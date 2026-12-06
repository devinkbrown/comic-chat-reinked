// SPDX-License-Identifier: MIT
#pragma once
// The built-in guide for the Qt and GTK 4 clients (Help > Comic Chat Help),
// in Markdown, so it works offline. Keep it to what both clients do.

namespace comic_help {

inline constexpr const char kGuide[] = R"md(# Comic Chat: Reinked

Comic Chat turns an IRC conversation into a comic strip: everyone in the room
is a character, and what they say appears in speech balloons.

## Getting connected

Choose **File > Connect**, pick a server or type one in, choose a nickname
and the room to join, and press **Connect**. Servers use TLS (encryption)
unless you turn it off. **Favorites** keeps servers and rooms you return to.

## Rooms

- **Room > Join** enters a room; **Room > Leave** leaves it.
- **Room > Room List** (Ctrl+L) shows the server's rooms with how many people
  are in each and their topics. Type to narrow the list; double-click a room
  to join it.
- **Room > Room Properties** shows the topic and the room's settings: who
  may change the topic, whether outsiders may talk to it, moderation,
  invitation only, secret, a room password and the most people allowed. A
  room operator can change them.
- **Room > Send Backdrop to Room** gives everyone your backdrop (operators).

## Talking

Type in the box at the bottom and press Enter. **Say**, **Think**,
**Whisper** and **Action** change how your line appears. The emotion wheel
sets your character's expression; words such as "hi" or "lol" pick gestures
on their own.

## Members

Right-click a member, or use the **Member** menu:

- **Whisper** and **Get Profile**.
- **Identity (Whois)** asks the server who they are.
- **Ignore** hides what they say until you choose Ignore again.
- **Invite to Room** asks them to join a room.
- Room operators can **Make Operator**, **Give Voice**, **Kick** and **Ban**.

## Away and notifications

**Tools > Away** marks you away with a message people see when they talk to
you; choose it again when you are back. **Tools > Notifications** lists people
to tell you about when they come online or go offline, and whether a message
that says your name, or a private message, alerts you while the window is not
in front.

## Views

**View** switches between the comic strip and plain text, and sets the theme,
the balloon style and how many panels fit in a row. **Character** and
**Backdrop** change how you look.

## Flood protection and scripts

**Tools > Flood Protection** sets how much traffic counts as a flood and lists
the people being ignored. **Tools > Scripts** manages scripts that respond to
events and add commands.

## Commands

Type **/help** in the message box for the list of commands. Anything starting
with / that the client does not know goes to the server as typed.
)md";

inline constexpr const char kCommands[] =
    "Commands: /msg, /notice, /join, /part, /nick, /topic, /away, /back, /whois, /invite, "
    "/kick, /mode, /memo, /quote, /sysinfo, /uptime, /flood, /ignore, /unignore, /script. "
    "Other commands go to the server as typed.";

} // namespace comic_help
