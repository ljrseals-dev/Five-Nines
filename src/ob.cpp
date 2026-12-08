#include "ntk/ob.hpp"

#include <algorithm>
#include <cctype>

#include "ntk/trace.hpp"

namespace ntk {
namespace {
constexpr std::uint32_t kObMagic = 0x314A424Fu;  // "OBJ1"
constexpr std::size_t kMaxHandles = 65535;

ObjectHeader* checked(void* body) {
  auto* h = ob_header(body);
  if (h->magic != kObMagic) bugcheck(BugCode::ReferenceByPointer, reinterpret_cast<std::uintptr_t>(body), 1 /*bad magic*/);
  return h;
}

// Names are absolute ("\Device\Null"), case-insensitive, no empty components.
bool normalize(std::string_view in, std::string& out) {
  if (in.size() < 2 || in.size() > 255 || in.front() != '\\' || in.back() == '\\') return false;
  out.clear();
  char prev = 0;
  for (char c : in) {
    if (c == '\0' || (c == '\\' && prev == '\\')) return false;
    out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    prev = c;
  }
  return true;
}
}  // namespace

ObjectHeader* ob_header(void* body) noexcept {
  return reinterpret_cast<ObjectHeader*>(static_cast<std::uint8_t*>(body) - kObBodyOffset);
}
const ObjectType* ob_type(void* body) noexcept { return ob_header(body)->type; }

Result<void*> ob_allocate(const ObjectType& type, std::size_t body_size, SecurityDescriptor sd) {
  void* raw = pool_alloc(kObBodyOffset + body_size, type.pool_tag, true);
  if (!raw) return fail(Status::InsufficientResources);
  auto* h = new (raw) ObjectHeader();
  h->magic = kObMagic;
  h->refs.store(1);
  h->type = &type;
  h->sd = std::move(sd);
  counter("ob.objects.created").add();
  return static_cast<std::uint8_t*>(raw) + kObBodyOffset;
}

void ob_ref(void* body) {
  auto* h = checked(body);
  if (h->refs.fetch_add(1, std::memory_order_relaxed) <= 0)
    bugcheck(BugCode::ReferenceByPointer, reinterpret_cast<std::uintptr_t>(body), 2 /*ref of dead object*/);
}

void ob_deref(void* body) {
  auto* h = checked(body);
  const auto prev = h->refs.fetch_sub(1, std::memory_order_acq_rel);
  if (prev <= 0) bugcheck(BugCode::ReferenceByPointer, reinterpret_cast<std::uintptr_t>(body), 3 /*over-dereference*/);
  if (prev == 1) {
    const ObjectType* t = h->type;
    t->destroy(body);
    h->~ObjectHeader();
    pool_free(h, t->pool_tag);
    counter("ob.objects.destroyed").add();
  }
}

// ---- namespace ----
ObNamespace::~ObNamespace() {
  for (auto& [k, v] : map_) ob_deref(v);
}

Status ObNamespace::insert(std::string_view name, void* body) {
  std::string key;
  if (!normalize(name, key)) return Status::InvalidParameter;
  std::lock_guard lk(m_);
  if (map_.count(key)) return Status::ObjectNameCollision;
  ob_ref(body);
  ob_header(body)->name = std::string(name);
  map_.emplace(std::move(key), body);
  return Status::Success;
}

Status ObNamespace::remove(std::string_view name) {
  std::string key;
  if (!normalize(name, key)) return Status::InvalidParameter;
  void* obj = nullptr;
  {
    std::lock_guard lk(m_);
    auto it = map_.find(key);
    if (it == map_.end()) return Status::ObjectNameNotFound;
    obj = it->second;
    map_.erase(it);
  }
  ob_deref(obj);
  return Status::Success;
}

void* ObNamespace::lookup(std::string_view name) {
  std::string key;
  if (!normalize(name, key)) return nullptr;
  std::lock_guard lk(m_);
  auto it = map_.find(key);
  if (it == map_.end()) return nullptr;
  ob_ref(it->second);
  return it->second;
}

std::size_t ObNamespace::size() const {
  std::lock_guard lk(m_);
  return map_.size();
}

// ---- handle table ----
// Handle layout: bits 63..32 = generation, bits 31..2 = (index + 1); low two bits zero like NT handles.
HandleTable::~HandleTable() {
  for (auto& e : entries_)
    if (e.obj) { ob_header(e.obj)->handles.fetch_sub(1); ob_deref(e.obj); }
}

Result<Handle> HandleTable::create(void* body, AccessMask granted) {
  std::lock_guard lk(m_);
  std::uint32_t idx;
  if (!free_.empty()) {
    idx = free_.back();
    free_.pop_back();
  } else {
    if (entries_.size() >= kMaxHandles) return fail(Status::InsufficientResources);
    idx = static_cast<std::uint32_t>(entries_.size());
    entries_.emplace_back();
  }
  Entry& e = entries_[idx];
  ob_ref(body);
  ob_header(body)->handles.fetch_add(1);
  e.obj = body;
  e.granted = granted;
  ++live_;
  return (static_cast<Handle>(e.gen) << 32) | (static_cast<Handle>(idx + 1) << 2);
}

Result<void*> HandleTable::reference(Handle h, AccessMask required, const ObjectType* expect) {
  std::lock_guard lk(m_);
  const std::uint32_t slot = static_cast<std::uint32_t>(h & 0xFFFFFFFFu) >> 2;
  if (slot == 0 || (h & 3) || slot > entries_.size()) return fail(Status::InvalidHandle);
  Entry& e = entries_[slot - 1];
  if (!e.obj || e.gen != static_cast<std::uint32_t>(h >> 32)) return fail(Status::InvalidHandle);
  if ((e.granted & required) != required) {
    counter("ob.handle.access_denied").add();
    return fail(Status::AccessDenied);
  }
  if (expect && ob_type(e.obj) != expect) return fail(Status::ObjectTypeMismatch);
  ob_ref(e.obj);
  return e.obj;
}

Status HandleTable::close(Handle h) {
  void* obj = nullptr;
  {
    std::lock_guard lk(m_);
    const std::uint32_t slot = static_cast<std::uint32_t>(h & 0xFFFFFFFFu) >> 2;
    if (slot == 0 || (h & 3) || slot > entries_.size()) return Status::InvalidHandle;
    Entry& e = entries_[slot - 1];
    if (!e.obj || e.gen != static_cast<std::uint32_t>(h >> 32)) return Status::InvalidHandle;
    obj = e.obj;
    e.obj = nullptr;
    e.granted = 0;
    ++e.gen;  // invalidate every outstanding copy of this handle
    if (e.gen == 0) e.gen = 1;
    free_.push_back(slot - 1);
    --live_;
  }
  ob_header(obj)->handles.fetch_sub(1);
  ob_deref(obj);
  return Status::Success;
}

std::size_t HandleTable::count() const {
  std::lock_guard lk(m_);
  return live_;
}

Result<Handle> ob_open_by_name(ObNamespace& ns, HandleTable& table, const Token& who, std::string_view name,
                               AccessMask desired, const ObjectType* expect) {
  void* obj = ns.lookup(name);
  if (!obj) return fail(Status::ObjectNameNotFound);
  struct Release { void* o; ~Release() { ob_deref(o); } } release{obj};  // drop the lookup reference
  if (expect && ob_type(obj) != expect) return fail(Status::ObjectTypeMismatch);
  auto granted = se_access_check(ob_header(obj)->sd, who, desired);
  if (!granted) return fail(granted.error());
  return table.create(obj, *granted);
}

}  // namespace ntk
