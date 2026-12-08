// Boots the kernel, runs two cooperating threads over the integrity-filtered RAM disk,
// injects bit rot, and prints the flight recorder and telemetry.
#include <cstdio>
#include <cstring>
#include <vector>

#include "ntk/boot.hpp"
#include "ntk/hal.hpp"
#include "ntk/io.hpp"
#include "ntk/simd.hpp"

using namespace ntk;

static Task writer(DeviceObject* ram, KEvent* ready) {
  std::vector<std::uint8_t> block(2048);
  for (std::size_t i = 0; i < block.size(); ++i) block[i] = static_cast<std::uint8_t>(i * 7);
  Irp w = Irp::write(block.data(), block.size(), 0);
  io_issue(ram, w);
  std::printf("[writer]  wrote %zu bytes -> %s\n", w.information, std::string(to_string(w.status)).c_str());
  co_await ke::sleep(10);  // pretend to do other work
  ready->set();
}

static Task reader(DeviceObject* ram, KEvent* ready) {
  co_await ke::wait(*ready);
  std::vector<std::uint8_t> out(2048);
  RamCrcRequest q{0, 2048, 0, 0};
  Irp c = Irp::control(IOCTL_RAM_CRC32C, &q, sizeof q);
  io_issue(ram, c);
  std::printf("[reader]  device CRC-32C of block = %08x (%s)\n", q.crc, simd::active_isa());

  Irp ok = Irp::read(out.data(), out.size(), 0);
  io_issue(ram, ok);
  std::printf("[reader]  clean read -> %s\n", std::string(to_string(ok.status)).c_str());

  ramdisk_backing_store(ram)[1300] ^= 0x04;  // silent bit rot below the filter
  Irp bad = Irp::read(out.data(), out.size(), 0);
  io_issue(ram, bad);
  std::printf("[reader]  after bit rot -> %s\n", std::string(to_string(bad.status)).c_str());
}

int main() {
  std::printf("ntk demo | platform=%s cpus=%u | %s\n", hal::platform_name(), hal::cpu_count(), simd::active_isa());
  Kernel k;
  if (!nt_success(boot_standard_devices(k))) { std::puts("boot failed"); return 1; }
  auto* ram = static_cast<DeviceObject*>(k.ns().lookup("\\Device\\Ram0"));
  KEvent ready(true, false);
  k.create_thread("writer", 10, writer(ram, &ready));
  k.create_thread("reader", 10, reader(ram, &ready));
  auto r = k.run();
  std::printf("scheduler: %s after %llu ticks\n", r == Kernel::RunResult::AllDone ? "all threads finished" : "STOPPED EARLY",
              static_cast<unsigned long long>(k.ticks()));
  ob_deref(ram);

  std::puts("\n--- flight recorder (Warn and above) ---");
  for (auto& rec : trace().snapshot().records)
    if (rec.level >= Level::Warn) std::puts(format_record(rec).c_str());
  std::puts("--- telemetry ---");
  for (auto& [name, v] : counters_snapshot()) std::printf("%-28s %llu\n", name.c_str(), static_cast<unsigned long long>(v));
  return r == Kernel::RunResult::AllDone ? 0 : 1;
}
