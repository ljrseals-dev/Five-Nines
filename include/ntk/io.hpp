#pragma once
// I/O manager: IRPs, driver/device objects, layered device stacks, completion routines.
// Convention (as in NT): a dispatch routine either completes the IRP itself and returns, or
// returns Pending and completes later with io_complete_request(). Callers read irp.status.
// Completion routines run at DISPATCH level and therefore may not block.
#include <array>
#include <memory>

#include "ntk/ke.hpp"

namespace ntk {

enum class Major : std::uint8_t { Create, Close, Read, Write, DeviceControl, kCount };

struct Irp;
struct DeviceObject;
using DispatchFn = Status (*)(DeviceObject*, Irp*);
using CompletionFn = Status (*)(DeviceObject*, Irp*, void* ctx);  // may return MoreProcessingRequired
using DispatchTable = std::array<DispatchFn, static_cast<std::size_t>(Major::kCount)>;

struct DeviceExt { virtual ~DeviceExt() = default; };  // driver-private per-device state

struct DriverObject { DispatchTable dispatch{}; };

struct DeviceObject {
  DriverObject* driver = nullptr;
  DeviceObject* lower = nullptr;  // next device down the stack
  DeviceObject* upper = nullptr;  // filter attached on top
  std::unique_ptr<DeviceExt> ext;
  ~DeviceObject();
};

struct CompletionEntry { CompletionFn fn; void* ctx; DeviceObject* dev; };

struct Irp {
  Major major = Major::Read;
  std::uint64_t offset = 0;
  void* buffer = nullptr;
  std::size_t length = 0;
  std::uint32_t ioctl = 0;
  AccessMask granted = access::All;  // rights of the handle the request came through
  Status status = Status::Pending;
  std::size_t information = 0;       // bytes transferred / ioctl output size
  DeviceObject* current = nullptr;
  std::vector<CompletionEntry> completions;
  KEvent done{true, false};          // signaled when the IRP is finally complete
  bool completed = false;

  static Irp read(void* buf, std::size_t len, std::uint64_t off, AccessMask g = access::All);
  static Irp write(const void* buf, std::size_t len, std::uint64_t off, AccessMask g = access::All);
  static Irp control(std::uint32_t code, void* buf, std::size_t len, AccessMask g = access::All);
};

inline constexpr ObjectType kDriverType = object_type<DriverObject>("Driver", pool_tag("Drvr"));
inline constexpr ObjectType kDeviceType = object_type<DeviceObject>("Device", pool_tag("Devc"));

// Loading drivers and creating devices requires an Elevated (or Kernel) token: the elevation gate.
Result<DriverObject*> io_create_driver(Kernel& k, const Token& caller, std::string_view name, const DispatchTable& table);
Result<DeviceObject*> io_create_device(Kernel& k, const Token& caller, DriverObject* drv, std::string_view name,
                                       SecurityDescriptor sd, std::unique_ptr<DeviceExt> ext);
Status io_attach(DeviceObject* filter, DeviceObject* target);  // filter becomes the top of target's stack

Status io_call_driver(DeviceObject* dev, Irp* irp);  // invoke one device's dispatch routine
Status io_issue(DeviceObject* named, Irp& irp);      // start at the top of the stack above `named`
Status io_forward(DeviceObject* self, Irp* irp);     // filter helper: pass to the next lower device
void io_set_completion(Irp* irp, CompletionFn fn, void* ctx);
void io_complete_request(Irp* irp, Status status, std::size_t information);

Result<DeviceObject*> io_device_from_handle(HandleTable& t, Handle h, AccessMask required, AccessMask* granted = nullptr);

// ---- standard drivers (src/drivers.cpp) ----
inline constexpr std::uint32_t IOCTL_RAM_GET_SIZE = 0x100;  // out: u64 size
inline constexpr std::uint32_t IOCTL_RAM_CRC32C = 0x101;    // in/out: RamCrcRequest
inline constexpr std::uint32_t IOCTL_RAM_WIPE = 0x102;      // needs Write access
struct RamCrcRequest { std::uint64_t offset, length; std::uint32_t crc; std::uint32_t pad; };

Result<DeviceObject*> load_null_driver(Kernel& k, const Token& caller);
Result<DeviceObject*> load_ramdisk_driver(Kernel& k, const Token& caller, std::string_view device_name, std::size_t bytes);
Result<DeviceObject*> load_log_driver(Kernel& k, const Token& caller);
constexpr std::size_t kSectorSize = 512;
Result<DeviceObject*> load_integrity_filter(Kernel& k, const Token& caller, DeviceObject* target, std::string_view name);
std::uint8_t* ramdisk_backing_store(DeviceObject* ramdisk);  // for fault-injection tests only

}  // namespace ntk
