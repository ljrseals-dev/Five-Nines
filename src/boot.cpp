#include "ntk/boot.hpp"

#include "ntk/io.hpp"

namespace ntk {

Status boot_standard_devices(Kernel& k) {
  const Token& sys = k.system_token();
  auto null = load_null_driver(k, sys);
  if (!null) return null.error();
  auto ram = load_ramdisk_driver(k, sys, "\\Device\\Ram0", 1 << 20);
  if (!ram) return ram.error();
  auto filt = load_integrity_filter(k, sys, *ram, "\\Device\\Ram0.Integrity");
  if (!filt) return filt.error();
  auto lg = load_log_driver(k, sys);
  if (!lg) return lg.error();
  log(Provider::Kernel, Level::Info, 0x0002, "standard devices online");
  return Status::Success;
}

}  // namespace ntk
