// End-to-end link battle: two protocol sessions over real TCP sockets, paired by
// the relay.
//
// The host suites prove the protocol against an in-memory pipe. This proves the
// parts the pipe cannot: that the stream transport reassembles frames that arrive
// split across reads, and that the relay really does connect two independent
// devices. Everything except the wire is the same code the firmware runs.
//
// Built with the static sysroot toolchain, because sockets need libc.

#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>

#include "digiadv_link.h"

// The interface has a virtual destructor, so the compiler emits a sized delete
// call. Nothing here allocates; these exist to satisfy the linker.
void operator delete(void*) noexcept {}
void operator delete(void*, unsigned long) noexcept {}

namespace {

int failures = 0;

void check(bool cond, const char* label) {
  if (!cond) {
    ++failures;
    printf("FAIL %s\n", label);
  } else {
    printf("ok   %s\n", label);
  }
}

int connect_to(const char* host, std::uint16_t port) {
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return -1;
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  inet_pton(AF_INET, host, &addr.sin_addr);
  if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
    ::close(fd);
    return -1;
  }
  // Non-blocking, like the device transport: a blocking recv on a quiet peer
  // stops the whole game loop, which is exactly what this test must not do.
  const int flags = fcntl(fd, F_GETFL, 0);
  fcntl(fd, F_SETFL, flags | O_NONBLOCK);
  return fd;
}

// Stream transport: TCP gives bytes, not messages, so frames are reassembled by
// reading the payload length out of the header -- the same logic link_net.cpp
// uses on the device.
struct SocketTransport : digiadv::LinkTransport {
  int fd = -1;
  std::uint8_t staging[digiadv::kLinkMaxFrame * 3];
  std::size_t staged = 0;
  std::size_t sent_bytes = 0;
  std::size_t partial_reads = 0;

  bool send(const std::uint8_t* data, std::size_t len) override {
    const ssize_t put = ::send(fd, data, len, 0);
    if (put != static_cast<ssize_t>(len)) return false;
    sent_bytes += len;
    return true;
  }

  std::size_t poll(std::uint8_t* out, std::size_t cap) override {
    if (staged < sizeof(staging)) {
      const ssize_t got = ::recv(fd, staging + staged, sizeof(staging) - staged, 0);
      if (got > 0) {
        staged += static_cast<std::size_t>(got);
      } else if (got == 0) {
        return 0;
      } else if (errno != EWOULDBLOCK && errno != EAGAIN) {
        return 0;
      }
    }
    while (staged >= digiadv::kLinkOverhead) {
      const std::size_t total = digiadv::kLinkOverhead + staging[6];
      if (total > digiadv::kLinkMaxFrame) {   // nonsense length
        staged = 0;
        return 0;
      }
      if (staged < total) break;
      if (staged > total) ++partial_reads;
      const std::size_t copy = total <= cap ? total : 0;
      if (copy > 0) memcpy(out, staging, copy);
      for (std::size_t i = total; i < staged; ++i) staging[i - total] = staging[i];
      staged -= total;
      if (copy > 0) return copy;
    }
    return 0;
  }
};

const digiadv::BattleForm* fighter(const char* name) {
  const digiadv::BattleForm* f = digiadv::battle_form_by_name(name);
  if (f == nullptr || f->power == 0 || f->stage < digiadv::kFirstBattleStage) return nullptr;
  return f;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    printf("usage: %s <relay-ip> <relay-port>\n", argv[0]);
    return 2;
  }
  const std::uint16_t port = static_cast<std::uint16_t>(atoi(argv[2]));

  const int fd_host = connect_to(argv[1], port);
  const int fd_guest = connect_to(argv[1], port);
  check(fd_host >= 0 && fd_guest >= 0, "both devices reach the relay");
  if (fd_host < 0 || fd_guest < 0) return 1;

  const digiadv::BattleForm* host_form = fighter("Agumon");
  const digiadv::BattleForm* guest_form = fighter("Gabumon");
  check(host_form != nullptr && guest_form != nullptr, "both pets can fight");
  if (host_form == nullptr || guest_form == nullptr) return 1;

  digiadv::LinkSnapshot host_snap, guest_snap;
  check(digiadv::link_snapshot_for(*host_form, host_form->hp, &host_snap), "host snapshot");
  check(digiadv::link_snapshot_for(*guest_form, guest_form->hp, &guest_snap), "guest snapshot");

  SocketTransport host_tx, guest_tx;
  host_tx.fd = fd_host;
  guest_tx.fd = fd_guest;

  digiadv::LinkSession host, guest;
  digiadv::link_start(host, digiadv::LinkRole::Host, host_snap, 0xC0FFEEu);
  digiadv::link_start(guest, digiadv::LinkRole::Guest, guest_snap, 0);

  std::uint32_t now = 1;
  int steps = 0;
  for (; steps < 6000; ++steps, now += 20) {
    digiadv::link_tick(host, host_tx, now);
    digiadv::link_tick(guest, guest_tx, now);
    if (host.state == digiadv::LinkState::Battle && !host.my_action_ready) {
      digiadv::link_set_action(host, static_cast<digiadv::BattleCommand>(host.exchange_no % 3));
    }
    if (guest.state == digiadv::LinkState::Battle && !guest.my_action_ready) {
      digiadv::link_set_action(guest,
                               static_cast<digiadv::BattleCommand>((guest.exchange_no * 2) % 3));
    }
    if (host.state == digiadv::LinkState::Done && guest.state == digiadv::LinkState::Done) break;
    if (host.state == digiadv::LinkState::Failed || guest.state == digiadv::LinkState::Failed) break;
    usleep(2000);
  }

  printf("result: host=%s guest=%s after %d exchanges over the relay\n",
         digiadv::link_state_name(host.state), digiadv::link_state_name(guest.state),
         static_cast<int>(host.result.exchanges));

  check(host.state == digiadv::LinkState::Done, "host finished");
  check(guest.state == digiadv::LinkState::Done, "guest finished");
  check(host.result.won != guest.result.won, "exactly one side won");
  check(host.result.exchanges == guest.result.exchanges, "exchange counts agree");
  check(host.result.my_hp_left == guest.result.peer_hp_left, "health mirrors across the wire");
  check(host.result.exchanges > 0, "a real battle took place");

  ::close(fd_host);
  ::close(fd_guest);
  printf("socket link test %s\n", failures ? "FAILED" : "passed");
  return failures ? 1 : 0;
}
