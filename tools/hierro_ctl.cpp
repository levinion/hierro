#include "hierro/ipc.hpp"

#include <algorithm>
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
  bool pretty
) {
  auto client = connect_remote(socket_path);
  if (!client) {
    std::cerr << "error: " << client.error().message << '\n';
    return 1;
  }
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
    if (arg == "--image") {
      if (i + 1 >= args.size()) {
        std::cerr << "error: --image requires a value\n";
        return 1;
      }
      image = args[++i];
      continue;
    }
    if (arg.starts_with("--image=")) {
      image = std::string(arg.substr(std::string_view("--image=").size()));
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
  const auto read_option = [&](std::string_view arg, std::string_view name) -> std::optional<std::string> {
    if (arg == name) {
      return std::nullopt;
    }
    const std::string prefix = std::string(name) + "=";
    if (arg.starts_with(prefix)) {
      return std::string(arg.substr(prefix.size()));
    }
    return std::nullopt;
  };
  for (size_t i = 0; i < args.size(); ++i) {
    const std::string_view arg = args[i];
    if (arg == "--warmup" || arg == "--frames") {
      if (i + 1 >= args.size()) {
        std::cerr << "error: " << arg << " requires a value\n";
        return 1;
      }
      const std::string_view value = args[++i];
      uint32_t parsed = 0;
      if (!parse_u32(value, parsed)) {
        std::cerr << "error: invalid " << arg << " value: " << value << '\n';
        return 1;
      }
      if (arg == "--warmup") {
        warmup = parsed;
      } else {
        frames = parsed;
      }
      continue;
    }
    if (arg.starts_with("--warmup=") || arg.starts_with("--frames=")) {
      const std::string_view name = arg.starts_with("--warmup=") ? "--warmup" : "--frames";
      const auto value = read_option(arg, name);
      uint32_t parsed = 0;
      if (!value || !parse_u32(*value, parsed)) {
        std::cerr << "error: invalid " << name << " value\n";
        return 1;
      }
      if (name == "--warmup") {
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
