// helptopic.cpp - opens Comic Chat: Reinked's HTML help (see helptopic.h).

#include "stdafx.h"
#include "resource.h"
#include "helptopic.h"

void OpenProjectPage(const char* path);

namespace {

struct TemplateTopic { UINT id; const char* topic; };

// Each dialog and property page with the help topic that covers it.
// scripts/test_help.py checks that every topic named here exists.
const TemplateTopic kTopics[] = {
	{ IDD_SETUPDIALOG, "getting-started" },
	{ IDD_SERVEREDIT, "getting-started" },
	{ IDD_SERVERSPAGE, "servers-and-sign-in" },
	{ IDD_PASSWORD, "servers-and-sign-in" },
	{ IDD_CHANNEL, "rooms" },
	{ IDD_CHANNELCREATE, "rooms" },
	{ IDD_ROOMLIST, "rooms" },
	{ IDD_CHANNELPROP, "rooms" },
	{ IDD_CHANPASSWORD, "rooms" },
	{ IDD_INVITE, "rooms" },
	{ IDD_INVITATION, "rooms" },
	{ IDD_KICK, "rooms" },
	{ IDD_BAN, "rooms" },
	{ IDD_MOTD, "rooms" },
	{ IDD_WHISPERBOX, "talking" },
	{ IDD_SOUND_DLG, "talking" },
	{ IDD_SETTEXTFONT, "talking" },
	{ IDD_CHARACTERPAGE, "characters-and-backgrounds" },
	{ IDD_BACKGROUNDPAGE, "characters-and-backgrounds" },
	{ IDD_COMICS_VIEW, "comic-and-text-views" },
	{ IDD_TEXTFONTPAGE_IRC, "comic-and-text-views" },
	{ IDD_USERLIST, "members" },
	{ IDD_AWAYDLG, "members" },
	{ IDD_FILE_TRANSFER, "members" },
	{ IDD_NOTIFICATIONS, "members" },
	{ IDD_NOTIFICATIONUSERS, "members" },
	{ IDD_NICKNAME, "members" },
	{ IDD_PERSONALPAGE_IRC, "options" },
	{ IDD_SETTINGSPAGE, "options" },
	{ IDD_THEMEDLG, "appearance" },
	{ IDD_CHOOSECOLOR, "appearance" },
	{ IDD_AUTOMATION_PAGE, "automation" },
	{ IDD_RULESPAGE, "automation" },
	{ IDD_EDITRULE, "automation" },
	{ IDD_ADVANCEDEVENTPARAMS, "automation" },
	{ IDD_RULESETSPAGE, "automation" },
	{ IDD_ADDTOSETS, "automation" },
	{ IDD_RENAMELOADEDSET, "automation" },
	{ IDD_RENAMESET, "automation" },
	{ IDD_CREATESET, "automation" },
	{ IDD_ADVANCEDRULESETTINGS, "automation" },
	{ IDD_FLOODDLG, "flood-protection" },
	{ IDD_SCRIPTSDLG, "scripts" },
	{ IDD_SCRIPTNEW, "scripts" },
	{ IDD_ONYXCALL, "onyx" },
	{ IDD_ABOUTBOX, "about" },
};

bool Exists(const CString& path)
{
	const DWORD attributes = ::GetFileAttributes(path);
	return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

// Help\ beside the executable; a developer build also finds it a few levels up.
CString FindHelpPage(const char* topic)
{
	char module[MAX_PATH] = {};
	if (!::GetModuleFileName(NULL, module, MAX_PATH))
		return CString();
	CString folder(module);
	for (int level = 0; level < 4; ++level)
	{
		const int slash = folder.ReverseFind('\\');
		if (slash <= 0)
			break;
		folder = folder.Left(slash);
		const CString page = folder + "\\Help\\" + topic + ".html";
		if (Exists(page))
			return page;
	}
	return CString();
}

bool IsTopicName(const char* topic)
{
	if (!topic || !*topic || strlen(topic) > 40)
		return false;
	for (const char* c = topic; *c; ++c)
		if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '-'))
			return false;
	return true;
}

} // namespace

void OpenHelpTopic(const char* topic)
{
	if (!IsTopicName(topic))
		topic = "index";
	const CString page = FindHelpPage(topic);
	if (!page.IsEmpty() &&
		reinterpret_cast<INT_PTR>(::ShellExecute(NULL, "open", page, NULL, NULL, SW_SHOWNORMAL)) > 32)
		return;
	// No help beside the program: read the topic's source on the project's site.
	OpenProjectPage(CString("/blob/main/clients/windows/help/") + topic + ".md");
}

const char* HelpTopicForTemplate(UINT templateId)
{
	for (const TemplateTopic& entry : kTopics)
		if (entry.id == templateId)
			return entry.topic;
	return "index";
}

namespace {
// MFC keeps a dialog's template (help) ID protected; a member pointer taken
// through a derived class reads it from any dialog or property page.
struct HelpIdReader : CDialog
{
	static UINT Of(CDialog* dialog) { return dialog->*(&HelpIdReader::m_nIDHelp); }
};
} // namespace

void OpenHelpForActiveWindow()
{
	UINT templateId = 0;
	if (CWnd* active = CWnd::FromHandlePermanent(::GetActiveWindow()))
	{
		if (CPropertySheet* sheet = DYNAMIC_DOWNCAST(CPropertySheet, active))
		{
			if (CPropertyPage* page = sheet->GetActivePage())
				templateId = HelpIdReader::Of(page);
		}
		else if (CDialog* dialog = DYNAMIC_DOWNCAST(CDialog, active))
			templateId = HelpIdReader::Of(dialog);
	}
	OpenHelpTopic(HelpTopicForTemplate(templateId));
}
