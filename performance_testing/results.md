# Performance Test Results: `pyca/cryptography` vs. Bare C `libcrypto`

## Environment

- **Python:** 3.14.10
- **cryptography:** 50.0.2
- **OpenSSL (shared by Python & C):** OpenSSL 4.0.3 29 Sep 2026
- **Platform:** Linux 7.3.6-200.fc44.x86_64 (x86_64)

## Summary Table (median latency in microseconds, higher MB/s is faster)

| Benchmark | Iters | Py Median (µs) | Py p95 (µs) | Py MB/s | C Median (µs) | C p95 (µs) | C MB/s | Delta (µs) | Py / C Ratio |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `fernet_encrypt_256B` | 5000 | 15.218 | 29.088 | 16.0 | 3.196 | 4.703 | 76.4 | +12.022 | 4.76x |
| `fernet_decrypt_256B` | 5000 | 14.994 | 31.954 | 16.3 | 2.411 | 3.610 | 101.3 | +12.583 | 6.22x |
| `fernet_encrypt_64KiB` | 2000 | 414.077 | 513.575 | 150.9 | 222.404 | 277.005 | 281.0 | +191.673 | 1.86x |
| `fernet_decrypt_64KiB` | 2000 | 278.615 | 346.558 | 224.3 | 201.193 | 431.086 | 310.6 | +77.422 | 1.38x |
| `cobblestone_encrypt_221B` | 3000 | 8.731 | 12.023 | 24.1 | 3.557 | 3.831 | 59.3 | +5.174 | 2.45x |
| `cobblestone_decrypt_221B` | 3000 | 6.746 | 11.185 | 31.2 | 3.008 | 3.570 | 70.1 | +3.738 | 2.24x |
| `cobblestone_encrypt_91KB` | 1000 | 25.104 | 37.799 | 3470.2 | 13.776 | 16.194 | 6323.6 | +11.328 | 1.82x |
| `cobblestone_decrypt_91KB` | 1000 | 24.809 | 39.010 | 3511.5 | 13.346 | 15.592 | 6527.1 | +11.462 | 1.86x |
| `aes128gcm_encrypt_256B` | 5000 | 1.105 | 1.711 | 220.9 | 0.699 | 0.838 | 349.3 | +0.406 | 1.58x |
| `aes128gcm_decrypt_256B` | 5000 | 1.127 | 2.168 | 216.6 | 0.890 | 1.815 | 274.3 | +0.237 | 1.27x |
| `aes128gcm_encrypt_64KiB` | 2000 | 9.482 | 13.359 | 6591.1 | 7.564 | 11.313 | 8262.8 | +1.918 | 1.25x |
| `aes128gcm_decrypt_64KiB` | 2000 | 9.063 | 13.684 | 6896.2 | 7.012 | 8.823 | 8913.3 | +2.051 | 1.29x |
| `x509_parse_verify` | 2000 | 119.983 | 150.315 | - | 141.404 | 177.424 | - | -21.421 | 0.85x |
| `ecdsa_p256_sign` | 2000 | 30.771 | 37.485 | - | 27.294 | 33.538 | - | +3.478 | 1.13x |
| `ecdsa_p256_verify` | 2000 | 80.849 | 99.968 | - | 78.989 | 98.664 | - | +1.860 | 1.02x |
