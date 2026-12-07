#include "link_net.h"

#include <cerrno>
#include <algorithm>
#include <cstdio>
#include <cstring>

#include <fcntl.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_now.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"

namespace cardputer_test {
namespace {

constexpr const char* kTag = "digiadv-link";
constexpr std::size_t kQueueFrames = 8;
constexpr std::size_t kFrameCap = 250;
constexpr std::size_t kTcpTxCap = kFrameCap * 4;

constexpr std::uint8_t kBroadcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

// One queue per transport. The radio task writes, the main loop reads; the
// critical section is only there to keep the indices consistent.
struct FrameQueue {
  std::uint8_t data[kQueueFrames][kFrameCap];
  std::uint16_t len[kQueueFrames];
  std::uint8_t head = 0;
  std::uint8_t tail = 0;
  portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;

  void push(const std::uint8_t* frame, std::size_t size) {
    if (size == 0 || size > kFrameCap) return;
    taskENTER_CRITICAL(&lock);
    const std::uint8_t next = static_cast<std::uint8_t>((head + 1) % kQueueFrames);
    if (next != tail) {
      memcpy(data[head], frame, size);
      len[head] = static_cast<std::uint16_t>(size);
      head = next;
    }
    taskEXIT_CRITICAL(&lock);
  }

  std::size_t pop(std::uint8_t* out, std::size_t cap) {
    std::size_t got = 0;
    taskENTER_CRITICAL(&lock);
    if (tail != head) {
      got = len[tail] <= cap ? len[tail] : 0;
      if (got > 0) memcpy(out, data[tail], got);
      tail = static_cast<std::uint8_t>((tail + 1) % kQueueFrames);
    }
    taskEXIT_CRITICAL(&lock);
    return got;
  }
};

FrameQueue g_esp_queue;
FrameQueue g_tcp_queue;
std::uint8_t g_tcp_staging[kFrameCap * 2] = {};
std::size_t g_tcp_staged = 0;
std::uint8_t g_tcp_tx[kTcpTxCap] = {};
std::size_t g_tcp_tx_staged = 0;
std::size_t g_tcp_tx_sent = 0;

bool g_esp_started = false;
bool g_esp_peer_known = false;
bool g_esp_unicast_peer_added = false;
std::uint8_t g_esp_channel = 0;
std::uint8_t g_esp_peer[6] = {0};

bool g_wifi_up = false;
int g_sock = -1;
int g_tcp_listener = -1;
bool g_tcp_up = false;

void format_mac(const std::uint8_t* mac, char* out, std::size_t cap) {
  snprintf(out, cap, "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4],
           mac[5]);
}

bool flush_tcp_tx() {
  if (!g_tcp_up || g_sock < 0) return false;
  while (g_tcp_tx_sent < g_tcp_tx_staged) {
    const int sent = ::send(g_sock, g_tcp_tx + g_tcp_tx_sent,
                            g_tcp_tx_staged - g_tcp_tx_sent, 0);
    if (sent > 0) {
      g_tcp_tx_sent += static_cast<std::size_t>(sent);
      continue;
    }
    if (sent < 0 && errno == EINTR) continue;
    if (sent < 0 && (errno == EWOULDBLOCK || errno == EAGAIN)) return true;
    g_tcp_up = false;
    return false;
  }
  g_tcp_tx_staged = 0;
  g_tcp_tx_sent = 0;
  return true;
}

// --- ESP-NOW ---------------------------------------------------------------

void esp_recv(const esp_now_recv_info_t* info, const std::uint8_t* data, int len) {
  if (info == nullptr || data == nullptr || len <= 0) return;
  // A broadcast hello is how the guest learns the host's address; afterwards the
  // host answers unicast. Learning from every sender keeps it simple and is
  // harmless because only one peer is expected.
  if (info->src_addr != nullptr) {
    memcpy(g_esp_peer, info->src_addr, 6);
    g_esp_peer_known = true;
  }
  g_esp_queue.push(data, static_cast<std::size_t>(len));
}

void esp_sent(const std::uint8_t* mac, esp_now_send_status_t status) {
  if (status != ESP_NOW_SEND_SUCCESS) {
    ESP_LOGD(kTag, "esp-now send failed");
  }
  (void)mac;
}

bool ensure_netif() {
  // Both calls are idempotent; the M5 stack may have done part of this already.
  esp_err_t err = esp_netif_init();
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return false;
  err = esp_event_loop_create_default();
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return false;
  // esp_wifi_start() alone does not create the station interface or start DHCP.
  // Without this netif, association may succeed but the IP polling in wifi_join()
  // can only time out, which looked exactly like a bad password to the UI.
  if (esp_netif_get_handle_from_ifkey("WIFI_STA_DEF") == nullptr &&
      esp_netif_create_default_wifi_sta() == nullptr) return false;
  return true;
}

bool associated_with_ssid(const char* ssid) {
  if (ssid == nullptr || ssid[0] == '\0') return false;
  wifi_ap_record_t ap{};
  if (esp_wifi_sta_get_ap_info(&ap) != ESP_OK) return false;
  if (strncmp(reinterpret_cast<const char*>(ap.ssid), ssid, sizeof(ap.ssid)) != 0)
    return false;
  esp_netif_t* netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  if (netif == nullptr) return false;
  esp_netif_ip_info_t ip{};
  return esp_netif_get_ip_info(netif, &ip) == ESP_OK && ip.ip.addr != 0;
}

}  // namespace

bool espnow_start(std::uint8_t channel) {
  if (g_esp_started) espnow_stop();
  if (!ensure_netif()) return false;

  wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
  if (esp_wifi_init(&cfg) != ESP_OK) return false;
  esp_wifi_set_storage(WIFI_STORAGE_RAM);
  if (esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK) { esp_wifi_deinit(); return false; }
  if (esp_wifi_start() != ESP_OK) { esp_wifi_deinit(); return false; }
  // No router: the two devices only have to agree on a channel.
  if (esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE) != ESP_OK) {
    esp_wifi_stop();
    esp_wifi_deinit();
    return false;
  }
  esp_wifi_set_ps(WIFI_PS_NONE);   // latency matters more than power here

