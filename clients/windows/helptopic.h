// helptopic.h - Comic Chat: Reinked's HTML help.
//
// The help is generated from help\*.md (scripts/build-help.py) into a Help
// folder beside CChat.exe. Topics are named by their file, without .html.
#pragma once

// Opens a help topic ("index", "rooms", ...) in the default browser.
void OpenHelpTopic(const char* topic);

// The topic that documents a dialog or property page template (IDD_*), or
// "index" for one without its own topic.
const char* HelpTopicForTemplate(UINT templateId);

// Opens the topic for the dialog or property sheet in front, or the contents.
void OpenHelpForActiveWindow();
