# Scripts

This topic explains how to add, edit and manage scripts in Comic Chat. Scripts can answer messages, add commands and menus, react to people joining and leaving, and much more. For the scripting languages themselves, see the full Scripting Guide.

## What scripts can be

- **mIRC scripts** (`.mrc`) run inside Comic Chat with its own interpreter. Nothing else needs to be installed.
- **Python** (`.py`), **JavaScript** (`.js`, run with Node.js), **Java** (`.java`) and **Rust** (`.rs`) scripts each run as a separate program, using the language installed on your computer. Java and Rust scripts are compiled the first time they run, and again whenever you change them.

Comic Chat finds the languages on your `PATH`: `python` (or `py -3`, or `python3`), `node`, `javac` and `java`, and `rustc`.

## The scripts folder

Scripts live in `%APPDATA%\Comic Chat\Scripts`. Every script file in the folder is loaded when Comic Chat starts.

Scripts can read and write files only in the folder's `data` subfolder. For safety, mIRC scripts cannot run programs, open network connections or load DLLs.

When Comic Chat starts, it writes a small helper library for each language into the folder: `comicchat.py`, `comicchat.js`, `ComicChat.java` and `comicchat.rs`. Do not edit these; they are replaced each time.

## The Scripts dialog

Choose **View > Scripts...**, or click **Scripts...** on the **General** page of **View > Automation**. The list shows each script with its language and status, such as Running, Compiling, Stopped, Disabled, or an error.

- Clear a script's check box to disable it, and select it again to start it.
- **New...** makes a new script from a starter template and opens it.
- **Edit** opens the selected script in your editor.
- **Reload** reloads the selected script after you change it. **Reload All** reloads every script.
- **Remove...** deletes the selected script, after asking.
- **Open Folder** opens the scripts folder.

The box under **What scripts printed and reported** shows script output and any errors. When you are debugging a Python, JavaScript, Java or Rust script, write messages to standard error; they appear here.

## Making a new script

1. Choose **View > Scripts...** and click **New...**.
2. In the **New Script** dialog, type a **Name** and choose a **Language**.
3. Click **OK**. Comic Chat creates the file and opens it in your editor.
4. Edit the script and save it, then click **Reload** in the Scripts dialog.

## Script Commands

mIRC scripts can add their own menus. Items for the menu bar appear under **View > Script Commands**. Items for members appear when you right-click someone in the member list, and items for the conversation when you right-click it. When no script adds menu items, **Script Commands** shows *(No script commands)*.

## Typing script commands

Scripts can add commands you type, called aliases. For example, a script with an alias named `hi` runs when you type `/hi` in a room.

You can also manage scripts by typing:

- `/script` lists your scripts.
- `/script load`, `unload`, `reload`, `enable`, `disable`, `new` or `edit`, followed by a script name, does the rest.

## Macros from older versions

Comic Chat 2.5 had macros: up to ten canned lines sent with Alt+0 to Alt+9. Scripts replace them. The first time this version starts, it turns your saved macros into a script named `macros.mrc`, with one alias per macro. The alias is the macro's name in lowercase without punctuation, so a macro named *Say Hi!* runs when you type `/say_hi`. Open `macros.mrc` to see the names. Automation rules that ran a macro now run its alias.

## What scripts send

Everything a script sends goes through flood protection's pacing, so a script cannot get you disconnected for flooding. Lines a script sends to the room you have open appear in the comic like your own.

## The Scripting Guide

The Scripting Guide describes the mIRC language as Comic Chat supports it, the helper libraries for the other languages, events, and examples. Choose **Help > Scripting Guide** to open it, or read it on the project's pages: [Scripting Guide](https://github.com/devinkbrown/comic-chat-reinked/blob/main/docs/SCRIPTING.md).

## See also

- [Automation](automation.html)
- [Flood protection](flood-protection.html)
- [Commands](commands.html)
