#include <mbedtls/base64.h>
#include <mbedtls/pk.h>
#include <mbedtls/rsa.h>
#include <mbedtls/x509_crt.h>

#include <cstring>
#include <algorithm>
#ifndef MBEDTLS_PRIVATE
#define MBEDTLS_PRIVATE(member) member
#endif
#include <iostream>
#include <stdexcept>

#include "adb_crypto.h"
#include "mbedtls_compat.h"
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
  for (int i = 0; i < 20; i++) token[i] = i;
  auto sig = imported.adb_sign_token(token);
  check(sig.size() == 256 && sig == c.adb_sign_token(token));
  mbedtls_pk_context pk;
  mbedtls_pk_init(&pk);
  check(!test_pk_parse_private_key(&pk, (const unsigned char*)pem.c_str(), pem.size() + 1));
  auto cert_pem = c.cert_pem();
  mbedtls_x509_crt crt;
  mbedtls_x509_crt_init(&crt);
  check(!mbedtls_x509_crt_parse(&crt, (const unsigned char*)cert_pem.c_str(), cert_pem.size() + 1));
  char dn[256];
  mbedtls_x509_dn_gets(dn, sizeof dn, &crt.subject);
  check(std::string(dn).find("CN=Adb") != std::string::npos);
  mbedtls_x509_dn_gets(dn, sizeof dn, &crt.issuer);
  check(std::string(dn).find("CN=Adb") != std::string::npos);
  check(mbedtls_pk_get_bitlen(&crt.pk) == 2048);
  check(!test_rsa_pkcs1_verify(mbedtls_pk_rsa(crt.pk), MBEDTLS_MD_SHA1, token.data(), 20,
                               sig.data()));
  check(crt.MBEDTLS_PRIVATE(ca_istrue) && crt.version == 3);
  check(std::string(dn).find("C=US") != std::string::npos);
  check(std::string(dn).find("O=Android") != std::string::npos);
  check(crt.serial.len == 1 && crt.serial.p[0] == 1);
  check(crt.MBEDTLS_PRIVATE(sig_md) == MBEDTLS_MD_SHA256);
  check(crt.MBEDTLS_PRIVATE(key_usage) == (MBEDTLS_X509_KU_DIGITAL_SIGNATURE |
                          MBEDTLS_X509_KU_KEY_CERT_SIGN | MBEDTLS_X509_KU_CRL_SIGN));
  // Locate the SKI extension OID in the parsed extensions (also supported by 2.x).
  const unsigned char ski_oid[] = {0x06, 0x03, 0x55, 0x1d, 0x0e};
  check(std::search(crt.v3_ext.p, crt.v3_ext.p + crt.v3_ext.len,
                    ski_oid, ski_oid + sizeof ski_oid) != crt.v3_ext.p + crt.v3_ext.len);
  uint32_t flags = 0;
  check(!mbedtls_x509_crt_verify(&crt, &crt, nullptr, nullptr, &flags, nullptr, nullptr));
  check(flags == 0);
  mbedtls_x509_crt_free(&crt);
  auto* r = mbedtls_pk_rsa(pk);
  check(!test_rsa_pkcs1_verify(r, MBEDTLS_MD_SHA1, token.data(), 20, sig.data()));
  unsigned char raw[256];
  check(!mbedtls_rsa_public(r, sig.data(), raw));
  check(raw[0] == 0 && raw[1] == 1);
  for (int i = 2; i < 220; ++i) check(raw[i] == 255);
  check(raw[220] == 0);
  const unsigned char prefix[] = {0x30, 0x21, 0x30, 9, 6, 5, 0x2b, 0x0e, 3, 2, 0x1a, 5, 0, 4, 0x14};
  check(!memcmp(raw + 221, prefix, 15) && !memcmp(raw + 236, token.data(), 20));
  token[0] ^= 1;
  check(test_rsa_pkcs1_verify(r, MBEDTLS_MD_SHA1, token.data(), 20, sig.data()) != 0);
  auto pub = c.encode_adb_public_key();
  auto split = pub.find(' ');
  check(pub.substr(split) == " esp32-adb-host");
  auto fp = c.public_key_fingerprint();
  check(fp.size() == 16 && fp == imported.public_key_fingerprint());
  for (char ch : fp) check((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'));
  unsigned char b[524];
  size_t n;
  check(!mbedtls_base64_decode(b, sizeof b, &n, (const unsigned char*)pub.data(), split) &&
        n == 524);
  check(adb::get32(b) == 64 && adb::get32(b + 520) == 65537);
  check(uint32_t(adb::get32(b + 8) * adb::get32(b + 4)) == 0xffffffff);
  mbedtls_mpi N, E;
  mbedtls_mpi_init(&N);
  mbedtls_mpi_init(&E);
  check(!mbedtls_mpi_read_binary_le(&N, b + 8, 256));
  check(!mbedtls_mpi_read_binary_le(&E, b + 520, 4));
  mbedtls_rsa_context restored;
  test_rsa_init_ctx(&restored);
  check(!mbedtls_rsa_import(&restored, &N, nullptr, nullptr, nullptr, &E));
  check(!mbedtls_rsa_complete(&restored) && !mbedtls_rsa_check_pubkey(&restored));
  token[0] ^= 1;
  check(!test_rsa_pkcs1_verify(&restored, MBEDTLS_MD_SHA1, token.data(), 20, sig.data()));
  mbedtls_rsa_free(&restored);
  mbedtls_mpi_free(&N);
  mbedtls_mpi_free(&E);
  mbedtls_pk_free(&pk);
  std::cout << "RSA signature, DigestInfo, rejection, public key restoration: PASS\n";
}
