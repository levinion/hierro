#include "hierro/ipc.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

void print_usage() {
  std::cerr
    << "usage:\n"
    << "  hierro-ctl [--socket <path>] [--pretty] <method> [json_params]\n"
    << "  hierro-ctl [--socket <path>] [--pretty] <command> [options]\n"
    << "\nglobal options:\n"
    << "  --socket <path>       connect to a specific socket (or --socket=<path>)\n"
    << "  --pretty              pretty-print JSON output (compact by default)\n"
    << "  --help, -h            show this help\n"
    << "\nshortcut commands:\n"
    << "  sockets [--clean]              list /tmp/hierro-*.sock and probe liveness\n"
    << "  methods                        call hierro/methods\n"
    << "  stats                          call render/stats\n"
    << "  graph                          call render/graph\n"
    << "  reload [--force]               call render/reload_shaders\n"
    << "  quality <low|medium|high>      call render/set_quality\n"
    << "  scale <float>                  call render/set_scale\n"
    << "  screenshot <path.png> [--image <name>]\n"
    << "                                 call render/screenshot\n"
    << "  bench [--warmup N] [--frames N]\n"
    << "                                 call render/benchmark\n"
    << "  resize <WxH>                   call render/resize\n"
    << "  step [frames] [--dt <seconds>] call app/step\n"
    << "  key <key> [pressed|released|tap]\n"
    << "                                 call input/key (default tap)\n"
    << "  click [left|right|middle] [x y]\n"
    << "                                 call input/mouse_button click (default left)\n"
    << "  move <x> <y>                   call input/mouse_move\n"
    << "  text <string>                  call input/text\n"
    << "  save-scene <path>              call world/save_scene\n"
    << "  load-scene <path>              call world/load_scene\n"
    << "  quit                           call app/quit\n"
    << "\nraw RPC passthrough (backwards compatible):\n"
    << "  hierro-ctl --socket /tmp/hierro.sock render/stats '{}'\n";
}

std::optional<std::string> environment_socket() {
  const char* value = std::getenv("HIERRO_REMOTE_SOCKET");
  if (value && *value != '\0') {
    return std::string(value);
  }
  return std::nullopt;
}

struct SocketCandidate {
  std::filesystem::path path;
  std::filesystem::file_time_type modified {};
};

std::vector<SocketCandidate> scan_sockets() {
  std::vector<SocketCandidate> candidates;
  std::error_code error;
  std::filesystem::directory_iterator it("/tmp", error);
  if (error) {
    return candidates;
  }
  const std::filesystem::directory_iterator end;
  for (; !error && it != end; it.increment(error)) {
    const auto name = it->path().filename().string();
    if (!name.starts_with("hierro-") || !name.ends_with(".sock")) {
      continue;
    }
    const auto modified = it->last_write_time(error);
    if (error) {
      error.clear();
      continue;
    }
    candidates.push_back(SocketCandidate { it->path(), modified });
  }
  std::sort(
    candidates.begin(),
    candidates.end(),
    [](const SocketCandidate& a, const SocketCandidate& b) {
      if (a.modified != b.modified) {
        return a.modified > b.modified;
      }
      return a.path < b.path;
    }
  );
  return candidates;
}

hierro::StatusOr<hierro::IpcClient> connect_remote(std::optional<std::string> explicit_socket) {
  if (explicit_socket) {
    return hierro::IpcClient::connect(*explicit_socket);
  }
  if (auto env_socket = environment_socket()) {
    return hierro::IpcClient::connect(*env_socket);
  }
  hierro::Error last_error {
    hierro::Code::IoError,
    "no reachable hierro remote socket found in /tmp",
  };
  for (const auto& candidate : scan_sockets()) {
    auto client = hierro::IpcClient::connect(candidate.path.string());
    if (client) {
      return client;
    }
    last_error = client.error();
  }
  return std::unexpected(std::move(last_error));
}

int print_json(const hierro::IpcJson& value, bool pretty) {
  if (pretty) {
    auto encoded = glz::write<glz::opts { .prettify = true }>(value);
    if (!encoded) {
      std::cerr << "error: failed to serialize result\n";
      return 1;
    }
    std::cout << *encoded << '\n';
    return 0;
  }
  auto encoded = glz::write_json(value);
  if (!encoded) {
    std::cerr << "error: failed to serialize result\n";
    return 1;
  }
  std::cout << *encoded << '\n';
  return 0;
}

