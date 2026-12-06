// SPDX-License-Identifier: AGPL-3.0-or-later
// Test host only. Node holds TLS/WSS, reparses no authority rows and passes
// exact verified lines to two independent processes over their private pipes.
#include "media_session.h"
#include "../../../armortls/tests/media_abi_vectors.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QRandomGenerator>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QElapsedTimer>
#include <QThread>
#include <array>
#include <cstdio>
#include <cstring>
#include <thread>

using namespace onyx::experimental;
extern "C" {
void cc_vox_encode(const int16_t *, char *);
void cc_vox_decode(const char *, int16_t *);
size_t cc_vis_encode(const char *, char *);
bool cc_vis_decode(const char *, size_t, char *);
}
#ifdef ONYX_MEDIA_VERIFY_WIPE
static unsigned erasures;
extern "C" void onyxMediaVerifyWipe(const uint8_t *p,size_t n) noexcept {
    for(size_t i=0;i<n;++i) if(p[i]) std::abort();
    ++erasures;
}
#endif
namespace {
const QByteArray room = "#Media[Review]";
ccm_bytes raw(QByteArrayView v) { return {reinterpret_cast<const uint8_t*>(v.data()),size_t(v.size())}; }
QByteArray url(const ccm_id &id) {
    return QByteArray(reinterpret_cast<const char*>(id.bytes),16).toBase64(QByteArray::Base64UrlEncoding|QByteArray::OmitTrailingEquals);
}
bool is(ccm_error err,const char *s) { return err && std::strcmp(err,s)==0; }
QByteArray coded(bool video,QByteArrayView label,QByteArray *pixels = nullptr) {
    auto hash = QCryptographicHash::hash(label,QCryptographicHash::Sha256);
    if (video) {
        QByteArray plane(4800,Qt::Uninitialized), frame(14400,Qt::Uninitialized);
        for (int i=0;i<4800;++i) plane[i]=hash[(i/80)%32];
        if (pixels) *pixels=plane;
        frame.resize(qsizetype(cc_vis_encode(plane.constData(),frame.data())));
        return frame;
    }
    std::array<int16_t,960> pcm{};
    for (int i=0;i<960;++i) pcm[i]=int16_t(((i*17+uint8_t(hash[i%32]))%1024)*32-16000);
    QByteArray frame(480,Qt::Uninitialized);
    cc_vox_encode(pcm.data(),frame.data());
    return frame;
}
struct Endpoint final : PacketEndpoint {
    QByteArray last;
    ccm_delivery meta{};
    int writes=0;
    QSemaphore *entered=nullptr,*resume=nullptr;
    bool writePacket(const ccm_delivery &m,QByteArrayView v) noexcept override {
        ++writes; meta=m;
        if(entered) { entered->release(); if (!resume->tryAcquire(1,5000)) return false; }
        last=v.toByteArray(); // Deliberate test-only endpoint retention for assertions.
        return true;
    }
};
struct Fixture {
    Endpoint network,playback;
    std::unique_ptr<MediaSession> session;
    MediaWorker parked;
    QByteArray directory,account,peerAccount,nick,peerNick,server="localhost";
    ccm_id connection{},confirmed{};
    ccm_seed seed{};
    ccm_identity me{},peer{};
    bool alice=false,hasConfirmation=false,provisioned=false;
    int parkedWrites=-1;
    Fixture(const char *name,const char *dir) : directory(dir),account(name),alice(account=="alice") {
        peerAccount=alice?"bob":"alice"; nick=alice?"MediaAlice":"MediaBob"; peerNick=alice?"MediaBob":"MediaAlice";
        me=alice?alice_id:bob_id; peer=alice?bob_id:alice_id;
        std::memset(seed.bytes,alice?0x42:0x43,sizeof seed.bytes);
        for(auto &v:connection.bytes) v=uint8_t(QRandomGenerator::system()->generate());
    }
    ccm_error command(const QByteArray &cmd,const QByteArray &a,QByteArray &out) {
        out="ok";
        if(cmd=="DIRECTORY") {
            auto cols=QByteArray(alice?alice_device:bob_device).split(' ');
            QByteArray material="ONYX-OGC1-DEVICE-ID-v1";material.append(char(0));
            material+=QByteArray::fromBase64(cols[5].mid(4),QByteArray::Base64UrlEncoding);
            auto digest=QCryptographicHash::hash(material,QCryptographicHash::Sha256);
            auto id=digest.toBase64(QByteArray::Base64UrlEncoding|QByteArray::OmitTrailingEquals).left(22);
            out="E2EEKEY ADD ogc1-"+id+" "+cols[4].mid(4)+" "+cols[5].mid(4);
            return nullptr;
        }
        if(cmd=="START") {
            if(session) return "AlreadyActive";
            ccm_config c{};
            c.version=1;c.struct_size=sizeof c;c.policy=CCM_OFF;c.directory=raw(directory);
            c.room=raw(room);c.server=raw(server);c.local_nick=raw(nick);c.peer_nick=raw(peerNick);
            c.local_account=raw(account);c.peer_account=raw(peerAccount);c.connection=connection;
            c.local_identity=me;c.peer_identity=peer;
            if(!provisioned) {
                if(auto e=ccm_provision(c.directory,&me))return e;
                provisioned=true;
            }
            ccm_error e=nullptr;
            session=MediaSession::open(c,network,playback,e);
            return e;
        }
        if(!session) return "Unavailable";
        auto w=session->worker();
        if(cmd=="NEXT") {
            ccm_query q{};if(auto e=session->next(q))return e;
            out=QByteArray(reinterpret_cast<const char*>(q.data),q.size);return nullptr;
        }
        if(cmd=="AUTHLINE") {
            auto pos=a.indexOf(' '); bool valid=false;auto seq=a.left(pos).toULongLong(&valid);
            return valid ? session->event(connection,seq,QByteArrayView(a).sliced(pos+1)) : "InvalidSequence";
        }
        if(cmd=="MAC") return session->mac(connection,a);
        if(cmd=="CONFIRM") {
            auto v=QByteArray::fromBase64(a,QByteArray::Base64UrlEncoding|QByteArray::AbortOnBase64DecodingErrors);
            if(v.size()!=16 || hasConfirmation) return "BadConfirmation";
            std::memcpy(confirmed.bytes,v.constData(),16);hasConfirmation=true;return nullptr;
        }
        if(cmd=="ADMIT")return hasConfirmation ? session->admit(connection,confirmed,peer,a) : "NoConfirmation";
        if(cmd=="OFFER") {
            if(auto e=session->offer(seed))return e;
            if(auto e=session->sendOne(w))return e;
            if(network.meta.type!=CCM_OFFER)return "InvalidOutput";
            auto v=QByteArray::fromBase64(network.last);
            if(v.size()<17 || v[0]!=2)return "InvalidOffer";
            ccm_id attachment{};std::memcpy(attachment.bytes,v.constData()+1,16);
            out=url(attachment)+" "+network.last;return nullptr;
        }
        if(cmd=="ROTATE") {
            if(auto e=session->rotateAndWrap())return e;
            if(auto e=session->sendOne(session->worker()))return e;
            auto &m=network.meta;if(m.type!=CCM_GROUP_KEY)return "InvalidOutput";
            out="MEDIA E2EE-GROUPKEY "+room+" "+url(m.sender_attachment)+" "+peerNick+" "+
                url(m.recipient_attachment)+" "+QByteArray::number(m.epoch)+" :"+network.last.toBase64();return nullptr;
        }
        if(cmd=="KEY")return session->acceptWrap(connection,a);
        if(cmd=="QUEUE") {
            auto pos=a.indexOf(' ');bool video=a.left(pos)=="video";
            auto bytes=coded(video,QByteArrayView(a).sliced(pos+1));
            ccm_error result=nullptr;
            std::thread worker([&]{result=w.seal(seed,video?CCM_VIDEO_KEYFRAME:CCM_AUDIO,9000,bytes);});
            worker.join();return result;
        }
        if(cmd=="SEND") {
            if(auto e=session->sendOne(w))return e;
            if(network.meta.type!=CCM_DATAGRAM)return "InvalidOutput";
            out=network.last.toBase64();return nullptr;
        }
        if(cmd=="RECEIVE")return w.receive(QByteArray::fromBase64(a,QByteArray::AbortOnBase64DecodingErrors));
        if(cmd=="PLAY") {
            if(auto e=session->playOne(w))return e;
            auto &m=playback.meta;
            if(m.type!=CCM_PLAYBACK)return "InvalidOutput";
            if(m.band==67 && m.keyframe) {
                QByteArray expected,actual(4800,Qt::Uninitialized);
                (void)coded(true,a,&expected);
                if(!cc_vis_decode(playback.last.constData(),size_t(playback.last.size()),actual.data()) || actual!=expected) return "BadVideo";
            } else {
                if(m.band!=66 || playback.last.size()!=480)return "BadAudio";
                auto expected=coded(false,a);
                std::array<int16_t,960> pcm{},reference{};
                cc_vox_decode(playback.last.constData(),pcm.data());cc_vox_decode(expected.constData(),reference.data());
                if(pcm!=reference)return "BadAudio";
            }
            playback.last.fill(0); playback.last.clear();return nullptr;
        }
        if(cmd=="CLOSE") {session->cancellation().request();out="retired";return nullptr;}
        if(cmd=="EXPIRE") {
            // stdin deliberately parked this affinity thread. Resume its real
            // Qt timer and posted output together, past the authority deadline.
            QElapsedTimer wait;
            wait.start();
            while(!session->cancellation().complete() && wait.elapsed()<2000) {
                QCoreApplication::processEvents();
                QThread::msleep(1);
            }
            if(!session->cancellation().complete())return "LeaseTimerDidNotStop";
            out="retired";return nullptr;
        }
        if(cmd=="BOUNDS") {
            for(int i=0;i<4;++i)if(auto e=w.seal(seed,CCM_AUDIO,0,"a"))return e;
            if(!is(w.seal(seed,CCM_AUDIO,0,"fifth"),"OutputFull"))return "CapacityExceeded";
            ccm_error wrongThread=nullptr;
            std::thread worker([&]{wrongThread=session->sendOne(w);});worker.join();
            if(!is(wrongThread,"WrongThread"))return "ThreadAffinity";
            if(!is(session->sendOne(MediaWorker{}),"StaleGeneration"))return "WrongOwner";
            for(int i=0;i<4;++i)if(auto e=session->sendOne(w))return e;
            if(!is(session->sendOne(w),"MissingOutput"))return "ExtraPacket";
            return nullptr;
        }
        if(cmd=="PARK") {
            parked=w;if(auto e=w.seal(seed,CCM_AUDIO,0,"discard on rotation"))return e;
            if(auto e=w.wakeNetwork())return e;
            return is(w.wakeNetwork(),"Busy")?nullptr:"UnboundedWake";
        }
        if(cmd=="CHECKSTALE") {
            if(auto e=w.seal(seed,CCM_AUDIO,0,"new generation"))return e;
            int before=network.writes;
            QCoreApplication::sendPostedEvents(nullptr,QEvent::MetaCall);
            if(network.writes!=before || !is(parked.wakeNetwork(),"StaleGeneration") ||
               !is(parked.seal(seed,CCM_AUDIO,0,"stale"),"StaleGeneration"))return "StaleDelivered";
            ccm_error wake=nullptr;std::thread thread([&]{wake=w.wakeNetwork();});thread.join();
            if(wake)return wake;
            QCoreApplication::sendPostedEvents(nullptr,QEvent::MetaCall);
            return network.writes==before+1?nullptr:"FreshNotDelivered";
        }
        if(cmd=="PARKOUTPUTS") {
            parkedWrites=network.writes+playback.writes;
            if(auto e=w.wakeNetwork())return e;
            return w.wakePlayback();
        }
        if(cmd=="CHECKSTOP") {
            QCoreApplication::sendPostedEvents(nullptr,QEvent::MetaCall);
            return session->cancellation().complete() && parkedWrites==network.writes+playback.writes ? nullptr : "StoppedOutput";
        }
        if(cmd=="RACESTOP") {
            auto stop=session->cancellation();QSemaphore entered,resume;
            network.entered=&entered;network.resume=&resume;bool bounded=false;
            std::thread t([&]{
                if(entered.tryAcquire(1,5000)) {
                    bounded=stop.request()==StopResult::Pending && !stop.complete() && is(w.wakePlayback(),"StaleGeneration");
                }
                resume.release();
            });
            auto e=session->sendOne(w);t.join();network.entered=network.resume=nullptr;
            if(e)return e;
            if(!bounded || !stop.complete())return "StopNotAcknowledged";
#ifdef ONYX_MEDIA_VERIFY_WIPE
            if(!erasures)return "WipeNotObserved";
#endif
            return nullptr;
        }
        if(cmd=="AFTERDELETE") {
            auto stop=session->cancellation();session.reset();
            return stop.complete() && is(w.wakeNetwork(),"StaleGeneration") &&
                is(w.seal(seed,CCM_AUDIO,0,"old"),"StaleGeneration")?nullptr:"DanglingOwner";
        }
        return "InvalidCommand";
    }
};
}
int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    if(argc==2 && std::strcmp(argv[1],"--lifetime")==0) {
        QTemporaryDir temp;
        if(!temp.isValid())return 1;
        Fixture f("alice",temp.path().toUtf8().constData());
        QByteArray result;
        if(f.command("START",{},result)) return 2;
        auto w=f.session->worker();
        auto stop=f.session->cancellation();
        if(w.wakeNetwork())return 3;
        ccm_error err=nullptr;
        std::thread t([&]{err=f.session->event(f.connection,1,":localhost CAP MediaAlice ACK :-account-notify");});
        t.join();
        if(!is(err,"WrongThread") || !stop.complete())return 4;
        f.session.reset();
        QCoreApplication::sendPostedEvents(nullptr,QEvent::MetaCall);
        if(f.network.writes || !is(w.wakeNetwork(),"StaleGeneration"))return 5;
        if(f.command("START",{},result))return 6;
        auto fresh=f.session->worker();
        if(fresh.wakeNetwork())return 7;
        if(!is(f.session->sendOne(w),"StaleGeneration"))return 8;
        f.session.reset();
        QCoreApplication::sendPostedEvents(nullptr,QEvent::MetaCall);
        return f.network.writes==0 && is(fresh.wakeNetwork(),"StaleGeneration")?0:9;
    }
    if(argc!=3)return 2;
    Fixture f(argv[1],argv[2]);
    std::array<char,4096> line{};
    while(std::fgets(line.data(),int(line.size()),stdin)) {
        QByteArray rawLine=line.data();if(!rawLine.endsWith('\n'))return 3;
        if(rawLine.endsWith("\r\n"))rawLine.chop(2);else rawLine.chop(1);
        auto pos=rawLine.indexOf(' ');QByteArray out;
        auto err=f.command(pos<0?rawLine:rawLine.left(pos),pos<0?QByteArray():rawLine.mid(pos+1),out);
        if(err)out=QByteArray("ERR ")+err;
        std::fwrite(out.constData(),1,size_t(out.size()),stdout);std::fputc('\n',stdout);std::fflush(stdout);
    }
}
