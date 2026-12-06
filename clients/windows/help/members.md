# Members

This topic covers the member list and everything you can do with another person: profiles, identity, version and lag checks, ignoring, inviting, sending files, finding people, logon notifications, being away and changing your nickname.

## The member list

The member list beside the conversation shows everyone in the room, each with their character's face. Hosts and other ranks are marked as the server reports them.

- Choose **View > Member List > List** or **Icon** to change how it is shown, or right-click an empty part of the list.
- Click a member to select them. Hold Ctrl and click to select several, for example to whisper to more than one person.
- Right-click a member for a menu of the commands below. The same commands are on the **Member** menu and act on the selected member.

The **Member** toolbar has buttons for **Away from Keyboard**, **Get Identity**, **Ignore**, **Whisper Box**, **Send E-mail**, **Visit Home Page** and Onyx room calls. Show or hide it with **View > Toolbar > Member**.

## Finding out about someone

- **Get Profile** shows the member's profile: the description they wrote on their **Personal Info** page. Profiles are available only from people using Comic Chat.
- **Get Identity** shows the member's user name and the address they connect from, in the form `user@address`.
- **Version** shows which chat program and version the member is using.
- **Lag Time** measures how long a message takes to reach the member's computer and come back, in seconds.
- **Local Time** shows the date and time on the member's computer.
- **Visit Home Page** opens the web page the member gave in their profile.
- **Send E-mail** starts an e-mail to the address the member gave in their profile.

To see the identity of everyone who arrives, turn on **Get identity on arrival** on the **Settings** page of **View > Options**.

## Ignoring someone

Select a member and choose **Member > Ignore** to stop seeing their messages. Choose it again to stop ignoring them. Comic Chat says in the room when you start and stop ignoring someone.

Flood protection can also ignore people for a while, and has its own `/ignore` command; see [Flood protection](flood-protection.html).

## Whispering and inviting

- **Whisper Box...** opens a private conversation with the member; see [Talking](talking.html).
- **Member > Invite...** invites people to the room you are in; see [Rooms](rooms.html).

To refuse whispers altogether, turn off **Allow whispers** on the **Settings** options page.

## Sending files

**Send File...** sends a file directly to the selected member.

1. Select the member and choose **Member > Send File...**.
2. Choose the file and click **Open**.
3. The **File Send** window shows the progress, the bytes sent and the total, and the status. It waits until the other person accepts.

When someone sends you a file, Comic Chat asks whether to accept it and where to save it. Accept files only from people you trust. To refuse all file offers, turn off **Receive file transfer requests** on the **Settings** options page.

> Files travel over a direct connection between the two computers, and the contents are not encrypted.

Comic Chat can send and receive files of any practical size. Some older chat programs cannot handle files larger than 2 GB, and your disk and the other person's program may set their own limits. A received file replaces the name you chose only after the whole transfer has arrived safely.

## The User List

**Member > User List...** searches the people on the current server.

1. Under **Search for**, choose **All users**, **Nickname**, **Identity** or **Members of room**.
2. Type in **Names containing**, or the **Room** to list.
3. Click **Search**.

Select a person in the results and click **Invite** to invite them to your room, **Whisper Box...** to whisper to them, or **Join User** to go to the room they are in. To keep your own name out of other people's searches, turn off **Appear in others' user lists** on the **Settings** options page.

## Logon Notifications

Logon notifications tell you when people you care about connect to your network.

- To add someone you can see, select them and choose **Member > Add to Notifications...**.
- **View > Logon Notifications...** shows who on your list is connected now. From there you can **Whisper Box...**, **Invite** or **Join User**, **Update List**, **Clear List**, or **Define Notification...**.

**Define Notification...** opens the **Logon Notifications** page of the Automation dialog. Each notification matches a **Nickname**, **User name** and **Net address**, each with **Any**, **Equals**, **Contains**, **Starts with** or **Ends with**, on a **Network or server**. Use **Add**, **Modify** and **Delete** to manage the list.

## Away from Keyboard

Choose **Member > Away from Keyboard...** to tell others you have stepped away. Type an **Away message** and click **OK**. People who whisper to you, or look you up, see your message.

When you come back, choose **Away from Keyboard...** again; Comic Chat asks whether to turn it off. You can also type `/away` with a message to go away, and `/away` on its own to come back.

## Changing your nickname

The nickname on the **Personal Info** page of **View > Options** is the one used when you connect. To change it while connected, type `/nick` followed by the new name.

If the server refuses a nickname, or it is already in use, Comic Chat asks for another in the **Enter New Nickname** dialog.

## Showing arrivals and departures

Turn on **Show arrivals/departures** on the **Settings** options page to see a line each time someone enters or leaves the room.

## See also

- [Talking](talking.html)
- [Rooms](rooms.html)
- [Flood protection](flood-protection.html)
- [Automation](automation.html)
