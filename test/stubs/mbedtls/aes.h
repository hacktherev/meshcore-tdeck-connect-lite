#pragma once
#include <openssl/aes.h>
#define MBEDTLS_AES_DECRYPT 0
typedef struct { AES_KEY k; } mbedtls_aes_context;
inline void mbedtls_aes_init(mbedtls_aes_context*) {}
inline void mbedtls_aes_free(mbedtls_aes_context*) {}
inline int mbedtls_aes_setkey_dec(mbedtls_aes_context* c, const unsigned char* key, unsigned bits) { return AES_set_decrypt_key(key, bits, &c->k); }
inline int mbedtls_aes_crypt_ecb(mbedtls_aes_context* c, int, const unsigned char in[16], unsigned char out[16]) { AES_decrypt(in, out, &c->k); return 0; }
