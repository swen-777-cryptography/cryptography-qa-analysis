"""Benchmark runner comparing `pyca/cryptography` against C `libcrypto`.

Compiles `c_tasks.c` + `c_bench.c` into a shared library (`libcrypto_bench.so`),
calls the C timing functions directly via `ctypes` (all timing loops still run
entirely inside C using `clock_gettime(CLOCK_MONOTONIC)`), runs the matching
Python tasks from `python_tasks.py`, and writes `results.md` + `results_summary.csv`.
"""

from __future__ import annotations

import csv
import ctypes
import gc
import platform
import statistics
import subprocess
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Callable

import cryptography
from cryptography.hazmat.backends import openssl as openssl_backend

from python_tasks import (
    PkiFixture,
    aes128gcm_task,
    cobblestone_task,
    create_pki_fixture,
    ecdsa_p256_task,
    fernet_task,
    x509_parse_verify_task,
)

HERE = Path(__file__).resolve().parent
C_FILES = [HERE / "c_tasks.c", HERE / "c_bench.c", HERE / "c_tasks.h"]
C_SHARED_LIB = HERE / "libcrypto_bench.so"


@dataclass(frozen=True)
class BenchmarkCase:
    """Definition of one Python-vs-C benchmark comparison."""

    name: str
    payload_bytes: int | None
    warmup: int
    iters: int
    build_python_task: Callable[[PkiFixture], Callable[[], object]]
    run_c_task: Callable[[ctypes.CDLL, PkiFixture, int, int], list[int]]


@dataclass(frozen=True)
class Stats:
    """Summary latency statistics in microseconds."""

    min_us: float
    median_us: float
    mean_us: float
    stdev_us: float
    p95_us: float
    p99_us: float


def load_c_library() -> ctypes.CDLL:
    """Compile `libcrypto_bench.so` if missing/stale and configure ctypes signatures."""
    latest_src_mtime = max(path.stat().st_mtime for path in C_FILES)
    if not C_SHARED_LIB.exists() or C_SHARED_LIB.stat().st_mtime < latest_src_mtime:
        subprocess.run(
            [
                "gcc",
                "-O2",
                "-shared",
                "-fPIC",
                "-Wall",
                "-Wextra",
                "-Werror",
                str(HERE / "c_tasks.c"),
                str(HERE / "c_bench.c"),
                "-lcrypto",
                "-o",
                str(C_SHARED_LIB),
            ],
            check=True,
        )

    lib = ctypes.CDLL(str(C_SHARED_LIB))
    u64_ptr = ctypes.POINTER(ctypes.c_uint64)
    u8_ptr = ctypes.POINTER(ctypes.c_uint8)

    for fn_name in ("bench_fernet", "bench_cobblestone", "bench_aes128gcm"):
        fn = getattr(lib, fn_name)
        fn.argtypes = [ctypes.c_int, ctypes.c_size_t, ctypes.c_int, ctypes.c_int, u64_ptr]
        fn.restype = ctypes.c_int

    lib.bench_x509_parse_verify.argtypes = [
        u8_ptr,
        ctypes.c_size_t,
        u8_ptr,
        ctypes.c_size_t,
        ctypes.c_int,
        ctypes.c_int,
        u64_ptr,
    ]
    lib.bench_x509_parse_verify.restype = ctypes.c_int

    lib.bench_ecdsa_p256.argtypes = [
        ctypes.c_int,
        u8_ptr,
        ctypes.c_size_t,
        ctypes.c_int,
        ctypes.c_int,
        u64_ptr,
    ]
    lib.bench_ecdsa_p256.restype = ctypes.c_int
    return lib


def time_python(task: Callable[[], object], warmup: int, iters: int) -> list[int]:
    """Execute `task` for `warmup + iters` calls and return per-iteration nanoseconds."""
    for _ in range(warmup):
        task()

    samples_ns = [0] * iters
    was_gc_enabled = gc.isenabled()
    gc.disable()
    try:
        perf_ns = time.perf_counter_ns
        for i in range(iters):
            t0 = perf_ns()
            task()
            t1 = perf_ns()
            samples_ns[i] = t1 - t0
    finally:
        if was_gc_enabled:
            gc.enable()
    return samples_ns


def invoke_c_size_bench(
    lib: ctypes.CDLL,
    fn_name: str,
    mode: int,
    payload_size: int,
    warmup: int,
    iters: int,
) -> list[int]:
    """Call a C benchmark function taking `(mode, payload_size, warmup, iters, samples_ns)`."""
    samples_buf = (ctypes.c_uint64 * iters)()
    rc = getattr(lib, fn_name)(mode, payload_size, warmup, iters, samples_buf)
    if rc != 0:
        raise RuntimeError(f"C benchmark {fn_name} failed with status {rc}")
    return list(samples_buf)


def as_u8_buffer(data: bytes) -> tuple[ctypes.Array[ctypes.c_uint8], int]:
    """Create a ctypes uint8 array view over `data` for passing PEM bytes into C."""
    buf = (ctypes.c_uint8 * len(data)).from_buffer_copy(data)
    return buf, len(data)


