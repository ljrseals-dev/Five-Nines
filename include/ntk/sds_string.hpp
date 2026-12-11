#pragma once

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <string_view>
#include <utility>

#include "ntk/irql.hpp"
#include "ntk/pool.hpp"
#include "sds.h"

namespace ntk {

// Optional RAII facade over the vendored SDS 0.2 C library.
// SDS allocations are backed by the NTK tagged pool; std::string remains the
// normal owning string type for existing Five-Nines interfaces.
class SdsString {
 public:
  static constexpr std::size_t max_size = 255;

  SdsString() : value_(make(nullptr, 0)) {}
  explicit SdsString(std::string_view initial)
      : value_(make(initial.data(), initial.size())) {}

  ~SdsString() { sdsfree(value_); }

  SdsString(const SdsString&) = delete;
  SdsString& operator=(const SdsString&) = delete;

  SdsString(SdsString&& other) noexcept
      : value_(std::exchange(other.value_, nullptr)) {}

  SdsString& operator=(SdsString&& other) noexcept {
    if (this != &other) {
      sdsfree(value_);
      value_ = std::exchange(other.value_, nullptr);
    }
    return *this;
  }

  bool valid() const noexcept { return value_ != nullptr; }
  bool empty() const noexcept { return size() == 0; }
  std::size_t size() const noexcept { return sdslen(value_); }
  const char* c_str() const noexcept { return value_ != nullptr ? value_ : ""; }
  const char* data() const noexcept { return c_str(); }
  std::string_view view() const noexcept { return {c_str(), size()}; }

  // Failure is non-destructive: this object retains its original value.
  bool append(std::string_view suffix) {
    irql_assert_le(Irql::Dispatch, "SdsString::append");
    if (value_ == nullptr) return false;
    sds replacement = sdscatlen(value_, suffix.data(), suffix.size());
    if (replacement == nullptr) return false;
    value_ = replacement;
    return true;
  }

 private:
  struct alignas(std::max_align_t) PoolPrefix {
    std::size_t allocation_size;
  };
  static_assert(sizeof(PoolPrefix) % alignof(std::max_align_t) == 0);

  static constexpr std::uint32_t kSdsPoolTag = pool_tag("SDS1");

  static void* pool_malloc(void*, std::size_t bytes) noexcept {
    if (bytes > static_cast<std::size_t>(-1) - sizeof(PoolPrefix)) return nullptr;
    try {
      auto* prefix = static_cast<PoolPrefix*>(
          pool_alloc(sizeof(PoolPrefix) + bytes, kSdsPoolTag, false));
      if (prefix == nullptr) return nullptr;
      prefix->allocation_size = bytes;
      return prefix + 1;
    } catch (...) {
      return nullptr;
    }
  }

  static void* pool_realloc(void*, void* pointer, std::size_t bytes) noexcept {
    if (pointer == nullptr) return pool_malloc(nullptr, bytes);
    auto* old_prefix = static_cast<PoolPrefix*>(pointer) - 1;
    void* replacement = pool_malloc(nullptr, bytes);
    if (replacement == nullptr) return nullptr;
    std::memcpy(replacement, pointer,
                std::min(old_prefix->allocation_size, bytes));
    pool_free(old_prefix, kSdsPoolTag);
    return replacement;
  }

  static void pool_release(void*, void* pointer) noexcept {
    if (pointer != nullptr)
      pool_free(static_cast<PoolPrefix*>(pointer) - 1, kSdsPoolTag);
  }

  static const sds_allocator& allocator() noexcept {
    static const sds_allocator instance{
        pool_malloc, pool_realloc, pool_release, nullptr};
    return instance;
  }

  static sds make(const void* initial, std::size_t length) {
    irql_assert_le(Irql::Dispatch, "SdsString construction");
    return sdsnewlen_with_allocator(initial, length, &allocator());
  }

  sds value_ = nullptr;
};

}  // namespace ntk
