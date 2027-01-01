#include "hierro/render/app/present_mode.hpp"
#include <algorithm>

namespace hierro {

std::optional<PresentMode> parse_present_mode(std::string_view value) {
  if (value == "fifo") {
    return PresentMode::eFifo;
  }
  if (value == "mailbox") {
    return PresentMode::eMailbox;
  }
  if (value == "immediate") {
    return PresentMode::eImmediate;
  }
  if (value == "auto") {
    return PresentMode::eAuto;
  }
  return std::nullopt;
}

PresentMode resolve_present_mode(
  PresentMode requested,
  std::span<const PresentMode> available
) {
  const auto supported = [&](PresentMode mode) {
    return std::ranges::find(available, mode) != available.end();
  };
  if (requested != PresentMode::eAuto && supported(requested)) {
    return requested;
  }
  if (requested == PresentMode::eAuto && supported(PresentMode::eMailbox)) {
    return PresentMode::eMailbox;
  }
  return PresentMode::eFifo;
}

} // namespace hierro
