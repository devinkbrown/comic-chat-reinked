// Uses the production original MFC IRC socket, server registration, device dialog and vault.
#include "stdafx.h"
#include "chat.h"
#include <array>
#include <cstdio>
#include <ctime>
#include <string>
#include <vector>
void SetMyName(const char*);
void SetMyRealName(const char*);
extern "C" __declspec(dllimport) int review_widget_step(int);
extern "C" __declspec(dllimport) int review_widget_close_modal(void*, void (*)(void*));
class NativeReviewSocket : public CIrcSocket {
public:
    std::vector<unsigned char> root;
    bool signedIn=false,failed=false;
    void ProcessMessage(char* wire) override {
        std::string safe;
        if(FilterRoomTraffic(wire,safe))return;
        if(strstr(wire," 001 "))signedIn=CanReviewDevices() && AuthenticatedAccount() &&
            strcmp(AuthenticatedAccount(),"stageacct")==0;
        if(strstr(wire,"AUTHENTICATE ")||strstr(wire,"SESSIONTOKEN "))failed=true;
    }
    void OnClose(int) override {failed=true;}
    const char* CreateTlsClient(cc_armor_client** client,LPCSTR host) override {
        const cc_armor_bytes ca{root.data(),root.size()};
        return cc_armor_create(client,{reinterpret_cast<const uint8_t*>(host),strlen(host)},&ca,1,std::time(nullptr),0);
    }
};
int main(int argc,char** argv) {
    if(argc!=5) return 1;
    const std::string desk="ComicChatReview"+std::to_string(GetCurrentProcessId());
    HDESK desktop=CreateDesktopA(desk.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
    if(!desktop||!SetThreadDesktop(desktop)||!AfxWinInit(GetModuleHandle(nullptr),nullptr,GetCommandLineA(),SW_HIDE)||!AfxSocketInit())return 2;
    NativeReviewSocket client;
    CWnd owner;
    if(!owner.CreateEx(0,AfxRegisterWndClass(0),"Review fixture",WS_POPUP,0,0,40,40,nullptr,nullptr)||
       FAILED(client.HrInitAlloc(512)))return 3;
    AfxGetThread()->m_pMainWnd=&owner;
    SetMyName("MFCReview");SetMyRealName("Comic Chat");
    FILE* file=nullptr;if(fopen_s(&file,argv[2],"rb"))return 4;
    std::array<unsigned char,4096> bytes{};auto count=fread(bytes.data(),1,bytes.size(),file);fclose(file);
    if(!count||count==bytes.size())return 5;
    client.root.assign(bytes.begin(),bytes.begin()+count);
    if(client.CanReviewDevices())return 6;
    client.SetAuthentication(strstr(argv[4],"token")?5:4,"stageacct",getenv("NATIVE_SASL_TEST_SECRET"));
    client.ConfigureRoomPolicies(true);client.ConfigureTransport(argv[3],TRUE);
    if(!client.Create())return 7;
    if(client.Connect("127.0.0.1",atoi(argv[1])))client.OnConnect(0);else if(WSAGetLastError()!=WSAEWOULDBLOCK)return 8;
    int step=-1;
    const auto end=GetTickCount64()+22000;
    while(!client.failed&&GetTickCount64()<end&&step<9) {
        MSG m;
        while(PeekMessage(&m,nullptr,0,0,PM_REMOVE)){TranslateMessage(&m);DispatchMessage(&m);}
        client.DispatchWriteError();client.PollDeviceReview();
        if(step==-1&&client.signedIn){client.ShowDeviceReview(&owner);step=0;}
        if (step == 7) {
            const auto closeAndPoll = [](void* context) {
                auto* socket = static_cast<NativeReviewSocket*>(context);
                socket->Close();
                socket->PollDeviceReview(); // Reenter from a live Qt consent handler.
            };
            if (!review_widget_close_modal(&client, closeAndPoll) || client.CanReviewDevices()) return 10;
            ++step;
        } else if (step >= 0 && review_widget_step(step)) {
            ++step;
        }
        MsgWaitForMultipleObjects(0,nullptr,FALSE,5,QS_ALLINPUT);
    }
    client.Close();AfxGetThread()->m_pMainWnd=nullptr;
    if(step!=9||client.CanReviewDevices()){fprintf(stderr,"Native device lifecycle stopped at %d\n",step);return 9;}
    puts("MFC verified account, declined enrollment, persistent device, peer fingerprint rejection/approval, confirmed retirement and destruction after a nested consent disconnect passed");
    return 0;
}
