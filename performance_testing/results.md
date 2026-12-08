# Performance Test Results: `pyca/cryptography` vs. Bare C `libcrypto`

## Environment

- **Python:** 3.14.4
- **cryptography:** 51.0.0-dev1
- **OpenSSL (shared by Python & C):** OpenSSL 3.5.5 27 Jan 2026
- **Platform:** Linux 6.18.33.2-microsoft-standard-WSL2 (x86_64)

## Summary Table (median latency in microseconds, higher MB/s is faster)

| Benchmark | Iters | Py Median (µs) | Py p95 (µs) | Py MB/s | C Median (µs) | C p95 (µs) | C MB/s | Delta (µs) | Py / C Ratio |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `fernet_encrypt_256B` | 5000 | 1.875 | 2.036 | 130.2 | 2.046 | 2.391 | 119.3 | -0.171 | 0.92x |
| `fernet_decrypt_256B` | 5000 | 1.232 | 1.431 | 198.2 | 1.455 | 1.702 | 167.8 | -0.223 | 0.85x |
| `fernet_encrypt_64KiB` | 2000 | 71.684 | 114.837 | 871.9 | 160.800 | 212.686 | 388.7 | -89.116 | 0.45x |
| `fernet_decrypt_64KiB` | 2000 | 56.982 | 74.825 | 1096.8 | 128.200 | 161.651 | 487.5 | -71.218 | 0.44x |
| `cobblestone_encrypt_221B` | 3000 | 3.981 | 4.658 | 52.9 | 2.220 | 2.424 | 94.9 | +1.761 | 1.79x |
| `cobblestone_decrypt_221B` | 3000 | 3.420 | 3.782 | 61.6 | 1.735 | 1.906 | 121.5 | +1.685 | 1.97x |
| `cobblestone_encrypt_91KB` | 1000 | 17.793 | 21.125 | 4896.1 | 11.405 | 13.000 | 7638.3 | +6.388 | 1.56x |
| `cobblestone_decrypt_91KB` | 1000 | 14.852 | 18.612 | 5865.5 | 10.906 | 12.167 | 7987.7 | +3.946 | 1.36x |
| `aes128gcm_encrypt_256B` | 5000 | 0.382 | 0.572 | 639.1 | 0.371 | 0.389 | 658.1 | +0.011 | 1.03x |
| `aes128gcm_decrypt_256B` | 5000 | 0.361 | 0.393 | 676.3 | 0.350 | 0.367 | 697.5 | +0.011 | 1.03x |
| `aes128gcm_encrypt_64KiB` | 2000 | 6.414 | 6.589 | 9744.3 | 5.788 | 6.043 | 10798.2 | +0.626 | 1.11x |
| `aes128gcm_decrypt_64KiB` | 2000 | 6.414 | 7.227 | 9744.3 | 5.793 | 6.339 | 10788.9 | +0.621 | 1.11x |
| `x509_parse_verify` | 2000 | 60.130 | 72.889 | - | 63.251 | 73.060 | - | -3.122 | 0.95x |
| `ecdsa_p256_sign` | 2000 | 15.888 | 18.416 | - | 14.900 | 16.704 | - | +0.988 | 1.07x |
| `ecdsa_p256_verify` | 2000 | 41.165 | 46.866 | - | 40.382 | 44.837 | - | +0.783 | 1.02x |
