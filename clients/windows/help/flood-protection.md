# Flood protection

This topic explains how Comic Chat protects you from people who flood a room, how it paces what you send so the server never disconnects you, and the commands and settings that control both.

## What flood protection does

Every line from the server passes through flood protection before it reaches a room. When someone floods, Comic Chat ignores them for a few minutes (three, unless you change it) and says so in the status window, with the reason. Their requests for information about you, such as version or lag checks, are not answered while they are ignored.

Flood protection notices:

- too many lines, or too much text, from one person;
- the same line repeated, even if colors, spacing or expressions are changed to hide it;
- the same line from several people;
- too many requests for your version, time and similar details;
- rapid nickname changes;
- joining and leaving over and over.

While a whole room is flooding, people who have just joined are held back for a short time too. People are ignored by their address, so changing nickname does not get around it.

## Pacing what you send

Servers disconnect people who send too fast. Comic Chat paces what you type, and what your scripts send, the way the server expects: a short burst, then about one line every two seconds. A long paste is sent steadily rather than all at once, so you are never dropped for flooding. Replies the program sends on its own go out at once.

Encrypted Onyx rooms are not paced.

## The Flood Protection dialog

Choose **View > Flood Protection...**, or click **Flood Protection...** on the **General** page of **View > Automation**.

- **Ignore people who flood** turns flood protection on or off.
- **A flood is** sets each limit as a count and a number of seconds: **Lines from one person**, **Bytes of text from one person**, **The same line again**, **The same line from several people**, **CTCP requests from one person**, **Nick changes**, **Joins and leaves** and **Lines from everyone in the room**.
- **Hold back newcomers while the room floods for** sets how long, in seconds, new arrivals are held back.
- **Ignore a flooder for** sets how many minutes a flooder is ignored.
- **Pace what I send, so the server never drops me for flooding** turns pacing on or off.
- **Ignored now** lists who is being ignored and why. Select entries and click **Remove**, or click **Remove All**.
- **Restore Defaults** puts back the standard limits.

Click **OK** to save your changes.

The **Auto ignore flooders** settings on the Automation **General** page are the same switch and line limit, kept in step with this dialog. See [Automation](automation.html).

## Commands

You can also control flood protection by typing in any room or status window. Replies appear in the status window.

| Command | What it does |
|---|---|
| `/flood` | Says whether flood protection is on and how it is set. |
| `/flood on` or `/flood off` | Turns flood protection on or off. |
| `/flood list` | Lists who is ignored, why, and for how much longer. |
| `/flood clear` | Stops ignoring everyone. |
| `/ignore` | Lists who is ignored. |
| `/ignore nickname` | Ignores a person, or a pattern such as `*!*@example.net`, until you `/unignore` them. |
| `/ignore nickname minutes` | Ignores them for that many minutes. |
| `/unignore nickname` | Stops ignoring a person or pattern. |
| `/unignore all` | Stops ignoring everyone. |

> These ignores are flood protection's own list. **Member > Ignore** is a separate switch for a member of the room; see [Members](members.html).

## See also

- [Automation](automation.html)
- [Members](members.html)
- [Commands](commands.html)
- [Scripts](scripts.html)
