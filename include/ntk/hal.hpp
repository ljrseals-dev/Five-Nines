#pragma once
// Hardware abstraction layer for the HOSTED kernel (user-mode on Linux / macOS / Windows).
// It deliberately stays thin: clock, CPU count, console, halt. Bare-metal services
// (interrupts, paging, port I/O) are out of scope for this layer.
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace ntk::hal {
std::uint64_t now_ns() noexcept;   // monotonic
std::uint32_t cpu_count() noexcept;
const char* platform_name() noexcept;  // "linux" | "macos" | "windows" | "unknown"
void debug_print(std::string_view s) noexcept;
void cpu_relax() noexcept;
void secure_zero(void* p, std::size_t n) noexcept;
[[noreturn]] void halt() noexcept;
}  // namespace ntk::hal
