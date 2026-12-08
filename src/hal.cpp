#include "ntk/hal.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

#if defined(_MSC_VER)
#include <intrin.h>
#endif

namespace ntk::hal {

std::uint64_t now_ns() noexcept {
  using namespace std::chrono;
  return static_cast<std::uint64_t>(duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count());
}

std::uint32_t cpu_count() noexcept {
  auto n = std::thread::hardware_concurrency();
  return n ? n : 1;
}

const char* platform_name() noexcept {
#if defined(_WIN32)
  return "windows";
#elif defined(__APPLE__)
  return "macos";
#elif defined(__linux__)
  return "linux";
#else
  return "unknown";
#endif
}

void debug_print(std::string_view s) noexcept {
  std::fwrite(s.data(), 1, s.size(), stderr);
  std::fflush(stderr);
}

void cpu_relax() noexcept {
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
  _mm_pause();
#elif defined(__x86_64__) || defined(__i386__)
  __builtin_ia32_pause();
#elif defined(__aarch64__)
  asm volatile("yield" ::: "memory");
#else
  std::this_thread::yield();
#endif
}

void secure_zero(void* p, std::size_t n) noexcept {
  volatile unsigned char* v = static_cast<volatile unsigned char*>(p);
  while (n--) *v++ = 0;
}

void halt() noexcept { std::abort(); }

}  // namespace ntk::hal
