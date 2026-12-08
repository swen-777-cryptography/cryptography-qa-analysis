#define _POSIX_C_SOURCE 200809L

#include "c_tasks.h"

#include <openssl/bio.h>
#include <openssl/core_names.h>
#include <openssl/crypto.h>
#include <openssl/params.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <string.h>
#include <time.h>

static size_t urlsafe_b64_encode(const uint8_t *input, size_t input_len,
                                 char *base64_out) {
  int encoded_len =
      EVP_EncodeBlock((unsigned char *)base64_out, input, (int)input_len);
  for (int i = 0; i < encoded_len; i++) {
    if (base64_out[i] == '+')
      base64_out[i] = '-';
    else if (base64_out[i] == '/')
      base64_out[i] = '_';
  }
  return (size_t)encoded_len;
}

static int urlsafe_b64_decode(const char *base64_in, size_t base64_len,
                              uint8_t *binary_out, char *base64_scratch) {
  if (base64_len == 0 || base64_len % 4 != 0)
    return -1;
  memcpy(base64_scratch, base64_in, base64_len);
  for (size_t i = 0; i < base64_len; i++) {
    if (base64_scratch[i] == '-')
      base64_scratch[i] = '+';
    else if (base64_scratch[i] == '_')
      base64_scratch[i] = '/';
  }

  /* OpenSSL EVP_DecodeBlock includes '=' padding bytes in its return count, so
   * subtract them. */
  int padding_chars = 0;
  if (base64_len >= 1 && base64_scratch[base64_len - 1] == '=')
    padding_chars++;
  if (base64_len >= 2 && base64_scratch[base64_len - 2] == '=')
    padding_chars++;

  int decoded_len = EVP_DecodeBlock(
      binary_out, (const unsigned char *)base64_scratch, (int)base64_len);
  if (decoded_len < 0)
    return -1;
  return decoded_len - padding_chars;
}

size_t fernet_encrypt_c(const uint8_t signing_key[16],
                        const uint8_t encryption_key[16],
                        const uint8_t *plaintext, size_t plaintext_len,
                        uint8_t *raw_token_buf, char *base64_out,
                        EVP_CIPHER_CTX *cipher_ctx, EVP_MAC_CTX *hmac_ctx) {
  uint8_t iv[16];
  if (RAND_bytes(iv, sizeof(iv)) != 1)
    return 0;

  /* Header: 1-byte version (0x80) || 8-byte big-endian timestamp || 16-byte IV.
   */
  uint64_t timestamp = (uint64_t)time(NULL);
  raw_token_buf[0] = 0x80;
  for (int i = 0; i < 8; i++) {
    raw_token_buf[1 + i] = (uint8_t)((timestamp >> (56 - 8 * i)) & 0xff);
  }
  memcpy(raw_token_buf + 9, iv, 16);

  int update_len = 0;
  int final_len = 0;
  if (EVP_EncryptInit_ex(cipher_ctx, EVP_aes_128_cbc(), NULL, encryption_key,
                         iv) != 1)
    return 0;
  if (EVP_EncryptUpdate(cipher_ctx, raw_token_buf + 25, &update_len, plaintext,
                        (int)plaintext_len) != 1)
    return 0;
  if (EVP_EncryptFinal_ex(cipher_ctx, raw_token_buf + 25 + update_len,
                          &final_len) != 1)
    return 0;

  size_t signed_len = 25 + (size_t)update_len + (size_t)final_len;
  size_t mac_len = 0;
  if (EVP_MAC_init(hmac_ctx, signing_key, 16, NULL) != 1)
    return 0;
  if (EVP_MAC_update(hmac_ctx, raw_token_buf, signed_len) != 1)
    return 0;
  if (EVP_MAC_final(hmac_ctx, raw_token_buf + signed_len, &mac_len, 32) != 1)
    return 0;

  return urlsafe_b64_encode(raw_token_buf, signed_len + mac_len, base64_out);
}

