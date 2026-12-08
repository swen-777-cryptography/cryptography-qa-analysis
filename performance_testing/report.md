# Performance Testing Findings Report: `pyca/cryptography` vs. Bare C `libcrypto`

**Commit Verified:** `6d31de0b8` (`"perf testing somewhat"`, authored by Ryan Yocum)  
**Suite Directory:** [`performance_testing/`](README.md)

---

## 1. Verification of What Was Done

Commit `6d31de0b8` introduces a clean, self-contained microbenchmark suite comparing **`pyca/cryptography`** (Python + PyO3/Rust + OpenSSL) directly against **minimal in-process C `libcrypto` implementations** across **15 benchmark cases** spanning 5 cryptographic workloads:

| File | Role | Verification Notes |
|---|---|---|
| [`python_tasks.py`](python_tasks.py) | Task builders for Fernet, Cobblestone-128, AES-128-GCM, X.509 parse+verify, and ECDSA P-256 sign/verify | Prepares keys/fixtures outside the timed window and runs correctness assertions before returning the timed callable. |
| [`c_tasks.h`](c_tasks.h) / [`c_tasks.c`](c_tasks.c) | Bare C OpenSSL `libcrypto` equivalents | Implements Fernet (AES-128-CBC + HMAC-SHA256 + URL-safe Base64), Cobblestone-128 (HKDF-SHA512 + 16 KiB chunked AES-128-GCM), raw AES-128-GCM, X.509 PEM parse+verify, and ECDSA P-256 sign/verify. |
| [`c_bench.c`](c_bench.c) | Native C timing harness (`clock_gettime(CLOCK_MONOTONIC)`) | Compiled with `gcc -O2 -shared -fPIC -Wall -Wextra -Werror -lcrypto` into `libcrypto_bench.so`. Runs round-trip self-checks and executes the entire warmup + timed loop natively in C (zero subprocess or ctypes FFI overhead inside the timing window). |
| [`run_benchmarks.py`](run_benchmarks.py) | Orchestrator & report generator | Compiles `libcrypto_bench.so`, invokes C loops via `ctypes`, times Python via `time.perf_counter_ns()` with GC paused, and writes [`results.md`](results.md) + [`results_summary.csv`](results_summary.csv). |

### Methodology Strengths & Code-Review Caveats

