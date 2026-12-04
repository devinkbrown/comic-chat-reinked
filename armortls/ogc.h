// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <stddef.h>
#include <stdint.h>
#ifndef __cplusplus
#include <stdbool.h>
#else
extern "C" {
#endif

/* Fixed sizes match ODD1, OGC1-v2 and OGW1. The device owns both private
   keys. Its record is public and may be sent to E2EEKEY ADD. */
typedef struct cc_ogc_device cc_ogc_device;
cc_ogc_device *cc_ogc_device_new(uint8_t record[102]);
cc_ogc_device *cc_ogc_device_restore(const uint8_t root[32], const uint8_t scope[32], uint8_t record[102]);
void cc_ogc_device_free(cc_ogc_device *device);
bool cc_ogc_device_id(const uint8_t record[102], uint8_t id[27]);
bool cc_ogc_sign(const cc_ogc_device *device, const uint8_t *transcript, size_t size, uint8_t signature[64]);
bool cc_ogc_verify(const uint8_t record[102], const uint8_t *transcript, size_t size, const uint8_t signature[64]);
bool cc_ogc_backup_derive(const uint8_t* password,size_t len,const uint8_t* salt,size_t salt_size,uint32_t iterations,uint8_t out[32]);
bool cc_ogc_backup_open(const uint8_t key[32],const uint8_t* aad,size_t aad_size,const uint8_t* cipher,size_t size,const uint8_t nonce[12],const uint8_t tag[16],uint8_t* plain);
bool cc_ogc_backup_key(const uint8_t *password, size_t size, const uint8_t salt[16], uint8_t key[32]);
bool cc_ogc_random(uint8_t *output, size_t size);
bool cc_ogc_seal(const uint8_t key[32], const uint8_t *aad, size_t aad_size,
                 const uint8_t *plain, size_t size, uint8_t nonce[12], uint8_t *cipher, uint8_t tag[16]);
bool cc_ogc_open(const uint8_t key[32], const uint8_t *aad, size_t aad_size,
                 const uint8_t *cipher, size_t size, const uint8_t nonce[12], const uint8_t tag[16], uint8_t *plain);
bool cc_ogc_wrap(const uint8_t recipient[102], const uint8_t *context, size_t context_size,
                 const uint8_t plain[109], uint8_t ephemeral[65], uint8_t nonce[12], uint8_t cipher[109], uint8_t tag[16]);
bool cc_ogc_unwrap(const cc_ogc_device *device, const uint8_t *context, size_t context_size,
                   const uint8_t ephemeral[65], const uint8_t nonce[12], const uint8_t cipher[109], const uint8_t tag[16], uint8_t plain[109]);
#ifdef __cplusplus
}
#endif
