// Scripting in the Windows client: mIRC scripts run inside the client, and
// Python, JavaScript, Java and Rust scripts as their own processes (see
// ../portable-client/scripting.h). Scripts live in %APPDATA%\Comic Chat\Scripts.
#pragma once

#define ID_SCRIPT_TICK 32494  // the main window's timer for scripts

void ScriptsStart(CWnd* timerOwner);
void ScriptsStop();
// Each server line, after flood protection. TRUE when a script hid it.
BOOL ScriptsIncoming(const char* line);
// After the client has handled the line: what scripts said about it goes out.
void ScriptsLineDone();
// What the user typed in a room. TRUE when scripts handled it.
BOOL ScriptsInput(const CString& text);
void ScriptsTick();
void ScriptsDisconnected();
// A rule's "execute macro": runs the alias the macro became, with nick as $1.
void ScriptsRunMacro(const CString& name, const char* nick);
// The scripts dialog needs the manager itself.
namespace comic_script { class Manager; }
comic_script::Manager* Scripts();

// Flood protection's settings, kept in the registry; the Automation page's
// on/off and line limit stay in step with them.
namespace comic_flood { struct Settings; }
comic_flood::Settings& FloodSettings();
void FloodSettingsChanged();  // after /flood or the Automation page changed them
void ShowFloodDialog(CWnd* parent);
void ShowScriptsDialog(CWnd* parent);

// Script popup menus (mIRC "menu" blocks). Their items take command ids
// ID_SCRIPT_MENU_FIRST to _LAST (resource.h); View > Script Commands holds
// ID_SCRIPT_MENU_HOLDER until it opens.
// Adds the scripts' menu of this kind ("nicklist", "channel", "status",
// "menubar") to the end of popup. nick is the selected member, or null.
void ScriptsAppendMenu(CMenu* popup, const char* kind, const char* nick);
// Before a popup opens: refills it when it is the Script Commands menu.
void ScriptsInitMenuPopup(CMenu* popup);
void ScriptsRunMenuCommand(UINT id);
