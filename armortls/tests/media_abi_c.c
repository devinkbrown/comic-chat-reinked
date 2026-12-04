/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "../media_abi.h"
#include "media_abi_vectors.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#endif

#define CHECK(expr) do { if(!(expr)){fprintf(stderr,"C ABI check failed at line %d: %s\n",__LINE__,#expr);exit(1);} } while(0)
#define OK(expr) do {ccm_error e_=(expr);if(e_){fprintf(stderr,"C ABI error at line %d: %s\n",__LINE__,e_);exit(1);}} while(0)
#define FAIL(expr,expected) do {ccm_error e_=(expr);CHECK(e_ && strcmp(e_,expected)==0);} while(0)

_Static_assert(sizeof(ccm_lifetime)==16 && sizeof(ccm_generation)==40 && sizeof(ccm_receipt)==72,"v1 tokens");
_Static_assert(sizeof(ccm_identity)==97 && sizeof(ccm_session)==56,"v1 identity/session");
static ccm_bytes str(const char *s){ccm_bytes v={(const uint8_t*)s,strlen(s)};return v;}
static ccm_bytes data(const uint8_t *s,size_t n){ccm_bytes v={s,n};return v;}
static ccm_buffer buf(uint8_t *s,size_t n){ccm_buffer v={s,n};return v;}
static int filled(const void *p,size_t n,int ch){
    const uint8_t *q=p;
    for(size_t i=0;i<n;i++)if(q[i]!=ch)return 0;
    return 1;
}
typedef struct {
    const char *nick,*peer;
    ccm_config config;
    ccm_session session;
    ccm_seed seed;
    uint64_t sequence;
    char offer[513];
    ccm_id attachment;
} actor;

