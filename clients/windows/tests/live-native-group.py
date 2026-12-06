"""Drive two original x64 MFC clients through a disposable pinned Onyx server."""
from pathlib import Path
from contextlib import ExitStack
import os
import re
import socket
import ssl
import subprocess
import sys
import tempfile
import time

portable = Path(__file__).resolve().parents[3] / "clients/portable/tests"
sys.path.insert(0,str(portable))
from live_onyx_group import Wire, vacant_port


def start_onyx(daemon,cfg,tmp,plain,stack):
    # Keep the daemon's output so a start-up failure explains itself.
    log=open(Path(tmp)/"onyx.log","wb");stack.callback(log.close)
    process=subprocess.Popen([daemon,cfg],cwd=tmp,stdout=log,stderr=subprocess.STDOUT)
    stack.callback(process.wait,10);stack.callback(process.terminate)
    deadline=time.monotonic()+20
    while True:
        try:
            with socket.create_connection(("127.0.0.1",plain),.15):return process
        except OSError:
            if process.poll() is not None or time.monotonic()>=deadline:
                log.flush()
                text=(Path(tmp)/"onyx.log").read_text(errors="replace")[-4000:]
                raise RuntimeError("Onyx did not start"+"\n--- Onyx output ---\n"+(text or "(none)"))
            time.sleep(.05)


