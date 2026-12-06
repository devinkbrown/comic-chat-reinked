# Comic and text views

This topic covers the two ways to show a room, comic strip or plain text, and how to lay out panels, find text, save, open and print conversations, and clear a room's history.

## Comic Strip or Plain Text

- **View > Comic Strip** draws the conversation as comic panels, with characters, backgrounds and balloons.
- **View > Plain Text** shows it as a formatted transcript.

The toolbar has a button for each view, and both are on the menu you get by right-clicking the conversation. Switching views keeps the conversation; only the way it is shown changes. Some options pages differ between the views: see [Options](options.html).

Scroll the conversation with the mouse wheel, the scroll bar, or Page Up and Page Down while you type.

## Panels per row and panel size

**View > Panels per Row** sets how the comic page is laid out:

- **Automatic (fit the window)** fits as many whole panels across as the window allows, and adjusts when you resize the window.
- **1 per row** to **6 per row** fix the number of panels across. A fixed number is reduced only when panels would become too narrow to read.
- **Small Panels (more per row)**, **Classic Panels** and **Large Panels (fewer per row)** set how small an automatic panel may get.

The **Page layout** list on the **Comics View** options page also sets the number of panels across.

## Plain Text features

Right-click the plain-text transcript for **Copy**, **Select All**, **Find...**, **Find Next**, **Find Previous**, **Show Timestamps**, **Save Transcript...**, **Clear History**, the two views and **Room Properties...**.

### Timestamps

Each new line, such as a speaker's name, an action, someone arriving or leaving, or an information line, starts with the local time as `[HH:MM]`. The text of a message under its speaker's name is not stamped. Choose **Show Timestamps** on the right-click menu to turn them off or on.

### Finding text

1. Press Ctrl+Shift+F, or choose **Find...** on the right-click menu.
2. Type what to look for. Turn on **Match case** or **Match whole word** if you need them, and choose a direction.
3. Click **Find Next**.

After closing the Find dialog, press F3 to find the next match and Shift+F3 to find the previous one. The search wraps around once at the start or end of the transcript.

> Ctrl+F on its own does not open Find: in the compose box it switches the fixed-pitch font.

### Saving a transcript

Choose **Save Transcript...** on the right-click menu to save the transcript as plain text or as rich text (`.rtf`). In Plain Text view, **File > Save As** with a name ending in `.rtf` does the same.

## Saving and opening conversations

**File > Save** (Ctrl+S) and **File > Save As...** save the room's conversation as a Comic Chat Conversation (`.ccc`) file. A saved conversation can be opened again later with **File > Open...** (Ctrl+O), even when you are not connected. **File > Close** closes it.

Turn on **Prompt to save on exit** on the **Settings** options page if you want Comic Chat to offer to save conversations when you quit.

## Printing

**File > Print...** (Ctrl+P) prints the conversation as you see it: comic pages in Comic Strip view, or the transcript in Plain Text view. Pages are numbered at the bottom. **File > Print Setup...** chooses the printer and paper. Printing uses the printer's own resolution, so comic art prints sharply.

## Clearing history

**Edit > Clear History** removes everything shown in the current room or status window, after asking you to confirm. It is also on the right-click menus of the conversation and the status window. Clearing history does not affect anyone else.

## The Comics View options page

In Comic Strip view, **View > Options** has a **Comics View** page:

- **Comic fonts**: **Change Font...** opens **Set Text Font** to choose the fonts used in balloons for each kind of message. **Reset Defaults** puts back the standard fonts.
- **Show rich text formatting**: shows colors, bold and other formatting in balloons.
- **Page layout**: how many panels go across the page.
- **Characters and backgrounds**: the two automatic download options. The original art servers no longer exist, so these options have no effect; Comic Chat uses its bundled art.

## The Text View options page

In Plain Text view, **View > Options** has a **Text View** page instead:

- **Line spacing**: place blank lines between **all messages**, between **different message types**, or **no blank lines**.
- **Headers and messages on different lines**: puts the speaker's name on a line of its own.
- **Text fonts**: **Change Font...** and **Reset Defaults**, as on the Comics View page.
- **Host messages**: **Make host message headers bold** and **Make host messages bold** make what room hosts say stand out.

## See also

- [Talking](talking.html)
- [Characters and backgrounds](characters-and-backgrounds.html)
- [Options](options.html)
- [Keyboard shortcuts](keyboard-shortcuts.html)