  if (esp_now_init() != ESP_OK) {
    esp_wifi_stop();
    esp_wifi_deinit();
    return false;
  }
  esp_now_register_recv_cb(esp_recv);
  esp_now_register_send_cb(esp_sent);

  esp_now_peer_info_t peer{};
  memcpy(peer.peer_addr, kBroadcast, 6);
  peer.channel = channel;
  peer.encrypt = false;
  if (esp_now_add_peer(&peer) != ESP_OK) {
    esp_now_deinit();
    esp_wifi_stop();
    esp_wifi_deinit();
    return false;
  }

  g_esp_peer_known = false;
  g_esp_unicast_peer_added = false;
  g_esp_channel = channel;
  g_esp_started = true;
  ESP_LOGI(kTag, "esp-now up on channel %u", static_cast<unsigned>(channel));
  return true;
}

void espnow_stop() {
  if (!g_esp_started) return;
  if (g_esp_unicast_peer_added) esp_now_del_peer(g_esp_peer);
  esp_now_del_peer(kBroadcast);
  esp_now_unregister_recv_cb();
  esp_now_unregister_send_cb();
  esp_now_deinit();
  esp_wifi_stop();
  esp_wifi_deinit();
  g_esp_started = false;
  g_esp_peer_known = false;
  g_esp_unicast_peer_added = false;
  g_esp_channel = 0;
}

bool espnow_send(const std::uint8_t* data, std::size_t len) {
  if (!g_esp_started || data == nullptr || len == 0 || len > kFrameCap) return false;
  // Until the host hears an ack it has nobody to address, so it broadcasts; the
  // guest always answers the address it just learned. ESP-NOW requires an
  // explicit peer-table entry for unicast TX; learning a source MAC in the RX
  // callback alone is not enough (the send would fail with NOT_FOUND).
  const std::uint8_t* dest = g_esp_peer_known ? g_esp_peer : kBroadcast;
  if (g_esp_peer_known && !g_esp_unicast_peer_added) {
    esp_now_peer_info_t peer{};
    memcpy(peer.peer_addr, g_esp_peer, sizeof(g_esp_peer));
    peer.channel = g_esp_channel;
    peer.encrypt = false;
    const esp_err_t err = esp_now_add_peer(&peer);
    if (err != ESP_OK && err != ESP_ERR_ESPNOW_EXIST) {
      ESP_LOGW(kTag, "could not add unicast peer: %s", esp_err_to_name(err));
      return false;
    }
    g_esp_unicast_peer_added = true;
  }
  return esp_now_send(dest, data, len) == ESP_OK;
}

