#include "userinfo.h"
#include "chatprot.h"
#include "binddoc.h"
#include "chatdoc.h"
#include "textcore.h"
#include "textview.h"
#include "histent.h"
#include "format.h"
#include "saywnd.h"

extern CIrcSocket serverConn;
static std::string projectedBody;
static bool checkStage(bool ok, const char *w) {
    if (!ok)
        fprintf(stderr, "MFC review failed: %s\n", w);
    return ok;
}
class ReviewDoc : public CChatDoc {
  public:
    ReviewDoc() {
        m_fileType = FT_CCC;
        m_bComicView = FALSE;
    }
    using CChatDoc::Serialize;
};
class ReviewView : public CTextView {
  public:
    using CTextView::OnPrint;
    using CTextView::m_strFind;
};
class ReviewSay : public CSayWnd {
  public:
    CSayCtrl &input() { return m_wndSayCtrl; }
};
struct ReviewPolicy : CIrcSocket {
    static ircv3::ClassicRoomPolicies &policy(CIrcSocket &s) { return *(s.*(&ReviewPolicy::m_roomPolicies)); }
};
static int CALLBACK collectMarks(HDC, HANDLETABLE *, const ENHMETARECORD *r, int, LPARAM arg) {
    auto &out = *reinterpret_cast<std::wstring *>(arg);
    if (r->iType == EMR_EXTTEXTOUTW) {
        auto &t = reinterpret_cast<const EMREXTTEXTOUTW *>(r)->emrtext;
        if (t.offString && t.nChars && t.offString + 2 * t.nChars <= r->nSize) {
            auto *text = reinterpret_cast<const wchar_t *>(reinterpret_cast<const char *>(r) + t.offString);
            out.append(text, t.nChars);
        }
    }
    if (r->iType == EMR_EXTTEXTOUTA) {
        auto &t = reinterpret_cast<const EMREXTTEXTOUTA *>(r)->emrtext;
        if (t.offString && t.nChars && t.offString + t.nChars <= r->nSize) {
            auto *text = reinterpret_cast<const char *>(r) + t.offString;
            for (UINT i = 0; i < t.nChars; ++i)
                out.push_back((unsigned char)text[i]);
        }
    }
    return 1;
}
// Plain-text view upgrades: timestamps on new entries only, Find with wrap,
// and transcript saving as text and RTF.
static bool stampAt(const CString &text, int at) {
    return at + 8 <= text.GetLength() && text[at] == '[' && isdigit((unsigned char)text[at + 1]) &&
           isdigit((unsigned char)text[at + 2]) && text[at + 3] == ':' && isdigit((unsigned char)text[at + 4]) &&
           isdigit((unsigned char)text[at + 5]) && text[at + 6] == ']' && text[at + 7] == ' ';
}
static bool textModeUpgrades(CWnd &owner, const std::string &path) {
    auto *edit = new CTextEdit;
    if (!checkStage(edit->Create(WS_CHILD | ES_MULTILINE | ES_READONLY, CRect(0, 0, 600, 400), &owner, 633),
                    "plain-text view RichEdit"))
        return false;
    auto *view = new ReviewView;
    view->m_pRichEdit = edit;
    auto &core = view->m_textCore;
    if (!checkStage(SUCCEEDED(core.AttachTextViewHWnd(edit->m_hWnd, AfxGetInstanceHandle())) &&
                        core.bSetTextViewBufferMaxSize(256000),
                    "plain-text core attach"))
        return false;
    void InitializeTextCore(CTextCore *, BOOL, BOOL);
    const BOOL stamps = theApp.m_bTextTimestamps;
    theApp.m_bTextTimestamps = TRUE;
    InitializeTextCore(&core, FALSE, FALSE);
    // The fixture executable links no resource script, so give the core the
    // original TextView.rc formats that CChat.exe loads from its string table.
    core.bSetMessageString("%1%2 says:", (DWORD)-1, mtNormal, (MEMBER_STATUS)-1);
    core.bSetMessageString("%1%2 has joined the conversation.", (DWORD)-1, mtJoin, (MEMBER_STATUS)-1);
    core.bSetMessageString("%1%2 has left the conversation.", (DWORD)-1, mtLeave, (MEMBER_STATUS)-1);
    core.bSetMessageString("", (DWORD)-1, (MSG_TYPE)-1, msParticipant);
    core.iDisplayMemberStatus("Bolo", 0, mtJoin, msParticipant, NULL, -1);
    const char *body = "hello lighthouse keeper";
    core.iDisplayMsgHeader((DWORD)strlen(body), "Bolo", 0, "", 0, mtNormal, msParticipant, NULL, -1);
    core.iDisplayMsgText(body, 0, mtNormal, msParticipant, TRUE, FALSE, FALSE, 0, NULL, -1, NULL, 0);
    theApp.m_bTextTimestamps = FALSE;
    InitializeTextCore(&core, FALSE, FALSE);
    core.iDisplayMemberStatus("Buck", 0, mtLeave, msParticipant, NULL, -1);
    theApp.m_bTextTimestamps = stamps;
    InitializeTextCore(&core, FALSE, FALSE);
    CString all;
    edit->GetWindowTextA(all);
    int stampCount = 0;
    for (int i = 0; i < all.GetLength(); ++i)
        if (stampAt(all, i)) ++stampCount;
    const int buck = all.Find("Buck");
    int buckLine = buck;
    while (buckLine > 0 && all[buckLine - 1] != '\r' && all[buckLine - 1] != '\n') --buckLine;
    const int bodyAt = all.Find(body);
    if (!checkStage(stampAt(all, 0) && all.Find("Bolo") > 0 && stampCount == 2 && bodyAt > 0 &&
                        !stampAt(all, bodyAt - 8) && buck > 0 && !stampAt(all, buckLine),
                    "timestamps on new entries only"))
        return false;
    view->m_strFind = "lighthouse";
    edit->SetSel(0, 0);
    long start = 0, end = 0;
    const bool forward = view->FindInTranscript(FALSE);
    edit->GetSel(start, end);
    const CString hit = edit->GetSelText();
    edit->SetSel(0, 0);
    const bool wrapped = view->FindInTranscript(TRUE);
    view->m_strFind = "not in transcript";
    const bool missing = !view->FindInTranscript(FALSE);
    if (!checkStage(forward && hit == "lighthouse" && end - start == 10 && wrapped && missing,
                    "transcript find, wrap and miss"))
        return false;
    const std::string text = path + ".txt", rich = path + ".rtf";
    if (!checkStage(view->SaveTranscript(text.c_str(), FALSE) && view->SaveTranscript(rich.c_str(), TRUE),
                    "transcript save"))
        return false;
    auto slurp = [](const std::string &name) {
        std::string out;
        FILE *in = nullptr;
        if (fopen_s(&in, name.c_str(), "rb")) return out;
        char chunk[4096];
        size_t n;
        while ((n = fread(chunk, 1, sizeof(chunk), in)) > 0) out.append(chunk, n);
        fclose(in);
        return out;
    };
    const auto plain = slurp(text), rtf = slurp(rich);
    if (!checkStage(plain.find(body) != plain.npos && plain.find("Buck") != plain.npos &&
                        plain.find("\r\r\n") == plain.npos && rtf.rfind("{\\rtf", 0) == 0 &&
                        rtf.find("lighthouse") != rtf.npos,
                    "saved text and RTF transcripts"))
        return false;
    remove(text.c_str());
    remove(rich.c_str());
    core.DetachTextViewHWnd();
    return true;
}
static bool preservedOutput(CWnd &owner, CIrcSocket &socket, const char *account) {
    if (!checkStage(projectedBody == "[Encrypted room message]", "positive projected body"))
        return false;
    AfxInitRichEdit2();
    auto *doc = new ReviewDoc;
    doc->m_proto->m_strChannel = "#MfC";
    const char *control = "PublicControlToken";
    auto *person = new CUserInfo("guest");
    doc->m_history.AddTail(new SayEntry(person, control, nullptr));
    doc->m_history.AddTail(new SayEntry(person, projectedBody.c_str(), nullptr));
    const std::string path =
        std::string(getenv("COMIC_CHAT_MFC_TEST_BACKUPS")) + "/" + std::to_string(GetCurrentProcessId());
    {
        CFile file((path + ".ccc").c_str(), CFile::modeCreate | CFile::modeWrite);
        CArchive ar(&file, CArchive::store);
        doc->Serialize(ar);
        ar.Close();
        file.Close();
    }
    FILE *fileIn = nullptr;
    if (fopen_s(&fileIn, (path + ".ccc").c_str(), "rb"))
        return false;
    char block[8192]{};
    const auto count = fread(block, 1, sizeof(block), fileIn);
    fclose(fileIn);
    std::string artifact(block, count);
    if (!checkStage(artifact.find("#CHATCONVERSATION") != artifact.npos &&
                        artifact.find(control) != artifact.npos &&
                        artifact.find(projectedBody) != artifact.npos &&
                        artifact.find("MFC confidential") == artifact.npos,
                    ".ccc history and real control marker"))
        return false;
    auto *print = new ReviewView;
    auto *edit = new CTextEdit;
    print->m_pRichEdit = edit;
    if (!checkStage(edit->Create(WS_CHILD | ES_MULTILINE, CRect(0, 0, 600, 400), &owner, 631),
                    "print RichEdit"))
        return false;
    print->m_pFooterFont = CFont::FromHandle((HFONT)GetStockObject(DEFAULT_GUI_FONT));
    auto text = std::string(control) + "\r\n" + projectedBody;
    edit->SetWindowTextA(text.c_str());
    auto ref = ::GetDC(nullptr);
    CRect bounds(0, 0, 21000, 29700);
    auto mdc = CreateEnhMetaFileA(ref, (path + ".emf").c_str(), &bounds, "MFC review\0public transcript\0\0");
    if (!checkStage(mdc != nullptr, "enhanced metafile context"))
        return false;
    CDC dc;
    dc.Attach(mdc);
    CPrintInfo info;
    info.m_nCurPage = 1;
    info.m_rectDraw = CRect(0, 0, 800, 1000);
    info.m_bContinuePrinting = TRUE;
    print->OnPrint(&dc, &info);
    dc.Detach();
    auto metafile = CloseEnhMetaFile(mdc);
    std::wstring marks;
    if (metafile) {
        EnumEnhMetaFile(nullptr, metafile, collectMarks, &marks, nullptr);
        DeleteEnhMetaFile(metafile);
    }
    ::ReleaseDC(nullptr, ref);
    if (!checkStage(marks.find(L"PublicControlToken") != marks.npos &&
                        marks.find(L"Encrypted room message") != marks.npos &&
                        marks.find(L"MFC confidential") == marks.npos,
                    "positive and redacted GDI print output"))
        return false;
    if (!textModeUpgrades(owner, path))
        return false;
    auto *say = new ReviewSay;
    if (!checkStage(say->input().Create(WS_CHILD | ES_MULTILINE, CRect(0, 0, 500, 100), &owner, 632),
                    "composer RichEdit"))
        return false;
    auto *saved = currentRoom;
    currentRoom = doc->m_proto;
    auto &policy = ReviewPolicy::policy(serverConn);
    policy = ReviewPolicy::policy(socket);
    if (!checkStage(!serverConn.MaySendTo("#MfC") &&
                        policy.encryption("#MfC") == ircv3::RoomEncryption::required,
                    "verified required socket snapshot"))
        return false;
    CDosKey recall;
    recall.SetMaxSize(16);
    recall.bAppendEntry("priorPublic", nullptr);
    say->input().m_bEnChangeFreeze = FALSE;
    say->input().SetDosKey(&recall);
    say->input().SetWindowTextA("/me MFC confidential draft");
    say->OnSayEditChanged();
    CString draft;
    say->input().GetWindowTextA(draft);
    if (!checkStage(draft.IsEmpty() && !say->input().CanUndo(), "held slash draft and undo clearance"))
        return false;
    auto event = [&](std::string line) {
        auto v = ircv3::parse(line);
        if (v)
            policy.receive(*v, true);
    };
    event(":setter!i@h PROP #MfC encryption-policy :off");
    event(std::string(":localhost 818 ") + account + " #MfC SECURITY :e2ee=off");
    event(std::string(":localhost 818 ") + account + " #MfC encryption-policy :off");
    event(std::string(":localhost 819 ") + account + " #MfC :End of properties");
    if (!checkStage(serverConn.MaySendTo("#MfC"), "confirmed ordinary policy after transition"))
        return false;
    say->input().Undo();
    say->input().GetWindowTextA(draft);
    recall.SeekToEnd();
    CDWordArray *fmt = nullptr;
    auto previous = recall.StrGetPrevEntry(&fmt);
    if (!checkStage(draft.IsEmpty() && previous == "priorPublic",
                    "post-downgrade undo and actual command recall"))
        return false;
    currentRoom = saved;
    return true;
}
