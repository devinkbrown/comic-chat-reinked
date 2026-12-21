# Scripting

Every Comic Chat: Reinked client (Windows, Qt, Mac and GTK) runs scripts:

- **mIRC scripts** (`.mrc`), run by the client's own interpreter. Nothing else
  needs to be installed.
- **Python** (`.py`), **JavaScript** (`.js`, Node.js), **Java** (`.java`) and
  **Rust** (`.rs`) scripts. Each runs as its own process, using the language
  you have installed. Java and Rust scripts are compiled the first time they
  run, and again whenever you change them.

## Where scripts live

| Client | Scripts folder |
|---|---|
| Windows (`CChat.exe`) | `%APPDATA%\Comic Chat\Scripts` |
| Qt | the app's data folder, `scripts` (Tools > Scripts shows it) |
| GTK | `~/.local/share/comic-chat/scripts` |
| Mac | `~/Library/Application Support/Comic Chat/Scripts` |

Setting `COMIC_CHAT_SCRIPTS_DIR` uses another folder. Every script file in the
folder is loaded when the client starts. Scripts can only read and write files
in the folder's `data` subfolder.

## The Scripts dialog

Open it from **View > Scripts...** in the Windows client, or **Tools >
Scripts...** in the Qt, GTK and Mac clients. It lists every script with its
language and status (Running, Compiling, Stopped, Disabled or the error).

- Untick a script to disable it; tick it to start it again.
- **New** makes a starter script in the language you choose and opens it.
- **Edit** opens the script in your editor. **Reload** reloads the selected
  script; **Reload All** reloads them all.
- **Remove** deletes the script and its compiled form.
- **Open Folder** shows the scripts folder.
- The log at the bottom shows what scripts printed and any errors.

The same can be typed: **/script** lists the scripts, and
`/script load|unload|reload|enable|disable|new|edit name` does the rest.

## mIRC scripts

The interpreter follows mIRC's language:

- **Aliases** (`alias greet { msg $chan Hello $1 }`, and `alias -l` for local
  ones), callable as `/greet` or as identifiers (`$greet(...)` with `$isid`).
- **Events**: `on TEXT`, `ACTION`, `NOTICE`, `JOIN`, `PART`, `QUIT`, `NICK`,
  `KICK`, `TOPIC`, `INVITE`, `MODE`/`RAWMODE`, `OP`, `DEOP`, `VOICE`,
  `DEVOICE`, `HELP`, `DEHELP`, `BAN`, `UNBAN`, `SNOTICE`, `WALLOPS`,
  `CONNECT`, `DISCONNECT`, `INPUT`, `START`, `EXIT`, `LOAD`, `UNLOAD`,
  `SIGNAL`, `PING`, `PONG`, `ERROR`, `USERMODE`, `SERVERMODE`, `NOTIFY`,
  `UNOTIFY`, `ctcp` and `raw` handlers. User levels, `!` (not me), `@` (when
  I'm an operator), `^` (before the client shows it) and `$` (regular
  expression matches, read with `$regml`) prefixes work as in mIRC.
- **`#groups`** with `/enable` and `/disable`.
- **Control flow**: `if`/`elseif`/`else`, `while`, `break`, `continue`,
  `return`, `halt` and `haltdef` (the client's own CTCP VERSION reply is always
  sent, as in mIRC), with mIRC's operators (`==`, `===`, `isin`,
  `iswm`, `isnum`, `ison`, `isop`, `isvoice`, `ischan`, `isalnum` and the
  rest, and `!` to negate them).
- **Variables**: `%global` (saved between runs), `var %local`, `set`, `unset`,
  `inc`, `dec`.
- **Timers** (`/timer`, `/timerNAME`, `/timers`), **hash tables** (`hmake`,
  `hadd`, `hget`, `hfind`, `hsave`, `hload`...), **ini files** (`writeini`,
  `$readini`, `remini`), text files (`write`, `$read`, `$lines`), user levels
  (`auser`, `ruser`, `$ulevel`), `tokenize` and `/signal`.
- **Identifiers**: `$nick`, `$chan`, `$me`, `$1-`, `$address`, `$mask`,
  `$calc`, `$iif`, `$len`, `$left`, `$mid`, `$replace`, `$gettok` and the
  other token identifiers, `$regex`/`$regsub`, `$time`, `$date`, `$ctime`,
  `$duration`, `$asctime`, `$rand`, `$chr`, `$asc`, `$upper`, `$lower`,
  `$strip`, `$encode`/`$decode` (base64), `$nick(#,N)`, `$comchan`, `$ial`
  and many more.
- **Popup menus**: `menu nicklist`, `channel`, `query`, `status` and
  `menubar` blocks, with `.` for submenus, `-` for separators, `$iif` labels
  that hide an item when empty, and `Label:{ ... }` blocks. They appear when
  you right-click a member or the conversation, and under Script Commands
  (Tools in the Qt, GTK and Mac clients, View in the Windows client).
- **Files**: `fopen`, `fwrite`, `fseek`, `fclose`, `$fread`, `$feof`,
  `$fopen()`, binary variables (`bset`, `bread`, `bwrite`, `bcopy`,
  `breplace`, `btrunc`, `$bvar`, `$bfind`), `copy`, `rename`, `mkdir`,
  `rmdir`, `$isdir`, `$lof`, `$file()`, `/filter` and `/play`. Every path stays
  inside the scripts' `data` folder.
- **Hashes**: `$md5`, `$sha1`, `$sha256`, `$sha384`, `$sha512`, `$crc` and
  `$hmac`, of text, a binary variable or a file.
