# ntk: NT-style hosted microkernel for Agentic-OS (C++23)

Layered like NT: HAL, executive (Ke / Ob / Se / Io / Pool), drivers. Runs as a user-mode library, so it is portable and testable. It is not a bare-metal kernel.

| Layer | Files | What it gives you |
|---|---|---|
| Status | `status.hpp` | NTSTATUS-style codes, `Result<T>` (`std::expected`) |
| SIMD | `simd.cpp`, `simd_arm64_crc.cpp` | CRC-32C, memeq: AVX-512BW / AVX2 / SSE4.2 / NEON / ARMv8 CRC, runtime dispatch, scalar reference |
| HAL | `hal.cpp` | clock, CPU count, console, halt (thin on purpose) |
| Trace | `trace.cpp` | lock-free flight recorder with per-record CRC, telemetry counters, bugcheck |
| Pool | `pool.cpp` | tagged allocator, canaries, quarantine + poison, leak stats |
| SDS adapter | `sds_string.hpp`, vendored SDS 0.2 | optional bounded strings backed by the tagged pool; existing `std::string` APIs remain unchanged |
| Irql | `irql.cpp` | execution levels; blocking at DISPATCH bugchecks |
| Se | `se.cpp` | tokens, ACL checks, fail-closed elevation gate |
| Ob | `ob.cpp` | refcounted objects, name space, generation-tagged handles |
| Ke | `ke.cpp` | priority scheduler (coroutine threads), events, mutexes, timers, deadlock + runaway-thread detection |
| Io | `io.cpp`, `drivers.cpp` | IRPs, device stacks, completion routines; Null, RAM disk, Log, integrity filter |

## Compiler toolchains

The project uses C++23. GCC and Clang are both supported build paths. The Linux Clang CI job pairs Clang 18 with libc++ 18 so that the standard-library implementation provides the required C++23 `std::expected` API. macOS CI uses Apple Clang and its platform standard library.

```sh
# GCC (default on Linux)
make compiler-info
make test test-asan test-tsan

# Clang on Ubuntu (after installing clang-18, libc++-18-dev, libc++abi-18-dev)
make CXX='clang++-18 -stdlib=libc++' compiler-info
make CXX='clang++-18 -stdlib=libc++' test test-asan

# macOS uses Apple Clang
make CXX=clang++ test test-asan demo
```

On Windows, CI uses Clang only when the detected `clang++` is version 22 or newer, matching the MSVC STL compatibility floor identified in the prior runner failure. Older or missing Clang selects the direct MSVC build path instead of attempting a known-incompatible Clang/STL combination. The Makefile is POSIX-oriented; MSVC is invoked directly in CI.

## Build and test

The vendored SDS C component is compiled separately with `CC` as C11 and linked into the NTK test/demo binaries. No network fetch is performed during builds. The optional `ntk::SdsString` facade uses pool tag `SDS1`; its current SDS 0.2 maximum length is 255 bytes. Use `std::string` for existing APIs and larger/general-purpose text.

    make test            # plain
    make test-asan       # AddressSanitizer + UBSan
    make test-tsan       # ThreadSanitizer (flight-recorder concurrency)
    make test-arm-shim   # AArch64 code path on an x86 host, via stand-in intrinsics
    make cross-arm64     # needs g++-aarch64-linux-gnu + qemu-user; builds and runs the suite as aarch64
    make demo

## Verification status

| Target | Status |
|---|---|
| Linux x86-64, GCC 13 | 161 checks pass: plain, ASan+UBSan, TSan (previously recorded run) |
| AArch64 logic (shim) | Previously recorded as passing |
| AArch64 real hardware / qemu-user | CI job present; latest result must be checked per commit |
| Clang on Linux | CI job added; not yet verified for this change |
| macOS (Intel + Apple Silicon) | CI jobs present; latest result must be checked per commit |
| Windows | CI selects Clang 22+ or MSVC fallback; latest result must be checked per commit |

## Known limits

Cooperative scheduling (no preemption), no priority inheritance, no paging/interrupts/ports (hosted), IRQL is advisory per host thread, the elevation approver you register is the real trust boundary.
