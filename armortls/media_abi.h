// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef COMIC_CHAT_MEDIA_OWNER_ABI_H
#define COMIC_CHAT_MEDIA_OWNER_ABI_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* ABI v1. Return NULL on success or an immutable, process-local error name.
 * No ownership of any caller buffer is taken. All ranges must be valid for
 * the call and outputs disjoint. Never publish secrets or tags in logs. */
#define CCM_ABI_V1 1u
#define CCM_MAX_DATAGRAM 4194304u
enum { CCM_OFF=0, CCM_OPTIONAL=1, CCM_REQUIRED=2 };
enum { CCM_AUDIO=1, CCM_VIDEO_DELTA=2, CCM_VIDEO_KEYFRAME=3 };
enum { CCM_OFFER=1, CCM_GROUP_KEY=2, CCM_DATAGRAM=3, CCM_PLAYBACK=4 };
typedef const char *ccm_error;
typedef struct { const uint8_t *data; size_t size; } ccm_bytes;
typedef struct { uint8_t *data; size_t size; } ccm_buffer;
typedef struct { uint8_t bytes[16]; } ccm_id;
typedef struct { uint8_t bytes[32]; } ccm_seed;
typedef struct { uint8_t signing[32], static_ecdh[65]; } ccm_identity;
/* Tokens refer to one private registry. Copying a token never copies state. */
typedef struct { uint8_t bytes[16]; } ccm_lifetime;
typedef struct { uint8_t bytes[40]; } ccm_generation;
typedef struct { ccm_lifetime lifetime; ccm_generation generation; } ccm_session;
typedef struct { uint8_t opaque[72]; } ccm_receipt;
typedef struct {
    uint32_t version, struct_size, policy, reserved;
    ccm_bytes directory, server, room, local_nick, peer_nick, local_account, peer_account;
    ccm_id connection;
    ccm_identity local_identity, peer_identity;
} ccm_config;
typedef struct { uint32_t size; uint8_t data[512]; } ccm_query;
typedef struct { uint32_t size; uint8_t data[128]; } ccm_name;
typedef struct {
    uint32_t type, size, band, codec, keyframe, stream_id, epoch;
    ccm_name room, sender, recipient;
    ccm_id sender_attachment, recipient_attachment;
} ccm_delivery;

uint32_t ccm_abi_version(void);
ccm_error ccm_provision(ccm_bytes directory,const ccm_identity *local);
ccm_error ccm_begin(const ccm_config *config,ccm_session *out);
ccm_error ccm_destroy(ccm_lifetime lifetime);
ccm_error ccm_expire(ccm_lifetime lifetime,ccm_id connection);
ccm_error ccm_requested(ccm_generation generation,ccm_id connection,ccm_query *out);
ccm_error ccm_event(ccm_lifetime lifetime,ccm_id connection,uint64_t sequence,ccm_bytes line);
ccm_error ccm_mac(ccm_generation generation,ccm_id connection,ccm_bytes line);
ccm_error ccm_offer(ccm_generation generation,const ccm_seed *local,ccm_receipt *out);
ccm_error ccm_admit(ccm_generation generation,ccm_id connection,ccm_id independently_confirmed_peer,const ccm_identity *peer,ccm_bytes line,ccm_generation *out);
ccm_error ccm_rotate(ccm_generation generation,ccm_generation *out);
ccm_error ccm_wrap(ccm_generation generation,ccm_receipt *out);
ccm_error ccm_accept_wrap(ccm_generation generation,ccm_id connection,ccm_bytes line,ccm_generation *out);
ccm_error ccm_seal(ccm_generation generation,ccm_id connection,const ccm_seed *local,uint32_t kind,uint64_t timestamp,ccm_bytes codec_bytes,ccm_receipt *out);
ccm_error ccm_receive(ccm_generation generation,ccm_id connection,ccm_bytes datagram,ccm_receipt *out);
ccm_error ccm_take_network(ccm_generation destination,ccm_id connection,ccm_receipt receipt,ccm_buffer bytes,ccm_delivery *out);
ccm_error ccm_take_playback(ccm_generation destination,ccm_receipt receipt,ccm_buffer bytes,ccm_delivery *out);
/* Bounded buffer sizing hint; final take authenticates the receipt. */
ccm_error ccm_receipt_size(ccm_receipt receipt,uint32_t *out);
ccm_error ccm_drop(ccm_generation destination,ccm_receipt receipt);
#ifdef __cplusplus
}
#include <utility>
/* Move-only lifetime owner. Snapshot generation tokens separately for worker
 * callbacks. Synchronize changes to this C++ object in the application. */
class ccm_owner final {
    ccm_session value_{};
    bool live_=false;
public:
    ccm_owner() noexcept=default;
    ~ccm_owner() { reset(); }
    ccm_owner(const ccm_owner&)=delete;
    ccm_owner& operator=(const ccm_owner&)=delete;
    ccm_owner(ccm_owner&& o) noexcept
        : value_(std::exchange(o.value_,ccm_session{})),live_(std::exchange(o.live_,false)) {}
    ccm_owner& operator=(ccm_owner&& o) noexcept {
        if(this!=&o){
            reset();
            value_=std::exchange(o.value_,ccm_session{});
            live_=std::exchange(o.live_,false);
        }
        return *this;
    }
    ccm_error open(const ccm_config& c) noexcept {
        if(live_)return "AlreadyActive";
        ccm_error err=ccm_begin(&c,&value_);
        live_=err==nullptr;
        return err;
    }
    ccm_session snapshot() const noexcept { return live_?value_:ccm_session{}; }
    ccm_error admit(ccm_id connection,ccm_id attachment,const ccm_identity& peer,ccm_bytes line) noexcept {
        return ccm_admit(value_.generation,connection,attachment,&peer,line,&value_.generation);
    }
    ccm_error rotate() noexcept {return ccm_rotate(value_.generation,&value_.generation);}
    ccm_error accept_wrap(ccm_id connection,ccm_bytes line) noexcept {
        return ccm_accept_wrap(value_.generation,connection,line,&value_.generation);
    }
    void reset() noexcept {
        if(live_){(void)ccm_destroy(value_.lifetime);live_=false;value_={};}
    }
};
#endif
#endif
