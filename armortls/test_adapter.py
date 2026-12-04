"""Exercise the C ABI against an independent OpenSSL TLS 1.3 server."""

import argparse
import ctypes as ct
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
    return dll


def exchange(dll, context, name, ca, now, system=0):
    root = Bytes.wrap(ca)
    client, out = ct.c_void_p(), Output()
    def check(err):
        if err:
            raise ValueError(err.decode())

    check(dll.cc_armor_create(ct.byref(client), Bytes.wrap(name), ct.byref(root), 1, now, system))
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


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("library", type=Path)
    p.add_argument("cert", type=Path, help="PEM server chain with a localhost DNS SAN")
    p.add_argument("key", type=Path)
    p.add_argument("ca", type=Path, help="PEM trust anchor for the test chain")
    p.add_argument("--ip-san", action="append", default=[], type=ipaddress.ip_address,
                   help="also complete a handshake for this IP SAN in the test certificate")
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
    print("TLS 1.3 verified, exchanged IRC records and authenticated shutdown")


if __name__ == "__main__":
    main()
