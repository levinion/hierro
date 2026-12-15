#pragma once
// std::expected-based, zero third-party dependency.
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <string>
#include <utility>

namespace hierro {

// Error categories; construct with the matching *Error() helper below.
enum class Code {
  Ok = 0,
  InvalidArgument, // bad value passed now (fix the argument)
  NotFound, // id/path lookup missed (create/register it first)
  FailedPrecondition, // right call, wrong mode (e.g. headless vs windowed)
  IoError, // file open/read/decode failed (check the file)
  Unsupported, // environment lacks the capability (change env/request)
  ResourceExhausted, // allocation failed (free resources / raise limits)
  DeviceError, // a device call failed at runtime (drivers; often transient)
  NotInitialized, // object used before ready (init/create it first)
  Internal, // violated engine invariant (file a bug)
  DeadlineExceeded, // waited operation did not complete within its timeout
};

inline const char* to_string(Code code) {
  switch (code) {
    case Code::Ok:
      return "Ok";
    case Code::InvalidArgument:
      return "InvalidArgument";
    case Code::NotFound:
      return "NotFound";
    case Code::FailedPrecondition:
      return "FailedPrecondition";
    case Code::IoError:
      return "IoError";
    case Code::Unsupported:
      return "Unsupported";
    case Code::ResourceExhausted:
      return "ResourceExhausted";
    case Code::DeviceError:
      return "DeviceError";
    case Code::NotInitialized:
      return "NotInitialized";
    case Code::Internal:
      return "Internal";
    case Code::DeadlineExceeded:
      return "DeadlineExceeded";
  }
  return "Unknown";
}

struct Error {
  Code code = Code::Internal;
  std::string message;
};

template<typename T>
using StatusOr = std::expected<T, Error>;

template<typename T>
using Result = StatusOr<T>;
// Default-constructed == success.
using Status = std::expected<void, Error>;

inline Status Ok() {
  return Status {};
}

inline std::unexpected<Error> InvalidArgument(std::string m) {
  return std::unexpected(Error { Code::InvalidArgument, std::move(m) });
}

inline std::unexpected<Error> NotFound(std::string m) {
  return std::unexpected(Error { Code::NotFound, std::move(m) });
}

inline std::unexpected<Error> FailedPrecondition(std::string m) {
  return std::unexpected(Error { Code::FailedPrecondition, std::move(m) });
}

inline std::unexpected<Error> IoError(std::string m) {
  return std::unexpected(Error { Code::IoError, std::move(m) });
}

inline std::unexpected<Error> Unsupported(std::string m) {
  return std::unexpected(Error { Code::Unsupported, std::move(m) });
}

inline std::unexpected<Error> ResourceExhausted(std::string m) {
  return std::unexpected(Error { Code::ResourceExhausted, std::move(m) });
}

inline std::unexpected<Error> DeviceError(std::string m) {
  return std::unexpected(Error { Code::DeviceError, std::move(m) });
}

inline std::unexpected<Error> NotInitialized(std::string m) {
  return std::unexpected(Error { Code::NotInitialized, std::move(m) });
}

inline std::unexpected<Error> Internal(std::string m) {
  return std::unexpected(Error { Code::Internal, std::move(m) });
}

inline std::unexpected<Error> DeadlineExceeded(std::string m) {
  return std::unexpected(Error { Code::DeadlineExceeded, std::move(m) });
}

} // namespace hierro

#define HIERRO_CONCAT_INNER(x, y) x##y
#define HIERRO_CONCAT(x, y) HIERRO_CONCAT_INNER(x, y)

#define HIERRO_RETURN_IF_ERROR(expr) \
  do { \
    const ::hierro::Status _hierro_s = (expr); \
    if (!_hierro_s.has_value()) { \
      return std::unexpected(_hierro_s.error()); \
    } \
  } while (0)

#define HIERRO_ASSIGN_OR_RETURN(lhs, rexpr) \
  auto HIERRO_CONCAT(_hierro_or_, __LINE__) = (rexpr); \
  if (!HIERRO_CONCAT(_hierro_or_, __LINE__).has_value()) { \
    return std::unexpected(HIERRO_CONCAT(_hierro_or_, __LINE__).error()); \
  } \
  lhs = std::move(HIERRO_CONCAT(_hierro_or_, __LINE__).value())

#define HIERRO_ASSIGN_OR_EXIT(lhs, rexpr) \
  auto HIERRO_CONCAT(_hierro_exit_or_, __LINE__) = (rexpr); \
  if (!HIERRO_CONCAT(_hierro_exit_or_, __LINE__).has_value()) { \
    const auto& _hierro_err = HIERRO_CONCAT(_hierro_exit_or_, __LINE__).error(); \
    std::fprintf( \
      stderr, \
      "error: %s: %s\n", \
      ::hierro::to_string(_hierro_err.code), \
      _hierro_err.message.c_str() \
    ); \
    std::exit(1); \
  } \
  lhs = std::move(HIERRO_CONCAT(_hierro_exit_or_, __LINE__).value())

// Main()-level: log to stderr and exit (no logging dependency).
#define HIERRO_EXIT_IF_ERROR(expr) \
  do { \
    const ::hierro::Status _hierro_e = (expr); \
    if (!_hierro_e.has_value()) { \
      std::fprintf( \
        stderr, \
        "error: %s: %s\n", \
        ::hierro::to_string(_hierro_e.error().code), \
        _hierro_e.error().message.c_str() \
      ); \
      std::exit(1); \
    } \
  } while (0)

// Backward-compatible short aliases. Define HIERRO_NO_SHORT_MACROS before
// including this header to opt out of the unscoped names.
#ifndef HIERRO_NO_SHORT_MACROS
#define RETURN_IF_ERROR(expr) HIERRO_RETURN_IF_ERROR(expr)
#define ASSIGN_OR_RETURN(lhs, rexpr) HIERRO_ASSIGN_OR_RETURN(lhs, rexpr)
#define ASSIGN_OR_EXIT(lhs, rexpr) HIERRO_ASSIGN_OR_EXIT(lhs, rexpr)
#define EXIT_IF_ERROR(expr) HIERRO_EXIT_IF_ERROR(expr)
#endif
