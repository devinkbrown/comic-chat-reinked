// SPDX-License-Identifier: MIT
#ifndef COMIC_CHAT_ARMOR_TLS_H
#define COMIC_CHAT_ARMOR_TLS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct cc_armor_client cc_armor_client;
typedef struct cc_armor_bytes {
    const uint8_t *data;
    size_t size;
} cc_armor_bytes;

/* Output is owned by the client and expires on the next operation. Queue wire
   bytes in order before announcing readiness or acting on incoming IRC data. */
typedef struct cc_armor_output {
    cc_armor_bytes wire;
    cc_armor_bytes plain;
    int ready;
    int peer_closed;
} cc_armor_output;

/* Each root is a full DER-encoded trusted CA. All inputs are copied. Set
   windows_system_trust to 1 when the roots come from the Windows system
   store, to apply the OS distrust and usage policies in addition to Armor. */
const char *cc_armor_create(cc_armor_client **client, cc_armor_bytes host,
                            const cc_armor_bytes *roots, size_t root_count,
                            int64_t unix_seconds, int windows_system_trust);
void cc_armor_destroy(cc_armor_client *client);
/* A NULL return signals success. An error is static text and terminates the
   session. A transport EOF without peer_closed is an unauthenticated EOF. */
const char *cc_armor_start(cc_armor_client *client, cc_armor_output *output);
const char *cc_armor_receive(cc_armor_client *client, cc_armor_bytes input,
                             cc_armor_output *output);
const char *cc_armor_send(cc_armor_client *client, cc_armor_bytes plaintext,
                          cc_armor_output *output);
const char *cc_armor_close(cc_armor_client *client, cc_armor_output *output);

#ifdef __cplusplus
}
#endif
#endif