int call_remote(
  const std::optional<std::string>& socket_path,
  std::string_view method,
  const hierro::IpcJson& params,
  bool pretty,
  int timeout_ms = 5000
) {
  auto client = connect_remote(socket_path);
  if (!client) {
    std::cerr << "error: " << client.error().message << '\n';
    return 1;
  }
  client->set_timeout(timeout_ms);
  auto result = client->call(method, params);
  if (!result) {
    std::cerr << "error: " << result.error().message << '\n';
    return 1;
  }
  return print_json(*result, pretty);
}

bool parse_u32(std::string_view text, uint32_t& out) {
  if (text.empty()) {
    return false;
  }
  uint32_t value = 0;
  const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
  if (result.ec != std::errc {} || result.ptr != text.data() + text.size()) {
    return false;
  }
  out = value;
  return true;
}

bool parse_double(std::string_view text, double& out) {
  if (text.empty()) {
    return false;
  }
  const std::string value(text);
  char* end = nullptr;
  errno = 0;
  const double parsed = std::strtod(value.c_str(), &end);
  if (errno == ERANGE || end != value.c_str() + value.size() || !std::isfinite(parsed)) {
    return false;
  }
  out = parsed;
  return true;
}

std::string lowercase_ascii(std::string_view text) {
  std::string result;
  result.reserve(text.size());
  for (const char ch : text) {
    result.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
  }
  return result;
}

enum class OptionMatch : uint8_t { None, Value, MissingValue };

OptionMatch consume_option_value(
  const std::vector<std::string>& args,
  size_t& index,
  std::string_view flag,
  std::string_view& value
) {
  const std::string_view arg = args[index];
  if (arg == flag) {
    if (index + 1 >= args.size()) {
      return OptionMatch::MissingValue;
    }
    value = args[++index];
    return OptionMatch::Value;
  }
  if (arg.size() > flag.size() && arg.starts_with(flag) && arg[flag.size()] == '=') {
    value = arg.substr(flag.size() + 1);
    return OptionMatch::Value;
  }
  return OptionMatch::None;
}

int command_sockets(const std::vector<std::string>& args, bool pretty) {
  bool clean = false;
  for (const auto& arg : args) {
    if (arg == "--clean") {
      clean = true;
      continue;
    }
    std::cerr << "error: unknown sockets option: " << arg << '\n';
    print_usage();
    return 1;
  }
  hierro::IpcJson::array_t entries;
  for (const auto& candidate : scan_sockets()) {
    const bool alive = hierro::IpcClient::connect(candidate.path.string()).has_value();
    if (!alive && clean) {
      std::error_code error;
      std::filesystem::remove(candidate.path, error);
    }
    hierro::IpcJson entry;
    entry["path"] = candidate.path.string();
    entry["alive"] = alive;
    entries.emplace_back(std::move(entry));
  }
  return print_json(hierro::IpcJson(std::move(entries)), pretty);
}

int command_reload(
  const std::optional<std::string>& socket_path,
  const std::vector<std::string>& args,
  bool pretty
) {
  bool force = false;
  for (const auto& arg : args) {
    if (arg == "--force") {
      force = true;
      continue;
    }
    std::cerr << "error: unknown reload option: " << arg << '\n';
    return 1;
  }
  hierro::IpcJson params;
  params["force"] = force;
  return call_remote(socket_path, "render/reload_shaders", params, pretty);
}

int command_screenshot(
  const std::optional<std::string>& socket_path,
  const std::vector<std::string>& args,
  bool pretty
) {
  std::optional<std::string> path;
  std::optional<std::string> image;
  for (size_t i = 0; i < args.size(); ++i) {
    const std::string_view arg = args[i];
    std::string_view value;
    const auto match = consume_option_value(args, i, "--image", value);
    if (match == OptionMatch::MissingValue) {
      std::cerr << "error: --image requires a value\n";
      return 1;
    }
    if (match == OptionMatch::Value) {
      image = std::string(value);
      continue;
    }
    if (arg.starts_with("--")) {
      std::cerr << "error: unknown screenshot option: " << arg << '\n';
      return 1;
    }
    if (path) {
      std::cerr << "error: unexpected screenshot argument: " << arg << '\n';
      return 1;
    }
    path = std::string(arg);
  }
  if (!path || path->empty()) {
    std::cerr << "error: screenshot requires <path.png>\n";
    return 1;
  }
  hierro::IpcJson params;
  params["path"] = *path;
  if (image) {
    params["image"] = *image;
  }
  return call_remote(socket_path, "render/screenshot", params, pretty);
}