def invoke_c_x509(lib: ctypes.CDLL, pki: PkiFixture, warmup: int, iters: int) -> list[int]:
    ca_buf, ca_len = as_u8_buffer(pki.ca_pem)
    leaf_buf, leaf_len = as_u8_buffer(pki.leaf_pem)
    samples_buf = (ctypes.c_uint64 * iters)()
    rc = lib.bench_x509_parse_verify(ca_buf, ca_len, leaf_buf, leaf_len, warmup, iters, samples_buf)
    if rc != 0:
        raise RuntimeError(f"C benchmark bench_x509_parse_verify failed with status {rc}")
    return list(samples_buf)


def invoke_c_ecdsa(lib: ctypes.CDLL, sign_mode: int, pki: PkiFixture, warmup: int, iters: int) -> list[int]:
    key_buf, key_len = as_u8_buffer(pki.key_pem)
    samples_buf = (ctypes.c_uint64 * iters)()
    rc = lib.bench_ecdsa_p256(sign_mode, key_buf, key_len, warmup, iters, samples_buf)
    if rc != 0:
        raise RuntimeError(f"C benchmark bench_ecdsa_p256 failed with status {rc}")
    return list(samples_buf)


def summarize_ns(samples_ns: list[int]) -> Stats:
    """Compute latency summary statistics (in microseconds) from nanosecond samples."""
    sorted_us = sorted(s / 1000.0 for s in samples_ns)
    n = len(sorted_us)
    return Stats(
        min_us=sorted_us[0],
        median_us=statistics.median(sorted_us),
        mean_us=statistics.fmean(sorted_us),
        stdev_us=statistics.stdev(sorted_us) if n > 1 else 0.0,
        p95_us=sorted_us[min(n - 1, int(0.95 * (n - 1)))],
        p99_us=sorted_us[min(n - 1, int(0.99 * (n - 1)))],
    )


def throughput_mb_s(payload_bytes: int | None, median_us: float) -> str:
    """Convert payload size and median latency into MiB/s throughput."""
    if payload_bytes is None or median_us <= 0:
        return "-"
    mb_s = (payload_bytes / (1024 * 1024)) / (median_us / 1_000_000)
    return f"{mb_s:.1f}"


def build_benchmark_cases() -> list[BenchmarkCase]:
    """Return the full ordered suite of benchmark cases."""
    return [
        BenchmarkCase(
            "fernet_encrypt_256B", 256, 200, 5000,
            lambda _pki: fernet_task(True, 256),
            lambda lib, _pki, w, n: invoke_c_size_bench(lib, "bench_fernet", 1, 256, w, n),
        ),
        BenchmarkCase(
            "fernet_decrypt_256B", 256, 200, 5000,
            lambda _pki: fernet_task(False, 256),
            lambda lib, _pki, w, n: invoke_c_size_bench(lib, "bench_fernet", 0, 256, w, n),
        ),
        BenchmarkCase(
            "fernet_encrypt_64KiB", 65536, 100, 2000,
            lambda _pki: fernet_task(True, 65536),
            lambda lib, _pki, w, n: invoke_c_size_bench(lib, "bench_fernet", 1, 65536, w, n),
        ),
        BenchmarkCase(
            "fernet_decrypt_64KiB", 65536, 100, 2000,
            lambda _pki: fernet_task(False, 65536),
            lambda lib, _pki, w, n: invoke_c_size_bench(lib, "bench_fernet", 0, 65536, w, n),
        ),
        BenchmarkCase(
            "cobblestone_encrypt_221B", 221, 200, 3000,
            lambda _pki: cobblestone_task(True, 221),
            lambda lib, _pki, w, n: invoke_c_size_bench(lib, "bench_cobblestone", 1, 221, w, n),
        ),
        BenchmarkCase(
            "cobblestone_decrypt_221B", 221, 200, 3000,
            lambda _pki: cobblestone_task(False, 221),
            lambda lib, _pki, w, n: invoke_c_size_bench(lib, "bench_cobblestone", 0, 221, w, n),
        ),
        BenchmarkCase(
            "cobblestone_encrypt_91KB", 91346, 50, 1000,
            lambda _pki: cobblestone_task(True, 91346),
            lambda lib, _pki, w, n: invoke_c_size_bench(lib, "bench_cobblestone", 1, 91346, w, n),
        ),
        BenchmarkCase(
            "cobblestone_decrypt_91KB", 91346, 50, 1000,
            lambda _pki: cobblestone_task(False, 91346),
            lambda lib, _pki, w, n: invoke_c_size_bench(lib, "bench_cobblestone", 0, 91346, w, n),
        ),
        BenchmarkCase(
            "aes128gcm_encrypt_256B", 256, 200, 5000,
            lambda _pki: aes128gcm_task(True, 256),
            lambda lib, _pki, w, n: invoke_c_size_bench(lib, "bench_aes128gcm", 1, 256, w, n),
        ),
        BenchmarkCase(
            "aes128gcm_decrypt_256B", 256, 200, 5000,
            lambda _pki: aes128gcm_task(False, 256),
            lambda lib, _pki, w, n: invoke_c_size_bench(lib, "bench_aes128gcm", 0, 256, w, n),
        ),
        BenchmarkCase(
            "aes128gcm_encrypt_64KiB", 65536, 100, 2000,
            lambda _pki: aes128gcm_task(True, 65536),
            lambda lib, _pki, w, n: invoke_c_size_bench(lib, "bench_aes128gcm", 1, 65536, w, n),
        ),
        BenchmarkCase(
            "aes128gcm_decrypt_64KiB", 65536, 100, 2000,
            lambda _pki: aes128gcm_task(False, 65536),
            lambda lib, _pki, w, n: invoke_c_size_bench(lib, "bench_aes128gcm", 0, 65536, w, n),
        ),
        BenchmarkCase(
            "x509_parse_verify", None, 100, 2000,
            x509_parse_verify_task,
            invoke_c_x509,
        ),
        BenchmarkCase(
            "ecdsa_p256_sign", None, 100, 2000,
            lambda pki: ecdsa_p256_task(True, pki),
            lambda lib, pki, w, n: invoke_c_ecdsa(lib, 1, pki, w, n),
        ),
        BenchmarkCase(
            "ecdsa_p256_verify", None, 100, 2000,
            lambda pki: ecdsa_p256_task(False, pki),
            lambda lib, pki, w, n: invoke_c_ecdsa(lib, 0, pki, w, n),
        ),
    ]


