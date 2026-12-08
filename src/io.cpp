#include "ntk/io.hpp"

#include "ntk/irql.hpp"

namespace ntk {

DeviceObject::~DeviceObject() {
  if (driver) ob_deref(driver);
}

Irp Irp::read(void* buf, std::size_t len, std::uint64_t off, AccessMask g) {
  Irp i; i.major = Major::Read; i.buffer = buf; i.length = len; i.offset = off; i.granted = g; return i;
}
Irp Irp::write(const void* buf, std::size_t len, std::uint64_t off, AccessMask g) {
  Irp i; i.major = Major::Write; i.buffer = const_cast<void*>(buf); i.length = len; i.offset = off; i.granted = g; return i;
}
Irp Irp::control(std::uint32_t code, void* buf, std::size_t len, AccessMask g) {
  Irp i; i.major = Major::DeviceControl; i.ioctl = code; i.buffer = buf; i.length = len; i.granted = g; return i;
}

Result<DriverObject*> io_create_driver(Kernel& k, const Token& caller, std::string_view name, const DispatchTable& table) {
  if (Status s = se_require(caller, Elevation::Elevated); !nt_success(s)) return fail(s);
  auto d = ob_new<DriverObject>(kDriverType, SecurityDescriptor{.null_dacl = true});
  if (!d) return fail(d.error());
  (*d)->dispatch = table;
  Status s = k.ns().insert(name, *d);
  ob_deref(*d);  // creator reference: the name space owns it now (or this frees it on failure)
  if (!nt_success(s)) return fail(s);
  log(Provider::Io, Level::Info, 0x1001, "driver loaded");
  counter("io.drivers.loaded").add();
  return *d;
}

Result<DeviceObject*> io_create_device(Kernel& k, const Token& caller, DriverObject* drv, std::string_view name,
                                       SecurityDescriptor sd, std::unique_ptr<DeviceExt> ext) {
  if (Status s = se_require(caller, Elevation::Elevated); !nt_success(s)) return fail(s);
  auto d = ob_new<DeviceObject>(kDeviceType, std::move(sd));
  if (!d) return fail(d.error());
  ob_ref(drv);
  (*d)->driver = drv;
  (*d)->ext = std::move(ext);
  Status s = k.ns().insert(name, *d);
  ob_deref(*d);
  if (!nt_success(s)) return fail(s);
  log(Provider::Io, Level::Info, 0x1002, "device created");
  return *d;
}

Status io_attach(DeviceObject* filter, DeviceObject* target) {
  if (!filter || !target || filter->lower || filter == target) return Status::InvalidParameter;
  DeviceObject* top = target;
  while (top->upper) top = top->upper;
  filter->lower = top;
  top->upper = filter;
  return Status::Success;
}

Status io_call_driver(DeviceObject* dev, Irp* irp) {
  counter("io.irp.dispatched").add();
  const DispatchFn f = dev->driver->dispatch[static_cast<std::size_t>(irp->major)];
  irp->current = dev;
  if (!f) {
    io_complete_request(irp, Status::InvalidDeviceRequest, 0);
    return Status::InvalidDeviceRequest;
  }
  return f(dev, irp);
}

Status io_issue(DeviceObject* named, Irp& irp) {
  DeviceObject* top = named;
  while (top->upper) top = top->upper;
  return io_call_driver(top, &irp);
}

Status io_forward(DeviceObject* self, Irp* irp) {
  if (!self->lower) {
    io_complete_request(irp, Status::NoSuchDevice, 0);
    return Status::NoSuchDevice;
  }
  return io_call_driver(self->lower, irp);
}

void io_set_completion(Irp* irp, CompletionFn fn, void* ctx) { irp->completions.push_back({fn, ctx, irp->current}); }

void io_complete_request(Irp* irp, Status status, std::size_t information) {
  if (irp->completed) bugcheck(BugCode::MultipleIrpCompleteRequests, reinterpret_cast<std::uintptr_t>(irp));
  irp->status = status;
  irp->information = information;
  {
    IrqlGuard at_dispatch(Irql::Dispatch);  // completion routines must not block
    while (!irp->completions.empty()) {
      CompletionEntry e = irp->completions.back();  // LIFO: lowest driver's filter ran last, so unwinds first
      irp->completions.pop_back();
      if (e.fn(e.dev, irp, e.ctx) == Status::MoreProcessingRequired) return;  // owner will complete again later
    }
  }
  irp->completed = true;
  counter("io.irp.completed").add();
  if (!nt_success(irp->status)) counter("io.irp.failed").add();
  irp->done.set();
}

Result<DeviceObject*> io_device_from_handle(HandleTable& t, Handle h, AccessMask required, AccessMask* granted) {
  auto r = ob_reference_by_handle<DeviceObject>(t, h, required, kDeviceType);
  if (!r) return fail(r.error());
  if (granted) *granted = access::All;  // rights are enforced by the reference() check above
  ob_deref(*r);                         // borrowed: the handle table keeps the device alive
  return *r;
}

}  // namespace ntk
