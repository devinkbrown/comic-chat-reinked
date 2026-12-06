# Automation

This topic explains the **Comic Chat Automations** dialog: the automatic greeting, flood settings, and rules that perform an action for you when something happens, organized into rule sets.

Open it with **View > Automation...** or Ctrl+L. It has four pages: **General**, **Logon Notifications**, **Rule Sets** and **Rules**. The Logon Notifications page is described in [Members](members.html).

## General

### Automatic greeting

When you are a host, Comic Chat can greet everyone who enters the room after you.

- **None** sends no greeting.
- **Whisper it** whispers the greeting to the person who arrives.
- **Say it** says it to the whole room.

Type the greeting in the box. `%Nickname%` is replaced with the newcomer's nickname and `%Room%` with the room's name.

### Auto ignore flooders

**Auto ignore enabled** turns flood protection on or off. **Message count** and **Interval (sec.)** set how many lines from one person, in how many seconds, count as a flood. People who flood are ignored for a few minutes, not permanently. See [Flood protection](flood-protection.html).

### Scripts and flood protection

**Scripts...** opens the Scripts dialog and **Flood Protection...** opens the full flood settings. Macros from older versions are now scripts: see [Scripts](scripts.html).

## How rules work

A rule pairs an *event*, such as someone joining a room, with an *action*, such as sending them a message. Rules belong to rule sets, and a rule runs only when both the rule and its set are turned on. Rules in a set are checked in order, from the top.

Comic Chat starts with two rule sets, **Samples** and **General**. The sample rules show what is possible; they are a good place to start.

## Rule Sets

The **Rule Sets** page lists your rule sets. The icon beside each set shows whether it is on. Click the icon, or select the set and press the Spacebar, to turn it on or off.

- **Create Set...** makes a new, empty set.
- **Rename Set...** and **Delete Set** change the selected set.
- **Move Up** and **Move Down** change the order of the sets.
- **Save Set...** saves the selected set to a Chat Rule Sets (`.crs`) file, to keep or share.
- **Open Set...** adds a set from a `.crs` file. If a set with the same name exists, you can **Overwrite** it, **Rename** the one being opened, or cancel.

## Rules

The **Rules** page shows the rules of the set selected in **Current rule sets**, each with its event and action. The icon beside a rule shows whether it is on; click it, or press the Spacebar, to turn the rule on or off.

- **Add Rule...** and **Edit Rule...** open **Edit Rule**. Double-clicking a rule also edits it.
- **Delete Rule** and **Duplicate Rule** remove or copy the selected rule.
- **Add to Sets...** copies the rule into other rule sets.
- **Move Up** and **Move Down** change the order in which rules are checked.
- **Advanced...** opens **Advanced Rules Settings**.

## Edit Rule

To make a rule:

1. On the **Rules** page, select a rule set and click **Add Rule...**.
2. Under **Select an event and define it**, choose an **Event**, then fill in its parameters.
3. Under **Perform this action**, choose an **Action**, then fill in its parameters.
4. Optionally set **Delay action by** a number of seconds.
5. Click **OK**.

The **Description** box explains whichever parameter you are filling in.

### Events

| Event | Parameters |
|---|---|
| A user connects to your chat server or network | Nickname, network |
| A user disconnects from your chat server or network | Nickname, network |
| A user invites you to a room | Nickname, room |
| A user joins a room | Nickname, room |
| A user is kicked from a room | Nickname, room |
| A user leaves a room | Nickname, room |
| A user sends a message to a room | Nickname, room, message |
| A user becomes a host in a room | Nickname, room |
| A new room is created | Room |
| A user outside your room sends a whisper to you | Nickname, message |
| A user in your room sends a whisper to you | Nickname, room, message |

For a nickname you can type a name, or a pattern of the form `nickname!username@netaddress`, where `*` matches anything. Instead of typing, you can pick a keyword from the list: `%Any%`, `%Anyone%`, `%Me%`, `%AnyoneButMe%`, `%AnyOfMyRooms%`, `%MyActivatedRoom%` or `%MyInactivatedRooms%`. A pattern that would match everyone is refused as too vague.

When an event has a message parameter, **Advanced...** lets you choose **Match case** and **Match whole word only**.

### Actions

| Action | What it does |
|---|---|
| Ban the event's user from the room | Bans the person (you must be a host). |
| Make the machine beep | Beeps a number of times. |
| Don't display the event in the history window | Hides the event from the conversation. |
| Execute a macro | Runs the script alias with that name. |
| Get the identity, lag time, local time, profile or version of the event's user | Shows that information. |
| Highlight the message associated with the event | Shows the message in one of four highlighting formats (Plain Text view). |
| Start ignoring the event's user | Ignores the person. |
| Invite the event's user to a room | Sends an invitation. |
| Join a room / Leave the event's room | Enters or leaves a room. |
| Kick the event's user from the room | Kicks the person, with a reason (you must be a host). |
| Make the event's user a host of the room | Makes the person a host. |
| Display a message window | Shows a message on your screen. |
| Play a sound on your machine | Plays a sound only you hear. |
| Connect to a server or network / Disconnect from the current chat server or network | Connects or disconnects. |
| Replace a part of an incoming message | Changes the text you see. |
| Send an action, message, sound or thought to a room | Says something in a room. |
| Send a line of a file to a room | Sends a line from a text file. Lines can be given as `2, 8-10, 5`. |
| Send a whisper to a user outside your room / in your room | Whispers to someone. |
| Whisper a line of a file to a user | Whispers a line from a text file. |
| Activate or deactivate a rule set | Turns a rule set on or off. |

Action parameters can use keywords from the list, such as `%EventNickname%`, `%EventRoom%`, `%EventMessage%`, `%EventServer%`, `%EventRecipients%`, `%MyActivatedRoom%`, `%Me%`, `%All%` and `%Random%`. Inside a message, write them between number signs, for example `Welcome, #EventNickname#!`.

> Macros from older versions became script aliases in `macros.mrc`. A rule that ran a macro now runs the alias of the same name.

### Other rule settings

- **Delay action by** waits the given number of seconds before acting.
- **Do not process subsequent rules** stops later rules from acting on the same event.

## Advanced Rules Settings

**Advanced...** on the Rules page limits how often rules can run: **Maximum number of rule executions** in a **Time interval (sec.)**. A rule that reaches the limit is stopped, and its icon shows that; click the icon to start it again. This keeps a rule from flooding a room if many events happen at once.

## See also

- [Flood protection](flood-protection.html)
- [Scripts](scripts.html)
- [Members](members.html)
- [Rooms](rooms.html)
