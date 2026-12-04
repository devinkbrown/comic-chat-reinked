"""Exercise two native Comic Chat group engines against a disposable pinned Onyx daemon."""
import argparse
import contextlib
import os
import re
import socket
import ssl
import subprocess
import tempfile
import time
from pathlib import Path


def vacant_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1",0))
        return s.getsockname()[1]


class Native:
    def __init__(self, command, account):
        self.p=subprocess.Popen([command,"--peer",account],stdin=subprocess.PIPE,stdout=subprocess.PIPE,text=True)
        self.identity=self.read().split()
        assert self.identity[0]=="DEVICE"

    def read(self):
        line=self.p.stdout.readline()
        if not line:
            raise RuntimeError("native peer exited")
        return line.strip()

    def ask(self, command):
        self.p.stdin.write(command+"\n")
        self.p.stdin.flush()
        return self.read()

    def close(self):
        self.p.stdin.close()
        self.p.wait(5)


class Wire:
    def __init__(self, port, roots, account, timeout=6):
        ctx=ssl.create_default_context(cafile=roots)
        self.sock=ctx.wrap_socket(socket.create_connection(("127.0.0.1",port)),server_hostname="localhost")
        self.sock.settimeout(timeout)
        self.file=self.sock.makefile("rb")
        self.send("CAP LS 302")
        self.until(" LS ")
        self.send("CAP REQ :message-tags account-tag echo-message onyx/e2ee")
        self.until(" ACK ")
        self.send("CAP END")
        self.send("NICK "+account)
        self.send("USER test 0 * :Local protocol fixture")
        self.until(" 001 ")
        self.send(f"REGISTER {account} * disposable-{account}-password")
        self.until("REGISTER SUCCESS")
        self.send("IRCX")
        self.until(" 800 ")

    def close(self):
        self.file.close()
        self.sock.close()

    def send(self,line):
        self.sock.sendall(line.encode()+b"\r\n")

    def until(self, marker):
        while True:
            line=self.file.readline(8192)
            if not line:
                raise RuntimeError("test daemon disconnected")
            line=line.decode().rstrip("\r\n")
            if " FAIL " in line or " WARN " in line:
                raise RuntimeError("daemon refused "+line.split(" :",1)[0])
            if marker in line:
                return line

    def directory(self, account, native):
        assert native.ask("DIRECTORY_BEGIN localhost "+account)=="OK"
        self.send("E2EEKEY LIST "+account)
        line=self.until(" :E2EEKEY DEVICE ")
        assert line.startswith(":localhost NOTICE ")
        match=re.fullmatch(r"account=([^ ]+) id=([^ ]+) alg=onyx-ogc1-v1 key=([A-Za-z0-9_-]+)",line.split(" :E2EEKEY DEVICE ")[1])
        assert match and match[1]==account
        end=self.until(" :E2EEKEY END ")
        assert end.endswith(f"account={account} devices=1")
        for event in (line,end):
            assert native.ask("DIRECTORY_NOTICE "+native.identity[1]+" "+event)=="OK"
        return match.groups()

    def apply(self, peer, kind):
        line=self.until(" E2EE."+kind.upper()+" ")
        route=line.split(" E2EE."+kind.upper()+" ")[1].split()
        room,account,device,*remaining=route
        return peer.ask(" ".join(["RECEIVE",account,"E2EEGROUP",room,kind,device,*remaining]))


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    for arg in ("daemon","native","cert","key","ca"):
        ap.add_argument("--"+arg,type=Path,required=True)
    ap.add_argument("--qt-client-test",type=Path,help="also enroll, reconnect and retire through the actual Qt UI")
    args=ap.parse_args()
    p,t=vacant_port(),vacant_port()
    with tempfile.TemporaryDirectory() as tmp, contextlib.ExitStack() as stack:
        cfg=Path(tmp)/"onyx.toml"
        cfg.write_text(f"""[node]
id = 1
[network]
name = "Onyx"
server_name = "localhost"
[listen]
host = "127.0.0.1"
irc = {p}
[tls]
enabled = true
port = {t}
cert_path = "{args.cert.resolve().as_posix()}"
key_path = "{args.key.resolve().as_posix()}"
dns_name = "localhost"
[sasl]
enabled = true
account_db = "accounts.db"
[accounts]
pbkdf2_rounds = 10000
[limits]
num_shards = 1
""")
        daemon=subprocess.Popen([args.daemon.resolve(),cfg],cwd=tmp,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
        stack.callback(daemon.wait,10)
        stack.callback(daemon.terminate)
        for _ in range(100):
            if daemon.poll() is not None:
                raise RuntimeError("test daemon exited during startup")
            try:
                with socket.create_connection(("127.0.0.1",p),.1):
                    break
            except OSError:
                time.sleep(.05)
        peers=[]
        for account in ("alice","bob"):
            native=Native(args.native,account)
            stack.callback(native.close)
            sock=Wire(t,args.ca,account)
            stack.callback(sock.close)
            _,account,device,record,fingerprint=native.identity
            sock.send(f"E2EEKEY ADD {device} onyx-ogc1-v1 {record}")
            sock.until(" :E2EEKEY ADDED ")
            peers.append((native,sock))
        owner,other=peers
        owner[1].send("CREATE #group")
        create=owner[1].until(" CREATE #group ")
        assert re.fullmatch(r":localhost CREATE #group 0[0-9a-fA-F]{8}",create)
        owner[1].send("NAMES #group")
        names=owner[1].until(" 353 ")
        assert len(names.split(" :")[-1].split())==1 and names.split(" :")[-1].lstrip("!~&@%.+")=="alice" and names.split(" :")[-1][0] in "!~&@", names
        owner[1].until(" 366 ")
        owner[1].send("PROP #group encryption-policy :required")
        owner[1].until("encryption-policy :required")
        def review(native,sock,trusted):
            _,account,device,record,fingerprint=trusted.identity
            row=sock.directory(account,native)
            assert row==(account,device.lower(),record)
            assert native.ask("PIN "+device+" "+fingerprint)=="OK"
        review(*owner,owner[0])
        assert owner[0].ask("CONFIGURE "+owner[0].identity[2])=="OK"
        assert owner[0].ask("GENESIS")=="OK"
        assert owner[0].ask("ROTATE")=="2"
        for _ in range(2):
            owner[1].send(owner[0].read())
        assert owner[1].apply(owner[0],"commit")=="HELD"
        assert owner[1].apply(owner[0],"welcome")=="READY"
        other[1].send("JOIN #group")
        other[1].until(" 366 ")
        for native,sock in peers:
            for trusted,_ in peers:
                review(native,sock,trusted)
            assert native.ask("CONFIGURE "+owner[0].identity[2])=="OK"
            assert native.ask("SEAL 616263")=="REJECT"
        assert owner[0].ask("ROTATE")=="3"
        controls=[owner[0].read() for _ in range(3)]
        for line in controls:
            owner[1].send(line)
        assert owner[1].apply(owner[0],"commit")=="HELD"
        assert owner[1].apply(owner[0],"welcome")=="READY"
        # Simulate the operators comparing the founder's actual accepted hash.
        checkpoint=owner[0].ask("HASH")
        assert other[0].ask("CHECKPOINT 2 "+checkpoint+" "+owner[0].identity[4])=="OK"
        assert other[1].apply(other[0],"commit")=="HELD"
        assert other[1].apply(other[0],"welcome")=="READY"
        for sender,recipient in ((owner,other),(other,owner)):
            body=os.urandom(720).hex()
            envelope=sender[0].ask("SEAL "+body.encode().hex())
            assert envelope.startswith("ONYXROOM1 ") and body not in envelope
            sender[1].send("@+onyx/e2ee=mls PRIVMSG #group :"+envelope)
            line=recipient[1].until(" PRIVMSG #group :ONYXROOM1 ")
            # echo-message includes our own most recent outbound message.
            if line.split(" PRIVMSG #group :")[1]!=envelope:
                line=recipient[1].until(" PRIVMSG #group :ONYXROOM1 ")
            assert line.split(" PRIVMSG #group :")[1]==envelope
            assert body not in line and recipient[0].ask("OPEN "+envelope)==body.encode().hex()
            assert recipient[0].ask("OPEN "+envelope)=="REJECT"
        if args.qt_client_test:
            account="devicefixture"
            provision=Wire(t,args.ca,account)
            provision.close()
            env=dict(os.environ,COMIC_CHAT_DEVICE_TEST_ACCOUNT=account,
                     COMIC_CHAT_DEVICE_TEST_PASSWORD=f"disposable-{account}-password",
                     COMIC_CHAT_CA_FILE=str(args.ca.resolve()),QT_QPA_PLATFORM="offscreen")
            subprocess.run([args.qt_client_test.resolve(),"--live-onyx-device",str(t)],env=env,timeout=80,check=True)
            owner[1].send("E2EEKEY LIST "+account)
            assert owner[1].until(" :E2EEKEY END ").endswith(f"account={account} devices=0")
            for member in ("guifounder", "guimember", "guicancel"):
                provision = Wire(t,args.ca,member)
                provision.close()
            subprocess.run([args.qt_client_test.resolve(),"--live-onyx-group",str(t)],env=env,timeout=150,check=True)
            for member in ("guifounder", "guimember", "guicancel"):
                owner[1].send("E2EEKEY LIST "+member)
                assert owner[1].until(" :E2EEKEY END ").endswith(f"account={member} devices=0")
        print("Two native group engines on pinned Onyx: TLS, accounts, ODD1, signed commit/self+peer welcomes, encrypted traffic in both directions, replay rejection passed.")


if __name__=="__main__":
    main()
