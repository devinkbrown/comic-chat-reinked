"""Exercise the C ABI against an independent OpenSSL TLS 1.3 server."""

import argparse
import ctypes as ct
import hashlib
import ipaddress
from pathlib import Path
import ssl
import time


class Bytes(ct.Structure):
    _fields_ = [("data", ct.c_void_p), ("size", ct.c_size_t)]

    @classmethod
    def wrap(cls, data):
        return cls(ct.cast(ct.c_char_p(data), ct.c_void_p), len(data))

    def read(self):
        return ct.string_at(self.data, self.size) if self.size else b""


class Output(ct.Structure):
    _fields_ = [("wire", Bytes), ("plain", Bytes), ("ready", ct.c_int), ("peer_closed", ct.c_int)]


def bind(path):
    dll = ct.CDLL(str(path.resolve()))
    client, out = ct.c_void_p, ct.POINTER(Output)
    for name, types in {
        "create": [ct.POINTER(client), Bytes, ct.POINTER(Bytes), ct.c_size_t, ct.c_int64, ct.c_int],
        "start": [client, out],
        "receive": [client, Bytes, out],
        "send": [client, Bytes, out],
        "close": [client, out],
        "destroy": [client],
    }.items():
        fn = getattr(dll, "cc_armor_" + name)
        fn.argtypes = types
        fn.restype = None if name == "destroy" else ct.c_char_p
    dll.cc_armor_set_client_identity.argtypes = [ct.c_void_p, Bytes, ct.c_char_p]
    dll.cc_armor_set_client_identity.restype = ct.c_char_p
    dll.cc_armor_allow_unverified.argtypes = [ct.c_void_p]
    dll.cc_armor_allow_unverified.restype = ct.c_char_p
    dll.cc_armor_peer_fingerprint.argtypes = [ct.c_void_p, ct.c_char_p]
    dll.cc_armor_peer_fingerprint.restype = ct.c_int
    return dll


def exchange(dll, context, name, ca, now, system=0, identity=None, unverified=False, seen=None):
    """Runs one session. Returns the client certificate fingerprint the
    adapter reported, if an identity was given."""
    root = Bytes.wrap(ca)
    client, out = ct.c_void_p(), Output()
    def check(err):
        if err:
            raise ValueError(err.decode())

    check(dll.cc_armor_create(ct.byref(client), Bytes.wrap(name), ct.byref(root), 1, now, system))
    mine = None
    if identity is not None:
        buffer = ct.create_string_buffer(32)
        try:
            check(dll.cc_armor_set_client_identity(client, Bytes.wrap(identity), buffer))
        except ValueError:
            dll.cc_armor_destroy(client)
            raise
        mine = buffer.raw
    if unverified:
        check(dll.cc_armor_allow_unverified(client))
    names = []
    context.sni_callback = lambda sock, sni, ctx: names.append(sni)
    try:
        ipaddress.ip_address(name.decode("ascii"))
    except ValueError:
        expected_sni = name.decode("ascii").removesuffix(".")
    else:
        expected_sni = None
    incoming, outgoing = ssl.MemoryBIO(), ssl.MemoryBIO()
    server = context.wrap_bio(incoming, outgoing, server_side=True)
    def send_to_client():
        plain = bytearray()
        while outgoing.pending:
            data = outgoing.read(17)
            check(dll.cc_armor_receive(client, Bytes.wrap(data), ct.byref(out)))
            incoming.write(out.wire.read())
            plain.extend(out.plain.read())
        return plain

    try:
        check(dll.cc_armor_start(client, ct.byref(out)))
        assert not out.ready
        incoming.write(out.wire.read())
        for _ in range(10):
            try:
                server.do_handshake()
                break
            except ssl.SSLWantReadError:
                assert names == [expected_sni], (name, names, expected_sni)
                send_to_client()
        else:
            raise AssertionError("handshake stalled")
        send_to_client()
        assert out.ready and server.version() == "TLSv1.3"
        if mine is not None:
            peer = server.getpeercert(binary_form=True)
            assert peer and hashlib.sha256(peer).digest() == mine, "client certificate fingerprint"
        leaf = ct.create_string_buffer(32)
        assert dll.cc_armor_peer_fingerprint(client, leaf) == 1
        if seen is not None:
            seen.append(leaf.raw)
        message = b"PRIVMSG #armor :hello\r\n"
        check(dll.cc_armor_send(client, Bytes.wrap(message), ct.byref(out)))
        incoming.write(out.wire.read())
        assert server.read() == message
        reply = b":server NOTICE * :hello\r\n"
        server.write(reply)
        assert send_to_client() == reply
        try:
            server.unwrap()
        except ssl.SSLWantReadError:
            pass
        send_to_client()
        assert out.peer_closed
        check(dll.cc_armor_close(client, ct.byref(out)))
        incoming.write(out.wire.read())
        server.unwrap()
    finally:
        dll.cc_armor_destroy(client)
    return mine


