#ifndef C_TASKS_H
#define C_TASKS_H

#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/x509.h>
#include <stddef.h>
#include <stdint.h>

/* Cobblestone-128 protocol constants (C2SP chunked-encryption@v1). */
#define COBBLESTONE_CHUNK_SIZE 16384
#define COBBLESTONE_SALT_LEN 24
#define COBBLESTONE_COMMITMENT_LEN 32
#define COBBLESTONE_HEADER_LEN (COBBLESTONE_SALT_LEN + COBBLESTONE_COMMITMENT_LEN)
#define COBBLESTONE_KEY_LEN 16
#define COBBLESTONE_NONCE_LEN 12
#define COBBLESTONE_TAG_LEN 16

/**
 * Encrypt a plaintext buffer using the Fernet token format
 * (version byte + 8-byte timestamp + 16-byte IV + AES-128-CBC + HMAC-SHA256,
 * encoded as URL-safe Base64).
 *
 * @param signing_key      16-byte HMAC-SHA256 signing key.
 * @param encryption_key   16-byte AES-128-CBC encryption key.
 * @param plaintext        Input bytes to encrypt.
 * @param plaintext_len    Number of bytes in `plaintext`.
 * @param raw_token_buf    Caller-provided scratch buffer for the binary token
 *                         before Base64 encoding (size >= 25 + plaintext_len + 16 + 32).
 * @param base64_out       Caller-provided output buffer for the URL-safe Base64 token.
 * @param cipher_ctx       Reusable OpenSSL symmetric cipher context (holds AES-128-CBC state).
 * @param hmac_ctx         Reusable OpenSSL MAC context preconfigured for HMAC-SHA256.
 * @return Length in bytes written to `base64_out`, or 0 on failure.
 */
size_t fernet_encrypt_c(
    const uint8_t signing_key[16],
    const uint8_t encryption_key[16],
    const uint8_t *plaintext,
    size_t plaintext_len,
    uint8_t *raw_token_buf,
    char *base64_out,
    EVP_CIPHER_CTX *cipher_ctx,
    EVP_MAC_CTX *hmac_ctx
);

/**
 * Verify and decrypt a URL-safe Base64 Fernet token.
 *
 * @param signing_key      16-byte HMAC-SHA256 signing key.
 * @param encryption_key   16-byte AES-128-CBC encryption key.
 * @param token            URL-safe Base64 Fernet token bytes.
 * @param token_len        Length of `token` in bytes.
 * @param raw_token_buf    Caller-provided buffer for the decoded binary token.
 * @param base64_scratch   Caller-provided buffer (size >= token_len) used to convert
 *                         URL-safe Base64 characters ('-'/'_') to standard Base64 ('+'/'/').
 * @param plaintext_out    Caller-provided output buffer for decrypted plaintext.
 * @param cipher_ctx       Reusable OpenSSL symmetric cipher context (AES-128-CBC).
 * @param hmac_ctx         Reusable OpenSSL MAC context (HMAC-SHA256).
 * @return Decrypted plaintext length in bytes, or -1 if verification/decryption fails.
 */
int fernet_decrypt_c(
    const uint8_t signing_key[16],
    const uint8_t encryption_key[16],
    const char *token,
    size_t token_len,
    uint8_t *raw_token_buf,
    char *base64_scratch,
    uint8_t *plaintext_out,
    EVP_CIPHER_CTX *cipher_ctx,
    EVP_MAC_CTX *hmac_ctx
);

/**
 * Encrypt a plaintext buffer using Cobblestone-128:
 * derives per-stream keys via HKDF-Expand (SHA-512), writes the 56-byte header
 * (24-byte salt + 32-byte commitment), and encrypts in 16 KiB AES-128-GCM chunks.
 *
 * @param hkdf_ctx         Reusable OpenSSL KDF context fetched for "HKDF".
 * @param cipher_ctx       Reusable OpenSSL AEAD cipher context (AES-128-GCM).
 * @param master_key       16-byte input key.
 * @param context          Domain-separation context string bound into HKDF info.
 * @param context_len      Length of `context` in bytes.
 * @param plaintext        Input bytes to encrypt.
 * @param plaintext_len    Number of bytes in `plaintext`.
 * @param ciphertext_out   Caller-provided output buffer for header + encrypted chunks + tags.
 * @return Total bytes written to `ciphertext_out`, or 0 on failure.
 */
size_t cobblestone_encrypt_c(
    EVP_KDF_CTX *hkdf_ctx,
    EVP_CIPHER_CTX *cipher_ctx,
    const uint8_t master_key[16],
    const uint8_t *context,
    size_t context_len,
    const uint8_t *plaintext,
    size_t plaintext_len,
    uint8_t *ciphertext_out
);

