#include "adb_crypto.h"
#include <cstring>
#include <iostream>
#include <mbedtls/base64.h>
#include <mbedtls/pk.h>
#include <mbedtls/rsa.h>
#include <stdexcept>
void check(bool b) {
  if (!b)
    throw std::runtime_error("crypto test failed");
}
int main() {
  adb::Crypto c;
  c.generate_rsa2048();
  auto pem = c.export_pem();
  adb::Crypto imported;
  imported.import_pem(pem);
  adb::Bytes token(20);
  for (int i = 0; i < 20; i++)
    token[i] = i;
  auto sig = imported.adb_sign_token(token);
  check(sig.size() == 256 && sig == c.adb_sign_token(token));
  mbedtls_pk_context pk;
  mbedtls_pk_init(&pk);
  check(!mbedtls_pk_parse_key(&pk, (const unsigned char *)pem.c_str(),
                              pem.size() + 1, nullptr, 0));
  auto *r = mbedtls_pk_rsa(pk);
  check(!mbedtls_rsa_pkcs1_verify(r, nullptr, nullptr, MBEDTLS_RSA_PUBLIC,
                                  MBEDTLS_MD_SHA1, 20, token.data(),
                                  sig.data()));
  unsigned char raw[256];
  check(!mbedtls_rsa_public(r, sig.data(), raw));
  check(raw[0] == 0 && raw[1] == 1);
  for (int i = 2; i < 220; ++i)
    check(raw[i] == 255);
  check(raw[220] == 0);
  const unsigned char prefix[] = {0x30, 0x21, 0x30, 9, 6, 5, 0x2b, 0x0e,
                                  3,    2,    0x1a, 5, 0, 4, 0x14};
  check(!memcmp(raw + 221, prefix, 15) && !memcmp(raw + 236, token.data(), 20));
  token[0] ^= 1;
  check(mbedtls_rsa_pkcs1_verify(r, nullptr, nullptr, MBEDTLS_RSA_PUBLIC,
                                 MBEDTLS_MD_SHA1, 20, token.data(),
                                 sig.data()) != 0);
  auto pub = c.encode_adb_public_key();
  auto split = pub.find(' ');
  check(pub.substr(split) == " esp32-adb-host");
  auto fp = c.public_key_fingerprint();
  check(fp.size() == 16 && fp == imported.public_key_fingerprint());
  for (char ch : fp)
    check((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'));
  unsigned char b[524];
  size_t n;
  check(!mbedtls_base64_decode(b, sizeof b, &n,
                               (const unsigned char *)pub.data(), split) &&
        n == 524);
  check(adb::get32(b) == 64 && adb::get32(b + 520) == 65537);
  check(uint32_t(adb::get32(b + 8) * adb::get32(b + 4)) == 0xffffffff);
  mbedtls_mpi N, E;
  mbedtls_mpi_init(&N);
  mbedtls_mpi_init(&E);
  check(!mbedtls_mpi_read_binary_le(&N, b + 8, 256));
  check(!mbedtls_mpi_read_binary_le(&E, b + 520, 4));
  mbedtls_rsa_context restored;
  mbedtls_rsa_init(&restored, MBEDTLS_RSA_PKCS_V15, MBEDTLS_MD_SHA1);
  check(!mbedtls_rsa_import(&restored, &N, nullptr, nullptr, nullptr, &E));
  check(!mbedtls_rsa_complete(&restored) &&
        !mbedtls_rsa_check_pubkey(&restored));
  token[0] ^= 1;
  check(!mbedtls_rsa_pkcs1_verify(&restored, nullptr, nullptr,
                                  MBEDTLS_RSA_PUBLIC, MBEDTLS_MD_SHA1, 20,
                                  token.data(), sig.data()));
  mbedtls_rsa_free(&restored);
  mbedtls_mpi_free(&N);
  mbedtls_mpi_free(&E);
  mbedtls_pk_free(&pk);
  std::cout
      << "RSA signature, DigestInfo, rejection, public key restoration: PASS\n";
}