int fernet_decrypt_c(const uint8_t signing_key[16],
                     const uint8_t encryption_key[16], const char *token,
                     size_t token_len, uint8_t *raw_token_buf,
                     char *base64_scratch, uint8_t *plaintext_out,
                     EVP_CIPHER_CTX *cipher_ctx, EVP_MAC_CTX *hmac_ctx) {
  int raw_len =
      urlsafe_b64_decode(token, token_len, raw_token_buf, base64_scratch);
  /* Minimum valid binary token: 1 (ver) + 8 (ts) + 16 (IV) + 16 (1 AES block) +
   * 32 (HMAC). */
  if (raw_len < 1 + 8 + 16 + 16 + 32 || raw_token_buf[0] != 0x80)
    return -1;

  size_t signed_len = (size_t)raw_len - 32;
  uint8_t expected_mac[32];
  size_t mac_len = 0;
  if (EVP_MAC_init(hmac_ctx, signing_key, 16, NULL) != 1)
    return -1;
  if (EVP_MAC_update(hmac_ctx, raw_token_buf, signed_len) != 1)
    return -1;
  if (EVP_MAC_final(hmac_ctx, expected_mac, &mac_len, sizeof(expected_mac)) !=
      1)
    return -1;

  if (CRYPTO_memcmp(expected_mac, raw_token_buf + signed_len, 32) != 0)
    return -1;

  const uint8_t *iv = raw_token_buf + 9;
  const uint8_t *ciphertext = raw_token_buf + 25;
  int ciphertext_len = (int)(signed_len - 25);

  int update_len = 0;
  int final_len = 0;
  if (EVP_DecryptInit_ex(cipher_ctx, EVP_aes_128_cbc(), NULL, encryption_key,
                         iv) != 1)
    return -1;
  if (EVP_DecryptUpdate(cipher_ctx, plaintext_out, &update_len, ciphertext,
                        ciphertext_len) != 1)
    return -1;
  if (EVP_DecryptFinal_ex(cipher_ctx, plaintext_out + update_len, &final_len) !=
      1)
    return -1;
  return update_len + final_len;
}

static int cobblestone_derive_keys(EVP_KDF_CTX *hkdf_ctx,
                                   const uint8_t master_key[16],
                                   const uint8_t salt[24],
                                   const uint8_t *context, size_t context_len,
                                   uint8_t derived_okm[60]) {
  static const char info_prefix[] =
      "c2sp.org/chunked-encryption@v1+AEAD_AES_128_GCM";
  uint8_t info[256];
  size_t prefix_len = sizeof(info_prefix) - 1;
  size_t info_len = prefix_len + 1 + COBBLESTONE_SALT_LEN + context_len;
  if (info_len > sizeof(info))
    return -1;

  memcpy(info, info_prefix, prefix_len);
  info[prefix_len] = 0x00;
  memcpy(info + prefix_len + 1, salt, COBBLESTONE_SALT_LEN);
  memcpy(info + prefix_len + 1 + COBBLESTONE_SALT_LEN, context, context_len);

  int mode = EVP_KDF_HKDF_MODE_EXPAND_ONLY;
  OSSL_PARAM params[] = {
      OSSL_PARAM_construct_int(OSSL_KDF_PARAM_MODE, &mode),
      OSSL_PARAM_construct_utf8_string(OSSL_KDF_PARAM_DIGEST, "SHA512", 0),
      OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_KEY, (void *)master_key,
                                        16),
      OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_INFO, info, info_len),
      OSSL_PARAM_construct_end(),
  };
  return EVP_KDF_derive(hkdf_ctx, derived_okm, 60, params) == 1 ? 0 : -1;
}

/**
 * Compute per-chunk 12-byte nonce by XORing the 8-byte big-endian chunk counter
 * into the last 8 bytes of `base_nonce`.
 */
static void compute_chunk_nonce(const uint8_t base_nonce[12],
                                uint64_t chunk_index, uint8_t nonce_out[12]) {
  memcpy(nonce_out, base_nonce, 12);
  for (int i = 0; i < 8; i++) {
    nonce_out[4 + i] ^= (uint8_t)((chunk_index >> (56 - 8 * i)) & 0xff);
  }
}

