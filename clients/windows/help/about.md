# About Comic Chat: Reinked

This topic explains what Comic Chat: Reinked is, where it came from, what changed from the original, and how to see its version and release notes.

## What it is

Comic Chat: Reinked is a modernized version of Microsoft Chat 2.5, the comic-strip chat program first released by Microsoft as Microsoft Comic Chat in 1996. It keeps the original program's comic engine, characters and dialogs, and brings them to today's Windows and today's chat servers.

This Windows program reports itself as *Comic Chat: Reinked 3.0* in its About box, its file properties and its reply when someone asks which program you use. It is free software under the MIT license.

## History

Microsoft Comic Chat drew chat rooms as comic strips, with characters whose poses and expressions followed what people typed. Later versions were called Microsoft Chat. Version 2.5 beta 1, from June 1998, was the most advanced version whose source code Microsoft opened to the public.

Comic Chat: Reinked starts from that 2.5 beta 1 source. The Microsoft and MSN chat servers and art servers it relied on are long gone, so this version connects to current IRC and Onyx servers and ships with its art.

## What is new

Compared with Microsoft Chat 2.5, Comic Chat: Reinked adds:

- encrypted connections with certificate checks, pinning and client certificates;
- account sign-in, including SCRAM passwords, Onyx session tokens, services sign-in and two-factor codes;
- Onyx room policies and room voice and video calls;
- remastered characters, backgrounds, toolbar images and emotion wheel;
- light and dark themes, presets, accent colors and chat bubble styles;
- rooms as tabs, which can be moved into windows of their own;
- a notification-area icon and taskbar alerts;
- timestamps, Find and Save Transcript in Plain Text view;
- flood protection and paced sending;
- scripts in mIRC script, Python, JavaScript, Java and Rust;
- the `/sysinfo` command;
- support for display scaling on every monitor.

## What was removed

Some features of the original depended on things that no longer exist, and were removed:

- NetMeeting calls, replaced by Onyx room calls.
- Content Advisor ratings.
- Macros (Alt+0 to Alt+9), replaced by scripts. Saved macros were converted to script aliases.
- The Cascade, Tile and Arrange Icons commands, since rooms are now tabs or windows of their own.
- The Microsoft on the Web links and the old Windows Help file, replaced by these pages and the project's pages online.
- Automatic downloads of characters and backgrounds from the old art servers.

## Help > About

Choose **Help > About Comic Chat: Reinked** to see the program's version, the original copyright, a short description, and a dedication to former MSN staff. Click **OK** to close it.

## Release notes and other help

The **Help** menu has:

- **Comic Chat Help** (F1): these pages.
- **Scripting Guide**: the full guide to writing scripts.
- **Release Notes**: what is new in this release, opened in your web browser.
- **Report a Problem...**: the project's issue tracker; see [Troubleshooting](troubleshooting.html).

You can also read the project's pages directly: [Comic Chat: Reinked on GitHub](https://github.com/devinkbrown/comic-chat-reinked) and the [Release Notes](https://github.com/devinkbrown/comic-chat-reinked/blob/main/docs/RELEASE-NOTES.md).

Comic Chat: Reinked also has clients for macOS, Linux and FreeBSD, described in the release notes. They share the same comic engine, so people using any of them can chat together.

## See also

- [Comic Chat: Reinked Help](index.html)
- [Getting started](getting-started.html)
- [Troubleshooting](troubleshooting.html)
