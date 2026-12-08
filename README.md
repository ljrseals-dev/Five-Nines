# ntk: NT-style hosted microkernel for Agentic-OS (C++23)

Clean-room design (no Microsoft source). Layered like NT: HAL, executive (Ke / Ob / Se / Io / Pool),
drivers. Runs as a user-mode library, so it is portable and testable. It is not a bare-metal kernel.

| Layer | Files | What it gives you |
|---|---|---|
| Status | `status.hpp` | NTSTATUS-style codes, `Result<T>` (`std::expected`) |
| SIMD | `simd.cpp`, `simd_arm64_crc.cpp` | CRC-32C, memeq: AVX-512BW / AVX2 / SSE4.2 / NEON / ARMv8 CRC, runtime dispatch, scalar reference |
| HAL | `hal.cpp` | clock, CPU count, console, halt (thin on purpose) |
| Trace | `trace.cpp` | lock-free flight recorder with per-record CRC, telemetry counters, bugcheck |
| Pool | `pool.cpp` | tagged allocator, canaries, quarantine + poison, leak stats |
| Irql | `irql.cpp` | execution levels; blocking at DISPATCH bugchecks |
| Se | `se.cpp` | tokens, ACL checks, fail-closed elevation gate |
| Ob | `ob.cpp` | refcounted objects, name space, generation-tagged handles |
| Ke | `ke.cpp` | priority scheduler (coroutine threads), events, mutexes, timers, deadlock + runaway-thread detection |
| Io | `io.cpp`, `drivers.cpp` | IRPs, device stacks, completion routines; Null, RAM disk, Log, integrity filter |

## Build and test
    make test            # plain
    make test-asan       # AddressSanitizer + UBSan (also proves no pool/object leaks)
    make test-tsan       # ThreadSanitizer (flight-recorder concurrency)
    make test-arm-shim   # AArch64 code path on an x86 host, via stand-in intrinsics
    make cross-arm64     # needs g++-aarch64-linux-gnu + qemu-user; builds and runs the suite as aarch64
    make demo

On macOS: `make CXX=clang++ test` (Apple Clang).  
On Windows: Git Bash + Clang (`make CXX=clang++ test`) or the MSVC path shown in `.github/workflows/ci.yml`.

## Verification status (be precise about what has been run)
| Target | Status |
|---|---|
| Linux x86-64, GCC 13 | 161 checks pass: plain, ASan+UBSan, TSan |
| AArch64 logic (shim) | passes; the test was shown to fail when the NEON tail logic is broken |
| AArch64 real hardware / qemu-user | CI job present (`make cross-arm64`); requires the cross toolchain |
| macOS (Intel + Apple Silicon) | CI jobs added (`macos-13`, `macos-14`); HAL/SIMD branches present; treat first CI run as the real verification |
| Windows | CI job added (`windows-latest`, Clang preferred / MSVC fallback); HAL/SIMD branches present; treat first CI run as the real verification |

## Known limits
Cooperative scheduling (no preemption), no priority inheritance, no paging/interrupts/ports (hosted),
IRQL is advisory per host thread, the elevation approver you register is the real trust boundary.
