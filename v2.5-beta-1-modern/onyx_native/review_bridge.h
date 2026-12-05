// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#ifdef CC_NATIVE_REVIEW_BUILD
#define CC_REVIEW_API __declspec(dllexport)
#else
#define CC_REVIEW_API __declspec(dllimport)
#endif
typedef struct cc_native_review cc_native_review;
// No allocator, Qt type, socket or private key crosses this ABI.
typedef int (*cc_native_send)(void *owner, uint32_t generation, const char *command, size_t length);
CC_REVIEW_API cc_native_review *cc_review_create(void *window, void *owner, uint32_t generation,
                                                 const char *host, uint16_t port, const char *server,
                                                 const char *account, cc_native_send send);
CC_REVIEW_API void cc_review_present(cc_native_review *);
CC_REVIEW_API void cc_review_receive(cc_native_review *, const char *wire, size_t length, const char *nick);
// The experiment uses typed operations and the same verified physical connection.
// Only group_sealed may write produced ciphertext or signed group controls.
enum cc_group_operation {
    group_state,
    group_request_caps,
    group_command,
    group_sealed,
    group_cancel_queue,
    group_hold_policy,
    group_read_policy
};
enum cc_group_state { group_authenticated = 1, group_capable = 2, group_required = 4 };
typedef int (*cc_native_group_host)(void *owner, uint32_t generation, enum cc_group_operation operation,
                                    const char *room, const char *wire, size_t length);
CC_REVIEW_API int cc_review_group_attach(cc_native_review *, cc_native_group_host, const char *nick,
                                         const char *backup_directory);
typedef int (*cc_native_pose)(void* owner, uint32_t generation, const char* room, int avatar, int face,
                              int torso, unsigned* pixels, size_t count);
CC_REVIEW_API void cc_review_enable_poses(cc_native_review*, cc_native_pose);
typedef int (*cc_native_balloon)(void* owner, uint32_t generation, const char* room, const char* utf8,
                                 size_t length, unsigned* pixels, size_t count);
CC_REVIEW_API void cc_review_enable_balloon_view(cc_native_review*, cc_native_balloon);
typedef int (*cc_native_page)(void* owner, uint32_t generation, const char* room, const char* utf8,
                              size_t length, unsigned page, unsigned* pixels, size_t count, unsigned* pages);
CC_REVIEW_API void cc_review_enable_page_navigation(cc_native_review*, cc_native_page);
// The gated pair view draws the latest two distinct speakers into one 320x276 panel.
struct cc_pair_speech { int avatar, face, torso; const char* text; size_t length; };
typedef int (*cc_native_pair)(void* owner, uint32_t generation, const char* room, const struct cc_pair_speech* first,
                              const struct cc_pair_speech* second, unsigned* pixels, size_t count);
// Returns false unless the bridge was built with the pair view and the balloon view is enabled.
CC_REVIEW_API int cc_review_enable_pair_view(cc_native_review*, cc_native_pair);
CC_REVIEW_API void cc_review_group_present(cc_native_review *, const char *room);
// Native room calls run the shared Qt call dialog on the same verified connection.
// The host answers call_allowed and validates every call_send line before writing it.
enum cc_call_operation { call_allowed, call_send };
typedef int (*cc_native_call_host)(void *owner, uint32_t generation, enum cc_call_operation operation,
                                   const char *room, const char *line, size_t length);
// Returns false when the bridge was built without Qt Multimedia or the host refuses the room.
CC_REVIEW_API int cc_review_call_present(cc_native_review *, cc_native_call_host, const char *room,
                                         const char *nick, const char *peer_address);
CC_REVIEW_API void cc_review_reset(cc_native_review *);
// Returns true while a retired window is waiting for its last UI handler to return.
CC_REVIEW_API int cc_review_poll(void);
#ifdef COMIC_CHAT_NATIVE_PAIR_BINDING
struct PairSnapshot;
CC_REVIEW_API int cc_review_test_pair(cc_native_review*,void* owner,uint32_t generation,
                                      const char* room,size_t roomLength,const char* revision,
                                      size_t revisionLength,struct PairSnapshot* output);
#endif
#ifdef __cplusplus
}
#endif