class Window:
    def __init__(self,exe,port,root,account,backups):
        self.account=account
        self.proc=subprocess.Popen([exe,str(port),root,account],stdin=subprocess.PIPE,stdout=subprocess.PIPE,encoding="utf-8",
            env=dict(os.environ,COMIC_CHAT_MFC_TEST_BACKUPS=str(backups)))
    def ask(self,command):
        self.proc.stdin.write(command+"\n");self.proc.stdin.flush()
        line=self.proc.stdout.readline()
        if not line:raise RuntimeError(f"{self.account} client exited during {command.split()[0]}")
        return line.rstrip()
    def ok(self,cmd):
        if self.ask(cmd)!="OK":raise RuntimeError(f"{self.account} {cmd.split()[0]} control unavailable")
    def wait(self,cmd,prefix):
        deadline=time.monotonic()+15
        while time.monotonic()<deadline:
            response=self.ask(cmd)
            if response.startswith(prefix):return response
            time.sleep(.03)
        raise RuntimeError(f"{self.account} {cmd.split()[-1]} expected {prefix}: {response[:170]}")
    def status(self,prefix):
        return self.wait("TEXT g groupStatus",prefix)
    def enroll(self):
        self.wait("READY","OK");self.ok("JOIN #lobby");self.ok("DEV")
        self.ok("YES d enrollLocalDevice")
        self.fingerprint=self.wait("TEXT d localDeviceStatus","Enrolled.").split()[-1]
        assert len(self.fingerprint)==64
        self.ok("GROUP #lobby");self.ok("SET g groupNetwork fixture-network");self.ok("CLICK g groupActivate")
        self.status("Device selected")
        self.ok("RUNTIME")
    def trust(self,other):
        self.ok("DEV");self.ok("SET d deviceAccount "+other.account);self.ok("CLICK d lookupDevices")
        self.wait("TEXT d deviceReviewStatus","Select a device")
        self.ok("SET d deviceFingerprint "+"0"*64);self.ok("CLICK d verifyDevice")
        self.wait("TEXT d deviceReviewStatus","Fingerprint mismatch")
        self.ok("SET d deviceFingerprint "+other.fingerprint);self.ok("CLICK d verifyDevice")
        self.wait("TEXT d deviceReviewStatus","Device fingerprint verified")
    def send(self,other,text):
        self.ok("SET g nativePrivateDraft "+text);self.ok("CLICK g nativePrivateSend")
        deadline=time.monotonic()+10
        while time.monotonic()<deadline:
            if text in other.ask("TEXT g nativePrivateTranscript"):return
            time.sleep(.03)
        raise RuntimeError(f"Encrypted message missing: {self.ask('TEXT g groupStatus')[:120]} / {other.ask('TEXT g groupStatus')[:120]}")
    def send_wire(self, wire):
        self.ok("SET g nativePrivateDraft " + wire)
        self.ok("CLICK g nativePrivateSend")
        deadline = time.monotonic() + 15
        while time.monotonic() < deadline:
            if self.ask("TEXT g nativePrivateDraft") == "":
                return
            time.sleep(.05)
        raise RuntimeError("Protected comic payload was not sent")

    def check_poses(self, peer):
        def received(body, visible):
            self.send_wire(body)
            deadline = time.monotonic() + 10
            while time.monotonic() < deadline:
                if visible in peer.ask("TEXT g nativePrivateTranscript"):
                    return
                time.sleep(.05)
            raise RuntimeError("Missing private comic message")
        self.send_wire("# Appears as Bolo")
        hashes = set()
        for index in (0, 1):
            body = f"(#G{index}00E{index}00M1) MFC confidential pose {index}"
            received(body, f"MFC confidential pose {index}")
            expected = peer.ask(f"REFERENCE {index} {index}")
            peer.ok(f"MATCHPOSE {index} {index}")
            if "--native-viewport" in sys.argv:
                peer.ok("MATCHVIEW")
            hashes.add(expected)
            if expected in ("NO","NONE") or peer.ask("POSEHASH g nativePrivateTranscript") != expected:
                raise RuntimeError("Private widget differs from original character renderer")
        if "--native-pair" in sys.argv:
            peer.ok("PAIR")
            print("Two private actor slots matched original placement and both Woodring anchors; public outputs stayed redacted.",flush=True)
        for tag, payload in (("batch","# Appears as ../../missing"),
                             ("label","(#G100E100M1) MFC confidential replayed pose")):
            peer.ok("TAGNEXT "+tag)
            self.send_wire(payload)
            peer.wait("TAGGED","OK")
        assert "MFC confidential replayed pose" not in peer.ask("TEXT g nativePrivateTranscript")
        if "--native-viewport" in sys.argv:
            peer.ok("MATCHVIEW")
            peer.ok("MATCHPOSE 1 1")
        received("(#G000E000M1) MFC confidential after tagged controls","MFC confidential after tagged controls")
        assert peer.ask("POSEHASH g nativePrivateTranscript")==peer.ask("REFERENCE 0 0")
        if "--native-viewport" in sys.argv:
            peer.ok("MATCHVIEW")
            for mode, msg in (("M3", "thought"), ("M2", "whisper"), ("M5", "action"), ("M4","shout"),
                              ("M1Tother", "addressed"), ("M1", "unsupported \u96ea"), ("M1", "oversize " + "w" * 513),
                              ("M1", "unicode " + "\u03b1"*130), ("M1", "long " + "word " * 44)):
                received("(#G000E000" + mode + ") MFC confidential " + msg, "MFC confidential " + msg)
                if "--native-navigation" in sys.argv and msg.startswith("long "):
                    peer.wait("TEXT g nativePrivatePagePosition","Page 1 of ")
                else:
                    peer.ok("NOVIEW g nativePrivateTranscript")
        peer.ok("EMPTYPOSE")
        assert len(hashes)==2
        if "--native-balloons" in sys.argv[1:]:
            import ctypes
            if ctypes.windll.kernel32.GetACP()==1252:
                sample="MFC confidential caf\u00e9 \u2014 d\u00e9j\u00e0 vu"
                annotation = "(#G000E000M1) " if "--native-viewport" in sys.argv else ""
                received(annotation+sample,sample)
                if annotation: peer.ok("MATCHVIEW")
            peer.ok("BALLOON")
            if "--native-latin-pages" in sys.argv:
                phrase = "Caf\u00e9, \u201cOl\u00e1\u201d \u2014 \u20ac5, d\u00e9j\u00e0 vu. "
                text = "MFC confidential. " + phrase*7
                received("(#G000E000M1) "+text,text)
                if ctypes.windll.kernel32.GetACP()==1252:
                    token=peer.ask("CONTID")
                    pages=int(peer.ask(f"CONT {token} 0"))
                    assert 2 <= pages <= 8
                    for n in range(pages):
                        peer.ok(f"READPAGE g nativePrivatePagePosition Page {n+1} of {pages}")
                        peer.ok(f"MATCHPAGE {token} {n}")
                        if n+1<pages: peer.ok("KEYNAV g nativePrivateNextPage")
                    peer.ok("DISABLED g nativePrivateNextPage")
                    peer.ok("KEYNAV g nativePrivatePreviousPage")
                    peer.ok(f"MATCHPAGE {token} {pages-2}")
                else: peer.ok("NOVIEW g nativePrivateTranscript")
                for suffix in ("\u96ea","\U0001f600","e\u0301","\u2212"):
                    received("(#G000E000M1) "+text+suffix,text+suffix)
                    peer.ok("NOPAGER g nativePrivateTranscript")
                    peer.ok("NOVIEW g nativePrivateTranscript")
                print("Paged verified Latin glyphs; unsupported tail stayed in the private transcript.",flush=True)
            print("Private memory-DC balloon matched original GDI drawing; public save, print and recall stayed redacted while its pixels were retained.",flush=True)
        else:
            peer.ok("OUTPUT")
        assert peer.ask("REFERENCE 127 127") == "NONE"
        received("(#Gz00Ez00M1) MFC confidential unsupported pose","MFC confidential unsupported pose")
        assert peer.ask("POSEHASH g nativePrivateTranscript") == "NONE"
        self.send_wire("# Appears as ../../bolo")
        received("(#G000E000M1) MFC confidential unknown actor","MFC confidential unknown actor")
        assert peer.ask("POSEHASH g nativePrivateTranscript") == "NONE"
        if "--native-continuation" in sys.argv:
            self.send_wire("# Appears as Bolo")
            long_text = "MFC confidential. " + "A rolling stone gathers no moss. " * 8
            received("(#G000E000M1) " + long_text,long_text)
            navigation = "--native-navigation" in sys.argv
            if not navigation: peer.ok("NOVIEW g nativePrivateTranscript")
            token = peer.ask("CONTID")
            assert len(token) == 32
            total = int(peer.ask(f"CONT {token} 0"))
            assert 3 <= total <= 8 and peer.ask(f"CONT {token} {total-1}") == str(total)
            assert peer.ask(f"CONT {token} {total}") == "NO"
            if navigation:
                peer.ok("DISABLED g nativePrivatePreviousPage")
                for page in range(total):
                    peer.wait("TEXT g nativePrivatePagePosition",f"Page {page+1} of {total}")
                    peer.ok(f"READPAGE g nativePrivatePagePosition Page {page+1} of {total}")
                    peer.ok(f"MATCHPAGE {token} {page}")
                    if page+1 < total: peer.ok("KEYNAV g nativePrivateNextPage")
                peer.ok("DISABLED g nativePrivateNextPage")
                peer.ok("KEYNAV g nativePrivatePreviousPage")
                peer.ok(f"MATCHPAGE {token} {total-2}")
                peer.ok("ARMNAV g nativePrivateNextPage")
            replacement = long_text.replace("rolling", "turning")
            received("(#G000E000M1) " + replacement,replacement)
            newer = peer.ask("CONTID")
            assert newer != token and int(peer.ask(f"CONT {newer} 1")) >= 3
            assert peer.ask(f"CONT {token} 1") == "NO"
            if navigation:
                peer.ok("OLDGONE g nativePrivateTranscript")
                peer.ok("STALEUP g nativePrivateNextPage")
                peer.ok(f"MATCHPAGE {newer} 0")
                peer.ok("ARMNAV g nativePrivateNextPage")
            self.send_wire("(#G000E000M1) " + replacement)
            deadline = time.monotonic() + 10
            while time.monotonic() < deadline and peer.ask("CONTID") == newer:
                time.sleep(.05)
            identical = peer.ask("CONTID")
            assert identical != newer and int(peer.ask(f"CONT {identical} 1")) >= 3
            assert peer.ask(f"CONT {newer} 1") == "NO"
            if navigation:
                peer.ok("OLDGONE g nativePrivateTranscript")
                peer.ok("STALEUP g nativePrivateNextPage")
                peer.ok(f"MATCHPAGE {identical} 0")
            received("MFC confidential next message","MFC confidential next message")
            current = peer.ask("CONTID")
            assert peer.ask(f"CONT {current} 0") == "1" and peer.ask(f"CONT {identical} 0") == "NO"
        self.send_wire("# Appears as Bolo, https://public.invalid/untrusted.avb")
        received("(#G000E000M1) MFC confidential local pixels","MFC confidential local pixels")
        assert peer.ask("POSEHASH g nativePrivateTranscript") == peer.ask("REFERENCE 0 0")
        if "--native-viewport" in sys.argv:
            peer.ok("MATCHVIEW")
        if "--native-navigation" in sys.argv:
            self.send_wire("(#G000E000M1) MFC confidential last message. " + "A rolling stone gathers no moss. " * 8)
            peer.wait("TEXT g nativePrivatePagePosition","Page 1 of ")
            peer.ok("KEYNAV g nativePrivateNextPage")
            peer.ok("MATCHPAGE " + peer.ask("CONTID") + " 1")
            print("Visible private speech pages matched original GDI through keyboard navigation and message replacement.",flush=True)
        print("Private native AVB receiver rendered two exact poses and rejected unknown catalog/pose indices.",flush=True)

    def retire(self):
        self.ok("CLICK g groupRelease");self.ok("DEV");self.ok("YES d retireLocalDevice")
        self.wait("TEXT d localDeviceStatus","Device removed")
    def close(self):
        if self.proc.poll() is None:
            try:self.ask("QUIT")
            except (OSError,RuntimeError):pass
        if not self.proc.stdin.closed:self.proc.stdin.close()
        try:self.proc.wait(6)
        except subprocess.TimeoutExpired:self.proc.kill();self.proc.wait()


