#pragma once

#include <glaze/json/generic_fwd.hpp>
#include <string>
#include <string_view>

namespace hierro::ipc_detail {

using Json = glz::generic;

bool parse_generic_json(std::string_view input, Json& value);
std::string stringify_generic_json(const Json& value);
const Json* object_member(const Json& value, std::string_view key);

} // namespace hierro::ipc_detail