static void start(actor *p,const char *dir,int bob){
    memset(p,0,sizeof *p);p->nick=bob?"bob":"alice";p->peer=bob?"alice":"bob";
    ccm_config *c=&p->config;c->struct_size=sizeof *c;c->version=1;c->policy=CCM_REQUIRED;
    c->server=str("relay");c->room=str("#room");c->local_nick=str(p->nick);c->peer_nick=str(p->peer);
    c->local_account=c->local_nick;c->peer_account=c->peer_nick;c->directory=str(dir);
    c->local_identity=bob?bob_id:alice_id;c->peer_identity=bob?alice_id:bob_id;
    memset(c->connection.bytes,bob?0x44:0x23,16);memset(p->seed.bytes,bob?0x43:0x42,32);
    ccm_identity invalid={0};FAIL(ccm_provision(c->directory,&invalid),"InvalidDevice");
    OK(ccm_provision(c->directory,&c->local_identity));
    ccm_config broken=*c;ccm_session sentinel;memset(&sentinel,0xa5,sizeof sentinel);
    broken.struct_size--;FAIL(ccm_begin(&broken,&sentinel),"InvalidAbi");
    CHECK(filled(&sentinel,sizeof sentinel,0xa5));broken=*c;broken.policy=99;
    FAIL(ccm_begin(&broken,&sentinel),"InvalidPolicy");
    broken=*c;broken.room=data((const uint8_t*)"#r\0x",4);
    FAIL(ccm_begin(&broken,&sentinel),"InvalidArgument");
    broken=*c;broken.room=data((const uint8_t*)"#x",SIZE_MAX);
    FAIL(ccm_begin(&broken,&sentinel),"InvalidLength");
    broken=*c;broken.room=data(NULL,3);FAIL(ccm_begin(&broken,&sentinel),"NullPointer");
    OK(ccm_begin(c,&p->session));FAIL(ccm_begin(c,&sentinel),"AlreadyActive");
    CHECK(filled(&sentinel,sizeof sentinel,0xa5));
    FAIL(ccm_expire(p->session.lifetime,c->connection),"NotExpired");
    ccm_receipt r;memset(&r,0x19,sizeof r);
    FAIL(ccm_offer(p->session.generation,&p->seed,&r),"AuthorityPending");
    CHECK(filled(&r,sizeof r,0x19));
}
static void event(actor *p,const char *fmt,...){
    char s[1800];va_list ap;va_start(ap,fmt);
    int n=vsnprintf(s,sizeof s,fmt,ap);va_end(ap);CHECK(n>0 && (size_t)n<sizeof s);
    OK(ccm_event(p->session.lifetime,p->config.connection,++p->sequence,str(s)));
}
static void request(actor *p,const char *expected){
    ccm_query query;
    OK(ccm_requested(p->session.generation,p->config.connection,&query));
    CHECK(query.size==strlen(expected) && !memcmp(expected,query.data,query.size));
}
static void bootstrap(actor *p){
    char command[130];
    request(p,"CAP LIST");event(p,":relay CAP %s LIST :sasl account-notify",p->nick);
    request(p,"PROP #room SECURITY,encryption-policy");
    event(p,":relay 818 %s #room SECURITY :e2ee=required",p->nick);
    event(p,":relay 819 %s #room :end",p->nick);
    for(int i=0;i<2;i++){
        const char *user=i?p->peer:p->nick;int alice=!strcmp(user,"alice");
        snprintf(command,sizeof command,"WHOIS %s",user);request(p,command);
        event(p,":relay 330 %s %s %s :is logged in as",p->nick,user,user);
        event(p,":relay 318 %s %s :end",p->nick,user);
        snprintf(command,sizeof command,"IDENTITY LIST %s",user);request(p,command);
        event(p,":relay NOTICE %s %s",p->nick,alice?alice_claim:bob_claim);
        event(p,":relay NOTICE %s :IDENTITY END account=%s keys=1",p->nick,user);
        snprintf(command,sizeof command,"E2EEKEY LIST %s",user);request(p,command);
        event(p,":relay NOTICE %s %s",p->nick,alice?alice_device:bob_device);
        event(p,":relay NOTICE %s :E2EEKEY END account=%s devices=1",p->nick,user);
    }
    request(p,"MEDIA ROSTER #room");
    event(p,":relay EVENT %s MEDIA ROSTER #room alice voice,video -",p->nick);
    event(p,":relay EVENT %s MEDIA ROSTER #room bob voice,video -",p->nick);
    event(p,":relay EVENT %s MEDIA ROSTER-END #room count=2",p->nick);
    snprintf(command,sizeof command,":relay EVENT %s MEDIA MACKEY #room AyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyM=",p->nick);
    FAIL(ccm_mac(p->session.generation,p->config.connection,data((const uint8_t*)"#",SIZE_MAX)),"InvalidLength");
    OK(ccm_mac(p->session.generation,p->config.connection,str(command)));
}
static const char b64[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static const char url[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
static void encode(const uint8_t *src,size_t n,char *dst,const char *alphabet,int pad){
    uint32_t v=0;unsigned bits=0;size_t j=0;
    for(size_t i=0;i<n;i++){v=(v<<8)|src[i];bits+=8;while(bits>=6){bits-=6;dst[j++]=alphabet[(v>>bits)&63];}}
    if(bits)dst[j++]=alphabet[(v<<(6-bits))&63];
    if(pad)while(j%4)dst[j++]='=';
    dst[j]=0;
}
static void offer(actor *p){
    ccm_receipt r;ccm_delivery m;OK(ccm_offer(p->session.generation,&p->seed,&r));
    OK(ccm_take_network(p->session.generation,p->config.connection,r,buf((uint8_t*)p->offer,sizeof p->offer-1),&m));
    CHECK(m.type==CCM_OFFER && m.size<sizeof p->offer && m.room.size==5);p->offer[m.size]=0;
    unsigned bits=0;uint32_t v=0;uint8_t prefix[17];size_t n=0;
    for(size_t i=0;n<sizeof prefix && i<m.size;i++){const char *place=strchr(b64,p->offer[i]);CHECK(place);
        v=(v<<6)|(uint32_t)(place-b64);bits+=6;if(bits>=8){bits-=8;prefix[n++]=(uint8_t)(v>>bits);}}
    CHECK(n==17 && prefix[0]==2);memcpy(p->attachment.bytes,prefix+1,16);
}
static void admit(actor *p,const actor *peer){
    char line[1024];snprintf(line,sizeof line,":relay EVENT %s MEDIA E2EE-HANDSHAKE #room %s :%s",p->nick,peer->nick,peer->offer);
    event(p,"%s",line);ccm_generation old=p->session.generation;
    OK(ccm_admit(old,p->config.connection,peer->attachment,&peer->config.local_identity,str(line),&p->session.generation));
    ccm_receipt r;FAIL(ccm_offer(old,&p->seed,&r),"StaleGeneration");
}
static void wrap(actor *a,actor *b){
    ccm_receipt r;ccm_delivery m;uint8_t bytes[128];char from[23],to[23],wrapped[173],line[400];
    OK(ccm_rotate(a->session.generation,&a->session.generation));OK(ccm_wrap(a->session.generation,&r));
    OK(ccm_take_network(a->session.generation,a->config.connection,r,buf(bytes,sizeof bytes),&m));
    CHECK(m.type==CCM_GROUP_KEY && m.epoch>0 && m.sender.size==strlen(a->nick) && m.recipient.size==strlen(b->nick));
    CHECK(!memcmp(m.sender.data,a->nick,m.sender.size)&& !memcmp(m.recipient.data,b->nick,m.recipient.size));
    CHECK(!memcmp(m.sender_attachment.bytes,a->attachment.bytes,16)&& !memcmp(m.recipient_attachment.bytes,b->attachment.bytes,16));
    encode(m.sender_attachment.bytes,16,from,url,0);encode(m.recipient_attachment.bytes,16,to,url,0);encode(bytes,m.size,wrapped,b64,1);
    snprintf(line,sizeof line,":relay EVENT %s MEDIA E2EE-GROUPKEY #room %s %s %s %s %u :%s",b->nick,a->nick,from,b->nick,to,(unsigned)m.epoch,wrapped);
    event(b,"%s",line);
    FAIL(ccm_offer(b->session.generation,&b->seed,&r),"AuthorityPending");
    OK(ccm_accept_wrap(b->session.generation,b->config.connection,str(line),&b->session.generation));
}
static ccm_receipt transmit(actor *a,actor *b,uint32_t kind){
    const char msg[]="synthetic codec octets";ccm_receipt send,play,bad;
    ccm_delivery m;uint8_t bytes[512];memset(&m,0xab,sizeof m);memset(bytes,0xc8,sizeof bytes);
    FAIL(ccm_seal(a->session.generation,a->config.connection,NULL,kind,12,str(msg),&send),"NullPointer");
    FAIL(ccm_seal(a->session.generation,a->config.connection,&a->seed,999,12,str(msg),&send),"InvalidKind");
    OK(ccm_seal(a->session.generation,a->config.connection,&a->seed,kind,12,str(msg),&send));
    FAIL(ccm_take_network(a->session.generation,b->config.connection,send,buf(bytes,sizeof bytes),&m),"WrongTransport");
    FAIL(ccm_take_network(b->session.generation,b->config.connection,send,buf(bytes,sizeof bytes),&m),"WrongDestination");
    FAIL(ccm_take_network(a->session.generation,a->config.connection,send,buf(bytes,1),&m),"BufferTooSmall");
    FAIL(ccm_take_network(a->session.generation,a->config.connection,send,buf((uint8_t*)&m,sizeof m),&m),"OverlappingOutput");
    bad=send;bad.opaque[71]^=1;
    FAIL(ccm_take_network(a->session.generation,a->config.connection,bad,buf(bytes,sizeof bytes),&m),"DeliveryConsumed");
    CHECK(filled(&m,sizeof m,0xab) && filled(bytes,sizeof bytes,0xc8));
    OK(ccm_take_network(a->session.generation,a->config.connection,send,buf(bytes,sizeof bytes),&m));
    CHECK(m.type==CCM_DATAGRAM && m.band==(kind==CCM_AUDIO?66u:67u) && m.keyframe==(kind==CCM_VIDEO_KEYFRAME));
    FAIL(ccm_drop(a->session.generation,send),"DeliveryConsumed");
    const uint32_t len=m.size;
    uint32_t hint=0;
    OK(ccm_receipt_size(send,&hint));CHECK(hint==len);
    bad=send;memset(bad.opaque+48,0xff,8);
    FAIL(ccm_receipt_size(bad,&hint),"InvalidReceipt");CHECK(hint==len);
    OK(ccm_receive(b->session.generation,b->config.connection,data(bytes,len),&play));
    FAIL(ccm_receive(b->session.generation,b->config.connection,data(bytes,len),&bad),"Replay");
    FAIL(ccm_take_network(b->session.generation,b->config.connection,play,buf(bytes,sizeof bytes),&m),"WrongOutput");
    return play;
}
#include <stdatomic.h>
#ifdef _WIN32
typedef HANDLE test_thread;
#define ENTRY DWORD WINAPI
static void pause_thread(void){SwitchToThread();}
#else
#include <sched.h>
typedef pthread_t test_thread;
#define ENTRY void *
static void pause_thread(void){sched_yield();}
#endif
typedef struct {ccm_generation g;ccm_receipt r;atomic_int *go,*ready;int result;} worker;
static ENTRY consume(void *ptr){
    worker *w=ptr;uint8_t bytes[64];ccm_delivery m;
    memset(bytes,0x71,sizeof bytes);memset(&m,0xaa,sizeof m);
    atomic_fetch_add(w->ready,1);while(!atomic_load(w->go))pause_thread();
    for(;;){
        ccm_error e=ccm_take_playback(w->g,w->r,buf(bytes,sizeof bytes),&m);
        if(e && !strcmp(e,"Busy")){pause_thread();continue;}
        if(!e){
            CHECK(m.type==CCM_PLAYBACK && m.size==strlen("synthetic codec octets") && !memcmp(bytes,"synthetic codec octets",m.size));
            w->result=1;
        }else{
            CHECK(filled(bytes,sizeof bytes,0x71)&&filled(&m,sizeof m,0xaa));
            w->result=!strcmp(e,"DeliveryConsumed")?2:!strcmp(e,"StaleGeneration")?3:0;
        }
        break;
    }
    return 0;
}
static test_thread launch(worker *w){
#ifdef _WIN32
    HANDLE h=CreateThread(NULL,0,consume,w,0,NULL);CHECK(h!=NULL);return h;
#else
    pthread_t t;CHECK(pthread_create(&t,NULL,consume,w)==0);return t;
#endif
}
static void join_thread(test_thread t){
#ifdef _WIN32
    CHECK(WaitForSingleObject(t,10000)==WAIT_OBJECT_0);CloseHandle(t);
#else
    CHECK(pthread_join(t,NULL)==0);
#endif
}
typedef struct {actor *sender;atomic_int *go,*ready;ccm_receipt receipt;} producer;
static ENTRY seal_concurrently(void *ptr){
    producer *p=ptr;
    atomic_fetch_add(p->ready,1);while(!atomic_load(p->go))pause_thread();
    OK(ccm_seal(p->sender->session.generation,p->sender->config.connection,&p->sender->seed,CCM_AUDIO,12,str("multi-thread producer"),&p->receipt));
    return 0;
}
static void producer_contention(actor *sender){
    atomic_int go=0,ready=0;producer jobs[4];test_thread threads[4];
    for(size_t i=0;i<4;i++){
        jobs[i]=(producer){.sender=sender,.go=&go,.ready=&ready};
#ifdef _WIN32
        threads[i]=CreateThread(NULL,0,seal_concurrently,&jobs[i],0,NULL);CHECK(threads[i]!=NULL);
#else
        CHECK(pthread_create(&threads[i],NULL,seal_concurrently,&jobs[i])==0);
#endif
    }
    while(atomic_load(&ready)!=4)pause_thread();atomic_store(&go,1);
    for(size_t i=0;i<4;i++)join_thread(threads[i]);
    unsigned mask=0;uint8_t prefix[8]={0};
    for(size_t i=0;i<4;i++){
        ccm_delivery m;uint8_t packet[512];
        OK(ccm_take_network(sender->session.generation,sender->config.connection,jobs[i].receipt,buf(packet,sizeof packet),&m));
        CHECK(m.size>23+28);
        if(i==0)memcpy(prefix,packet+23+16,8);
        CHECK(!memcmp(prefix,packet+23+16,8));
        const uint8_t *n=packet+23+24;
        CHECK(n[0]==0 && n[1]==0 && n[2]==0 && n[3]<4);
        mask|=1u<<n[3];
    }
    CHECK(mask==15);
}
int main(int argc,char **argv){
    CHECK(argc==3 && ccm_abi_version()==1);actor a,b;start(&a,argv[1],0);start(&b,argv[2],1);
    bootstrap(&a);bootstrap(&b);offer(&a);offer(&b);admit(&a,&b);admit(&b,&a);wrap(&a,&b);producer_contention(&a);
    ccm_receipt r=transmit(&a,&b,CCM_AUDIO);atomic_int go=0,ready=0;
    worker w1={b.session.generation,r,&go,&ready,0},w2=w1;
    test_thread t1=launch(&w1),t2=launch(&w2);
    while(atomic_load(&ready)!=2)pause_thread();atomic_store(&go,1);join_thread(t1);join_thread(t2);
    CHECK((w1.result==1 && w2.result==2)||(w1.result==2 && w2.result==1));
    ccm_receipt old=transmit(&b,&a,CCM_VIDEO_DELTA);ccm_generation old_grant=a.session.generation;
    wrap(&a,&b);FAIL(ccm_drop(old_grant,old),"StaleGeneration");
    FAIL(ccm_drop(a.session.generation,old),"WrongDestination");
    r=transmit(&b,&a,CCM_VIDEO_KEYFRAME);atomic_store(&go,0);atomic_store(&ready,0);
    worker late={a.session.generation,r,&go,&ready,0};t1=launch(&late);
    while(!atomic_load(&ready))pause_thread();
    ccm_bytes loss=str("@time=1 :relay CAP alice DEL :account-notify");
    FAIL(ccm_event(a.session.lifetime,b.config.connection,a.sequence+1,loss),"WrongTransport");
    FAIL(ccm_event(a.session.lifetime,a.config.connection,++a.sequence,loss),"AuthorityChanged");
    atomic_store(&go,1);join_thread(t1);CHECK(late.result==3);
    ccm_lifetime old_call=a.session.lifetime;FAIL(ccm_destroy(old_call),"StaleGeneration");
    OK(ccm_begin(&a.config,&a.session));FAIL(ccm_destroy(old_call),"StaleGeneration");
    request(&a,"CAP LIST");
    FAIL(ccm_event(a.session.lifetime,a.config.connection,1,data(NULL,SIZE_MAX)),"Malformed");
    FAIL(ccm_destroy(a.session.lifetime),"StaleGeneration");
    OK(ccm_destroy(b.session.lifetime));FAIL(ccm_destroy(b.session.lifetime),"StaleGeneration");
    puts("C ABI: two signed directory bootstraps, two epochs, bidirectional frames, invalid arguments, racing consumers, parked revoke, stale handles and double destroy passed.");
    return 0;
}
