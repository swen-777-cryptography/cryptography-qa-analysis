# Performance Test Results: `pyca/cryptography` vs. Bare C `libcrypto`

## Environment

- **Python:** 3.14.10
- **cryptography:** 51.0.0-dev1
- **OpenSSL (shared by Python & C):** OpenSSL 3.5.9 29 Sep 2026
- **Platform:** Linux 7.3.6-200.fc44.x86_64 (x86_64)

## Summary Table (median latency in microseconds, higher MB/s is faster)

| Benchmark | Iters | Py Median (µs) | Py p95 (µs) | Py MB/s | C Median (µs) | C p95 (µs) | C MB/s | Delta (µs) | Py / C Ratio |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `fernet_encrypt_256B` | 5000 | 1.713 | 1.961 | 142.5 | 1.689 | 1.953 | 144.5 | +0.024 | 1.01x |
| `fernet_decrypt_256B` | 5000 | 1.321 | 2.527 | 184.8 | 1.267 | 1.433 | 192.7 | +0.054 | 1.04x |
| `fernet_encrypt_64KiB` | 2000 | 85.881 | 101.476 | 727.8 | 143.839 | 167.910 | 434.5 | -57.958 | 0.60x |
| `fernet_decrypt_64KiB` | 2000 | 65.221 | 81.602 | 958.3 | 123.989 | 148.494 | 504.1 | -58.768 | 0.53x |
| `cobblestone_encrypt_221B` | 3000 | 4.852 | 6.247 | 43.4 | 2.504 | 2.559 | 84.2 | +2.348 | 1.94x |
| `cobblestone_decrypt_221B` | 3000 | 4.235 | 6.313 | 49.8 | 2.095 | 2.155 | 100.6 | +2.140 | 2.02x |
| `cobblestone_encrypt_91KB` | 1000 | 15.198 | 19.369 | 5732.0 | 8.419 | 10.377 | 10347.3 | +6.779 | 1.81x |
| `cobblestone_decrypt_91KB` | 1000 | 14.671 | 16.531 | 5937.9 | 8.105 | 9.102 | 10748.2 | +6.566 | 1.81x |
| `aes128gcm_encrypt_256B` | 5000 | 0.602 | 0.675 | 405.5 | 0.407 | 0.426 | 599.9 | +0.195 | 1.48x |
| `aes128gcm_decrypt_256B` | 5000 | 0.641 | 0.658 | 380.9 | 0.403 | 0.424 | 605.8 | +0.238 | 1.59x |
| `aes128gcm_encrypt_64KiB` | 2000 | 5.376 | 7.197 | 11625.7 | 4.992 | 5.018 | 12520.0 | +0.384 | 1.08x |
| `aes128gcm_decrypt_64KiB` | 2000 | 5.316 | 5.976 | 11758.1 | 4.468 | 4.919 | 13988.4 | +0.848 | 1.19x |
| `x509_parse_verify` | 2000 | 81.382 | 94.251 | - | 87.990 | 100.890 | - | -6.608 | 0.92x |
| `ecdsa_p256_sign` | 2000 | 20.067 | 23.021 | - | 18.030 | 20.725 | - | +2.037 | 1.11x |
| `ecdsa_p256_verify` | 2000 | 53.288 | 61.139 | - | 51.866 | 59.312 | - | +1.422 | 1.03x |