int command_bench(
  const std::optional<std::string>& socket_path,
  const std::vector<std::string>& args,
  bool pretty
) {
  std::optional<uint32_t> warmup;
  std::optional<uint32_t> frames;
  for (size_t i = 0; i < args.size(); ++i) {
    const std::string_view arg = args[i];
    std::string_view flag = "--warmup";
    std::string_view value;
    auto match = consume_option_value(args, i, flag, value);
    if (match == OptionMatch::None) {
      flag = "--frames";
      match = consume_option_value(args, i, flag, value);
    }
    if (match == OptionMatch::MissingValue) {
      std::cerr << "error: " << flag << " requires a value\n";
      return 1;
    }
    if (match == OptionMatch::Value) {
      uint32_t parsed = 0;
      if (!parse_u32(value, parsed)) {
        std::cerr << "error: invalid " << flag << " value: " << value << '\n';
        return 1;
      }
      if (flag == "--warmup") {
        warmup = parsed;
      } else {
        frames = parsed;
      }
      continue;
    }
    std::cerr << "error: unknown bench option: " << arg << '\n';
    return 1;
  }
  hierro::IpcJson params;
  if (warmup) {
    params["warmup"] = hierro::IpcJson(*warmup);
  }
  if (frames) {
    params["frames"] = hierro::IpcJson(*frames);
  }
  return call_remote(socket_path, "render/benchmark", params, pretty);
}

int command_resize(
  const std::optional<std::string>& socket_path,
  const std::vector<std::string>& args,
  bool pretty
) {
  if (args.size() != 1) {
    std::cerr << "error: resize requires <WxH>\n";
    return 1;
  }
  const std::string_view text = args[0];
  const auto separator = text.find_first_of("xX");
  if (separator == std::string_view::npos) {
    std::cerr << "error: resize requires <WxH>\n";
    return 1;
  }
  uint32_t width = 0;
  uint32_t height = 0;
  if (
    !parse_u32(text.substr(0, separator), width) || !parse_u32(text.substr(separator + 1), height)
    || width == 0 || height == 0
  ) {
    std::cerr << "error: invalid resize extent: " << text << '\n';
    return 1;
  }
  hierro::IpcJson params;
  params["width"] = hierro::IpcJson(width);
  params["height"] = hierro::IpcJson(height);
  return call_remote(socket_path, "render/resize", params, pretty);
}

int command_step(
  const std::optional<std::string>& socket_path,
  const std::vector<std::string>& args,
  bool pretty
) {
  uint32_t frames = 1;
  bool frames_set = false;
  std::optional<double> dt;
  for (size_t i = 0; i < args.size(); ++i) {
    const std::string_view arg = args[i];
    std::string_view value;
    const auto match = consume_option_value(args, i, "--dt", value);
    if (match == OptionMatch::MissingValue) {
      std::cerr << "error: --dt requires a value\n";
      return 1;
    }
    if (match == OptionMatch::Value) {
      double parsed = 0.0;
      if (!parse_double(value, parsed) || parsed <= 0.0) {
        std::cerr << "error: invalid --dt value: " << value << '\n';
        return 1;
      }
      dt = parsed;
      continue;
    }
    if (arg.starts_with("--")) {
      std::cerr << "error: unknown step option: " << arg << '\n';
      return 1;
    }
    if (frames_set) {
      std::cerr << "error: step accepts at most one frame count\n";
      return 1;
    }
    uint32_t parsed = 0;
    if (!parse_u32(arg, parsed) || parsed == 0) {
      std::cerr << "error: invalid frame count: " << arg << '\n';
      return 1;
    }
    frames = parsed;
    frames_set = true;
  }
  hierro::IpcJson params;
  params["frames"] = hierro::IpcJson(frames);
  if (dt) {
    params["dt"] = *dt;
  }
  return call_remote(socket_path, "app/step", params, pretty, 60000);
}

