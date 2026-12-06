# Onyx servers

This topic covers Onyx servers: how to add one, how room policies decide what you can do in a room, how to sign in, and how to join a room's voice and video call.

## What Onyx is

Onyx is a chat server that adds accounts, per-room security policies, protected (end-to-end encrypted) rooms and room calls to IRC. Comic Chat connects to Onyx servers over verified encrypted connections only.

## Adding an Onyx server

1. Choose **File > New Connection** (Ctrl+N).
2. On the **Connect** tab, click **Add...**.
3. Type the server's **Server address** and turn on **This is an Onyx server**. TLS is turned on for you and cannot be turned off, and the port becomes 6697.
4. Click **OK**.

In **View > Options > Servers**, the same server shows **Onyx room policy** turned on. You can turn this on for any server to make Comic Chat require a verified encrypted connection and check room policies, even if the server does not advertise its Onyx features. **Accept invalid certificates** cannot be used with it, but a pinned **Fingerprint** can. See [Servers and sign-in](servers-and-sign-in.html).

## Room policies

Each Onyx room has a policy saying whether ordinary, unencrypted messages are allowed in it. Comic Chat waits for the server to confirm the policy, over a verified encrypted connection, before it lets you take part.

- Until the policy is confirmed, the room is read-only: you can read, but sending messages and comic actions is locked. The status bar says *Onyx sending is locked until a verified TLS server confirms room encryption permits plaintext.*
- If the room requires end-to-end encryption, it stays locked.
- If the policy changes while you are in the room, the earlier confirmation no longer counts, and Comic Chat checks again.

Protected messages that the standard program cannot read are shown as a locked placeholder in the conversation.

## Signing in to an Onyx account

On the **Servers** page, choose how to sign in under **Sign in using**:

- **SASL: best available (SCRAM, then PLAIN)**, or one of the fixed SCRAM choices, for an account password.
- **SASL: Onyx session token** for a session token issued by the server.

Enter your account name in **Username**. Comic Chat asks for the password or token in a masked field each time you connect. If your account uses two-factor authentication, it then asks for the code from your authenticator app. Rooms open only after the server confirms the sign-in. See [Servers and sign-in](servers-and-sign-in.html).

## Onyx room calls

An Onyx room can have a voice and video call that people in the room can join.

### When calls are offered

The call commands are available only when all of these are true:

- you are connected to the server over a verified encrypted connection;
- you are signed in to an account;
- you are in an Onyx room whose confirmed policy permits calls.

Otherwise the commands are greyed out. Rooms that require end-to-end encryption refuse calls.

### Starting or joining a call

Open the call window in any of these ways:

- **Room > Onyx Room Call...**
- **Member > Start Onyx Call...**, also on a member's right-click menu
- the call button on the member toolbar

Then:

1. Check the **Microphone**, **Speaker** and **Camera** lists. They start on the system defaults and update when you plug in or remove a device.
2. Click **Join** to join with your microphone, or **Join with Video** to join with your microphone and camera.
3. Turn on **Mute my microphone** whenever you want to stay quiet.
4. Click **Leave** to leave the call, or **Close** to close the window and leave.

While you are in a call the device lists are locked. The picture area shows the room's video, with your own picture in the corner, and says how many others are in the call.

> Calls send audio and video without encryption. Other people on the network can receive them. The call window says so before you join.

### When a call ends

Your call ends when you leave the room, disconnect, change your nickname or account, or the room's policy changes. The window says why.

### Devices and privacy

If the microphone or camera cannot be opened, check that it is connected and that Windows lets desktop apps use it, in **Settings > Privacy & security > Microphone** or **Camera**. The camera needs Windows' Media Foundation; voice calls work without it.

Comic Chat speaks the same call format as the other Comic Chat: Reinked clients that support Onyx calls, so people using either can be in the same call.

## Device review and protected rooms

Builds of Comic Chat made with the optional Onyx device bridge add **Verify Onyx devices...** to the **Room** menu, for reviewing the devices that can read an account's protected rooms. The standard program does not include it: it keeps protected rooms locked and shows their messages as placeholders.

## See also

- [Servers and sign-in](servers-and-sign-in.html)
- [Rooms](rooms.html)
- [Troubleshooting](troubleshooting.html)