/**
 * Verify header commitment and decrypt a Cobblestone-128 ciphertext buffer.
 *
 * @param hkdf_ctx         Reusable OpenSSL KDF context fetched for "HKDF".
 * @param cipher_ctx       Reusable OpenSSL AEAD cipher context (AES-128-GCM).
 * @param master_key       16-byte input key.
 * @param context          Domain-separation context string used during encryption.
 * @param context_len      Length of `context` in bytes.
 * @param ciphertext       Input bytes containing the 56-byte header + chunked ciphertext/tags.
 * @param ciphertext_len   Length of `ciphertext` in bytes.
 * @param plaintext_out    Caller-provided output buffer for decrypted plaintext.
 * @return Decrypted plaintext length in bytes, or -1 on authentication/decryption failure.
 */
int cobblestone_decrypt_c(
    EVP_KDF_CTX *hkdf_ctx,
    EVP_CIPHER_CTX *cipher_ctx,
    const uint8_t master_key[16],
    const uint8_t *context,
    size_t context_len,
    const uint8_t *ciphertext,
    size_t ciphertext_len,
    uint8_t *plaintext_out
);

/**
 * Encrypt a plaintext buffer with raw AES-128-GCM (outputs ciphertext || 16-byte tag).
 *
 * @param cipher_ctx       Reusable OpenSSL cipher context (AES-128-GCM).
 * @param key              16-byte AES-128 key.
 * @param nonce            12-byte GCM nonce/IV.
 * @param plaintext        Input bytes to encrypt.
 * @param plaintext_len    Number of bytes in `plaintext`.
 * @param ciphertext_out   Output buffer (size >= plaintext_len + 16).
 * @return 0 on success, -1 on failure.
 */
int aes128gcm_encrypt_c(
    EVP_CIPHER_CTX *cipher_ctx,
    const uint8_t key[16],
    const uint8_t nonce[12],
    const uint8_t *plaintext,
    size_t plaintext_len,
    uint8_t *ciphertext_out
);

/**
 * Decrypt and verify an AES-128-GCM ciphertext buffer (expects ciphertext || 16-byte tag).
 *
 * @param cipher_ctx       Reusable OpenSSL cipher context (AES-128-GCM).
 * @param key              16-byte AES-128 key.
 * @param nonce            12-byte GCM nonce/IV.
 * @param ciphertext       Input buffer containing `plaintext_len` ciphertext bytes followed by 16-byte tag.
 * @param plaintext_len    Expected plaintext length (excluding the 16-byte tag).
 * @param plaintext_out    Output buffer (size >= plaintext_len).
 * @return 0 on success, -1 if tag verification or decryption fails.
 */
int aes128gcm_decrypt_c(
    EVP_CIPHER_CTX *cipher_ctx,
    const uint8_t key[16],
    const uint8_t nonce[12],
    const uint8_t *ciphertext,
    size_t plaintext_len,
    uint8_t *plaintext_out
);

/**
 * Parse two PEM-encoded X.509 certificates from memory and verify that `leaf_pem`
 * was directly signed by `ca_pem`'s public key.
 *
 * @param ca_pem           PEM bytes of the issuing CA certificate.
 * @param ca_len           Length of `ca_pem` in bytes.
 * @param leaf_pem         PEM bytes of the leaf certificate to verify.
 * @param leaf_len         Length of `leaf_pem` in bytes.
 * @return 0 if both certificates parse and the signature verifies, -1 otherwise.
 */
int x509_parse_verify_c(
    const uint8_t *ca_pem,
    size_t ca_len,
    const uint8_t *leaf_pem,
    size_t leaf_len
);

/**
 * Sign a message using ECDSA (P-256) with SHA-256.
 *
 * @param digest_ctx       Reusable OpenSSL message-digest signing context.
 * @param private_key      Loaded OpenSSL EC P-256 private key.
 * @param message          Input message bytes to hash and sign.
 * @param message_len      Length of `message` in bytes.
 * @param signature_out    Output buffer for the DER-encoded ECDSA signature.
 * @param signature_len    In: capacity of `signature_out`; Out: actual signature bytes written.
 * @return 0 on success, -1 on failure.
 */
int ecdsa_p256_sign_c(
    EVP_MD_CTX *digest_ctx,
    EVP_PKEY *private_key,
    const uint8_t *message,
    size_t message_len,
    uint8_t *signature_out,
    size_t *signature_len
);

/**
 * Verify an ECDSA (P-256) SHA-256 signature over a message.
 *
 * @param digest_ctx       Reusable OpenSSL message-digest verification context.
 * @param public_key       Loaded OpenSSL EC P-256 key (public or keypair).
 * @param message          Original message bytes.
 * @param message_len      Length of `message` in bytes.
 * @param signature        DER-encoded ECDSA signature bytes.
 * @param signature_len    Length of `signature` in bytes.
 * @return 0 if valid, -1 if verification fails.
 */
int ecdsa_p256_verify_c(
    EVP_MD_CTX *digest_ctx,
    EVP_PKEY *public_key,
    const uint8_t *message,
    size_t message_len,
    const uint8_t *signature,
    size_t signature_len
);

#endif // C_TASKS_H