std::size_t espnow_poll(std::uint8_t* out, std::size_t cap) { return g_esp_queue.pop(out, cap); }

bool espnow_peer_seen() { return g_esp_peer_known; }

void espnow_peer_text(char* out, std::size_t cap) {
  if (out == nullptr || cap == 0) return;
  if (!g_esp_peer_known) {
    snprintf(out, cap, "no peer yet");
    return;
  }
  format_mac(g_esp_peer, out, cap);
}

// --- internet -------------------------------------------------------------

bool wifi_scan(WifiAccessPoint* out, std::size_t capacity, std::size_t* count) {
  if (out == nullptr || capacity == 0 || count == nullptr) return false;
  *count = 0;
  if (g_esp_started) espnow_stop();
  if (g_wifi_up) wifi_leave();
  if (!ensure_netif()) return false;

  bool initialized = false;
  bool started = false;
  bool ok = false;
  const wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
  if (esp_wifi_init(&cfg) != ESP_OK) goto cleanup;
  initialized = true;
  if (esp_wifi_set_storage(WIFI_STORAGE_RAM) != ESP_OK ||
      esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK ||
      esp_wifi_start() != ESP_OK) goto cleanup;
  started = true;
  esp_wifi_set_ps(WIFI_PS_NONE);
  if (esp_wifi_scan_start(nullptr, true) != ESP_OK) goto cleanup;

  {
    std::uint16_t found = 0;
    if (esp_wifi_scan_get_ap_num(&found) != ESP_OK) goto cleanup;
    wifi_ap_record_t records[16]{};
    std::uint16_t copied = static_cast<std::uint16_t>(
        std::min<std::size_t>({found, capacity, sizeof(records) / sizeof(records[0])}));
    if (copied != 0 && esp_wifi_scan_get_ap_records(&copied, records) != ESP_OK) goto cleanup;
    for (std::uint16_t i = 0; i < copied; ++i) {
      if (records[i].ssid[0] == '\0') continue;
      WifiAccessPoint& result = out[*count];
      std::memset(&result, 0, sizeof(result));
      std::memcpy(result.ssid, records[i].ssid, sizeof(records[i].ssid));
      result.ssid[sizeof(result.ssid) - 1] = '\0';
      result.rssi = records[i].rssi;
      result.secured = records[i].authmode != WIFI_AUTH_OPEN;
      ++*count;
    }
    ok = true;
  }

cleanup:
  if (started) esp_wifi_stop();
  if (initialized) esp_wifi_deinit();
  return ok;
}

