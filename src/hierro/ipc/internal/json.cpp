#include "hierro/ipc/internal/json.hpp"

#include <glaze/json/generic.hpp>

namespace hierro::ipc_detail {

namespace {

struct strict_json_opts: glz::opts {
  bool validate_trailing_whitespace = true;
};

} // namespace

bool parse_generic_json(std::string_view input, IpcJson& value) {
  return !glz::read<strict_json_opts {}>(value, input);
}

std::string stringify_generic_json(const IpcJson& value) {
  std::string result;
  if (glz::write_json(value, result)) {
    return {};
  }
  return result;
}

const IpcJson* object_member(const IpcJson& value, std::string_view key) {
  const auto* object = value.get_if<IpcJson::object_t>();
  if (!object) {
    return nullptr;
  }
  const auto it = object->find(key);
  return it == object->end() ? nullptr : &it->second;
}

} // namespace hierro::ipc_detail
