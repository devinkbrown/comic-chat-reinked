#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""A tiny scripted IRC server for the native interfaces' screenshot self-tests.

It welcomes one client, lets it join #root with two made-up members and plays
a short conversation so the comic page has something to draw. Everything it
says is invented for the test.
"""
import socket
import sys
import threading
import time

CONVERSATION = [
    ("Bolo", "Has anyone seen the lighthouse keeper today?"),
    ("Lynnea", "He went past the cliffs at dawn."),
    ("Bolo", "\x01ACTION waves from the harbour\x01"),
    ("Lynnea", "Tell him the tea is ready!"),
    ("Bolo", "Will do. Is the storm still coming?"),
    ("Lynnea", "Not until tonight, the radio says."),
]


def serve(client: socket.socket) -> None:
    nick = "guest"
    buffer = b""

    def send(line: str) -> None:
        client.sendall((line + "\r\n").encode())

    negotiating = False
    user_seen = False

    def welcome() -> None:
        send(f":fixture 001 {nick} :Welcome to the fixture network")
        send(f":fixture 005 {nick} NETWORK=Fixture CHANTYPES=# PREFIX=(ov)@+ :are supported")
        send(f":fixture 376 {nick} :End of MOTD")

    def converse() -> None:
        time.sleep(1.0)
        for who, text in CONVERSATION:
            send(f":{who}!{who.lower()}@fixture PRIVMSG #root :{text}")
            time.sleep(0.4)

    while True:
        try:
            data = client.recv(4096)
        except OSError:
            return
        if not data:
            return
        buffer += data
        while b"\n" in buffer:
            raw, buffer = buffer.split(b"\n", 1)
            line = raw.decode(errors="replace").rstrip("\r")
            verb, _, rest = line.partition(" ")
            verb = verb.upper()
            if verb == "CAP" and rest.startswith("LS"):
                negotiating = True
                send(":fixture CAP * LS :multi-prefix message-tags")
            elif verb == "CAP" and rest.startswith("REQ"):
                # Everything asked for, as the client asks only for what was offered.
                send(":fixture CAP * ACK :" + rest[4:].lstrip(":"))
            elif verb == "CAP" and rest.startswith("END"):
                negotiating = False
                if user_seen:
                    welcome()
            elif verb == "NICK":
                nick = rest.split()[0].lstrip(":")
            elif verb == "USER":
                # As real servers do, registration waits for CAP END.
                user_seen = True
                if not negotiating:
                    welcome()
            elif verb == "PING":
                send(f":fixture PONG fixture {rest}")
            elif verb == "JOIN":
                channel = rest.split()[0].lstrip(":")
                send(f":{nick}!{nick.lower()}@fixture JOIN {channel}")
                send(f":fixture 353 {nick} = {channel} :@Bolo +Lynnea {nick}")
                send(f":fixture 366 {nick} {channel} :End of NAMES")
                threading.Thread(target=converse, daemon=True).start()
            elif verb == "PART":
                channel = rest.split()[0].lstrip(":")
                send(f":{nick}!{nick.lower()}@fixture PART {channel}")
            elif verb == "QUIT":
                client.close()
                return


def main() -> None:
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 16667
    lifetime = float(sys.argv[2]) if len(sys.argv) > 2 else 120
    server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    server.bind(("127.0.0.1", port))
    server.listen()
    server.settimeout(lifetime)
    print(f"fixture listening on 127.0.0.1:{port}", flush=True)
    deadline = time.time() + lifetime
    while time.time() < deadline:
        try:
            client, _ = server.accept()
        except socket.timeout:
            break
        threading.Thread(target=serve, args=(client,), daemon=True).start()


if __name__ == "__main__":
    main()
