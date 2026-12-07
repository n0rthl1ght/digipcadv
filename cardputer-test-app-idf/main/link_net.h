#pragma once

#include <cstddef>
#include <cstdint>

namespace cardputer_test {

// Two transports for the link battle protocol (`digiadv_link.h`). Both speak the
// same frames; only the wire differs.
//
//   ESP-NOW  — two Cardputers in the same room, no router, no IP. Fixed channel,
//              broadcast discovery, then unicast. This is the "quick fight with
//              the person next to you" path.
//   TCP      — a relay on the internet forwards raw frames between the two
//              devices. This is the "fight someone at a distance" path.
//
// Only one is active at a time: the local path parks the radio on a fixed
// channel, the internet path joins an access point, and a radio cannot do both.

// --- local radio -----------------------------------------------------------

// Brings up Wi-Fi in station mode without joining a network and starts ESP-NOW
// on `channel`. Both players must pick the same channel.
bool espnow_start(std::uint8_t channel);
void espnow_stop();
bool espnow_send(const std::uint8_t* data, std::size_t len);
// Returns the length of one queued frame, or 0.
std::size_t espnow_poll(std::uint8_t* out, std::size_t cap);
// Set once a peer has been heard, so the screen can say who we found.
bool espnow_peer_seen();
void espnow_peer_text(char* out, std::size_t cap);

// --- internet -------------------------------------------------------------

struct WifiAccessPoint {
  char ssid[33] = {0};
  std::int8_t rssi = 0;
  bool secured = false;
};

// Synchronous bounded scan of nearby Wi-Fi access points. Returns false on a
// radio/scan error; `count` is the number copied, up to `capacity`.
bool wifi_scan(WifiAccessPoint* out, std::size_t capacity, std::size_t* count);

// Joins an access point. Returns false on a bad password or a timeout.
bool wifi_join(const char* ssid, const char* password, int timeout_ms);
bool wifi_joined();
bool wifi_local_ip(char* out, std::size_t cap);
void wifi_leave();

// LAN host waits for one TCP client; LAN join and internet modes connect as clients.
bool tcp_listen(std::uint16_t port);
bool tcp_start(const char* host, std::uint16_t port, int timeout_ms);
void tcp_stop();
bool tcp_send(const std::uint8_t* data, std::size_t len);
std::size_t tcp_poll(std::uint8_t* out, std::size_t cap);
bool tcp_connected();
bool tcp_listening();

}  // namespace cardputer_test
