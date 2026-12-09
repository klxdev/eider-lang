/* What the FIPS module's service indicator says about each operation of the crypto ABI
   (eider_crypto.h), for the awslc-fips backend. Built and run by tests/crypto/run.sh.

   AWS-LC-FIPS refuses nothing: an algorithm outside its validation runs as in the default
   build, and the module only records, per thread, whether the call it just finished was an
   approved service (security policy, sections 2.4 and 4.3: FIPS_service_indicator_before_call
   and _after_call; the counter moves when an approved service completes). This program makes
   every ec_crypto_* call with valid inputs, twice, and prints one line each for the second
   pass (the module runs an algorithm's self-test the first time the algorithm is used, and a
   self-test moves the counter whatever the call was):

     approved      <operation>     the counter moved during the call
     not-approved  <operation>     it did not: the operation ran, outside the validation

   It fails (exit 1) when the library is not a FIPS build, an operation itself fails, or an
   operation's status is not the one recorded below (the second argument of OP and the
   `expect` fields: what AWS-LC-FIPS 3.1.0 answered), so that a new pin or a change in the glue
   that moves an operation in or out of the approved set is seen.

   scrypt is the one operation the glue refuses on a FIPS build (it is not a FIPS-approved
   algorithm, and nothing of it is inside the module): its line is `refused`, and anything but
   EC_CRYPTO_EUNSUPPORTED from it is a FAIL.

   The indicator is the module's own account of one call. It says nothing about whether the
   machine, the build or the program around it meet FIPS 140-3 (core/crypto/README.md "FIPS"). */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <openssl/bn.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rsa.h>
#include <openssl/service_indicator.h>

#include "eider_crypto.h"

void ec_in_clear(void);
void ec_in_push(int32_t b);
int32_t ec_out_byte(int64_t i);
int64_t ec_out_len(void);

static void push(const unsigned char *p, size_t n) {
  for (size_t i = 0; i < n; i++) ec_in_push(p[i]);
}
static size_t take(unsigned char *dst, size_t cap) {
  size_t n = (size_t)ec_out_len();
  if (n > cap) n = cap;
  for (size_t i = 0; i < n; i++) dst[i] = (unsigned char)ec_out_byte((int64_t)i);
  return n;
}

static int failed, approved_n, other_n, quiet;

/* `r` is the operation's result, `before` the counter read before it; `expect` 1 = approved */
static void report(const char *name, int64_t r, uint64_t before, int expect) {
  uint64_t after = FIPS_service_indicator_after_call();
  int approved = after != before;
  if (quiet && r >= 0) return;
  if (r < 0) {
    printf("FAIL          %s: the operation failed (%lld)\n", name, (long long)r);
    failed = 1;
    return;
  }
  if (approved) approved_n++; else other_n++;
  printf("%s  %s\n", approved ? "approved    " : "not-approved", name);
  if (approved != expect) {
    printf("FAIL          %s: recorded as %s\n", name, expect ? "approved" : "not approved");
    failed = 1;
  }
}
#define OP(name, expect, call)                                   \
  do {                                                           \
    uint64_t before_ = FIPS_service_indicator_before_call();     \
    int64_t r_ = (call);                                         \
    report(name, r_, before_, expect);                           \
  } while (0)

static unsigned char msg[64], key[32], nonce[12], aad[13], sk[48], pk[97], pk2[97], sig[1024], ct[128], prk[64];
static unsigned char der[4096], blob[2048];

