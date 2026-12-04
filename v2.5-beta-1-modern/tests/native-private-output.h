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