size_t cobblestone_encrypt_c(EVP_KDF_CTX *hkdf_ctx, EVP_CIPHER_CTX *cipher_ctx,
                             const uint8_t master_key[16],
                             const uint8_t *context, size_t context_len,
                             const uint8_t *plaintext, size_t plaintext_len,
                             uint8_t *ciphertext_out) {
  uint8_t salt[COBBLESTONE_SALT_LEN];
  if (RAND_bytes(salt, sizeof(salt)) != 1)
    return 0;

  uint8_t derived_okm[60];
  if (cobblestone_derive_keys(hkdf_ctx, master_key, salt, context, context_len,
                              derived_okm) != 0)
    return 0;
  const uint8_t *aead_key = derived_okm;
  const uint8_t *base_nonce = derived_okm + COBBLESTONE_KEY_LEN;
  const uint8_t *commitment =
      derived_okm + COBBLESTONE_KEY_LEN + COBBLESTONE_NONCE_LEN;

  memcpy(ciphertext_out, salt, COBBLESTONE_SALT_LEN);
  memcpy(ciphertext_out + COBBLESTONE_SALT_LEN, commitment,
         COBBLESTONE_COMMITMENT_LEN);
  size_t out_offset = COBBLESTONE_HEADER_LEN;

  /* Set the AEAD cipher and key once; only the nonce changes per chunk. */
  if (EVP_EncryptInit_ex(cipher_ctx, EVP_aes_128_gcm(), NULL, aead_key, NULL) !=
      1)
    return 0;

  uint64_t chunk_index = 0;
  size_t in_offset = 0;
  do {
    size_t chunk_len = plaintext_len - in_offset;
    if (chunk_len > COBBLESTONE_CHUNK_SIZE)
      chunk_len = COBBLESTONE_CHUNK_SIZE;

    uint8_t nonce[COBBLESTONE_NONCE_LEN];
    compute_chunk_nonce(base_nonce, chunk_index++, nonce);

    int update_len = 0;
    int final_len = 0;
    if (EVP_EncryptInit_ex(cipher_ctx, NULL, NULL, NULL, nonce) != 1)
      return 0;
    if (EVP_EncryptUpdate(cipher_ctx, ciphertext_out + out_offset, &update_len,
                          plaintext + in_offset, (int)chunk_len) != 1)
      return 0;
    if (EVP_EncryptFinal_ex(cipher_ctx,
                            ciphertext_out + out_offset + update_len,
                            &final_len) != 1)
      return 0;
    if (EVP_CIPHER_CTX_ctrl(
            cipher_ctx, EVP_CTRL_GCM_GET_TAG, COBBLESTONE_TAG_LEN,
            ciphertext_out + out_offset + update_len + final_len) != 1)
      return 0;

    in_offset += chunk_len;
    out_offset += (size_t)update_len + (size_t)final_len + COBBLESTONE_TAG_LEN;
  } while (in_offset < plaintext_len);

  return out_offset;
}

int cobblestone_decrypt_c(EVP_KDF_CTX *hkdf_ctx, EVP_CIPHER_CTX *cipher_ctx,
                          const uint8_t master_key[16], const uint8_t *context,
                          size_t context_len, const uint8_t *ciphertext,
                          size_t ciphertext_len, uint8_t *plaintext_out) {
  if (ciphertext_len < COBBLESTONE_HEADER_LEN + COBBLESTONE_TAG_LEN)
    return -1;

  uint8_t derived_okm[60];
  if (cobblestone_derive_keys(hkdf_ctx, master_key, ciphertext, context,
                              context_len, derived_okm) != 0)
    return -1;
  const uint8_t *aead_key = derived_okm;
  const uint8_t *base_nonce = derived_okm + COBBLESTONE_KEY_LEN;
  const uint8_t *commitment =
      derived_okm + COBBLESTONE_KEY_LEN + COBBLESTONE_NONCE_LEN;

  if (CRYPTO_memcmp(commitment, ciphertext + COBBLESTONE_SALT_LEN,
                    COBBLESTONE_COMMITMENT_LEN) != 0)
    return -1;
  if (EVP_DecryptInit_ex(cipher_ctx, EVP_aes_128_gcm(), NULL, aead_key, NULL) !=
      1)
    return -1;

  uint64_t chunk_index = 0;
  size_t in_offset = COBBLESTONE_HEADER_LEN;
  size_t out_offset = 0;
  while (in_offset < ciphertext_len) {
    size_t remaining = ciphertext_len - in_offset;
    size_t wire_chunk_len = COBBLESTONE_CHUNK_SIZE + COBBLESTONE_TAG_LEN;
    if (remaining < wire_chunk_len)
      wire_chunk_len = remaining;
    if (wire_chunk_len < COBBLESTONE_TAG_LEN)
      return -1;
    size_t chunk_ct_len = wire_chunk_len - COBBLESTONE_TAG_LEN;

    uint8_t nonce[COBBLESTONE_NONCE_LEN];
    compute_chunk_nonce(base_nonce, chunk_index++, nonce);

    int update_len = 0;
    int final_len = 0;
    if (EVP_DecryptInit_ex(cipher_ctx, NULL, NULL, NULL, nonce) != 1)
      return -1;
    if (EVP_DecryptUpdate(cipher_ctx, plaintext_out + out_offset, &update_len,
                          ciphertext + in_offset, (int)chunk_ct_len) != 1)
      return -1;
    if (EVP_CIPHER_CTX_ctrl(
            cipher_ctx, EVP_CTRL_GCM_SET_TAG, COBBLESTONE_TAG_LEN,
            (void *)(ciphertext + in_offset + chunk_ct_len)) != 1)
      return -1;
    if (EVP_DecryptFinal_ex(cipher_ctx, plaintext_out + out_offset + update_len,
                            &final_len) != 1)
      return -1;

    in_offset += wire_chunk_len;
    out_offset += (size_t)update_len + (size_t)final_len;
  }
  return (int)out_offset;
}