def mutual(dll, args, root, now):
    """Mutual TLS with each accepted key format, unverified servers and the
    identity rejections."""
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = context.maximum_version = ssl.TLSVersion.TLSv1_3
    context.load_cert_chain(args.cert, args.key)
    context.verify_mode = ssl.CERT_REQUIRED
    context.load_verify_locations(args.client_ca)
    for pem in args.client_identity:
        exchange(dll, context, b"localhost", root, now, identity=pem.read_bytes())
        print("client certificate accepted", pem.name)
    leaf = ssl.PEM_cert_to_DER_cert(args.cert.read_text().split("-----END CERTIFICATE-----")[0] + "-----END CERTIFICATE-----\n")
    plain = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    plain.minimum_version = plain.maximum_version = ssl.TLSVersion.TLSv1_3
    plain.load_cert_chain(args.cert, args.key)
    for host, anchor, when in [(b"wrong.example", root, now), (b"localhost", b"invalid DER", now),
                               (b"localhost", root, 253402300799)]:
        seen = []
        exchange(dll, plain, host, anchor, when, unverified=True, seen=seen)
        assert seen == [hashlib.sha256(leaf).digest()], "unverified server fingerprint"
    print("unverified servers accepted with their certificate fingerprint")
    for pem, expected in args.reject:
        try:
            exchange(dll, context, b"localhost", root, now, identity=Path(pem).read_bytes())
        except ValueError as e:
            assert str(e) == expected, (pem, str(e), expected)
            print("rejected identity", Path(pem).name, str(e))
        else:
            raise AssertionError("unexpected identity acceptance " + pem)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("library", type=Path)
    p.add_argument("cert", type=Path, help="PEM server chain with a localhost DNS SAN")
    p.add_argument("key", type=Path)
    p.add_argument("ca", type=Path, help="PEM trust anchor for the test chain")
    p.add_argument("--ip-san", action="append", default=[], type=ipaddress.ip_address,
                   help="also complete a handshake for this IP SAN in the test certificate")
    p.add_argument("--client-ca", type=Path, help="CA the server uses to verify client certificates")
    p.add_argument("--client-identity", action="append", default=[], type=Path,
                   help="PEM certificate and key the client presents (repeatable)")
    p.add_argument("--reject", nargs=2, action="append", default=[], metavar=("PEM", "ERROR"),
                   help="an identity the adapter must refuse with this error")
    args = p.parse_args()
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = context.maximum_version = ssl.TLSVersion.TLSv1_3
    context.load_cert_chain(args.cert, args.key)
    root = ssl.PEM_cert_to_DER_cert(args.ca.read_text())
    now = int(time.time())
    dll = bind(args.library)
    exchange(dll, context, b"localhost", root, now)
    for address in args.ip_san:
        exchange(dll, context, str(address).encode("ascii"), root, now)
    checks = [
        (b"wrong.example", root, now, "CertificateNameMismatch"),
        (b"192.0.2.1", root, now, "CertificateNameMismatch"),
        (b"2001:db8::1", root, now, "CertificateNameMismatch"),
        (b"localhost", b"invalid DER", now, "UnknownCa"),
        (b"localhost", root, 1, "NotYetValid"),
        (b"localhost", root, 253402300799, "Expired"),
    ]
    for host, anchor, when, expected in checks:
        try:
            exchange(dll, context, host, anchor, when)
        except ValueError as e:
            assert str(e) == expected, (str(e), expected)
            print("rejected", host.decode(), str(e))
        else:
            raise AssertionError("unexpected certificate acceptance")
    if args.client_ca:
        mutual(dll, args, root, now)
    print("TLS 1.3 verified, exchanged IRC records and authenticated shutdown")


if __name__ == "__main__":
    main()
