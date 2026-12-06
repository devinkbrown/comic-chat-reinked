# Rooms

This topic explains how to find, enter, create and leave chat rooms, and how hosts manage a room's properties, invitations, kicks and bans.

## Rooms are tabs

Each room you are in has its own tab under the toolbar, beside the server's **Status** tab. Click a tab to switch rooms, or press Ctrl+Tab and Ctrl+Shift+Tab. The window title shows the network and the room.

Right-click a room's tab for **Move to New Window**, **Room Properties...**, **Leave Room** and **Leave Other Rooms**. Right-click a server's status tab for **Room List...**. To move a room into a window of its own, see [Appearance](appearance.html).

## Entering a room

To enter a room you know the name of:

1. Choose **Room > Enter Room...**.
2. Type the room name, such as `#Comic_Chat`. If the room does not exist yet, the server usually creates it.
3. If the room has an entrance password, type it in **Optional password**.
4. Click **OK**.

You can also type `/join` followed by the room name. If you try to enter a room with a password and did not give one, Comic Chat asks for it in the **Room Password** dialog.

## The Room List

**Room > Room List...** opens the **Chat Room List**, which shows the rooms on the server with their **Members** count and **Topic**.

- **Show rooms matching** narrows the list to rooms whose names contain the text you type. Turn on **Search descriptions** to search topics too.
- **Show only registered rooms** hides rooms that are not registered with the server.
- **Members: Min** and **Max** limit the list by how many people are in each room.
- **Update** fetches the list again.
- **Members...** shows who is in the selected room.
- **Join Room** enters the selected room. Double-clicking a room does the same.
- **Create...** opens **Create Chat Room**.

## Creating a room

1. Choose **Room > Create Room...**, or click **Create...** in the Room List.
2. Type a **Chat room name** and, if you like, a **Topic**.
3. Choose the room's settings (see the next section).
4. Click **OK**.

The person who creates a room normally becomes its host.

## Room Properties

**Room > Room Properties...** shows the room's topic and settings. The line at the top tells you whether you are a host and can change them. Members who are not hosts can see the settings and, if the room allows it, change the topic.

- **Chat room topic**: the line describing the room.
- **Moderated**: only hosts and speakers can talk.
- **Set Topic anyone**: anyone in the room can change the topic.
- **Invite only**: people need an invitation to enter.
- **Hidden** and **Private**: keep the room out of room and user lists.
- **No whispers**: members cannot whisper to each other. This is greyed out unless the server supports it.
- **Set maximum users**: limits how many people can be in the room.
- **Optional password**: sets an entrance password.

The same settings appear in **Create Chat Room**.

## Invitations

To invite someone to the room you are in, choose **Member > Invite...**, type one or more nicknames, and click **OK**. You can also invite from the **User List** or **Logon Notifications** windows.

When someone invites you, the **Invitation** dialog says who and to which room. Click **Accept** to go there or **Reject** to decline. Turn on **Ignore user** to ignore further invitations and messages from that person.

To stop receiving invitations, turn off **Receive chat invitations** on the **Settings** page of **View > Options**.

## Hosting a room

When you are a host, the **Member** menu gains a **Host** submenu, and right-clicking a member shows the same commands:

- **Kick...**: removes the selected member from the room. Type a reason if you like. Turn on **Also ban** to stop them coming back; the box shows the ban pattern that will be used.
- **Ban / UnBan...**: lists the patterns banned from the room, in the form `nickname!username@netaddress`. Type a pattern and click **Ban**, or select one and click **UnBan**.
- **Sync Backgrounds**: in Comic Strip view, gives everyone in the room the same background as yours.
- **Host**, **Speaker** and **Spectator**: change the selected member's role. In a moderated room, only hosts and speakers can talk, and spectators can only watch. **Spectator** is available only in a moderated room.

## Message of the day

Most servers send a message of the day when you connect. Choose **View > Message of the Day** to read it again. Turn on **Show this whenever connecting** to see it automatically each time.

## Favorites and shortcuts

- **Favorites > Add to Favorites** saves the room you are in to your Favorites folder. Favorite rooms appear in the **Favorites** list on the Connect tab.
- **Favorites > Open Favorites...** opens the Favorites folder.
- **File > Create Shortcut** puts a shortcut to the room on your desktop. Opening it starts Comic Chat and takes you to the room.

## Leaving a room

Choose **Room > Leave Room**, close the room's tab, or type `/part`. You stay connected to the server. Leaving the last room on a server leaves you in its status window.

## See also

- [Getting started](getting-started.html)
- [Members](members.html)
- [Talking](talking.html)
- [Commands](commands.html)
