#include "hierro/ipc/json.hpp"

#include <glaze/json/generic.hpp>

namespace hierro::ipc_detail {

namespace {

struct StrictJsonOpts: glz::opts {
  bool validate_trailing_whitespace = true;
};

} // namespace

bool parse_generic_json(std::string_view input, Json& value) {
  return !glz::read<StrictJsonOpts {}>(value, input);
}

std::string stringify_generic_json(const Json& value) {
  std::string result;
  if (glz::write_json(value, result)) {
    return {};
  }
  return result;
}

const Json* object_member(const Json& value, std::string_view key) {
  const auto* object = value.get_if<Json::object_t>();
  if (!object) {
    return nullptr;
  }
  const auto it = object->find(key);
  return it == object->end() ? nullptr : &it->second;
}

} // namespace hierro::ipc_detail
