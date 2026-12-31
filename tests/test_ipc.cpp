#include "hierro/ipc.hpp"
#include "hierro/core/unique_fd.hpp"

#include "check.hpp"
#include "test_runner.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <glaze/json/generic.hpp>
#include <poll.h>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

std::string socket_path(std::string_view name) {
  return "/tmp/hierro-ipc-test-" + std::to_string(::getpid()) + "-"
    + std::string(name) + ".sock";
}

void remove_socket(const std::string& path) {
  std::error_code error;
  std::filesystem::remove(path, error);
}

class Driver {
public:
  explicit Driver(hierro::IpcServer& server)
    : thread_([this, &server] {
        while (!this->stop_.load()) {
          server.poll_once(5);
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
      }) {}

  ~Driver() {
    this->stop_.store(true);
    this->thread_.join();
  }

  Driver(const Driver&) = delete;
  Driver& operator=(const Driver&) = delete;

private:
  std::atomic<bool> stop_ { false };
  std::thread thread_;
};

hierro::UniqueFd raw_connect(std::string_view path) {
  hierro::UniqueFd connection(::socket(AF_UNIX, SOCK_STREAM, 0));
  if (!connection.valid()) {
    return connection;
  }

  sockaddr_un address {};
  address.sun_family = AF_UNIX;
  std::memcpy(address.sun_path, path.data(), path.size());
  address.sun_path[path.size()] = '\0';
  if (::connect(connection.get(), reinterpret_cast<sockaddr*>(&address), sizeof(address)) == -1) {
    connection.reset();
  }
  return connection;
}

std::string raw_read_line(int fd, int timeout_ms) {
  std::string result;
  while (true) {
    pollfd pfd { fd, POLLIN, 0 };
    if (::poll(&pfd, 1, timeout_ms) <= 0) {
      return {};
    }
    char buffer[1024];
    const auto n = ::read(fd, buffer, sizeof(buffer));
    if (n <= 0) {
      return {};
    }
    result.append(buffer, static_cast<std::size_t>(n));
    if (const auto newline = result.find('\n'); newline != std::string::npos) {
      result.resize(newline);
      return result;
    }
  }
}

void register_base_methods(hierro::IpcServer& server) {
  server.register_method("ping", [](const hierro::IpcJson&) {
    return hierro::StatusOr<hierro::IpcJson>(hierro::IpcJson {
      { "pong", true },
      { "version", "hierro-ipc-test" },
    });
  });
  server.register_method("echo", [](const hierro::IpcJson& params) {
    return hierro::StatusOr<hierro::IpcJson>(params);
  });
  server.register_method("methods", [&server](const hierro::IpcJson&) {
    hierro::IpcJson::array_t names;
    for (auto& name : server.methods()) {
      names.emplace_back(std::move(name));
    }
    return hierro::StatusOr<hierro::IpcJson>(hierro::IpcJson(std::move(names)));
  });
}

hierro::Status run_sync_methods() {
  const auto path = socket_path("sync");
  remove_socket(path);

  hierro::IpcServer server;
  HIERRO_RETURN_IF_ERROR(server.listen(path));
  register_base_methods(server);
  Driver driver(server);

  auto client = hierro::IpcClient::connect(path);
  test::check(client.has_value(), "IpcClient::connect reaches a listening server");
  if (!client) {
    return std::unexpected(client.error());
  }
  test::check(
    client->connected() && client->fd() >= 0,
    "a connected client exposes a valid socket fd"
  );

  const auto ping = client->call("ping");
  test::check(
    ping && ping->is_object() && (*ping)["pong"].is_boolean()
      && (*ping)["pong"].get<bool>()
      && (*ping)["version"].get<std::string>() == "hierro-ipc-test",
    "sync ping returns a structured result"
  );

  const auto echo = client->call("echo", hierro::IpcJson { { "value", 42 } });
  test::check(
    echo && (*echo)["value"].get<double>() == 42.0,
    "sync echo forwards params"
  );

  const auto methods = client->call("methods");
  bool has_ping = false;
  bool has_echo = false;
  bool has_methods = false;
  if (methods && methods->is_array()) {
    for (const auto& name : methods->get<hierro::IpcJson::array_t>()) {
      if (!name.is_string()) {
        continue;
      }
      const auto& text = name.get<std::string>();
      has_ping = has_ping || text == "ping";
      has_echo = has_echo || text == "echo";
      has_methods = has_methods || text == "methods";
    }
  }
  test::check(
    has_ping && has_echo && has_methods,
    "IpcServer::methods lists registered methods"
  );
  return hierro::Ok();
}

hierro::Status run_unknown_method() {
  const auto path = socket_path("unknown");
  remove_socket(path);

  hierro::IpcServer server;
  HIERRO_RETURN_IF_ERROR(server.listen(path));
  register_base_methods(server);
  Driver driver(server);

  auto client = hierro::IpcClient::connect(path);
  test::check(client.has_value(), "client connects for unknown method test");
  if (!client) {
    return std::unexpected(client.error());
  }

  const auto result = client->call("does.not.exist");
  test::check(
    !result && result.error().message.find("unknown method") != std::string::npos,
    "unknown method returns an error response"
  );
  return hierro::Ok();
}

hierro::Status run_malformed_json() {
  const auto path = socket_path("malformed");
  remove_socket(path);

  hierro::IpcServer server;
  HIERRO_RETURN_IF_ERROR(server.listen(path));
  register_base_methods(server);
  Driver driver(server);

  auto raw = raw_connect(path);
  test::check(raw.valid(), "raw fixture connects to the IPC server");
  if (!raw.valid()) {
    return hierro::Ok();
  }
  constexpr std::string_view malformed = "{not valid json}\n";
  const auto sent = ::send(raw.get(), malformed.data(), malformed.size(), 0);
  test::check(
    sent == static_cast<ssize_t>(malformed.size()),
    "malformed request bytes were sent"
  );
  const auto line = raw_read_line(raw.get(), 2000);
  raw.reset();

  hierro::IpcJson response;
  const bool parsed = line.empty() ? false : !glz::read_json(response, line);
  test::check(
    parsed && response.is_object() && response["ok"].is_boolean()
      && !response["ok"].get<bool>() && response["error"].is_string(),
    "malformed JSON receives an error response"
  );

  auto client = hierro::IpcClient::connect(path);
  test::check(client.has_value(), "a client can connect after malformed JSON");
  if (client) {
    const auto ping = client->call("ping");
    test::check(
      ping && (*ping)["pong"].get<bool>(),
      "server stays healthy after malformed JSON"
    );
  }
  return hierro::Ok();
}

hierro::Status run_async_reply() {
  const auto path = socket_path("async");
  remove_socket(path);

  hierro::IpcServer server;
  HIERRO_RETURN_IF_ERROR(server.listen(path));
  server.register_async_method(
    "async.echo",
    [](const hierro::IpcJson& params, hierro::IpcReplyFn reply) {
      std::thread([params, reply = std::move(reply)]() mutable {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        reply(hierro::IpcJson { { "echo", params } });
      }).detach();
    }
  );
  Driver driver(server);

  auto client = hierro::IpcClient::connect(path);
  test::check(client.has_value(), "client connects for async method test");
  if (!client) {
    return std::unexpected(client.error());
  }
  const auto result = client->call("async.echo", hierro::IpcJson { { "value", 42 } });
  test::check(
    result && (*result)["echo"]["value"].get<double>() == 42.0,
    "async method delivers a delayed reply"
  );
  return hierro::Ok();
}

hierro::Status run_events() {
  const auto path = socket_path("events");
  remove_socket(path);

  hierro::IpcServer server;
  HIERRO_RETURN_IF_ERROR(server.listen(path));
  register_base_methods(server);
  server.register_method("subscribe", [&server](const hierro::IpcJson& params) {
    std::vector<std::string> events;
    if (const auto* object = params.get_if<hierro::IpcJson::object_t>()) {
      if (const auto it = object->find("events"); it != object->end()) {
        if (const auto* list = it->second.get_if<hierro::IpcJson::array_t>()) {
          for (const auto& event : *list) {
            if (event.is_string()) {
              events.push_back(event.get<std::string>());
            }
          }
        }
      }
    }
    if (events.empty()) {
      return hierro::StatusOr<hierro::IpcJson>(
        hierro::InvalidArgument("missing events")
      );
    }
    server.subscribe(server.current_client_id(), events);
    hierro::IpcJson::array_t subscribed;
    for (auto& event : events) {
      subscribed.emplace_back(std::move(event));
    }
    return hierro::StatusOr<hierro::IpcJson>(hierro::IpcJson {
      { "subscribed", hierro::IpcJson(std::move(subscribed)) },
    });
  });
  Driver driver(server);

  auto subscribed = hierro::IpcClient::connect(path);
  auto wildcard = hierro::IpcClient::connect(path);
  auto plain = hierro::IpcClient::connect(path);
  test::check(
    subscribed.has_value() && wildcard.has_value() && plain.has_value(),
    "three clients connect for event test"
  );
  if (!subscribed || !wildcard || !plain) {
    return hierro::Ok();
  }

  const auto result = subscribed->call(
    "subscribe",
    hierro::IpcJson { { "events", hierro::IpcJson { "alpha" } } }
  );
  test::check(result.has_value(), "client subscribes to a named event");
  test::check(
    server.has_event_subscribers("alpha") && !server.has_event_subscribers("beta"),
    "has_event_subscribers reports named subscriptions"
  );

  const auto wildcard_result = wildcard->call(
    "subscribe",
    hierro::IpcJson { { "events", hierro::IpcJson { "*" } } }
  );
  test::check(wildcard_result.has_value(), "client subscribes to all events");
  test::check(
    server.has_event_subscribers("beta"),
    "a wildcard subscription matches any event"
  );

  test::check(plain->call("ping").has_value(), "plain client stays unsubscribed");

  server.publish_event("alpha", hierro::IpcJson { { "value", 1 } });

  const auto alpha = subscribed->read_event();
  test::check(
    alpha && (*alpha)["event"].get<std::string>() == "alpha"
      && (*alpha)["data"]["value"].get<double>() == 1.0,
    "subscribed client receives the published event"
  );
  const auto star = wildcard->read_event();
  test::check(
    star && (*star)["event"].get<std::string>() == "alpha",
    "wildcard client receives the published event"
  );

  plain->set_timeout(100);
  const auto plain_event = plain->read_event();
  test::check(
    !plain_event,
    "unsubscribed client does not receive the published event"
  );
  return hierro::Ok();
}

hierro::Status run_socket_cleanup() {
  const auto path = socket_path("cleanup");
  remove_socket(path);
  {
    hierro::IpcServer server;
    HIERRO_RETURN_IF_ERROR(server.listen(path));
    test::check(std::filesystem::exists(path), "listen creates the socket file");
    test::check(
      server.fd() >= 0 && server.path() == path,
      "IpcServer exposes its listen fd and path"
    );
  }
  test::check(
    !std::filesystem::exists(path),
    "IpcServer destruction removes the socket file"
  );
  return hierro::Ok();
}

hierro::Status run_socket_live_and_stale() {
  const auto live_path = socket_path("live");
  remove_socket(live_path);
  {
    hierro::IpcServer first;
    HIERRO_RETURN_IF_ERROR(first.listen(live_path));

    hierro::IpcServer second;
    const auto second_listen = second.listen(live_path);
    test::check(
      !second_listen && second_listen.error().code == hierro::Code::IoError,
      "listen refuses a socket already served by a live process"
    );
    test::check(
      std::filesystem::exists(live_path),
      "refused listen leaves the live socket path intact"
    );
    test::check(
      second.path() != live_path,
      "refused server does not claim the live path"
    );
    auto client = hierro::IpcClient::connect(live_path);
    test::check(client.has_value(), "the original live server still accepts clients");
  }
  test::check(
    !std::filesystem::exists(live_path),
    "destroying the live server removes its socket path"
  );

  const auto stale_path = socket_path("stale");
  remove_socket(stale_path);
  {
    hierro::UniqueFd fd(::socket(AF_UNIX, SOCK_STREAM, 0));
    test::check(fd.valid(), "stale socket fixture opens a socket");
    if (fd.valid()) {
      sockaddr_un address {};
      address.sun_family = AF_UNIX;
      std::memcpy(address.sun_path, stale_path.data(), stale_path.size());
      address.sun_path[stale_path.size()] = '\0';
      const bool bound =
        ::bind(fd.get(), reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0;
      test::check(bound, "stale socket fixture is bound");
    }
  }
  test::check(
    std::filesystem::exists(stale_path),
    "closed fixture leaves a stale socket file behind"
  );

  {
    hierro::IpcServer replacement;
    const auto listen_status = replacement.listen(stale_path);
    test::check(
      listen_status.has_value(),
      "listen replaces a stale socket left by a dead process"
    );
  }
  remove_socket(live_path);
  remove_socket(stale_path);
  return hierro::Ok();
}

} // namespace

int suite_ipc() {
  HIERRO_EXIT_IF_ERROR(run_sync_methods());
  HIERRO_EXIT_IF_ERROR(run_unknown_method());
  HIERRO_EXIT_IF_ERROR(run_malformed_json());
  HIERRO_EXIT_IF_ERROR(run_async_reply());
  HIERRO_EXIT_IF_ERROR(run_events());
  HIERRO_EXIT_IF_ERROR(run_socket_cleanup());
  HIERRO_EXIT_IF_ERROR(run_socket_live_and_stale());
  return 0;
}

int suite_remote();

int main(int argc, char** argv) {
  const std::array<test::Suite, 2> suites {{
    { "ipc", suite_ipc },
    { "remote", suite_remote },
  }};
  return test::run_suites(suites, argc, argv);
}