def check_bound_pair(owner,guest,boundary,retired):
    def ticket(window,previous=None):
        deadline=time.monotonic()+12
        while time.monotonic()<deadline:
            value=window.ask("PAIRTICKET")
            if re.fullmatch("[0-9a-f]{32}",value) and value!=previous: return value
            time.sleep(.03)
        raise RuntimeError("No new authenticated two-speaker revision")
    view="--native-pair-view" in sys.argv
    def shown(window,token):
        # The product two-speaker panel must match an independent render of the ticket's pair.
        if not view: return
        expected=window.ask("PAIRREF "+token)
        assert re.fullmatch("[0-9]+",expected),expected
        deadline=time.monotonic()+12
        while time.monotonic()<deadline:
            if window.ask("PAIRHASH g nativePrivatePair")==expected: return
            time.sleep(.03)
        raise RuntimeError("Two-speaker panel does not match the authenticated pair")
    def hidden(window):
        if view: window.wait("NOPAIR g nativePrivatePair","OK")
    first="(#G000E000M1) HI"
    second="(#G100E100M1) YES"
    for window in (owner,guest): window.send_wire("# Appears as Bolo")
    owner.send_wire(first)
    owner.send_wire(first)
    assert guest.ask("PAIRTICKET")=="NO"
    guest.send_wire(second)
    a,b=ticket(owner),ticket(guest)
    owner.ok("PAIRROUTE "+a);guest.ok("PAIRROUTE "+b)
    shown(owner,a);shown(guest,b)
    owner.ok("PAIRSCOPES "+a)
    assert owner.ask("PAIRROUTE "+b)=="NO" and guest.ask("PAIRROUTE "+a)=="NO"
    owner.send_wire(first)
    a2,b2=ticket(owner,a),ticket(guest,b)
    assert owner.ask("PAIRROUTE "+a)=="NO" and guest.ask("PAIRROUTE "+b)=="NO"
    owner.ok("PAIRROUTE "+a2);guest.ok("PAIRROUTE "+b2)
    shown(owner,a2);shown(guest,b2)
    # A tagged copy is ineligible even when otherwise cryptographically valid.
    guest.ok("TAGNEXT label");owner.send_wire(first);guest.wait("TAGGED","OK")
    guest.ok("PAIRROUTE "+b2)
    guest.ok("TAGNEXT wrong-account");owner.send_wire(first);guest.wait("TAGGED","OK")
    guest.ok("PAIRROUTE "+b2)
    for operation in ("CHANGESENDER","CHANGEPOSE","CHANGEBODY"):
        guest.ok(operation+" g nativePrivateTranscript")
        assert guest.ask("PAIRROUTE "+b2)=="NO"
        owner.send_wire(first)
        b2=ticket(guest,b2)
        guest.ok("PAIRROUTE "+b2)
    owner.send_wire("(#G000E000M1) snow \u96ea")
    guest.wait("PAIRTICKET","NO")
    assert guest.ask("PAIRROUTE "+b2)=="NO"
    hidden(guest)
    owner.send_wire("# Appears as missing")
    owner.send_wire(first)
    assert guest.ask("PAIRTICKET")=="NO"
    owner.send_wire("# Appears as Bolo");owner.send_wire(first)
    a,b=ticket(owner),ticket(guest)
    owner.ok("PAIRROUTE "+a);guest.ok("PAIRROUTE "+b)
    shown(owner,a);shown(guest,b)
    if boundary=="downgrade":
        owner.ok("ROOMOFF")
        for window,token in ((owner,a),(guest,b)):
            window.wait("ROOMOPEN","OK")
            assert window.ask("PAIRROUTE "+token)=="NO"
            hidden(window)
    elif boundary=="disconnect":
        guest.ok("DROPVIEW")
        assert guest.ask("PAIRROUTE "+b)=="NO"
    elif boundary=="part":
        guest.ok("LEAVE")
        owner.wait("PAIRTICKET","NO")
        assert owner.ask("PAIRROUTE "+a)=="NO"
        hidden(owner)
    elif boundary=="retire":
        guest.retire();retired.add(guest.account)
        assert guest.ask("PAIRROUTE "+b)=="NO"
        owner.ok("SET g nativePrivateDraft withheld")
        owner.ok("CLICK g nativePrivateSend")
        deadline=time.monotonic()+12
        while time.monotonic()<deadline:
            if owner.ask("TEXT g groupStatus").startswith(("Every account needs a complete device directory",
                                                          "Verify the current room and its epoch before sending")): break
            time.sleep(.03)
        else: raise RuntimeError("Room did not confirm the retired-peer send hold")
        assert owner.ask("PAIRROUTE "+a)=="NO"
    else:
        if boundary=="CAP":
            # The private DIB is still selected when the live owner's tagged
            # capability withdrawal arrives. Its final revision check must fail.
            owner.ok("PAIRREVOKE "+a)
        else:
            owner.ok("SECURITY "+boundary)
        assert owner.ask("PAIRROUTE "+a)=="NO"
        hidden(owner)
    print("Authenticated pair revision, identical replacement, replay, original joint body/speech pixels"+(", product two-speaker panel" if view else "")+" and "+boundary+" checks passed.",flush=True)

