#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace hierro {

// Backend-neutral presentation policy requested by the application.
enum class PresentMode : uint8_t {
  eFifo,
  eMailbox,
  eImmediate,
  eAuto,
};

// Parses the lowercase values accepted by HIERRO_PRESENT_MODE.
std::optional<PresentMode> parse_present_mode(std::string_view value);

// Resolves a request against the modes supported by a surface. Explicit
// requests use the requested mode when supported; Auto prefers Mailbox and
// otherwise falls back to Fifo. Unsupported requests fall back to Fifo.
PresentMode resolve_present_mode(
  PresentMode requested,
  std::span<const PresentMode> available
);

} // namespace hierro
