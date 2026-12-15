#include "hierro/core.hpp"

#include "check.hpp"
#include "test_runner.hpp"

#ifdef RETURN_IF_ERROR
#error "HIERRO_NO_SHORT_MACROS must suppress the short status macros"
#endif
#ifdef ASSIGN_OR_RETURN
#error "HIERRO_NO_SHORT_MACROS must suppress the short status macros"
#endif
#ifdef ASSIGN_OR_EXIT
#error "HIERRO_NO_SHORT_MACROS must suppress the short status macros"
#endif
#ifdef EXIT_IF_ERROR
#error "HIERRO_NO_SHORT_MACROS must suppress the short status macros"
#endif

namespace {

hierro::StatusOr<int> parse_positive(int value) {
  if (value <= 0) {
    return hierro::InvalidArgument("value must be positive");
  }
  return value;
}

hierro::Status require_positive(int value) {
  if (value <= 0) {
    return hierro::InvalidArgument("value must be positive");
  }
  return hierro::Ok();
}

hierro::Status run_assign_and_return() {
  int value = 0;
  HIERRO_ASSIGN_OR_RETURN(value, parse_positive(42));
  test::check(value == 42, "HIERRO_ASSIGN_OR_RETURN assigns the value");

  const auto failure = parse_positive(-1);
  test::check(!failure, "invalid input produces an error");
  if (failure) {
    return hierro::Internal("expected a failure");
  }
  test::check(
    failure.error().code == hierro::Code::InvalidArgument,
    "prefixed macros preserve the error code"
  );

  HIERRO_RETURN_IF_ERROR(require_positive(7));

  int exit_value = 0;
  HIERRO_ASSIGN_OR_EXIT(exit_value, parse_positive(9));
  test::check(exit_value == 9, "HIERRO_ASSIGN_OR_EXIT assigns the value");
  return hierro::Ok();
}

hierro::Status run_assign_failure_propagates() {
  int value = 0;
  HIERRO_ASSIGN_OR_RETURN(value, parse_positive(-1));
  (void)value;
  return hierro::Internal("HIERRO_ASSIGN_OR_RETURN did not propagate the error");
}

hierro::Status run_return_failure_propagates() {
  HIERRO_RETURN_IF_ERROR(require_positive(-1));
  return hierro::Internal("HIERRO_RETURN_IF_ERROR did not propagate the error");
}

} // namespace

int suite_status_macros() {
  HIERRO_EXIT_IF_ERROR(run_assign_and_return());

  const auto failure = run_assign_failure_propagates();
  test::check(
    !failure && failure.error().code == hierro::Code::InvalidArgument,
    "HIERRO_ASSIGN_OR_RETURN returns the underlying error"
  );

  const auto return_failure = run_return_failure_propagates();
  test::check(
    !return_failure && return_failure.error().code == hierro::Code::InvalidArgument,
    "HIERRO_RETURN_IF_ERROR returns the underlying error"
  );

  return 0;
}

int main(int argc, char** argv) {
  const std::array<test::Suite, 1> suites {{
    { "status_macros", suite_status_macros },
  }};
  return test::run_suites(suites, argc, argv);
}