int command_key(
  const std::optional<std::string>& socket_path,
  const std::vector<std::string>& args,
  bool pretty
) {
  if (args.empty() || args.size() > 2) {
    std::cerr << "error: key requires <key> [pressed|released|tap]\n";
    return 1;
  }
  const std::string state = lowercase_ascii(args.size() == 2 ? args[1] : "tap");
  if (state != "pressed" && state != "released" && state != "tap") {
    std::cerr << "error: invalid key state: " << state << '\n';
    return 1;
  }
  hierro::IpcJson params;
  params["key"] = args[0];
  params["state"] = state;
  return call_remote(socket_path, "input/key", params, pretty);
}

int command_click(
  const std::optional<std::string>& socket_path,
  const std::vector<std::string>& args,
  bool pretty
) {
  std::string button = "left";
  size_t coordinate_index = 0;
  if (!args.empty()) {
    const std::string lower = lowercase_ascii(args[0]);
    if (lower == "left" || lower == "right" || lower == "middle" || lower == "other") {
      button = lower;
      coordinate_index = 1;
    }
  }
  const size_t coordinate_count = args.size() - coordinate_index;
  if (coordinate_count != 0 && coordinate_count != 2) {
    std::cerr << "error: click requires optional button followed by optional <x> <y>\n";
    return 1;
  }
  hierro::IpcJson params;
  params["button"] = button;
  params["state"] = "click";
  if (coordinate_count == 2) {
    double x = 0.0;
    double y = 0.0;
    if (!parse_double(args[coordinate_index], x) || !parse_double(args[coordinate_index + 1], y)) {
      std::cerr << "error: click coordinates must be finite numbers\n";
      return 1;
    }
    params["x"] = x;
    params["y"] = y;
  }
  return call_remote(socket_path, "input/mouse_button", params, pretty);
}

int command_move(
  const std::optional<std::string>& socket_path,
  const std::vector<std::string>& args,
  bool pretty
) {
  if (args.size() != 2) {
    std::cerr << "error: move requires <x> <y>\n";
    return 1;
  }
  double x = 0.0;
  double y = 0.0;
  if (!parse_double(args[0], x) || !parse_double(args[1], y)) {
    std::cerr << "error: move coordinates must be finite numbers\n";
    return 1;
  }
  hierro::IpcJson params;
  params["x"] = x;
  params["y"] = y;
  return call_remote(socket_path, "input/mouse_move", params, pretty);
}

int command_save_scene(
  const std::optional<std::string>& socket_path,
  const std::vector<std::string>& args,
  bool pretty
) {
  if (args.size() != 1 || args[0].empty()) {
    std::cerr << "error: save-scene requires <path>\n";
    return 1;
  }
  hierro::IpcJson params;
  params["path"] = args[0];
  return call_remote(socket_path, "world/save_scene", params, pretty);
}

int command_load_scene(
  const std::optional<std::string>& socket_path,
  const std::vector<std::string>& args,
  bool pretty
) {
  if (args.size() != 1 || args[0].empty()) {
    std::cerr << "error: load-scene requires <path>\n";
    return 1;
  }
  hierro::IpcJson params;
  params["path"] = args[0];
  return call_remote(socket_path, "world/load_scene", params, pretty);
}

int command_text(
  const std::optional<std::string>& socket_path,
  const std::vector<std::string>& args,
  bool pretty
) {
  if (args.empty()) {
    std::cerr << "error: text requires <string>\n";
    return 1;
  }
  std::string text;
  for (size_t i = 0; i < args.size(); ++i) {
    if (i > 0) {
      text.push_back(' ');
    }
    text += args[i];
  }
  hierro::IpcJson params;
  params["text"] = text;
  return call_remote(socket_path, "input/text", params, pretty);
}

