#pragma once
#include "ntk/ke.hpp"

namespace ntk {
// Loads \Device\Null, \Device\Ram0 (1 MiB) with an integrity filter on top, and \Device\Log.
Status boot_standard_devices(Kernel& k);
}  // namespace ntk
