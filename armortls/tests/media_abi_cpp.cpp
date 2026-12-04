// SPDX-License-Identifier: AGPL-3.0-or-later
#include "../media_abi.h"
#include "media_abi_vectors.h"
#include <cstdio>
#include <cstring>
#include <type_traits>
static_assert(!std::is_copy_constructible_v<ccm_owner> && !std::is_copy_assignable_v<ccm_owner>);
static_assert(std::is_nothrow_move_constructible_v<ccm_owner> && std::is_nothrow_move_assignable_v<ccm_owner>);
static ccm_bytes text(const char *s){return {reinterpret_cast<const uint8_t*>(s),std::strlen(s)};}
static bool stale(ccm_lifetime id){auto e=ccm_destroy(id);return e && !std::strcmp(e,"StaleGeneration");}
static bool moved_from_is_inactive(ccm_owner& source,const ccm_config& config){
    const auto stale_generation=[](ccm_error e){return e && !std::strcmp(e,"StaleGeneration");};
    return stale_generation(source.rotate()) &&
           stale_generation(source.admit(config.connection,{},config.peer_identity,text("x"))) &&
           stale_generation(source.accept_wrap(config.connection,text("x")));
}
int main(int argc,char**argv){
    if(argc!=2)return 1;
    ccm_config c{};c.version=1;c.struct_size=sizeof c;c.directory=text(argv[1]);c.local_identity=alice_id;c.peer_identity=bob_id;
    c.server=text("relay");c.room=text("#room");c.local_nick=c.local_account=text("alice");c.peer_nick=c.peer_account=text("bob");c.connection.bytes[0]=1;
    if(ccm_provision(c.directory,&c.local_identity))return 2;
    ccm_lifetime previous{};
    {
        ccm_owner first;
        if(first.open(c))return 3;
        previous=first.snapshot().lifetime;
        ccm_owner second(std::move(first));
        if(!moved_from_is_inactive(first,c))return 8;
        first.reset();
        ccm_query out{};
        if(ccm_requested(second.snapshot().generation,c.connection,&out) || out.size!=8 || std::memcmp(out.data,"CAP LIST",8))return 4;
        ccm_owner third;third=std::move(second);
        if(!moved_from_is_inactive(second,c))return 9;
        second.reset();
        const auto snapshot=third.snapshot();if(std::memcmp(snapshot.lifetime.bytes,previous.bytes,16))return 5;
    }
    if(!stale(previous))return 6;
    ccm_owner replacement;if(replacement.open(c) || !stale(previous))return 7;
    replacement.reset();replacement.reset();
    std::puts("C++ ABI: move-only ownership, moved-from reset, destructor, repeated reset and replacement isolation passed.");
}
