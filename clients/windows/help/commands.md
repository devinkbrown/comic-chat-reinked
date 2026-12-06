# Commands

This topic lists the slash commands Comic Chat understands. Type a command in the compose box of any room or status window and press Enter.

## How commands work

A line that starts with `/` is a command rather than something to say. Command names are not case-sensitive, so `/JOIN` and `/join` are the same. In the tables, words in *italics* are values you supply, and words in square brackets are optional.

Commands are handled in this order:

1. Your scripts get the first chance, so a script alias such as `/hi` runs the script. See [Scripts](scripts.html).
2. Comic Chat's own commands, listed below.
3. Anything else is sent to the server as typed, so the server's own commands, such as `/quit`, still work.

If you type a command with the wrong arguments, Comic Chat shows the correct form. Most commands need a connection to a server.

## Talking

| Command | What it does |
|---|---|
| `/me` *action* | Describes something you do, like the Action button. `/action` is the same. |
| `/think` *text* | Shows the text as a thought balloon. |
| `/msg` *nickname* *text* | Sends a private message. Separate several names with commas. `/privmsg` is the same. |
| `/sound` *room-or-nickname* *file* [*message*] | Plays a sound for a room or a person, with an optional message. `.wav` is assumed if you leave out the extension. |
| `/sound off` | Stops any sounds playing on your computer. |
| `/away` *message* | Marks you as away from the keyboard, with a message. |
| `/away` | Marks you as back. |

## Rooms

| Command | What it does |
|---|---|
| `/join` *room* [*password*] | Enters a room, using the password if it has one. |
| `/create` *room* *modes* [*max-members*] [*password*] | Creates a room with the given modes. |
| `/part` [*room*] | Leaves the room, or the room you name. |
| `/list` [*filter*] | Opens the Chat Room List, optionally showing only matching rooms. |
| `/topic` *room* | Shows a room's topic. |
| `/topic` *room* *topic* | Sets a room's topic. |
| `/mode` *room* [*modes*] [*arguments*] | Shows or changes a room's modes. |
| `/mode` *nickname* [*modes*] | Shows or changes your own user modes. |
| `/prop` *room* *property* [*value*] | Reads or sets a room property, on servers that support room properties. |
| `/invite` *nickname* *room* | Invites someone to a room. |
| `/kick` *room* *nickname* [*reason*] | Removes someone from a room. You must be a host. |
| `/names` [*room*] | Lists who is in a room. |

## People

| Command | What it does |
|---|---|
| `/nick` *nickname* | Changes your nickname. |
| `/whois` *nickname* | Shows information about someone. |
| `/who` *search* | Searches for people and shows the results in the User List. |
| `/userhost` *nickname* | Shows a person's user name and address. |
| `/ison` *nickname* ... | Says which of the nicknames are connected now. |
| `/kill` *nickname* [*reason*] | Disconnects someone from the server. Only server operators can do this. |

## Servers

| Command | What it does |
|---|---|
| `/server` *server*[:*port*] | Connects to another server, or to a saved network by name, keeping your nickname. |
| `/raw` *text* | Sends a line to the server exactly as typed. `/quote` is the same. To enter or create rooms, use `/join` or `/create` instead. |

## Flood protection

| Command | What it does |
|---|---|
| `/flood` [on, off, list or clear] | Shows or changes flood protection, lists who is ignored, or clears the list. |
| `/ignore` [*nickname-or-mask* [*minutes*]] | Ignores someone, for a number of minutes or until you unignore them. On its own, lists who is ignored. |
| `/unignore` *nickname-or-mask* | Stops ignoring someone. `/unignore all` stops ignoring everyone. |

See [Flood protection](flood-protection.html) for details.

## Scripts

| Command | What it does |
|---|---|
| `/script` | Lists your scripts. `/scripts` is the same. |
| `/script` load, unload, reload, enable, disable, new or edit *name* | Manages a script. |

The mIRC commands that scripts use, and aliases your scripts define, can also be typed. Starting a line with `//` runs it as a script line, so identifiers such as `$me` are filled in first. See the Scripting Guide (**Help > Scripting Guide**).

## System information

`/sysinfo` says your system and client statistics in the room: Windows version and architecture, processor, memory, free disk space, graphics, screen, network traffic since your computer started, uptime, and Comic Chat's network, encryption, time connected and people in the room.

| Command | What it does |
|---|---|
| `/sysinfo` | Says all of the statistics in the room. `/sys` is the same. |
| `/sysinfo` *part* | Says one part: `os`, `cpu`, `mem`, `disk`, `gpu`, `screen`, `net`, `uptime` or `client`. |
| `/uptime` | The same as `/sysinfo uptime`. |
| `/sysinfo -l` | Shows the statistics only to you, in the status window. |

Outside a room the lines are shown only to you. Nothing is sent unless you type the command, and the lines never include your computer's name, your user name, addresses, serial numbers or file paths.

## See also

- [Talking](talking.html)
- [Rooms](rooms.html)
- [Flood protection](flood-protection.html)
- [Scripts](scripts.html)
