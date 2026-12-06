# Getting started

This topic walks you through your first connection: the Connect dialog, your saved servers, choosing a nickname, and the status window that shows what the server says.

## The first time you start Comic Chat

When Comic Chat starts, it opens the **Chat Connection** dialog so you can pick a server and a room. The dialog has several tabs:

- **Connect**: the server to use and what to do once connected.
- **Personal Info**: your nickname and the profile other people can read.
- **Character** and **Background**: how you look in the comic. These tabs appear when you are in Comic Strip view.

If you cancel the dialog, Comic Chat stays open and works offline. You can still open saved conversations, and connect later with **File > New Connection** (Ctrl+N).

## Choosing a nickname

Your nickname is the name other people see. Set it on the **Personal Info** tab before you connect.

1. In the Chat Connection dialog, click the **Personal Info** tab.
2. Type a name in **Nickname**.
3. Optionally fill in **Real name**, **E-mail address**, **WWW Home Page** and **Brief description of yourself**. Other Comic Chat users can read these with **Get Profile**.

If the nickname is already taken, Comic Chat shows the **Enter New Nickname** dialog when you connect, so you can choose another. You can change your nickname later; see [Members](members.html).

## The Connect tab

The **Servers** list shows every server you have saved, with its **Network**, **Address** and **Security** (whether the connection is encrypted).

- **Add...** opens a small dialog for a new server: its **Network name**, **Server address**, **Port**, **Encrypt the connection (TLS)** and **This is an Onyx server**. Leave the network name empty for a server on its own.
- **Edit...** changes the selected server in the same dialog.
- **Remove** deletes the selected server after asking you to confirm.
- Double-click a server to connect to it straight away.

Turning on **Encrypt the connection (TLS)** switches the port from 6667 to 6697, the usual secure port. An Onyx server always uses TLS. You can also type an address as `server:port`.

> Sign-in details, certificates and other security settings are not on this tab. Set them under **View > Options > Servers**; see [Servers and sign-in](servers-and-sign-in.html).

**Favorites** lists the rooms you have saved as favorites, so you can pick one to go to.

Under **Once connected**, choose what happens after the connection is made:

- **Go to chat room**: enter the room you type in the box, such as `#Comic_Chat`.
- **Show all available chat rooms**: open the **Chat Room List** so you can pick one.
- **Just connect to server**: connect without entering a room.

Click **OK** to connect.

## The default servers

Comic Chat comes with two servers at the top of the list:

| Network | Address | Connection |
|---|---|---|
| Eshmaki | `eshmaki.me` | Encrypted (TLS), port 6697 |
| Koach | `irc.koach.com` | Plain, port 6667 |

The Microsoft and MSN chat servers the original program used no longer exist. The first time you start this version it removes them from the list and adds the two servers above. Servers you added yourself are kept.

## Connecting and disconnecting

To connect to a server:

1. Choose **File > New Connection** (Ctrl+N), or click the connect button on the main toolbar.
2. Select a server in the **Servers** list.
3. Choose what to do under **Once connected**.
4. Click **OK**, or double-click the server.

The status bar shows progress. When an encrypted connection is ready it says *Connected securely* or, when the connection uses post-quantum key exchange, *Connected with post-quantum encryption*, followed by the protection used.

Each server opens in its own status window with its own room tabs, so you can be connected to several servers at once. Use **File > New Connection** again to add another.

To disconnect, choose **File > Disconnect**. The rooms stay open so you can read, save or print them, and Comic Chat works offline until you connect again.

## The status window

Every server has a status window, shown as the **Status** tab. It lists what the server tells you: the welcome messages, replies to commands you type, notices, flood protection reports and errors.

- Choose **View > Status Window** to show or hide it.
- Right-click it for **Copy** and **Clear History**.
- Commands such as `/sysinfo -l` and `/flood list` show their results here.

To read the server's message of the day again, choose **View > Message of the Day**.

## See also

- [Servers and sign-in](servers-and-sign-in.html)
- [Rooms](rooms.html)
- [Talking](talking.html)
- [Characters and backgrounds](characters-and-backgrounds.html)
