#include "check.hpp"
#include "hierro/render/app/present_mode.hpp"
#include <array>

int suite_present_mode() {
  using hierro::PresentMode;
  const auto parsed_fifo = hierro::parse_present_mode("fifo");
  const auto parsed_mailbox = hierro::parse_present_mode("mailbox");
  const auto parsed_immediate = hierro::parse_present_mode("immediate");
  const auto parsed_auto = hierro::parse_present_mode("auto");
  test::check(
    parsed_fifo == PresentMode::eFifo && parsed_mailbox == PresentMode::eMailbox
      && parsed_immediate == PresentMode::eImmediate && parsed_auto == PresentMode::eAuto,
    "present mode parser accepts every supported environment value"
  );
  test::check(
    !hierro::parse_present_mode("vsync") && !hierro::parse_present_mode("FIFO"),
    "present mode parser rejects unknown values"
  );

  const std::array<PresentMode, 1> fifo_only { PresentMode::eFifo };
  test::check(
    hierro::resolve_present_mode(PresentMode::eMailbox, fifo_only) == PresentMode::eFifo
      && hierro::resolve_present_mode(PresentMode::eImmediate, fifo_only) == PresentMode::eFifo
      && hierro::resolve_present_mode(PresentMode::eAuto, fifo_only) == PresentMode::eFifo,
    "unsupported requests and auto fall back to FIFO"
  );

  const std::array<PresentMode, 2> fifo_mailbox {
    PresentMode::eFifo,
    PresentMode::eMailbox,
  };
  test::check(
    hierro::resolve_present_mode(PresentMode::eMailbox, fifo_mailbox)
        == PresentMode::eMailbox
      && hierro::resolve_present_mode(PresentMode::eAuto, fifo_mailbox) == PresentMode::eMailbox
      && hierro::resolve_present_mode(PresentMode::eImmediate, fifo_mailbox) == PresentMode::eFifo,
    "mailbox and auto prefer mailbox while unsupported immediate still falls back"
  );

  const std::array<PresentMode, 2> fifo_immediate {
    PresentMode::eFifo,
    PresentMode::eImmediate,
  };
  test::check(
    hierro::resolve_present_mode(PresentMode::eImmediate, fifo_immediate)
        == PresentMode::eImmediate
      && hierro::resolve_present_mode(PresentMode::eAuto, fifo_immediate) == PresentMode::eFifo,
    "immediate is selected explicitly but auto still requires mailbox"
  );

  const std::array<PresentMode, 3> all_modes {
    PresentMode::eFifo,
    PresentMode::eMailbox,
    PresentMode::eImmediate,
  };
  test::check(
    hierro::resolve_present_mode(PresentMode::eFifo, all_modes) == PresentMode::eFifo
      && hierro::resolve_present_mode(PresentMode::eMailbox, all_modes) == PresentMode::eMailbox
      && hierro::resolve_present_mode(PresentMode::eImmediate, all_modes)
        == PresentMode::eImmediate
      && hierro::resolve_present_mode(PresentMode::eAuto, all_modes) == PresentMode::eMailbox,
    "supported requests preserve their explicit mode"
  );
  return 0;
}
