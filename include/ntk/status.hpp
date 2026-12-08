#pragma once
// NTSTATUS-style result codes. Numeric values follow the publicly documented NT convention
// (severity in the top two bits) so tooling that expects it keeps working.
#include <cstdint>
#include <expected>
#include <string_view>

namespace ntk {

enum class Status : std::uint32_t {
  Success = 0x00000000,
  Timeout = 0x00000102,
  Pending = 0x00000103,
  Unsuccessful = 0xC0000001,
  InvalidHandle = 0xC0000008,
  InvalidParameter = 0xC000000D,
  NoSuchDevice = 0xC000000E,
  InvalidDeviceRequest = 0xC0000010,
  MoreProcessingRequired = 0xC0000016,
  BufferTooSmall = 0xC0000023,
  AccessDenied = 0xC0000022,
  ObjectTypeMismatch = 0xC0000024,
  ObjectNameNotFound = 0xC0000034,
  ObjectNameCollision = 0xC0000035,
  DataError = 0xC000003E,
  InsufficientResources = 0xC000009A,
  NotSupported = 0xC00000BB,
  Cancelled = 0xC0000120,
};

constexpr bool nt_success(Status s) noexcept { return static_cast<std::uint32_t>(s) < 0x80000000u; }

constexpr std::string_view to_string(Status s) noexcept {
  switch (s) {
    case Status::Success: return "SUCCESS";
    case Status::Timeout: return "TIMEOUT";
    case Status::Pending: return "PENDING";
    case Status::Unsuccessful: return "UNSUCCESSFUL";
    case Status::InvalidHandle: return "INVALID_HANDLE";
    case Status::InvalidParameter: return "INVALID_PARAMETER";
    case Status::NoSuchDevice: return "NO_SUCH_DEVICE";
    case Status::InvalidDeviceRequest: return "INVALID_DEVICE_REQUEST";
    case Status::MoreProcessingRequired: return "MORE_PROCESSING_REQUIRED";
    case Status::BufferTooSmall: return "BUFFER_TOO_SMALL";
    case Status::AccessDenied: return "ACCESS_DENIED";
    case Status::ObjectTypeMismatch: return "OBJECT_TYPE_MISMATCH";
    case Status::ObjectNameNotFound: return "OBJECT_NAME_NOT_FOUND";
    case Status::ObjectNameCollision: return "OBJECT_NAME_COLLISION";
    case Status::DataError: return "DATA_ERROR";
    case Status::InsufficientResources: return "INSUFFICIENT_RESOURCES";
    case Status::NotSupported: return "NOT_SUPPORTED";
    case Status::Cancelled: return "CANCELLED";
  }
  return "UNKNOWN";
}

template <class T> using Result = std::expected<T, Status>;
inline std::unexpected<Status> fail(Status s) { return std::unexpected<Status>(s); }

}  // namespace ntk
