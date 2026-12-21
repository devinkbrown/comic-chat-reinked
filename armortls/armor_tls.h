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

/* Call before cc_armor_start. pem holds one X.509 certificate and its
   unencrypted private key (PKCS#8 Ed25519, ECDSA P-256 or RSA, SEC1 P-256 or
   PKCS#1 RSA). The key must match the certificate. It is presented only when
   the server requests a client certificate. fingerprint, when not NULL,
   receives the certificate's SHA-256 (the CertFP IRC services register). */
const char *cc_armor_set_client_identity(cc_armor_client *client, cc_armor_bytes pem,
                                         uint8_t fingerprint[32]);
/* SECURITY: call before cc_armor_start to accept any server certificate,
   including self-signed, expired or misnamed ones. The handshake still proves
   the server holds the presented key; read its fingerprint to identify it. */
const char *cc_armor_allow_unverified(cc_armor_client *client);
/* Returns 1 and writes the SHA-256 of the server's leaf certificate once it
   has been received, otherwise 0. */
int cc_armor_peer_fingerprint(cc_armor_client *client, uint8_t fingerprint[32]);
/* Returns 1 once the TLS 1.3 handshake has completed and writes the negotiated
   key-exchange group and cipher suite as IANA code points: 0x11EC is the
   hybrid post-quantum X25519MLKEM768, 0x11EB SecP256r1MLKEM768, 0x11ED
   SecP384r1MLKEM1024, 0x0200..0x0202 standalone ML-KEM-512/768/1024, 0x001D
   X25519, 0x0017 P-256, 0x0018 P-384; 0x1302 TLS_AES_256_GCM_SHA384, 0x1303
   ChaCha20-Poly1305, 0x1301 AES-128-GCM. The client offers X25519MLKEM768 and
   AES-256-GCM first. */
int cc_armor_session_info(cc_armor_client *client, uint16_t *group, uint16_t *suite);
/* Returns 1 if an IANA NamedGroup code point is post-quantum (hybrid or
   standalone ML-KEM supported by ArmorTLS v0.2.0). */
static inline int cc_armor_group_is_post_quantum(uint16_t group) {
    return group == 0x11EC || group == 0x11EB || group == 0x11ED ||
           group == 0x0200 || group == 0x0201 || group == 0x0202;
}
/* A short description such as "TLS 1.3, X25519MLKEM768 (post-quantum),
   AES-256-GCM", or NULL before the handshake. Static text. */
const char *cc_armor_describe(uint16_t group, uint16_t suite);

#ifdef __cplusplus
}
#endif
#endif
