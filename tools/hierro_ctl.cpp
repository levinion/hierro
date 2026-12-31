#include "hierro/ipc.hpp"

#include <algorithm>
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
  std::cerr << "usage: hierro-ctl [--socket <path>] <method> [json_params]\n";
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

} // namespace

int main(int argc, char** argv) {
  std::optional<std::string> socket_path;
  int index = 1;
  while (index < argc) {
    const std::string_view arg(argv[index]);
    if (arg == "--help" || arg == "-h") {
      print_usage();
      return 0;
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
  const std::string method = argv[index++];
  std::string params_text = "{}";
  if (index < argc) {
    params_text = argv[index++];
  }
  if (index < argc) {
    print_usage();
    return 1;
  }

  hierro::IpcJson params;
  if (auto error = glz::read_json(params, params_text); error) {
    std::cerr << "error: invalid json_params: " << params_text << '\n';
    return 1;
  }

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
  const auto encoded = glz::write_json(*result);
  if (!encoded) {
    std::cerr << "error: failed to serialize result\n";
    return 1;
  }
  std::cout << *encoded << '\n';
  return 0;
}