bool wifi_join(const char* ssid, const char* password, int timeout_ms) {
  if (ssid == nullptr || ssid[0] == '\0') return false;
  // Connecting to the already selected network should be a no-op. Tearing down
  // and reinitializing the station here made the saved-network menu fail on a
  // second connect even though scan-and-select had just succeeded.
  if (g_wifi_up && associated_with_ssid(ssid)) return true;
  if (g_wifi_up) wifi_leave();
  if (!ensure_netif()) return false;

  wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
  if (esp_wifi_init(&cfg) != ESP_OK) return false;
  esp_wifi_set_storage(WIFI_STORAGE_RAM);
  if (esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK) { esp_wifi_deinit(); return false; }

  wifi_config_t wc{};
  strncpy(reinterpret_cast<char*>(wc.sta.ssid), ssid, sizeof(wc.sta.ssid) - 1);
  if (password != nullptr && password[0] != '\0') {
    strncpy(reinterpret_cast<char*>(wc.sta.password), password, sizeof(wc.sta.password) - 1);
    // This is the minimum accepted AP auth mode, not a request for a specific
    // algorithm. Keep OPEN as the threshold so WPA2/WPA3 and mixed-mode APs work.
    wc.sta.threshold.authmode = WIFI_AUTH_OPEN;
  } else {
    wc.sta.threshold.authmode = WIFI_AUTH_OPEN;
  }

  if (esp_wifi_set_config(WIFI_IF_STA, &wc) != ESP_OK) { esp_wifi_deinit(); return false; }
  if (esp_wifi_start() != ESP_OK) { esp_wifi_deinit(); return false; }
  esp_wifi_set_ps(WIFI_PS_NONE);

  const esp_err_t connect = esp_wifi_connect();
  if (connect != ESP_OK) {
    esp_wifi_stop();
    esp_wifi_deinit();
    return false;
  }

  // Require both association to the requested SSID and DHCP. A stale IP from a
  // previous lease alone must not be mistaken for a successful join.
  const int steps = timeout_ms / 100;
  for (int i = 0; i < steps; ++i) {
    if (associated_with_ssid(ssid)) {
      g_wifi_up = true;
      return true;
    }
    vTaskDelay(pdMS_TO_TICKS(100));
  }
  esp_wifi_disconnect();
  esp_wifi_stop();
  esp_wifi_deinit();
  return false;
}

bool wifi_joined() {
  if (!g_wifi_up) return false;
  wifi_ap_record_t ap{};
  // g_wifi_up means DHCP completed once; also check the live association so the
  // Home badge turns OFF if the access point drops after a successful join.
  return esp_wifi_sta_get_ap_info(&ap) == ESP_OK;
}

bool wifi_local_ip(char* out, std::size_t cap) {
  if (out == nullptr || cap == 0 || !wifi_joined()) return false;
  esp_netif_t* netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  if (netif == nullptr) return false;
  esp_netif_ip_info_t info{};
  if (esp_netif_get_ip_info(netif, &info) != ESP_OK) return false;
  return inet_ntop(AF_INET, &info.ip, out, cap) != nullptr;
}

void wifi_leave() {
  tcp_stop();
  if (!g_wifi_up) return;
  esp_wifi_disconnect();
  esp_wifi_stop();
  esp_wifi_deinit();
  g_wifi_up = false;
}

bool tcp_start(const char* host, std::uint16_t port, int timeout_ms) {
  tcp_stop();
  if (host == nullptr || host[0] == '\0' || port == 0) return false;

  g_sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (g_sock < 0) return false;

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) {
    // A hostname would need DNS; the relay address is meant to be an IP so the
    // device does not depend on a resolver being up.
    ESP_LOGW(kTag, "relay address must be an IP: %s", host);
    ::close(g_sock);
    g_sock = -1;
    return false;
  }
  if (::connect(g_sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
    ::close(g_sock);
    g_sock = -1;
    return false;
  }
  // Non-blocking from here on so the game loop never stalls on a slow peer.
  const int flags = fcntl(g_sock, F_GETFL, 0);
  fcntl(g_sock, F_SETFL, flags | O_NONBLOCK);
  g_tcp_up = true;
  (void)timeout_ms;   // connect() above already applied the socket default
  ESP_LOGI(kTag, "relay connected %s:%u", host, static_cast<unsigned>(port));
  return true;
}