int run_raw(
  const std::optional<std::string>& socket_path,
  const std::string& method,
  const std::vector<std::string>& args,
  bool pretty
) {
  if (args.size() > 1) {
    print_usage();
    return 1;
  }
  const std::string params_text = args.empty() ? "{}" : args[0];
  hierro::IpcJson params;
  if (auto error = glz::read_json(params, params_text); error) {
    std::cerr << "error: invalid json_params: " << params_text << '\n';
    return 1;
  }
  return call_remote(socket_path, method, params, pretty);
}

} // namespace

int main(int argc, char** argv) {
  std::optional<std::string> socket_path;
  bool pretty = false;
  int index = 1;
  while (index < argc) {
    const std::string_view arg(argv[index]);
    if (arg == "--help" || arg == "-h") {
      print_usage();
      return 0;
    }
    if (arg == "--pretty") {
      pretty = true;
      ++index;
      continue;
    }
    if (arg == "--socket") {
      if (index + 1 >= argc) {
        print_usage();
        return 1;
      }
      socket_path = argv[index + 1];
      index += 2;
      continue;
    }
    if (arg.starts_with("--socket=")) {
      socket_path = std::string(arg.substr(std::string_view("--socket=").size()));
      ++index;
      continue;
    }
    break;
  }
  if (index >= argc) {
    print_usage();
    return 1;
  }
  const std::string command = argv[index++];
  std::vector<std::string> args;
  for (int i = index; i < argc; ++i) {
    if (std::string_view(argv[i]) == "--pretty") {
      pretty = true;
      continue;
    }
    args.emplace_back(argv[i]);
  }

  if (command.find('/') != std::string::npos) {
    return run_raw(socket_path, command, args, pretty);
  }
  if (command == "sockets") {
    return command_sockets(args, pretty);
  }
  if (command == "methods") {
    if (!args.empty()) {
      std::cerr << "error: methods takes no arguments\n";
      return 1;
    }
    return call_remote(socket_path, "hierro/methods", hierro::IpcJson {}, pretty);
  }
  if (command == "stats") {
    if (!args.empty()) {
      std::cerr << "error: stats takes no arguments\n";
      return 1;
    }
    return call_remote(socket_path, "render/stats", hierro::IpcJson {}, pretty);
  }
  if (command == "graph") {
    if (!args.empty()) {
      std::cerr << "error: graph takes no arguments\n";
      return 1;
    }
    return call_remote(socket_path, "render/graph", hierro::IpcJson {}, pretty);
  }
  if (command == "reload") {
    return command_reload(socket_path, args, pretty);
  }
  if (command == "quality") {
    if (args.size() != 1) {
      std::cerr << "error: quality requires <low|medium|high>\n";
      return 1;
    }
    hierro::IpcJson params;
    params["preset"] = args[0];
    return call_remote(socket_path, "render/set_quality", params, pretty);
  }
  if (command == "scale") {
    if (args.size() != 1) {
      std::cerr << "error: scale requires <float>\n";
      return 1;
    }
    double scale = 0.0;
    if (!parse_double(args[0], scale)) {
      std::cerr << "error: invalid scale value: " << args[0] << '\n';
      return 1;
    }
    hierro::IpcJson params;
    params["scale"] = scale;
    return call_remote(socket_path, "render/set_scale", params, pretty);
  }
  if (command == "screenshot") {
    return command_screenshot(socket_path, args, pretty);
  }
  if (command == "bench") {
    return command_bench(socket_path, args, pretty);
  }
  if (command == "resize") {
    return command_resize(socket_path, args, pretty);
  }
  if (command == "step") {
    return command_step(socket_path, args, pretty);
  }
  if (command == "key") {
    return command_key(socket_path, args, pretty);
  }
  if (command == "click") {
    return command_click(socket_path, args, pretty);
  }
  if (command == "move") {
    return command_move(socket_path, args, pretty);
  }
  if (command == "text") {
    return command_text(socket_path, args, pretty);
  }
  if (command == "save-scene") {
    return command_save_scene(socket_path, args, pretty);
  }
  if (command == "load-scene") {
    return command_load_scene(socket_path, args, pretty);
  }
  if (command == "quit") {
    if (!args.empty()) {
      std::cerr << "error: quit takes no arguments\n";
      return 1;
    }
    return call_remote(socket_path, "app/quit", hierro::IpcJson {}, pretty);
  }
  std::cerr << "error: unknown subcommand: " << command << '\n';
  print_usage();
  return 1;
}
