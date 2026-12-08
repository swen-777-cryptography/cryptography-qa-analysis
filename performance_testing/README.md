# Performance Testing (`pyca/cryptography` vs. OpenSSL `libcrypto`)

This suite measures the Python wrapper overhead of `pyca/cryptography` compared against minimal in-process C equivalents calling OpenSSL `libcrypto` directly.

## Structure

- [python_tasks.py](python_tasks.py) — Python `cryptography` task builders (Fernet, Cobblestone-128, AES-128-GCM, X.509 parse+verify, ECDSA P-256 sign/verify).
- [c_tasks.h](c_tasks.h) / [c_tasks.c](c_tasks.c) — Equivalent C `libcrypto` cryptographic implementations with documented parameters and OpenSSL context types.
- [c_bench.c](c_bench.c) — C timing wrappers (`clock_gettime(CLOCK_MONOTONIC)`) compiled with `c_tasks.c` into `libcrypto_bench.so`.
- [run_benchmarks.py](run_benchmarks.py) — Runner that builds `libcrypto_bench.so`, invokes the C timing loops directly via `ctypes` so FFI time isn't counted, times Python tasks via `time.perf_counter_ns()`, and generates `results.md` + `results_summary.csv`.

## Methodology

- **Matched OpenSSL backend:** Run with the repo `.venv` (`cryptography 51.0.0-dev1` linked against `OpenSSL 3.5.9`) so Python and C `libcrypto` execute against the exact same OpenSSL library.
- **In-process C timing:** `run_benchmarks.py` calls each C benchmark function once over `ctypes`, passing an output `uint64_t[]` buffer; the entire warmup + `iters` timing loop executes natively inside C.
- **Timing hygiene:** Both harnesses discard warm-up runs and record per-iteration monotonic nanoseconds (`time.perf_counter_ns()` with GC paused in Python; `clock_gettime(CLOCK_MONOTONIC)` in C).

## Running

```bash
.venv/bin/python performance_testing/run_benchmarks.py
```

Outputs:
- `performance_testing/results.md`
- `performance_testing/results_summary.csv`

## Disclaimer
AI was used to assist in the creation of this benchmarking suite. Due to the complexities of cryptography, as well as the OpenSSL headers, we decided that creating this benchmarking tool as opposed to just running normal python perf timers on functions was more practical.