static int pass(void) {
  for (size_t i = 0; i < sizeof msg; i++) msg[i] = (unsigned char)(i * 7 + 1);
  memset(key, 3, sizeof key);
  memset(nonce, 4, sizeof nonce);
  memset(aad, 5, sizeof aad);
  memset(sk, 0, sizeof sk);
  sk[0] = 0x11; sk[31] = 0x42; sk[47] = 0x17;

  /* digests */
  static const struct { const char *name; int32_t alg; int expect; } H[] = {
    {"SHA-256", EC_CRYPTO_SHA256, 1}, {"SHA-384", EC_CRYPTO_SHA384, 1}, {"SHA-512", EC_CRYPTO_SHA512, 1},
    {"SHA3-256", EC_CRYPTO_SHA3_256, 1}, {"SHA3-384", EC_CRYPTO_SHA3_384, 1}, {"SHA3-512", EC_CRYPTO_SHA3_512, 1},
    {"BLAKE2b-256", EC_CRYPTO_BLAKE2B_256, 0},
  };
  for (size_t i = 0; i < sizeof H / sizeof H[0]; i++) {
    ec_in_clear(); push(msg, sizeof msg);
    OP(H[i].name, H[i].expect, ec_crypto_hash(H[i].alg));
  }
  static const struct { const char *hmac, *extract, *expand; int32_t alg; } M[] = {
    {"HMAC-SHA-256", "HKDF-Extract SHA-256 (computed as HMAC)", "HKDF-Expand SHA-256", EC_CRYPTO_SHA256},
    {"HMAC-SHA-384", "HKDF-Extract SHA-384 (computed as HMAC)", "HKDF-Expand SHA-384", EC_CRYPTO_SHA384},
    {"HMAC-SHA-512", "HKDF-Extract SHA-512 (computed as HMAC)", "HKDF-Expand SHA-512", EC_CRYPTO_SHA512},
  };
  for (size_t i = 0; i < sizeof M / sizeof M[0]; i++) {
    ec_in_clear(); push(key, 32); push(msg, sizeof msg);
    OP(M[i].hmac, 1, ec_crypto_hmac(M[i].alg, 32));
    ec_in_clear(); push(key, 32); push(msg, 32);
    OP(M[i].extract, 1, ec_crypto_hkdf_extract(M[i].alg, 32));
    size_t pn = take(prk, sizeof prk);
    ec_in_clear(); push(prk, pn); push(aad, sizeof aad);
    OP(M[i].expand, 1, ec_crypto_hkdf_expand(M[i].alg, (int64_t)pn, 42));
  }

  /* PBKDF2: the module counts it as approved only with a password of 14 bytes or more, a salt
     of 16 or more and 1000 iterations or more (SP 800-132; PBKDF2_verify_service_indicator in
     the module's service_indicator.c). The glue passes anything, so both sides are recorded. */
  static const struct { const char *name; int32_t alg; } K[] = {
    {"PBKDF2-HMAC-SHA-256 (32-byte password, 16-byte salt, 1000 iterations)", EC_CRYPTO_SHA256},
    {"PBKDF2-HMAC-SHA-384 (32-byte password, 16-byte salt, 1000 iterations)", EC_CRYPTO_SHA384},
    {"PBKDF2-HMAC-SHA-512 (32-byte password, 16-byte salt, 1000 iterations)", EC_CRYPTO_SHA512},
  };
  for (size_t i = 0; i < sizeof K / sizeof K[0]; i++) {
    ec_in_clear(); push(key, 32); push(msg, 16);
    OP(K[i].name, 1, ec_crypto_pbkdf2(K[i].alg, 32, 1000, 32));
  }
  ec_in_clear(); push(key, 8); push(msg, 16);
  OP("PBKDF2-HMAC-SHA-256 with an 8-byte password", 0, ec_crypto_pbkdf2(EC_CRYPTO_SHA256, 8, 1000, 32));
  /* scrypt: refused by the glue on a FIPS build */
  ec_in_clear(); push(key, 32); push(msg, 16);
  int64_t sr = ec_crypto_scrypt(32, 16, 1, 1, 32);
  if (sr != EC_CRYPTO_EUNSUPPORTED) {
    printf("FAIL          scrypt: %lld, not refused as unsupported on a FIPS build\n", (long long)sr);
    failed = 1;
  } else if (!quiet) {
    printf("refused       scrypt (not a FIPS-approved algorithm: EC_CRYPTO_EUNSUPPORTED)\n");
  }

  /* AEAD: the nonce is the caller's */
  static const struct { const char *seal, *open; int32_t alg; int64_t kn; int expect; } A[] = {
    {"AES-128-GCM seal (caller's nonce)", "AES-128-GCM open", EC_CRYPTO_AES_128_GCM, 16, 0},
    {"AES-256-GCM seal (caller's nonce)", "AES-256-GCM open", EC_CRYPTO_AES_256_GCM, 32, 0},
    {"ChaCha20-Poly1305 seal", "ChaCha20-Poly1305 open", EC_CRYPTO_CHACHA20_POLY1305, 32, 0},
  };
  for (size_t i = 0; i < sizeof A / sizeof A[0]; i++) {
    ec_in_clear(); push(key, (size_t)A[i].kn); push(nonce, 12); push(aad, sizeof aad); push(msg, sizeof msg);
    OP(A[i].seal, A[i].expect, ec_crypto_aead_seal(A[i].alg, A[i].kn, 12, (int64_t)sizeof aad));
    size_t cn = take(ct, sizeof ct);
    ec_in_clear(); push(key, (size_t)A[i].kn); push(nonce, 12); push(aad, sizeof aad); push(ct, cn);
    OP(A[i].open, A[i].expect, ec_crypto_aead_open(A[i].alg, A[i].kn, 12, (int64_t)sizeof aad));
  }

  /* X25519, Ed25519 */
  ec_in_clear(); push(key, 32);
  OP("X25519 public key", 0, ec_crypto_x25519_public());
  take(pk2, 32);
  ec_in_clear(); push(sk, 32); push(pk2, 32);
  OP("X25519", 0, ec_crypto_x25519());
  ec_in_clear(); push(sk, 32);
  OP("Ed25519 public key", 1, ec_crypto_ed25519_public());
  take(pk, 32);
  ec_in_clear(); push(sk, 32); push(msg, sizeof msg);
  OP("Ed25519 sign", 1, ec_crypto_ed25519_sign());
  take(sig, 64);
  ec_in_clear(); push(pk, 32); push(sig, 64); push(msg, sizeof msg);
  OP("Ed25519 verify", 1, ec_crypto_ed25519_verify());

  /* ECDSA and ECDH, keys imported from their scalar and point */
  static const struct { const char *pub, *sign, *verify, *ecdh; int32_t curve, hash; size_t dn; } E[] = {
    {"P-256 public key from the scalar", "ECDSA P-256 SHA-256 sign", "ECDSA P-256 SHA-256 verify", "ECDH P-256", EC_CRYPTO_CURVE_P256, EC_CRYPTO_SHA256, 32},
    {"P-384 public key from the scalar", "ECDSA P-384 SHA-384 sign", "ECDSA P-384 SHA-384 verify", "ECDH P-384", EC_CRYPTO_CURVE_P384, EC_CRYPTO_SHA384, 48},
  };
  for (size_t i = 0; i < sizeof E / sizeof E[0]; i++) {
    size_t dn = E[i].dn, pn = 2 * dn + 1;
    ec_in_clear(); push(sk, dn);
    OP(E[i].pub, 0, ec_crypto_ec_public(E[i].curve));
    take(pk, pn);
    ec_in_clear(); push(sk, dn); push(msg, sizeof msg);
    OP(E[i].sign, 1, ec_crypto_ec_sign(E[i].curve, E[i].hash));
    size_t sn = take(sig, sizeof sig);
    ec_in_clear(); push(pk, pn); push(sig, sn); push(msg, sizeof msg);
    OP(E[i].verify, 1, ec_crypto_ec_verify(E[i].curve, E[i].hash, (int64_t)sn));
    ec_in_clear(); push(sk, dn); push(pk, pn);
    OP(E[i].ecdh, 1, ec_crypto_ec_ecdh(E[i].curve));
  }

  /* RSA: the ABI has no key generation, so the key is made with the library here (2048 bits) */
  RSA *rsa = RSA_new();
  BIGNUM *e = BN_new();
  EVP_PKEY *pkey = EVP_PKEY_new();
  unsigned char *dp = der;
  int dn = -1;
  if (rsa && e && pkey && BN_set_word(e, RSA_F4) && RSA_generate_key_ex(rsa, 2048, e, NULL) && EVP_PKEY_set1_RSA(pkey, rsa)) {
    dn = i2d_PrivateKey(pkey, NULL);
    if (dn > 0 && (size_t)dn <= sizeof der) dn = i2d_PrivateKey(pkey, &dp); else dn = -1;
  }
  EVP_PKEY_free(pkey); RSA_free(rsa); BN_free(e);
  if (dn <= 0) {
    printf("FAIL          RSA key generation\n");
    return 1;
  }
  ec_in_clear(); push(der, (size_t)dn);
  OP("private key from DER (RSA)", 0, ec_crypto_priv_parse());
  size_t bn = take(blob, sizeof blob);
  if (bn < 2) return 1;
  bn -= 1; /* kind || blob */
  static const struct { const char *sign, *verify; int32_t scheme; int64_t salt; } R[] = {
    {"RSA 2048 PKCS#1 v1.5 SHA-256 sign", "RSA 2048 PKCS#1 v1.5 SHA-256 verify", EC_CRYPTO_RSA_PKCS1, 0},
    {"RSA 2048 PSS SHA-256 sign (salt 32)", "RSA 2048 PSS SHA-256 verify", EC_CRYPTO_RSA_PSS, 32},
  };
  for (size_t i = 0; i < sizeof R / sizeof R[0]; i++) {
    ec_in_clear(); push(der, (size_t)dn); push(msg, sizeof msg);
    OP(R[i].sign, 1, ec_crypto_rsa_sign(R[i].scheme, EC_CRYPTO_SHA256, R[i].salt, dn));
    size_t sn = take(sig, sizeof sig);
    ec_in_clear(); push(blob + 1, bn); push(sig, sn); push(msg, sizeof msg);
    OP(R[i].verify, 1, ec_crypto_rsa_verify(R[i].scheme, EC_CRYPTO_SHA256, R[i].salt, (int64_t)bn, (int64_t)sn));
  }

  OP("random bytes", 1, ec_crypto_random(32));
  ec_crypto_wipe();
  return 0;
}

int main(void) {
  char name[256];
  ec_crypto_provider();
  size_t n = take((unsigned char *)name, sizeof name - 1);
  name[n] = 0;
  printf("backend: %s; FIPS_mode() = %d\n", name, FIPS_mode());
  if (FIPS_mode() != 1) {
    printf("FAIL          not a FIPS build of the library\n");
    return 1;
  }
  quiet = 1;
  if (pass() != 0) return 1;
  quiet = 0;
  if (pass() != 0) return 1;
  printf("fips-indicator: %d approved, %d not approved, %s\n", approved_n, other_n, failed ? "FAILED" : "as recorded");
  return failed;
}