def run_call(daemon,exe):
    """Room calls in the original client: permission, device lists, signaling and teardown."""
    with ExitStack() as stack:
        tmp=Path(stack.enter_context(tempfile.TemporaryDirectory(prefix="native-call-")))
        certs=dict(re.findall(r'char (ca|cert|key)\[\] = R"PEM\((.*?)\)PEM";',(portable/"tls_fixture.h").read_text(),re.S))
        for n,v in certs.items():(tmp/n).write_text(v,encoding="ascii")
        der=tmp/"root.der";der.write_bytes(ssl.PEM_cert_to_DER_cert(certs["ca"]))
        plain,tls=vacant_port(),vacant_port()
        def udp_port():
            with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as s:
                s.bind(("127.0.0.1",0));return s.getsockname()[1]
        media,native=udp_port(),udp_port()
        cfg=tmp/"onyx.toml"
        cfg.write_text(f"""[node]
id=1
[network]
server_name="localhost"
[listen]
host="127.0.0.1"
irc={plain}
media={media}
native_media={native}
media_host="127.0.0.1"
[tls]
enabled=true
port={tls}
cert_path="cert"
key_path="key"
dns_name="localhost"
[sasl]
enabled=true
account_db="accounts.db"
[accounts]
pbkdf2_rounds=10000
[media]
enabled=true
native_media_require_mac=true
[limits]
num_shards=1
""")
        process=start_onyx(daemon,cfg,tmp,plain,stack)
        for name in ("mfcowner","mfcguest"):
            w=Wire(tls,tmp/"ca",name,timeout=30);w.close()
        windows=[Window(exe,tls,der,name,tmp/"backups") for name in ("mfcowner","mfcguest")]
        for w in windows:stack.callback(w.close)
        boxes=("callMicrophone","callSpeaker","callCamera")
        for w in windows:
            w.wait("READY","OK")
            assert w.ask("CALLOK #mfccall")=="NO"  # not joined yet
            w.ok("JOIN #mfccall")
            w.wait("CALLOK #mfccall","OK")
            assert w.ask("CALLOK #elsewhere")=="NO"
        for w in windows:
            w.ok("CALL #mfccall");w.ok("VISIBLE c -")
            for box in boxes:w.ok(f"DEVICES c {box} open")
            w.ok("CLICK c joinVoice")
            for box in boxes:w.ok(f"DEVICES c {box} locked")
            deadline=time.monotonic()+15
            while time.monotonic()<deadline:
                acks,candidates,keys=map(int,w.ask("MEDIA").split())
                if acks and candidates and keys:break
                time.sleep(.05)
            else:raise RuntimeError(f"{w.account} call signaling stopped at {acks} {candidates} {keys}: "+w.ask("TEXT c callStatus"))
            w.ok("VISIBLE c -")
            w.ok("CALL #mfccall")  # an open call is raised, not duplicated
        owner,guest=windows
        owner.ok("PART #mfccall")
        deadline=time.monotonic()+10
        while time.monotonic()<deadline and owner.ask("VISIBLE c -")=="OK":time.sleep(.05)
        assert owner.ask("VISIBLE c -")=="NO" and owner.ask("CALLOK #mfccall")=="NO"
        assert owner.ask("CALL #mfccall")=="NO"
        guest.ok("VISIBLE c -")
        print("Original-client room calls: verified TLS/SASL sessions, plaintext room policy, device lists, "
              "real Onyx offer/answer, native endpoint and key delivery, and teardown on leaving passed.",flush=True)

