# Troubleshooting

This topic suggests fixes for common problems: connections and certificates, signing in, locked Onyx rooms, sound, missing art and settings. It ends with how to report a problem.

## Windows asks before starting Comic Chat

Comic Chat is not signed with a commercial certificate, so Windows SmartScreen may ask you to confirm the first time you start it. If you downloaded it from the project's own page, choose to run it anyway.

## Cannot connect

If Comic Chat says it *could not connect to server or network*:

- Check the server address and port in the Connect dialog. Servers normally use 6697 for encrypted connections and 6667 for plain ones. Using the plain port with **Encrypt the connection (TLS)** turned on, or the other way round, fails.
- Check that your internet connection works and that a firewall is not blocking Comic Chat.
- Try another server in the same network, or one of the default servers.

If the server is full, or has banned your address, Comic Chat says so. Try another server.

## Certificate errors

If Comic Chat says *The secure IRC connection failed*, the encrypted connection could not be set up. Check the server address, the TLS port, and any client certificate you set under **Certificate**.

A server with a self-signed or expired certificate, or one issued for another name, fails this check. If you trust the server, you can:

- enter its SHA-256 fingerprint under **Fingerprint**, which keeps the connection verified; or
- turn on **Accept invalid certificates**, which keeps the connection encrypted but unverified.

Both are on the **Servers** page of **View > Options**; see [Servers and sign-in](servers-and-sign-in.html). Get the fingerprint from the server's operator, not from the server itself.

## Fingerprint mismatch

If Comic Chat says *The server presented a different certificate than the trusted fingerprint*, the server's certificate does not match the fingerprint you saved, and the connection was closed. The message shows the fingerprint the server presented.

This can mean the server's operator renewed the certificate, or that someone is intercepting your connection. Check the new fingerprint with the operator before you replace the saved one.

## Sign-in failures

If Comic Chat says *Account sign-in failed*, the server refused the account or did not finish signing you in.

- Check **Username** and **Sign in using** on the **Servers** page, and retype the password or token when asked.
- Make sure the server supports the method you chose. If a fixed SCRAM method fails, try **SASL: best available (SCRAM, then PLAIN)**.
- SASL sign-in needs an encrypted, verified connection. It cannot be used with **Accept invalid certificates**.
- With two-factor sign-in, the password cannot contain spaces, and the code must be the current one from your authenticator app.
- For services sign-in, check that you registered the account with the network's services and that the right service is chosen.

If your nickname is already in use, Comic Chat asks for another in the **Enter New Nickname** dialog.

## Nothing in the room is allowed

In an Onyx room, sending messages and comic actions stays locked until the server confirms the room's policy over a verified encrypted connection. The status bar says *Onyx sending is locked...*.

- Wait a moment after entering; the confirmation usually arrives quickly.
- Make sure the connection is verified. A connection made with **Accept invalid certificates** never counts as verified; use a pinned **Fingerprint** instead.
- A room that requires end-to-end encryption stays locked in the standard program.

If **Onyx Room Call** is greyed out, the room, connection or account does not meet the conditions for calls. See [Onyx servers](onyx.html).

## You are a spectator

If Comic Chat says you are a spectator and not allowed to communicate, the room is moderated. Only hosts and speakers can talk; ask a host to make you a speaker.

## No sound

- Check that **Play sounds** is on, on the **Settings** page of **View > Options**.
- Check the **Sound search path** on the same page. You hear a sound only if the same file is in one of those folders on your computer.
- Check the Windows volume and the output device.
- **View > Turn Off Sounds** stops sounds that are playing; it does not turn sound off for good.

For calls, see *Devices and privacy* in [Onyx servers](onyx.html).

## Art is missing

Comic Chat's characters and backgrounds are in the `ComicArt` folder beside the program. If the **Character** or **Background** lists are empty, or Comic Chat reports an invalid art file, reinstall or unpack the program again so that `ComicArt` sits next to it.

Comic Chat no longer downloads characters or backgrounds; the art servers are gone. If someone uses a character you do not have, they are drawn as one of yours. See [Characters and backgrounds](characters-and-backgrounds.html).

## Disconnected for flooding

Comic Chat paces what you send so the server does not drop you. Make sure **Pace what I send** is on in **View > Flood Protection...**. See [Flood protection](flood-protection.html).

## Where settings are kept

Comic Chat keeps its settings in the Windows registry under `HKEY_CURRENT_USER\Software\Microsoft\Microsoft Comic Chat`. Scripts are in `%APPDATA%\Comic Chat\Scripts`.

If settings seem wrong and you want to start over, close Comic Chat, use Registry Editor to export the key as a backup, then delete it. Comic Chat starts with its standard settings the next time. Remembered passwords are lost when you do this.

## Reporting a problem

Choose **Help > Report a Problem...** to open the project's issue tracker in your web browser: [Comic Chat: Reinked issues](https://github.com/devinkbrown/comic-chat-reinked/issues).

A good report says:

- the version, from **Help > About Comic Chat: Reinked**;
- your Windows version;
- what you did, what you expected, and what happened instead;
- the exact text of any message.

Typing `/sysinfo -l` shows your system details in the status window without sending them anywhere, which can help you fill in the report. Never include passwords, tokens or two-factor codes in a report.

## See also

- [Servers and sign-in](servers-and-sign-in.html)
- [Onyx servers](onyx.html)
- [Getting started](getting-started.html)
- [About Comic Chat: Reinked](about.html)