int aes128gcm_encrypt_c(EVP_CIPHER_CTX *cipher_ctx, const uint8_t key[16],
                        const uint8_t nonce[12], const uint8_t *plaintext,
                        size_t plaintext_len, uint8_t *ciphertext_out) {
  int update_len = 0;
  int final_len = 0;
  if (EVP_EncryptInit_ex(cipher_ctx, EVP_aes_128_gcm(), NULL, key, nonce) != 1)
    return -1;
  if (EVP_EncryptUpdate(cipher_ctx, ciphertext_out, &update_len, plaintext,
                        (int)plaintext_len) != 1)
    return -1;
  if (EVP_EncryptFinal_ex(cipher_ctx, ciphertext_out + update_len,
                          &final_len) != 1)
    return -1;
  if (EVP_CIPHER_CTX_ctrl(cipher_ctx, EVP_CTRL_GCM_GET_TAG, 16,
                          ciphertext_out + update_len + final_len) != 1)
    return -1;
  return 0;
}

int aes128gcm_decrypt_c(EVP_CIPHER_CTX *cipher_ctx, const uint8_t key[16],
                        const uint8_t nonce[12], const uint8_t *ciphertext,
                        size_t plaintext_len, uint8_t *plaintext_out) {
  int update_len = 0;
  int final_len = 0;
  if (EVP_DecryptInit_ex(cipher_ctx, EVP_aes_128_gcm(), NULL, key, nonce) != 1)
    return -1;
  if (EVP_DecryptUpdate(cipher_ctx, plaintext_out, &update_len, ciphertext,
                        (int)plaintext_len) != 1)
    return -1;
  if (EVP_CIPHER_CTX_ctrl(cipher_ctx, EVP_CTRL_GCM_SET_TAG, 16,
                          (void *)(ciphertext + plaintext_len)) != 1)
    return -1;
  if (EVP_DecryptFinal_ex(cipher_ctx, plaintext_out + update_len, &final_len) !=
      1)
    return -1;
  return 0;
}

int x509_parse_verify_c(const uint8_t *ca_pem, size_t ca_len,
                        const uint8_t *leaf_pem, size_t leaf_len) {
  BIO *ca_bio = BIO_new_mem_buf(ca_pem, (int)ca_len);
  BIO *leaf_bio = BIO_new_mem_buf(leaf_pem, (int)leaf_len);
  X509 *ca_cert = PEM_read_bio_X509(ca_bio, NULL, NULL, NULL);
  X509 *leaf_cert = PEM_read_bio_X509(leaf_bio, NULL, NULL, NULL);
  int verified = 0;
  if (ca_cert && leaf_cert) {
    EVP_PKEY *issuer_pubkey = X509_get0_pubkey(ca_cert);
    if (issuer_pubkey && X509_verify(leaf_cert, issuer_pubkey) == 1)
      verified = 1;
  }
  X509_free(leaf_cert);
  X509_free(ca_cert);
  BIO_free(leaf_bio);
  BIO_free(ca_bio);
  return verified ? 0 : -1;
}

int ecdsa_p256_sign_c(EVP_MD_CTX *digest_ctx, EVP_PKEY *private_key,
                      const uint8_t *message, size_t message_len,
                      uint8_t *signature_out, size_t *signature_len) {
  if (EVP_DigestSignInit(digest_ctx, NULL, EVP_sha256(), NULL, private_key) !=
      1)
    return -1;
  if (EVP_DigestSign(digest_ctx, signature_out, signature_len, message,
                     message_len) != 1)
    return -1;
  return 0;
}

int ecdsa_p256_verify_c(EVP_MD_CTX *digest_ctx, EVP_PKEY *public_key,
                        const uint8_t *message, size_t message_len,
                        const uint8_t *signature, size_t signature_len) {
  if (EVP_DigestVerifyInit(digest_ctx, NULL, EVP_sha256(), NULL, public_key) !=
      1)
    return -1;
  if (EVP_DigestVerify(digest_ctx, signature, signature_len, message,
                       message_len) != 1)
    return -1;
  return 0;
}
