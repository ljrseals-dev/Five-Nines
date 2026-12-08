#pragma once
// Object manager: reference-counted typed objects, a case-insensitive name space, and per-process
// handle tables whose handles carry a generation so stale handles are rejected.
#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <new>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ntk/pool.hpp"
#include "ntk/se.hpp"
#include "ntk/status.hpp"

namespace ntk {

struct ObjectType {
  const char* name;
  std::uint32_t pool_tag;
  void (*destroy)(void* body);
};

template <class T> void ob_destroy_impl(void* p) { static_cast<T*>(p)->~T(); }
template <class T> constexpr ObjectType object_type(const char* name, std::uint32_t tag) {
  return ObjectType{name, tag, &ob_destroy_impl<T>};
}

struct ObjectHeader {
  std::uint32_t magic = 0;
  std::atomic<std::int64_t> refs{0};
  std::atomic<std::int64_t> handles{0};
  const ObjectType* type = nullptr;
  std::string name;
  SecurityDescriptor sd;
};

constexpr std::size_t kObBodyOffset = (sizeof(ObjectHeader) + 15) & ~std::size_t{15};

ObjectHeader* ob_header(void* body) noexcept;
const ObjectType* ob_type(void* body) noexcept;
void ob_ref(void* body);
void ob_deref(void* body);  // destroys the object when the last reference goes away

// Allocates header+body (zeroed body, refcount 1 owned by the caller).
Result<void*> ob_allocate(const ObjectType& type, std::size_t body_size, SecurityDescriptor sd);

template <class T, class... A>
Result<T*> ob_new(const ObjectType& type, SecurityDescriptor sd, A&&... a) {
  auto r = ob_allocate(type, sizeof(T), std::move(sd));
  if (!r) return fail(r.error());
  return new (*r) T(std::forward<A>(a)...);
}

class ObNamespace {
 public:
  ObNamespace() = default;
  ~ObNamespace();
  ObNamespace(const ObNamespace&) = delete;
  ObNamespace& operator=(const ObNamespace&) = delete;
  Status insert(std::string_view name, void* body);  // takes its own reference
  Status remove(std::string_view name);              // drops that reference
  void* lookup(std::string_view name);               // returns +1 reference, or nullptr
  std::size_t size() const;
 private:
  mutable std::mutex m_;
  std::map<std::string, void*> map_;
};

using Handle = std::uint64_t;

class HandleTable {
 public:
  HandleTable() = default;
  ~HandleTable();
  HandleTable(const HandleTable&) = delete;
  HandleTable& operator=(const HandleTable&) = delete;
  Result<Handle> create(void* body, AccessMask granted);                      // takes its own reference
  Result<void*> reference(Handle h, AccessMask required, const ObjectType* expect = nullptr);  // +1 ref
  Status close(Handle h);
  std::size_t count() const;
 private:
  struct Entry { void* obj = nullptr; AccessMask granted = 0; std::uint32_t gen = 1; };
  mutable std::mutex m_;
  std::vector<Entry> entries_;
  std::vector<std::uint32_t> free_;
  std::size_t live_ = 0;
};

// Name lookup + access check + handle creation in one step (the NtOpen* path).
Result<Handle> ob_open_by_name(ObNamespace& ns, HandleTable& table, const Token& who, std::string_view name,
                               AccessMask desired, const ObjectType* expect = nullptr);

template <class T>
Result<T*> ob_reference_by_handle(HandleTable& t, Handle h, AccessMask required, const ObjectType& type) {
  auto r = t.reference(h, required, &type);
  if (!r) return fail(r.error());
  return static_cast<T*>(*r);
}

}  // namespace ntk