def write_reports(rows: list[dict[str, str]]) -> None:
    """Write `results_summary.csv` and `results.md` from collected benchmark rows."""
    csv_path = HERE / "results_summary.csv"
    with csv_path.open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
        writer.writeheader()
        writer.writerows(rows)

    md_lines = [
        "# Performance Test Results: `pyca/cryptography` vs. Bare C `libcrypto`",
        "",
        "## Environment",
        "",
        f"- **Python:** {platform.python_version()}",
        f"- **cryptography:** {cryptography.__version__}",
        f"- **OpenSSL (shared by Python & C):** {openssl_backend.backend.openssl_version_text()}",
        f"- **Platform:** {platform.system()} {platform.release()} ({platform.machine()})",
        "",
        "## Summary Table (median latency in microseconds, higher MB/s is faster)",
        "",
        "| Benchmark | Iters | Py Median (µs) | Py p95 (µs) | Py MB/s | C Median (µs) | C p95 (µs) | C MB/s | Delta (µs) | Py / C Ratio |",
        "|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|",
    ]
    for row in rows:
        md_lines.append(
            f"| `{row['benchmark']}` | {row['iters']} | {row['py_median_us']} | {row['py_p95_us']} | {row['py_mb_s']} | "
            f"{row['c_median_us']} | {row['c_p95_us']} | {row['c_mb_s']} | {row['overhead_us']} | {row['ratio_py_over_c']} |"
        )
    md_lines.append("")
    (HERE / "results.md").write_text("\n".join(md_lines))


def main() -> None:
    c_lib = load_c_library()
    pki = create_pki_fixture()
    rows: list[dict[str, str]] = []

    for case in build_benchmark_cases():
        py_task = case.build_python_task(pki)
        py_stats = summarize_ns(time_python(py_task, case.warmup, case.iters))
        c_stats = summarize_ns(case.run_c_task(c_lib, pki, case.warmup, case.iters))

        ratio = py_stats.median_us / c_stats.median_us if c_stats.median_us > 0 else float("inf")
        delta_us = py_stats.median_us - c_stats.median_us
        rows.append(
            {
                "benchmark": case.name,
                "iters": str(case.iters),
                "payload_bytes": str(case.payload_bytes or "-"),
                "py_median_us": f"{py_stats.median_us:.3f}",
                "py_mean_us": f"{py_stats.mean_us:.3f}",
                "py_p95_us": f"{py_stats.p95_us:.3f}",
                "py_p99_us": f"{py_stats.p99_us:.3f}",
                "py_mb_s": throughput_mb_s(case.payload_bytes, py_stats.median_us),
                "c_median_us": f"{c_stats.median_us:.3f}",
                "c_mean_us": f"{c_stats.mean_us:.3f}",
                "c_p95_us": f"{c_stats.p95_us:.3f}",
                "c_p99_us": f"{c_stats.p99_us:.3f}",
                "c_mb_s": throughput_mb_s(case.payload_bytes, c_stats.median_us),
                "overhead_us": f"{delta_us:+.3f}",
                "ratio_py_over_c": f"{ratio:.2f}x",
            }
        )
        print(
            f"{case.name:26s} | py={py_stats.median_us:8.3f} us | "
            f"c={c_stats.median_us:8.3f} us | delta={delta_us:+8.3f} us ({ratio:.2f}x)"
        )

    write_reports(rows)


if __name__ == "__main__":
    main()
