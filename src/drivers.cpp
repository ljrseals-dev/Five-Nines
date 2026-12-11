#include <algorithm>
#include <cstring>
#include <unordered_map>

#include "ntk/io.hpp"
#include "ntk/simd.hpp"

namespace ntk {
namespace {

bool in_range(std::uint64_t off, std::uint64_t len, std::uint64_t size) { return off <= size && len <= size - off; }

SecurityDescriptor open_to_everyone() {
  SecurityDescriptor sd;
  sd.owner = kSidSystem;
  sd.dacl = {{true, kSidEveryone, access::Read | access::Write | access::Synchronize}};
  return sd;
}

// ---------- \Device\Null ----------
Status null_ok(DeviceObject*, Irp* irp) { io_complete_request(irp, Status::Success, 0); return Status::Success; }
Status null_write(DeviceObject*, Irp* irp) { io_complete_request(irp, Status::Success, irp->length); return Status::Success; }

// ---------- RAM disk ----------
struct RamExt : DeviceExt { std::vector<std::uint8_t> data; };
RamExt& ram(DeviceObject* d) { return static_cast<RamExt&>(*d->ext); }

Status ram_rw(DeviceObject* d, Irp* irp) {
  auto& r = ram(d);
  if (irp->length && !irp->buffer) { io_complete_request(irp, Status::InvalidParameter, 0); return Status::InvalidParameter; }
  if (!in_range(irp->offset, irp->length, r.data.size())) {
    io_complete_request(irp, Status::InvalidParameter, 0);
    return Status::InvalidParameter;
  }
  if (irp->major == Major::Read) {
    if (!(irp->granted & access::Read)) { io_complete_request(irp, Status::AccessDenied, 0); return Status::AccessDenied; }
    if (irp->length) std::memcpy(irp->buffer, r.data.data() + irp->offset, irp->length);
  } else {
    if (!(irp->granted & access::Write)) { io_complete_request(irp, Status::AccessDenied, 0); return Status::AccessDenied; }
    if (irp->length) std::memcpy(r.data.data() + irp->offset, irp->buffer, irp->length);
  }
  counter("driver.ram.bytes").add(irp->length);
  io_complete_request(irp, Status::Success, irp->length);
  return Status::Success;
}

Status ram_ioctl(DeviceObject* d, Irp* irp) {
  auto& r = ram(d);
  Status s = Status::Success;
  std::size_t info = 0;
  switch (irp->ioctl) {
    case IOCTL_RAM_GET_SIZE: {
      if (irp->length < sizeof(std::uint64_t)) { s = Status::BufferTooSmall; break; }
      const std::uint64_t n = r.data.size();
      std::memcpy(irp->buffer, &n, sizeof n);
      info = sizeof n;
      break;
    }
    case IOCTL_RAM_CRC32C: {
      if (irp->length < sizeof(RamCrcRequest)) { s = Status::BufferTooSmall; break; }
      RamCrcRequest q;
      std::memcpy(&q, irp->buffer, sizeof q);
      if (!in_range(q.offset, q.length, r.data.size())) { s = Status::InvalidParameter; break; }
      q.crc = simd::crc32c(r.data.data() + q.offset, q.length);
      std::memcpy(irp->buffer, &q, sizeof q);
      info = sizeof q;
      break;
    }
    case IOCTL_RAM_WIPE:
      if (!(irp->granted & access::Write)) { s = Status::AccessDenied; break; }
      std::fill(r.data.begin(), r.data.end(), std::uint8_t{0});
      break;
    default: s = Status::InvalidDeviceRequest;
  }
  io_complete_request(irp, s, info);
  return s;
}

// ---------- \Device\Log : write text into the flight recorder, read the recent records back ----------
Status log_write(DeviceObject*, Irp* irp) {
  if (irp->length && !irp->buffer) { io_complete_request(irp, Status::InvalidParameter, 0); return Status::InvalidParameter; }
  log(Provider::User, Level::Info, 0x7001, std::string_view(static_cast<const char*>(irp->buffer), irp->length));
  counter("driver.log.writes").add();
  io_complete_request(irp, Status::Success, irp->length);
  return Status::Success;
}
Status log_read(DeviceObject*, Irp* irp) {
  if (irp->length && !irp->buffer) { io_complete_request(irp, Status::InvalidParameter, 0); return Status::InvalidParameter; }
  auto snap = trace().snapshot();
  std::string text;
  const std::size_t from = snap.records.size() > 32 ? snap.records.size() - 32 : 0;
  for (std::size_t i = from; i < snap.records.size(); ++i) text += format_record(snap.records[i]) + "\n";
  const std::size_t n = std::min(text.size(), irp->length);
  if (n) std::memcpy(irp->buffer, text.data(), n);
  io_complete_request(irp, Status::Success, n);
  return Status::Success;
}

// ---------- integrity filter: per-sector CRC-32C kept on write, verified on read ----------
struct IntegrityExt : DeviceExt { std::unordered_map<std::uint64_t, std::uint32_t> crc; };

Status integrity_read_done(DeviceObject* self, Irp* irp, void*) {
  if (!nt_success(irp->status)) return Status::Success;
  auto& ext = static_cast<IntegrityExt&>(*self->ext);
  const auto* buf = static_cast<const std::uint8_t*>(irp->buffer);
  for (std::size_t off = 0; off + kSectorSize <= irp->information; off += kSectorSize) {
    auto it = ext.crc.find((irp->offset + off) / kSectorSize);
    if (it == ext.crc.end()) continue;  // never written through the filter: nothing to verify
    if (simd::crc32c(buf + off, kSectorSize) != it->second) {
      irp->status = Status::DataError;  // surface corruption instead of returning bad data as good
      counter("io.integrity.errors").add();
      log(Provider::Driver, Level::Error, 0x7101, "integrity: sector crc mismatch");
      return Status::Success;
    }
  }
  return Status::Success;
}

Status integrity_write_done(DeviceObject* self, Irp* irp, void*) {
  if (!nt_success(irp->status)) return Status::Success;
  auto& ext = static_cast<IntegrityExt&>(*self->ext);
  const auto* buf = static_cast<const std::uint8_t*>(irp->buffer);
  for (std::size_t off = 0; off + kSectorSize <= irp->length; off += kSectorSize)
    ext.crc[(irp->offset + off) / kSectorSize] = simd::crc32c(buf + off, kSectorSize);
  return Status::Success;
}

Status integrity_dispatch(DeviceObject* self, Irp* irp) {
  if (irp->major == Major::Read || irp->major == Major::Write) {
    if (irp->offset % kSectorSize || irp->length % kSectorSize || irp->length == 0 || !irp->buffer) {
      io_complete_request(irp, Status::InvalidParameter, 0);
      return Status::InvalidParameter;
    }
    io_set_completion(irp, irp->major == Major::Read ? integrity_read_done : integrity_write_done, nullptr);
  }
  return io_forward(self, irp);
}

}  // namespace

Result<DeviceObject*> load_null_driver(Kernel& k, const Token& caller) {
  DispatchTable t{};
  t[static_cast<std::size_t>(Major::Create)] = null_ok;
  t[static_cast<std::size_t>(Major::Close)] = null_ok;
  t[static_cast<std::size_t>(Major::Read)] = null_ok;   // EOF
  t[static_cast<std::size_t>(Major::Write)] = null_write;
  auto drv = io_create_driver(k, caller, "\\Driver\\Null", t);
  if (!drv) return fail(drv.error());
  return io_create_device(k, caller, *drv, "\\Device\\Null", open_to_everyone(), std::make_unique<DeviceExt>());
}

Result<DeviceObject*> load_ramdisk_driver(Kernel& k, const Token& caller, std::string_view device_name, std::size_t bytes) {
  if (bytes == 0 || bytes % kSectorSize) return fail(Status::InvalidParameter);
  DispatchTable t{};
  t[static_cast<std::size_t>(Major::Create)] = null_ok;
  t[static_cast<std::size_t>(Major::Close)] = null_ok;
  t[static_cast<std::size_t>(Major::Read)] = ram_rw;
  t[static_cast<std::size_t>(Major::Write)] = ram_rw;
  t[static_cast<std::size_t>(Major::DeviceControl)] = ram_ioctl;
  auto drv = io_create_driver(k, caller, "\\Driver\\RamDisk", t);
  if (!drv) return fail(drv.error());
  auto ext = std::make_unique<RamExt>();
  ext->data.assign(bytes, 0);
  return io_create_device(k, caller, *drv, device_name, open_to_everyone(), std::move(ext));
}

Result<DeviceObject*> load_log_driver(Kernel& k, const Token& caller) {
  DispatchTable t{};
  t[static_cast<std::size_t>(Major::Create)] = null_ok;
  t[static_cast<std::size_t>(Major::Close)] = null_ok;
  t[static_cast<std::size_t>(Major::Read)] = log_read;
  t[static_cast<std::size_t>(Major::Write)] = log_write;
  auto drv = io_create_driver(k, caller, "\\Driver\\Log", t);
  if (!drv) return fail(drv.error());
  return io_create_device(k, caller, *drv, "\\Device\\Log", open_to_everyone(), std::make_unique<DeviceExt>());
}

Result<DeviceObject*> load_integrity_filter(Kernel& k, const Token& caller, DeviceObject* target, std::string_view name) {
  DispatchTable t{};
  for (auto m : {Major::Create, Major::Close, Major::Read, Major::Write, Major::DeviceControl})
    t[static_cast<std::size_t>(m)] = integrity_dispatch;
  auto drv = io_create_driver(k, caller, "\\Driver\\Integrity", t);
  if (!drv) return fail(drv.error());
  auto dev = io_create_device(k, caller, *drv, name, open_to_everyone(), std::make_unique<IntegrityExt>());
  if (!dev) return fail(dev.error());
  if (Status s = io_attach(*dev, target); !nt_success(s)) return fail(s);
  return *dev;
}

std::uint8_t* ramdisk_backing_store(DeviceObject* d) { return ram(d).data.data(); }

}  // namespace ntk