bool tcp_listen(std::uint16_t port) {
  tcp_stop();
  if (port == 0) return false;
  g_tcp_listener = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (g_tcp_listener < 0) return false;
  int reuse = 1;
  (void)setsockopt(g_tcp_listener, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  addr.sin_addr.s_addr = htonl(INADDR_ANY);
  if (::bind(g_tcp_listener, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
      ::listen(g_tcp_listener, 1) != 0) {
    ::close(g_tcp_listener);
    g_tcp_listener = -1;
    return false;
  }
  const int flags = fcntl(g_tcp_listener, F_GETFL, 0);
  (void)fcntl(g_tcp_listener, F_SETFL, flags | O_NONBLOCK);
  ESP_LOGI(kTag, "LAN listener ready on port %u", static_cast<unsigned>(port));
  return true;
}

void tcp_stop() {
  if (g_sock >= 0) {
    ::close(g_sock);
    g_sock = -1;
  }
  if (g_tcp_listener >= 0) {
    ::close(g_tcp_listener);
    g_tcp_listener = -1;
  }
  g_tcp_up = false;
  g_tcp_staged = 0;
  g_tcp_tx_staged = 0;
  g_tcp_tx_sent = 0;
  // Frames from a previous session must not leak into the next one.
  std::uint8_t drain[kFrameCap];
  while (g_tcp_queue.pop(drain, sizeof(drain)) > 0) {
  }
}

bool tcp_connected() { return g_tcp_up; }
bool tcp_listening() { return g_tcp_listener >= 0; }

bool tcp_send(const std::uint8_t* data, std::size_t len) {
  if (!g_tcp_up || g_sock < 0 || data == nullptr || len == 0) return false;
  const std::size_t pending = g_tcp_tx_staged - g_tcp_tx_sent;
  if (len > sizeof(g_tcp_tx) - pending) return false;
  // A nonblocking stream write may accept only part of a frame or return EAGAIN.
  // Preserve the remainder and finish it on a later poll instead of declaring
  // the connection dead and leaving the peer with a truncated protocol frame.
  if (g_tcp_tx_sent != 0) {
    memmove(g_tcp_tx, g_tcp_tx + g_tcp_tx_sent, pending);
    g_tcp_tx_staged = pending;
    g_tcp_tx_sent = 0;
  }
  memcpy(g_tcp_tx + g_tcp_tx_staged, data, len);
  g_tcp_tx_staged += len;
  return flush_tcp_tx();
}

std::size_t tcp_poll(std::uint8_t* out, std::size_t cap) {
  if (!g_tcp_up && g_tcp_listener >= 0) {
    sockaddr_in peer{};
    socklen_t peer_len = sizeof(peer);
    const int accepted = ::accept(g_tcp_listener, reinterpret_cast<sockaddr*>(&peer), &peer_len);
    if (accepted >= 0) {
      g_sock = accepted;
      const int flags = fcntl(g_sock, F_GETFL, 0);
      (void)fcntl(g_sock, F_SETFL, flags | O_NONBLOCK);
      ::close(g_tcp_listener);
      g_tcp_listener = -1;
      g_tcp_up = true;
      g_tcp_staged = 0;
      g_tcp_tx_staged = 0;
      g_tcp_tx_sent = 0;
      ESP_LOGI(kTag, "LAN peer connected");
    } else if (errno != EWOULDBLOCK && errno != EAGAIN) {
      ::close(g_tcp_listener);
      g_tcp_listener = -1;
      return 0;
    } else {
      return 0;
    }
  }
  if (!g_tcp_up || g_sock < 0) return 0;
  if (!flush_tcp_tx()) return 0;
  // TCP is a stream: read what is there, then hand out whole frames. Partial
  // frames stay in the socket buffer until the rest arrives, which is why the
  // read sits in a small staging buffer.
  const int got = ::recv(g_sock, g_tcp_staging + g_tcp_staged,
                         sizeof(g_tcp_staging) - g_tcp_staged, 0);
  if (got > 0) {
    g_tcp_staged += static_cast<std::size_t>(got);
  } else if (got == 0) {
    g_tcp_up = false;
    g_tcp_staged = 0;
    return 0;
  } else if (errno != EWOULDBLOCK && errno != EAGAIN) {
    g_tcp_up = false;
    g_tcp_staged = 0;
    return 0;
  }

  // A frame is 9 + payload bytes and the payload length sits at offset 6, so the
  // length is known before the frame is complete.
  while (g_tcp_staged >= 9) {
    const std::size_t total = 9u + g_tcp_staging[6];
    if (total > sizeof(g_tcp_staging)) {
      g_tcp_staged = 0;   // nonsense length: drop the buffer rather than spin
      return 0;
    }
    if (g_tcp_staged < total) break;
    g_tcp_queue.push(g_tcp_staging, total);
    for (std::size_t i = total; i < g_tcp_staged; ++i)
      g_tcp_staging[i - total] = g_tcp_staging[i];
    g_tcp_staged -= total;
  }
  return g_tcp_queue.pop(out, cap);
}

}  // namespace cardputer_test
