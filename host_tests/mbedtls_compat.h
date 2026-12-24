// Compatibility helpers so host tests build against both mbedTLS 2.x (e.g.
// Ubuntu 22.04) and mbedTLS 3.x (Ubuntu 24.04+ / ESP-IDF 5.5).
#pragma once

#include <mbedtls/pk.h>
#include <mbedtls/rsa.h>
#include <mbedtls/version.h>

inline int test_pk_parse_private_key(mbedtls_pk_context *ctx, const unsigned char *buf,
                                     size_t len) {
#if MBEDTLS_VERSION_MAJOR >= 3
  return mbedtls_pk_parse_key(ctx, buf, len, nullptr, 0, nullptr, nullptr);
#else
  return mbedtls_pk_parse_key(ctx, buf, len, nullptr, 0);
#endif
}

inline int test_rsa_pkcs1_verify(mbedtls_rsa_context *ctx, mbedtls_md_type_t md,
                                 const unsigned char *hash, size_t hash_len,
                                 const unsigned char *sig) {
#if MBEDTLS_VERSION_MAJOR >= 3
  return mbedtls_rsa_pkcs1_verify(ctx, md, hash_len, hash, sig);
#else
  return mbedtls_rsa_pkcs1_verify(ctx, nullptr, nullptr, MBEDTLS_RSA_PUBLIC, md, hash_len, hash,
                                  sig);
#endif
}

inline void test_rsa_init_ctx(mbedtls_rsa_context *ctx) {
#if MBEDTLS_VERSION_MAJOR >= 3
  mbedtls_rsa_init(ctx);
  mbedtls_rsa_set_padding(ctx, MBEDTLS_RSA_PKCS_V15, MBEDTLS_MD_SHA1);
#else
  mbedtls_rsa_init(ctx, MBEDTLS_RSA_PKCS_V15, MBEDTLS_MD_SHA1);
#endif
}