def run(daemon,exe,scenario,poses=False):
    queued = scenario == "queue"
    with ExitStack() as stack:
        tmp=Path(stack.enter_context(tempfile.TemporaryDirectory(prefix="native-protected-")))
        certs=dict(re.findall(r'char (ca|cert|key)\[\] = R"PEM\((.*?)\)PEM";',(portable/"tls_fixture.h").read_text(),re.S))
        for n,v in certs.items():(tmp/n).write_text(v,encoding="ascii")
        der=tmp/"root.der";der.write_bytes(ssl.PEM_cert_to_DER_cert(certs["ca"]))
        plain,tls=vacant_port(),vacant_port()
        cfg=tmp/"onyx.toml"
        cfg.write_text(f"""[node]
id=1
[network]
server_name="localhost"
[listen]
host="127.0.0.1"
irc={plain}
[tls]
enabled=true
port={tls}
cert_path="cert"
key_path="key"
dns_name="localhost"
[sasl]
enabled=true
account_db="accounts.db"
[accounts]
pbkdf2_rounds=10000
[limits]
num_shards=1
""")
        process=start_onyx(daemon,cfg,tmp,plain,stack)
        for name in ("mfcowner","mfcguest"):
            w=Wire(tls,tmp/"ca",name,timeout=30);w.close()
        retired = set()
        # Reopen only this disposable daemon's exact account/port slots after a
        # failed run. The server must acknowledge retirement before vault deletion.
        def clean_accounts():
            for account in ("mfcowner", "mfcguest"):
                if account in retired:
                    continue
                closer = Window(exe, tls, der, account, tmp / "backups")
                try:
                    closer.wait("READY", "OK")
                    closer.ok("DEV")
                    closer.ok("CLICK d inspectLocalDevice")
                    deadline = time.monotonic() + 10
                    while time.monotonic() < deadline:
                        status = closer.ask("TEXT d localDeviceStatus")
                        if status.startswith("This account has no device"):
                            break
                        if status.startswith("Stored locally."):
                            closer.ok("YES d retireLocalDevice")
                            closer.wait("TEXT d localDeviceStatus", "Device removed")
                            break
                        time.sleep(.05)
                    else:
                        raise RuntimeError("Could not verify disposal of the fixture device")
                finally:
                    closer.close()
        stack.callback(clean_accounts)
        owner=Window(exe,tls,der,"mfcowner",tmp/"backups");stack.callback(owner.close)
        guest=Window(exe,tls,der,"mfcguest",tmp/"backups");stack.callback(guest.close)
        owner.enroll();guest.enroll()
        owner.ok("SET g groupNewRoom #MfC");owner.ok("CLICK g groupCreate");owner.status("Required-room policy verified")
        owner.ok("CLICK g groupReview");owner.status("Members and operator")
        owner.ok("CLICK g groupRotate");owner.status("Enter a backup passphrase")
        owner.ok("SET g groupBackupPass disposable MFC backup passphrase");owner.ok("CLICK g groupRotate");owner.status("Verified epoch 1")
        assert len(list((tmp/"backups").glob("*.ogbk")))==1
        owner.trust(guest);guest.trust(owner)
        guest.ok("GROUP #MfC");guest.ok("JOIN #MfC");guest.status("Required-room policy verified")
        guest.ok("CLICK g groupReview");guest.status("Members and operator")
        owner.ok("SET g groupBackupPass disposable MFC backup passphrase");owner.ok("CLICK g groupRotate")
        status=owner.status("Verified epoch 2")
        checkpoint=status.split("|")[1].split()[-1]
        guest.ok("SET g groupEpoch 2");guest.ok("SET g groupHash "+checkpoint)
        guest.ok("SET g groupFingerprint "+owner.fingerprint);guest.ok("CLICK g groupCheckpoint");guest.status("Verified epoch 2")
        owner.ok("CHECK #MfC");guest.ok("CHECK #MfC")
        owner.send(guest,"MFC confidential "+"x"*1450);guest.send(owner,"MFC confidential reply")
        assert int(guest.ask("REDACTED"))>0 and int(owner.ask("REDACTED"))>0
        owner.ok("PROJECTION");guest.ok("PROJECTION")
        if isinstance(scenario,str) and scenario.startswith("pair-"):
            check_bound_pair(owner,guest,scenario[5:],retired)
            return
        if isinstance(scenario, tuple):
            if "--native-viewport" in sys.argv:
                guest.send_wire("# Appears as Bolo")
                if "--native-navigation" in sys.argv:
                    guest.send_wire("(#G000E000M1) MFC confidential before account boundary. " + "A rolling stone gathers no moss. " * 8)
                    owner.wait("TEXT g nativePrivatePagePosition","Page 1 of ")
                    owner.ok("KEYNAV g nativePrivateNextPage")
                    owner.ok("MATCHPAGE " + owner.ask("CONTID") + " 1")
                else:
                    guest.send_wire("(#G000E000M1) MFC confidential before account boundary")
                    owner.wait("MATCHVIEW","OK")
            for window, event in zip((owner, guest), scenario):
                window.ok("SECURITY " + event)
                if "--native-navigation" in sys.argv: window.ok("NOPAGER g nativePrivateTranscript")
                if "--native-viewport" in sys.argv: window.ok("NOVIEW g nativePrivateTranscript")
                window.close()
            print("MFC tagged security transitions passed: " + ", ".join(scenario), flush=True)
            return
        if poses: owner.check_poses(guest)
        if "--native-continuation" in sys.argv:
            last_ticket = guest.ask("CONTID")
            assert len(last_ticket) == 32 and guest.ask(f"CONT {last_ticket} 0") != "NO"
        if scenario == "disconnect":
            guest.ok("DROPVIEW")
            if "--native-navigation" in sys.argv: guest.ok("NOPAGER g nativePrivateTranscript")
            if "--native-continuation" in sys.argv: assert guest.ask(f"CONT {last_ticket} 0") == "NO" and guest.ask("CONTID") == "NO"
            print("An active private balloon cleared during native socket teardown.",flush=True)
            return
        if scenario == "downgrade":
            for w in (owner,guest):
                w.ok("SET g nativePrivateDraft MFC confidential unsent")
                if "--native-viewport" in sys.argv:
                    w.ok("DRAFTCOPY g nativePrivateDraft")
            owner.ok("ROOMOFF")
            for w in (owner,guest):
                w.wait("ROOMOPEN","OK")
                if "--native-navigation" in sys.argv: w.ok("NOPAGER g nativePrivateTranscript")
                if "--native-continuation" in sys.argv: assert w.ask(f"CONT {last_ticket} 0") == "NO" and w.ask("CONTID") == "NO"
                assert w.ask("TEXT g nativePrivateDraft")==""
                assert w.ask("TEXT g nativePrivateTranscript")==""
                assert w.ask("POSEHASH g nativePrivateTranscript")=="NONE"
                if "--native-viewport" in sys.argv: w.ok("NOVIEW g nativePrivateTranscript")
                w.retire()
                retired.add(w.account)
            print("Private character surfaces and drafts cleared on a real policy downgrade.",flush=True)
            return
        count=int(guest.ask("REDACTED"))
        if queued:
            owner.ok("HOLD")
        else:
            guest.retire()
            retired.add(guest.account)
            if "--native-navigation" in sys.argv: guest.ok("NOPAGER g nativePrivateTranscript")
            assert guest.ask("TEXT g nativePrivateTranscript")==""
            if "--native-continuation" in sys.argv: assert guest.ask(f"CONT {last_ticket} 0") == "NO" and guest.ask("CONTID") == "NO"
            if poses: assert guest.ask("POSEHASH g nativePrivateTranscript")=="NONE"
            if "--native-viewport" in sys.argv: guest.ok("NOVIEW g nativePrivateTranscript")
        owner.ok("SET g nativePrivateDraft MFC confidential withheld");owner.ok("CLICK g nativePrivateSend")
        if queued:
            owner.wait("BLOCKED","OK");guest.ok("LEAVE");owner.wait("REVOKED","OK")
        else:
            deadline=time.monotonic()+12
            while time.monotonic()<deadline:
                status=owner.ask("TEXT g groupStatus")
                if status.startswith(("Every account needs a complete device directory","Verify the current room and its epoch before sending")):break
                time.sleep(.03)
            else:raise RuntimeError("No explicit directory or epoch hold after confirmed retirement")
            owner.ok("FENCE");owner.wait("FENCED","OK")
        guest.ok("FENCE");guest.wait("FENCED","OK")
        assert int(guest.ask("REDACTED"))==count
        if queued:
            guest.retire()
            retired.add(guest.account)
            owner.close()
            cleanup=Window(exe,tls,der,"mfcowner",tmp/"backups");stack.callback(cleanup.close)
            cleanup.wait("READY","OK");cleanup.ok("DEV");cleanup.ok("CLICK d inspectLocalDevice")
            cleanup.wait("TEXT d localDeviceStatus","Stored locally.")
            cleanup.ok("YES d retireLocalDevice");cleanup.wait("TEXT d localDeviceStatus","Device removed")
        else:owner.retire()
        retired.add(owner.account)
        print("MFC encrypted groups: real TLS/SASL sessions, device trust, backup consent, rotation, large encrypted text, "
              "redacted legacy parser input and "+("revocation during backpressure" if queued else "retired peer send hold")+" passed.")

if __name__=="__main__":
    poses = "--native-poses" in sys.argv[1:]
    args=[Path(a).resolve() for a in sys.argv[1:] if a not in ("--native-call","--native-call-only","--native-poses","--native-balloons","--native-viewport","--native-continuation","--native-navigation","--native-latin-pages","--native-pair","--native-pair-binding","--native-pair-view")]
    scenarios=["retire","queue",("CAP","LOGOUT"),("ACCOUNT","OWNER"),("NICK","LOGOUT")]
    if poses: scenarios.insert(0,"downgrade")
    if "--native-viewport" in sys.argv: scenarios.insert(1,"disconnect")
    if "--native-pair-binding" in sys.argv:
        scenarios[:0]=["pair-"+e for e in ("downgrade","disconnect","retire","part","CAP","OWNER")]
    if "--native-latin-pages" in sys.argv:
        from native_latin_acp import check_utf8_process
        check_utf8_process(args[1])
    if "--native-call" in sys.argv:
        run_call(*args)
        if "--native-call-only" in sys.argv:
            sys.exit(0)
    for scenario in scenarios:
        run(*args, scenario, poses)
