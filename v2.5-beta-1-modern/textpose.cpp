#include "textpose_rules.h"
#include "stdafx.h"

#include "chat.h"
#include "bbox.h"
#include "vector2d.h"
#include "pe.h"
#include "dib.h"
#include "avatar.h"
#include "bodycam.h"
#include "ui.h"
#include "userinfo.h"
#include "chatprot.h"
#include "binddoc.h"
#include "chatdoc.h"
#include "resource.h"

extern CChatApp theApp;

static UINT ruleIDs[] = {ID_RULE_SHOUT, ID_RULE_LAUGH, ID_RULE_HAPPY, ID_RULE_SAD,
						 ID_RULE_POINTOTHER, ID_RULE_POINTSELF, ID_RULE_WAVE,
						 ID_RULE_COY, ID_RULE_ANGRY, ID_RULE_SCARED, ID_RULE_BORED};
static float ruleEMs[] = {EM_SHOUT, EM_LAUGH, EM_HAPPY, EM_SAD,
						  EM_POINTOTHER, EM_POINTSELF, EM_WAVE,
						  EM_COY, EM_ANGRY, EM_SCARED, EM_BORED};

static comic_pose::Rules emotionRules;

int CheckWord(const char *buff, const char *substr) {
	return comic_pose::checkWord(buff, substr);
}

CEmotionOpts emo;

void ChatPreSendText(CString &str, int avID) {
	void GetEmotionsFromString(CString &str, CEmotionOpts &emOpts);

	if (!GetChatDoc() || !GetChatDoc()->m_bComicView) return;

	CAvatarX *av = avID ? GetAvatar(avID) : MyAvatar();
	if (!av || av->m_freeze != AF_UNFROZEN) return;
	GetEmotionsFromString(str, emo);
	CBody *newBody = av->GetBodyFromEmotion(emo);
	av->UpdateBody(newBody);
}

void InitializeEmotionRules() {
	emotionRules = {};
	for (unsigned i = 0; i < _countof(ruleIDs); ++i) {
		CString resource;
		if (resource.LoadString(ruleIDs[i]))
			emotionRules.load(static_cast<comic_pose::Emotion>(i), (LPCSTR)resource);
	}
}

void GetEmotionsFromString(CString &str, CEmotionOpts &emOpts) {
	emOpts.m_nOpts = 0;
	emotionRules.match((LPCSTR)str, [&](comic_pose::Emotion emotion, int priority) {
		emOpts.Add(ruleEMs[static_cast<unsigned>(emotion)], 1.0, priority);
	});
}

void DestroyEmotionRules() {
	emotionRules = {};
}