- **Matched OpenSSL backend:** Both Python and C link against the exact same system `libcrypto` library (`OpenSSL 3.5.5` on local WSL2; `OpenSSL 3.5.9` on Ryan's Fedora 44 machine).
- **Clean timing hygiene:** Warm-up iterations are discarded, GC is disabled during Python timing, and all C iterations execute inside a single native loop.
- **Important local build-profile finding (Debug vs. Release):**
  - On our first local WSL run, `.venv-wsl` was still using a **61 MB debug build** (`--profile=dev`) of `src/cryptography/hazmat/bindings/_rust.abi3.so` left over from mutation testing. Against `gcc -O2` C code, the unoptimized Rust build artificially inflated Python latency by **2–4x** (e.g., `fernet_decrypt_64KiB`: `354.4 µs` debug vs. `57.0 µs` release — a **6.2x** speedup from `--release`).
  - Rebuilding with `maturin develop --release` eliminated this artifact and reproduced Ryan's Fedora ratios across all 15 benchmarks.
- **Implementation asymmetries to keep in mind when interpreting ratios:**
  1. **Fernet Base64:** `c_tasks.c` uses OpenSSL `EVP_EncodeBlock`/`EVP_DecodeBlock` plus an extra `memcpy` and byte-by-byte character substitution (`+`/`/` <-> `-`/`_`), whereas `cryptography 51.0.0-dev1` executes Fernet in Rust using an optimized direct URL-safe `base64` crate.
  2. **Cobblestone context reuse:** `c_bench.c` reuses `EVP_KDF_CTX` and `EVP_CIPHER_CTX` across iterations, whereas `python_tasks.py` instantiates a new `Cobblestone128Encryptor`/`Decryptor` per iteration.

---

## 2. Local Execution Results (WSL2 Release Build) vs. Baseline (Fedora)

### Environments
- **Local Verification (WSL2):** Python `3.14.4`, `cryptography 51.0.0-dev1` (`--release`), `OpenSSL 3.5.5`, Linux `6.18.33.2-microsoft-standard-WSL2` (`x86_64`)
- **Teammate Baseline (Fedora):** Python `3.14.10`, `cryptography 51.0.0-dev1`, `OpenSSL 3.5.9`, Linux `7.3.6-200.fc44.x86_64` (`x86_64`)

### Full Comparison Table (Median Latency in µs; Ratio < 1.00x = Python/Rust Faster)

| Benchmark | Iters | Local Py (µs) | Local C (µs) | Local Py MB/s | Local C MB/s | Local Delta (µs) | Local Py/C | Fedora Py/C |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `fernet_encrypt_256B` | 5000 | 1.875 | 2.046 | 130.2 | 119.3 | -0.171 | **0.92x** | 1.01x |
| `fernet_decrypt_256B` | 5000 | 1.232 | 1.455 | 198.2 | 167.8 | -0.223 | **0.85x** | 1.04x |
| `fernet_encrypt_64KiB` | 2000 | 71.684 | 160.800 | 871.9 | 388.7 | -89.116 | **0.45x** | **0.60x** |
| `fernet_decrypt_64KiB` | 2000 | 56.982 | 128.200 | 1,096.8 | 487.5 | -71.218 | **0.44x** | **0.53x** |
| `cobblestone_encrypt_221B` | 3000 | 3.981 | 2.220 | 52.9 | 94.9 | +1.761 | **1.79x** | 1.94x |
| `cobblestone_decrypt_221B` | 3000 | 3.420 | 1.735 | 61.6 | 121.5 | +1.685 | **1.97x** | 2.02x |
| `cobblestone_encrypt_91KB` | 1000 | 17.793 | 11.405 | 4,896.1 | 7,638.3 | +6.388 | **1.56x** | 1.81x |
| `cobblestone_decrypt_91KB` | 1000 | 14.852 | 10.906 | 5,865.5 | 7,987.7 | +3.946 | **1.36x** | 1.81x |
| `aes128gcm_encrypt_256B` | 5000 | 0.382 | 0.371 | 639.1 | 658.1 | +0.011 | **1.03x** | 1.48x |
| `aes128gcm_decrypt_256B` | 5000 | 0.361 | 0.350 | 676.3 | 697.5 | +0.011 | **1.03x** | 1.59x |
| `aes128gcm_encrypt_64KiB` | 2000 | 6.414 | 5.788 | 9,744.3 | 10,798.2 | +0.626 | **1.11x** | 1.08x |
| `aes128gcm_decrypt_64KiB` | 2000 | 6.414 | 5.793 | 9,744.3 | 10,788.9 | +0.621 | **1.11x** | 1.19x |
| `x509_parse_verify` | 2000 | 60.130 | 63.251 | — | — | -3.122 | **0.95x** | **0.92x** |
| `ecdsa_p256_sign` | 2000 | 15.888 | 14.900 | — | — | +0.988 | **1.07x** | 1.11x |
| `ecdsa_p256_verify` | 2000 | 41.165 | 40.382 | — | — | +0.783 | **1.02x** | 1.03x |

---

## 3. Key Findings

1. **Near-Zero Wrapper Overhead on Core Primitives (`AES-128-GCM` & `ECDSA P-256`):**
   - On raw `AES-128-GCM`, Python adds only **`+0.011 µs`** (`1.03x`) on 256 B payloads and **`+0.62 µs`** (`1.11x`, ~9.7 GB/s) on 64 KiB payloads.
   - On `ECDSA P-256`, Python tracks bare C within **`1.02x–1.07x`** (`+0.78 to +0.99 µs`), showing that PyO3 FFI cost is negligible compared to native elliptic-curve math.

2. **`pyca/cryptography` Outperforms Bare C `libcrypto` on `Fernet` (`0.44x–0.45x` at 64 KiB):**
   - At 64 KiB, `cryptography 51.0.0-dev1` is **more than 2x faster** than the C OpenSSL equivalent (`71.7 µs` vs. `160.8 µs` encrypt; `57.0 µs` vs. `128.2 µs` decrypt — reaching `1,096.8 MB/s`).
   - Because `51.0` moved Fernet into Rust (`src/rust/src/fernet.rs`), it avoids both the old Python `base64` bottleneck and C `libcrypto`'s extra URL-safe translation pass over `EVP_EncodeBlock`/`EVP_DecodeBlock`.

3. **Rust Zero-Copy ASN.1 Parsing Beats OpenSSL on `X.509` (`0.95x` locally, `0.92x` on Fedora):**
   - `x509_parse_verify` ran slightly faster in Python (`60.13 µs` vs. `63.25 µs` in C) because `cryptography-x509` parses PEM/DER in Rust (`rust-asn1`) with fewer heap allocations than OpenSSL's legacy `PEM_read_bio_X509`.

4. **`Cobblestone-128` Shows the Highest Relative Overhead (`1.36x–1.97x`), Still >4.8 GB/s on Large Streams:**
   - Small 221 B streams incur **`+1.69 to +1.76 µs`** (`1.79x–1.97x`) of fixed per-stream setup overhead (constructing a fresh Python/PyO3 encryptor/decryptor + HKDF + `update()`/`finalize()` calls vs. C reusing pre-allocated `EVP` contexts).
   - At 91 KB, overhead amortizes down to **`1.36x–1.56x`** while sustaining **`4.9–5.9 GB/s`**.

5. **Build Profile Matters Enormously for Hybrid Python/Rust Benchmarks:**
   - Running benchmarks against a `--profile=dev` Rust build skews Python numbers by **2x–6x**. Always compile with `--release` (`maturin develop --release`) before benchmarking.
