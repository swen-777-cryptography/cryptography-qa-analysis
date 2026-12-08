#define _POSIX_C_SOURCE 200809L

#include "c_tasks.h"

#include <openssl/core_names.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/**
 * Return current monotonic clock timestamp in nanoseconds.
 * Matches Python's `time.perf_counter_ns()` on Linux (`CLOCK_MONOTONIC`).
 */
static inline uint64_t now_ns(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

/**
 * Benchmark Fernet authenticated encryption or decryption entirely inside C.
 * This implementation uses OpenSSL's EVP API for AES-128-CBC and HMAC-SHA256,
 * mocking the rust Fernet implementation.
 *
 * @param encrypt_mode  Operation selector: non-zero (1) for encrypt, 0 for
 * decrypt.
 * @param payload_size  Plaintext size in bytes to encrypt/decrypt per
 * iteration.
 * @param warmup        Number of untimed warm-up iterations to run before
 * recording.
 * @param iters         Number of timed iterations to record.
 * @param samples_ns    Caller-allocated output array of length >= `iters`;
 * receives per-iteration elapsed durations in nanoseconds.
 * @return 0 on success, -1 on key/buffer setup failure, self-check failure, or
 * OpenSSL error.
 */
int bench_fernet(int encrypt_mode, size_t payload_size, int warmup, int iters,
                 uint64_t *samples_ns) {
  uint8_t signing_key[16], encryption_key[16];
  if (RAND_bytes(signing_key, 16) != 1 || RAND_bytes(encryption_key, 16) != 1)
    return -1;

  uint8_t *plaintext = malloc(payload_size);
  size_t max_raw_len = 25 + payload_size + 16 + 32;
  size_t max_b64_len = ((max_raw_len + 2) / 3) * 4 + 4;
  uint8_t *raw_token_buf = malloc(max_raw_len);
  char *base64_buf = malloc(max_b64_len);
  char *base64_scratch = malloc(max_b64_len);
  uint8_t *decrypted_out = malloc(payload_size + 32);
  if (!plaintext || !raw_token_buf || !base64_buf || !base64_scratch ||
      !decrypted_out)
    return -1;
  memset(plaintext, 'A', payload_size);

  EVP_CIPHER_CTX *cipher_ctx = EVP_CIPHER_CTX_new();
  EVP_MAC *hmac_alg = EVP_MAC_fetch(NULL, "HMAC", NULL);
  EVP_MAC_CTX *hmac_ctx = EVP_MAC_CTX_new(hmac_alg);
  OSSL_PARAM hmac_params[] = {
      OSSL_PARAM_construct_utf8_string(OSSL_MAC_PARAM_DIGEST, "SHA256", 0),
      OSSL_PARAM_construct_end(),
  };
  if (!cipher_ctx || !hmac_alg || !hmac_ctx ||
      EVP_MAC_CTX_set_params(hmac_ctx, hmac_params) != 1)
    return -1;

  // Self-check roundtrip before timing to ensure valid cryptographic output.
  size_t token_len =
      fernet_encrypt_c(signing_key, encryption_key, plaintext, payload_size,
                       raw_token_buf, base64_buf, cipher_ctx, hmac_ctx);
  int decrypted_len = fernet_decrypt_c(signing_key, encryption_key, base64_buf,
                                       token_len, raw_token_buf, base64_scratch,
                                       decrypted_out, cipher_ctx, hmac_ctx);
  int status = (token_len > 0 && decrypted_len == (int)payload_size &&
                memcmp(plaintext, decrypted_out, payload_size) == 0)
                   ? 0
                   : -1;

  for (int i = 0; status == 0 && i < warmup + iters; i++) {
    uint64_t t0 = now_ns();
    if (encrypt_mode) {
      if (fernet_encrypt_c(signing_key, encryption_key, plaintext, payload_size,
                           raw_token_buf, base64_buf, cipher_ctx,
                           hmac_ctx) == 0) {
        status = -1;
      }
    } else {
      if (fernet_decrypt_c(signing_key, encryption_key, base64_buf, token_len,
                           raw_token_buf, base64_scratch, decrypted_out,
                           cipher_ctx, hmac_ctx) != (int)payload_size) {
        status = -1;
      }
    }
    uint64_t t1 = now_ns();
    if (i >= warmup)
      samples_ns[i - warmup] = t1 - t0;
  }

  EVP_MAC_CTX_free(hmac_ctx);
  EVP_MAC_free(hmac_alg);
  EVP_CIPHER_CTX_free(cipher_ctx);
  free(plaintext);
  free(raw_token_buf);
  free(base64_buf);
  free(base64_scratch);
  free(decrypted_out);
  return status;
}

/**
 * Benchmark Cobblestone-128 chunked encryption or decryption entirely inside C.
 * This implementation uses OpenSSL's EVP API for AES-128-GCM and HKDF-SHA256,
 * based on the rust Cobblestone implementation.
 *
 * @param encrypt_mode  Operation selector: non-zero (1) for encrypt, 0 for
 * decrypt.
 * @param payload_size  Plaintext size in bytes to encrypt/decrypt per
 * iteration.
 * @param warmup        Number of untimed warm-up iterations to run before
 * recording.
 * @param iters         Number of timed iterations to record.
 * @param samples_ns    Caller-allocated output array of length >= `iters`;
 * receives per-iteration elapsed durations in nanoseconds.
 * @return 0 on success, -1 on key/buffer setup failure, self-check failure, or
 * OpenSSL error.
 */
int bench_cobblestone(int encrypt_mode, size_t payload_size, int warmup,
                      int iters, uint64_t *samples_ns) {
  uint8_t master_key[16];
  if (RAND_bytes(master_key, sizeof(master_key)) != 1)
    return -1;
  const uint8_t context[] = "cryptography-test";
  size_t context_len = sizeof(context) - 1;

  uint8_t *plaintext = malloc(payload_size);
  size_t num_chunks =
      (payload_size + COBBLESTONE_CHUNK_SIZE - 1) / COBBLESTONE_CHUNK_SIZE;
  if (num_chunks == 0)
    num_chunks = 1;
  uint8_t *ciphertext = malloc(COBBLESTONE_HEADER_LEN + payload_size +
                               num_chunks * COBBLESTONE_TAG_LEN);
  uint8_t *decrypted_out = malloc(payload_size);
  if (!plaintext || !ciphertext || !decrypted_out)
    return -1;
  memset(plaintext, 'B', payload_size);

  EVP_KDF *hkdf_alg = EVP_KDF_fetch(NULL, "HKDF", NULL);
  EVP_KDF_CTX *hkdf_ctx = EVP_KDF_CTX_new(hkdf_alg);
  EVP_CIPHER_CTX *cipher_ctx = EVP_CIPHER_CTX_new();
  if (!hkdf_alg || !hkdf_ctx || !cipher_ctx)
    return -1;

  size_t ciphertext_len =
      cobblestone_encrypt_c(hkdf_ctx, cipher_ctx, master_key, context,
                            context_len, plaintext, payload_size, ciphertext);
  int decrypted_len = cobblestone_decrypt_c(hkdf_ctx, cipher_ctx, master_key,
                                            context, context_len, ciphertext,
                                            ciphertext_len, decrypted_out);
  int status = (ciphertext_len > 0 && decrypted_len == (int)payload_size &&
                memcmp(plaintext, decrypted_out, payload_size) == 0)
                   ? 0
                   : -1;

  for (int i = 0; status == 0 && i < warmup + iters; i++) {
    uint64_t t0 = now_ns();
    if (encrypt_mode) {
      if (cobblestone_encrypt_c(hkdf_ctx, cipher_ctx, master_key, context,
                                context_len, plaintext, payload_size,
                                ciphertext) == 0) {
        status = -1;
      }
    } else {
      if (cobblestone_decrypt_c(hkdf_ctx, cipher_ctx, master_key, context,
                                context_len, ciphertext, ciphertext_len,
                                decrypted_out) != (int)payload_size) {
        status = -1;
      }
    }
    uint64_t t1 = now_ns();
    if (i >= warmup)
      samples_ns[i - warmup] = t1 - t0;
  }

  EVP_CIPHER_CTX_free(cipher_ctx);
  EVP_KDF_CTX_free(hkdf_ctx);
  EVP_KDF_free(hkdf_alg);
  free(plaintext);
  free(ciphertext);
  free(decrypted_out);
  return status;
}

/**
 * Benchmark raw AES-128-GCM encryption or decryption entirely inside C.
 *
 * @param encrypt_mode  Operation selector: non-zero (1) for encrypt, 0 for
 * decrypt.
 * @param payload_size  Plaintext size in bytes to encrypt/decrypt per
 * iteration.
 * @param warmup        Number of untimed warm-up iterations to run before
 * recording.
 * @param iters         Number of timed iterations to record.
 * @param samples_ns    Caller-allocated output array of length >= `iters`;
 * receives per-iteration elapsed durations in nanoseconds.
 * @return 0 on success, -1 on key/buffer setup failure, self-check failure, or
 * OpenSSL error.
 */
int bench_aes128gcm(int encrypt_mode, size_t payload_size, int warmup,
                    int iters, uint64_t *samples_ns) {
  uint8_t key[16], nonce[12];
  if (RAND_bytes(key, sizeof(key)) != 1 ||
      RAND_bytes(nonce, sizeof(nonce)) != 1)
    return -1;

  uint8_t *plaintext = malloc(payload_size);
  uint8_t *ciphertext = malloc(payload_size + 16);
  uint8_t *decrypted_out = malloc(payload_size);
  if (!plaintext || !ciphertext || !decrypted_out)
    return -1;
  memset(plaintext, 'C', payload_size);

  EVP_CIPHER_CTX *cipher_ctx = EVP_CIPHER_CTX_new();
  if (!cipher_ctx)
    return -1;

  int status = aes128gcm_encrypt_c(cipher_ctx, key, nonce, plaintext,
                                   payload_size, ciphertext);
  if (status == 0)
    status = aes128gcm_decrypt_c(cipher_ctx, key, nonce, ciphertext,
                                 payload_size, decrypted_out);
  if (status == 0 && memcmp(plaintext, decrypted_out, payload_size) != 0)
    status = -1;

  for (int i = 0; status == 0 && i < warmup + iters; i++) {
    uint64_t t0 = now_ns();
    if (encrypt_mode) {
      status = aes128gcm_encrypt_c(cipher_ctx, key, nonce, plaintext,
                                   payload_size, ciphertext);
    } else {
      status = aes128gcm_decrypt_c(cipher_ctx, key, nonce, ciphertext,
                                   payload_size, decrypted_out);
    }
    uint64_t t1 = now_ns();
    if (i >= warmup)
      samples_ns[i - warmup] = t1 - t0;
  }

  EVP_CIPHER_CTX_free(cipher_ctx);
  free(plaintext);
  free(ciphertext);
  free(decrypted_out);
  return status;
}

/**
 * Benchmark parsing two PEM-encoded X.509 certificates and verifying the leaf
 * certificate's signature against the CA certificate inside C.
 *
 * @param ca_pem      Pointer to the PEM-encoded issuing CA certificate bytes.
 * @param ca_len      Length of `ca_pem` in bytes.
 * @param leaf_pem    Pointer to the PEM-encoded leaf certificate bytes to
 * verify.
 * @param leaf_len    Length of `leaf_pem` in bytes.
 * @param warmup      Number of untimed warm-up iterations to run before
 * recording.
 * @param iters       Number of timed iterations to record.
 * @param samples_ns  Caller-allocated output array of length >= `iters`;
 * receives per-iteration elapsed durations in nanoseconds.
 * @return 0 on success, -1 if certificate parsing or signature verification
 * fails.
 */
int bench_x509_parse_verify(const uint8_t *ca_pem, size_t ca_len,
                            const uint8_t *leaf_pem, size_t leaf_len,
                            int warmup, int iters, uint64_t *samples_ns) {
  if (x509_parse_verify_c(ca_pem, ca_len, leaf_pem, leaf_len) != 0)
    return -1;
  for (int i = 0; i < warmup + iters; i++) {
    uint64_t t0 = now_ns();
    if (x509_parse_verify_c(ca_pem, ca_len, leaf_pem, leaf_len) != 0)
      return -1;
    uint64_t t1 = now_ns();
    if (i >= warmup)
      samples_ns[i - warmup] = t1 - t0;
  }
  return 0;
}

/**
 * Benchmark ECDSA P-256 SHA-256 signing or signature verification over a
 * 256-byte message inside C.
 *
 * @param sign_mode   Operation selector: non-zero (1) for signing, 0 for
 * verification.
 * @param key_pem     Pointer to the PEM-encoded PKCS#8 EC P-256 private key
 * bytes.
 * @param key_len     Length of `key_pem` in bytes.
 * @param warmup      Number of untimed warm-up iterations to run before
 * recording.
 * @param iters       Number of timed iterations to record.
 * @param samples_ns  Caller-allocated output array of length >= `iters`;
 * receives per-iteration elapsed durations in nanoseconds.
 * @return 0 on success, -1 if PEM loading, signing, or verification fails.
 */
int bench_ecdsa_p256(int sign_mode, const uint8_t *key_pem, size_t key_len,
                     int warmup, int iters, uint64_t *samples_ns) {
  BIO *key_bio = BIO_new_mem_buf(key_pem, (int)key_len);
  EVP_PKEY *private_key =
      key_bio ? PEM_read_bio_PrivateKey(key_bio, NULL, NULL, NULL) : NULL;
  BIO_free(key_bio);
  if (!private_key)
    return -1;

  const uint8_t message[256] = {0x42};
  uint8_t signature[256];
  size_t signature_len = sizeof(signature);
  EVP_MD_CTX *digest_ctx = EVP_MD_CTX_new();
  if (!digest_ctx) {
    EVP_PKEY_free(private_key);
    return -1;
  }

  int status = ecdsa_p256_sign_c(digest_ctx, private_key, message,
                                 sizeof(message), signature, &signature_len);
  if (status == 0) {
    status = ecdsa_p256_verify_c(digest_ctx, private_key, message,
                                 sizeof(message), signature, signature_len);
  }

  for (int i = 0; status == 0 && i < warmup + iters; i++) {
    uint64_t t0 = now_ns();
    if (sign_mode) {
      size_t out_len = sizeof(signature);
      status = ecdsa_p256_sign_c(digest_ctx, private_key, message,
                                 sizeof(message), signature, &out_len);
    } else {
      status = ecdsa_p256_verify_c(digest_ctx, private_key, message,
                                   sizeof(message), signature, signature_len);
    }
    uint64_t t1 = now_ns();
    if (i >= warmup)
      samples_ns[i - warmup] = t1 - t0;
  }

  EVP_MD_CTX_free(digest_ctx);
  EVP_PKEY_free(private_key);
  return status;
}