- **Server details**: `$isupport`, `$prefix`, `$chantypes`, `$chanmodes`,
  `$modespl`, `$nickmode`, `$usermode`, `$msgtags` and `$msgstamp` (IRCv3
  tags), and a **notify list** (`/notify`, `$notify`) that uses MONITOR when
  the server has it and ISON otherwise.
- **More identifiers**: `$and`, `$or`, `$xor`, `$not`, `$biton`, `$bitoff`,
  `$isbit`, `$bytes`, `$rgb`, `$longip`, `$qt`, `$noqt`, `$replacex`,
  `$regsubex`, `$utfencode`, `$utfdecode`, the trigonometry and logarithm
  set, `$gmt`, `$timezone`, the case-sensitive token identifiers
  (`$addtokcs`, `$remtokcs`...), and `/alias` to define aliases while running.

```mirc
on *:TEXT:!hello*:#:{ msg # Hello $nick $+ ! }
on *:JOIN:#:{ if ($nick != $me) notice $nick Welcome to $chan $+ ! }
alias slap { describe $active slaps $1 with a large trout }
```

- **Dialogs & prompts**: `dialog` table blocks with `/dialog`, `/did`,
  `/didtok`, `$dialog`, `$did`, `$didwm`, `$didtok`, `$dname`, `$devent`,
  and `on *:DIALOG:<name>:<event>:<id>:` (`init`, `sclick`, `dclick`, `edit`,
  `close`), plus `$input(...)` native modal prompts on Windows, Qt, macOS and GTK.
- **Line interception**: `on *:PARSELINE:<in|out|*>:<match>:`, `/parseline`,
  `$parseline`, `$parsetype`, and `$parseutf`.
- **Sockets & TLS**: non-blocking TCP, UDP and ArmorTLS sockets via `/sockopen`
  (`-e` for post-quantum TLS 1.3), `/socklisten`, `/sockaccept`, `/sockudp`,
  `/sockwrite`, `/sockread`, `/sockclose`, `/sockmark`, `/sockrename`,
  `/sockpause`, `$sock*`, and `SOCKOPEN`/`SOCKREAD`/`SOCKWRITE`/`SOCKCLOSE`/
  `SOCKLISTEN`/`UDPREAD` events.
- **Custom windows & drawing**: `@window` text buffers (`/window`, `/aline`,
  `/iline`, `/rline`, `/dline`, `/clear`, `$line`, `$window`) and offscreen
  RGBA picture buffers (`/window -p`, `/drawrect`, `/drawline`, `/drawdot`,
  `/drawfill`, `/drawreplace`, `/drawsave` writing BMP files inside `data`).
- **Permissions & native plugins**: scripts run with capability gates stored
  in `<scripts>/.permissions` (manage them in the **Scripts** dialog or with
  `/script permissions` and `/script allow|deny sockets|run|dll`). Sockets are
  **on** by default; `/run` (detached process launch) and `$dll`/`$dllcall`/
  `/dll` (native plugins loaded only from the scripts folder) are **off** by
  default and opt-in. Legacy `dde`, `comopen`/`comclose`/`comreg`, `exit`, and
  `dcc` remain intentionally unsupported.

## Python, JavaScript, Java and Rust scripts

The client writes a small library for each language into the scripts folder
when it starts: `comicchat.py`, `comicchat.js`, `ComicChat.java` and
`comicchat.rs`. Don't edit them; they are replaced each time.

```python
import comicchat as cc

@cc.on("text")
def hello(e):
    if e.text == "!hello":
        e.reply("Hello, " + e.nick + "!")

@cc.alias("hi")          # typing /hi there runs this
def hi(args, e):
    cc.say(e.channel, "Hi " + args)

cc.run()
```

```javascript
const cc = require('./comicchat');
cc.on('text', e => { if (e.text === '!hello') e.reply(`Hello, ${e.nick}!`); });
cc.alias('hi', (args, e) => cc.say(e.channel, 'Hi ' + args));
```

Each library has `say`, `action`, `notice`, `raw`, `echo` (shown only to
you), `command` (one of the client's own commands, such as `/sysinfo`), `on`,
`alias`, `menu` (all 5 popup menu kinds), `prompt`, `dialog_open`,
`dialog_update`, `dialog_close`, `on_dialog`, `members`, `topic`, `state`,
`timer`, and `stop_timer`. Events are `text`, `action`, `notice`, `join`, `part`, `quit`,
`nick`, `kick`, `topic`, `invite`, `ctcp`, `raw`, `connect`, `disconnect`,
`input`, `signal` and `start`, or `*` for all of them. An event has `event`,
`nick`, `user`, `host`, `target`, `channel`, `text`, `other` (the new nick,
the kicked nick, the CTCP request or the raw command), `params`, `me` and
`network`.

The client finds the languages on the `PATH`: `python` (or `py -3`, or
`python3`), `node`, `javac` and `java`, and `rustc`. Scripts talk to the
client over their standard input and output, one JSON object per line, so
print to standard error, not standard output, when you debug. What they print
there appears in the Scripts dialog's log.

## What scripts send

Everything a script sends goes through flood protection's pacing, so a script
cannot get you disconnected for flooding. Lines a script sends to the room you
have open appear in the comic like your own.

## Macros from older versions

Comic Chat 1996 to 2.5 had **macros**: up to ten canned lines, defined with
Member > Macros > Define Macro and sent with Alt+0 to Alt+9. Scripts do all of
that and more, so the macro menu, keys and dialog are gone. The first time the
Windows client starts with scripting, it turns your saved macros into
`macros.mrc`, one alias per macro (`%Nickname%` becomes `$1` and `%Room%`
becomes the open room). Automation rules that ran a macro now run its alias.
