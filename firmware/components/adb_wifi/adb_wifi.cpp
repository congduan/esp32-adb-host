#include "adb_wifi.h"
#include "adb_user_settings.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_wifi_ap_get_sta_list.h"
#include "lwip/sockets.h"
#include "mdns.h"
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
static const char *TAG = "wifi";
// Bound application-level validation against ESP-IDF 5.5 SoftAP field sizes
// (esp_wifi_types_generic.h: uint8_t ssid[32], uint8_t password[64]).
static_assert(adb::kApSsidMaxLen <= sizeof(wifi_ap_config_t::ssid),
              "AP SSID limit exceeds wifi_ap_config_t::ssid");
static_assert(adb::kApPasswordMaxLen < sizeof(wifi_ap_config_t::password),
              "AP password limit leaves no NUL terminator space");
static esp_netif_t *ap_netif = nullptr;
static bool mdns_ready = false;
static bool ap_running = false;
static std::string boot_ssid;
static std::string boot_password;

static void fill_ap_config(wifi_config_t &ap, const std::string &ssid,
                           const std::string &password) {
  std::memset(&ap, 0, sizeof ap);
  const size_t ssid_len = std::min(ssid.size(), sizeof ap.ap.ssid);
  std::memcpy(ap.ap.ssid, ssid.data(), ssid_len);
  ap.ap.ssid_len = static_cast<uint8_t>(ssid_len);
  const size_t pass_len =
      std::min(password.size(), sizeof ap.ap.password - 1);
  std::memcpy(ap.ap.password, password.data(), pass_len);
  ap.ap.channel = 6;
  ap.ap.max_connection = 4;
  ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
}

void wifi_set_boot_ap_config(const std::string &ssid,
                             const std::string &password) {
  if (!adb::is_valid_ap_ssid(ssid) || !adb::is_valid_ap_password(password)) {
    ESP_LOGW(TAG, "ignoring invalid boot AP config; using Kconfig defaults");
    boot_ssid.clear();
    boot_password.clear();
    return;
  }
  boot_ssid = ssid;
  boot_password = password;
}
static void wifi_event(void *, esp_event_base_t base, int32_t id, void *data) {
  if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STACONNECTED) {
    auto *e = static_cast<wifi_event_ap_staconnected_t *>(data);
    ESP_LOGI(TAG, "station joined %02x:%02x:%02x:%02x:%02x:%02x", e->mac[0],
             e->mac[1], e->mac[2], e->mac[3], e->mac[4], e->mac[5]);
  } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STADISCONNECTED) {
    auto *e = static_cast<wifi_event_ap_stadisconnected_t *>(data);
    ESP_LOGI(TAG, "station left %02x:%02x:%02x:%02x:%02x:%02x", e->mac[0],
             e->mac[1], e->mac[2], e->mac[3], e->mac[4], e->mac[5]);
  } else if (base == IP_EVENT && id == IP_EVENT_AP_STAIPASSIGNED) {
    auto *e = static_cast<ip_event_ap_staipassigned_t *>(data);
    char buf[16];
    snprintf(buf, sizeof buf, IPSTR, IP2STR(&e->ip));
    ESP_LOGI(TAG, "lease %02x:%02x:%02x:%02x:%02x:%02x -> %s", e->mac[0],
             e->mac[1], e->mac[2], e->mac[3], e->mac[4], e->mac[5], buf);
  }
}
void wifi_start() {
  esp_err_t rc = esp_netif_init();
  if (rc != ESP_OK) {
    ESP_LOGE(TAG, "netif: %s", esp_err_to_name(rc));
    return;
  }
  rc = esp_event_loop_create_default();
  if (rc != ESP_OK && rc != ESP_ERR_INVALID_STATE)
    return;
  esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, nullptr);
  esp_event_handler_register(IP_EVENT, IP_EVENT_AP_STAIPASSIGNED, wifi_event,
                             nullptr);
  ap_netif = esp_netif_create_default_wifi_ap();
  if (!ap_netif)
    return;
  // mDNS runs on the default AP netif (CONFIG_MDNS_PREDEF_NETIF_AP=y). Start
  // it before esp_wifi_start() so the AP_START event enables the IPv4 PCB;
  // also explicitly enable below in case the interface is already up.
  if (mdns_init() == ESP_OK) {
    mdns_ready = true;
    mdns_hostname_set("esp32-adb-host");
    mdns_instance_name_set("esp32-adb-host");
  } else {
    ESP_LOGW(TAG, "mdns init failed");
  }
  wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
  if (esp_wifi_init(&cfg) != ESP_OK)
    return;
  std::string ssid = boot_ssid.empty() ? CONFIG_ADB_AP_SSID : boot_ssid;
  std::string password =
      boot_password.empty() ? CONFIG_ADB_AP_PASSWORD : boot_password;
  if (!adb::is_valid_ap_ssid(ssid)) {
    ESP_LOGW(TAG, "invalid AP SSID; using Kconfig default");
    ssid = CONFIG_ADB_AP_SSID;
    if (!adb::is_valid_ap_ssid(ssid)) {
      ESP_LOGE(TAG, "invalid Kconfig AP SSID (1-32 printable ASCII chars, "
                    "no leading/trailing spaces)");
      return;
    }
  }
  if (!adb::is_valid_ap_password(password)) {
    ESP_LOGE(TAG, "invalid AP password (must be 8-63 printable ASCII chars)");
    return;
  }
  wifi_config_t ap = {};
  fill_ap_config(ap, ssid, password);
  rc = esp_wifi_set_mode(WIFI_MODE_AP);
  if (rc == ESP_OK)
    rc = esp_wifi_set_config(WIFI_IF_AP, &ap);
  if (rc == ESP_OK)
    rc = esp_wifi_start();
  ap_running = (rc == ESP_OK);
  ESP_LOGI(TAG, "SoftAP %s: %s", ssid.c_str(), esp_err_to_name(rc));
  if (rc == ESP_OK && mdns_ready && ap_netif) {
    esp_err_t mrc = mdns_netif_action(ap_netif, MDNS_EVENT_ENABLE_IP4);
    if (mrc != ESP_OK)
      ESP_LOGW(TAG, "mdns AP enable: %s", esp_err_to_name(mrc));
  }
}

bool wifi_apply_ap_config(const std::string &ssid,
                          const std::string &password) {
  if (!ap_running) {
    ESP_LOGE(TAG, "cannot reconfigure AP: WiFi not running");
    return false;
  }
  if (!adb::is_valid_ap_ssid(ssid) || !adb::is_valid_ap_password(password)) {
    ESP_LOGE(TAG, "invalid AP credentials");
    return false;
  }
  // esp_wifi_set_config() accepts a running AP interface and stores the new
  // credentials without esp_wifi_stop()/esp_wifi_start(), so the netif and
  // mDNS service remain alive. Start from the active config to keep channel
  // and other driver-managed fields intact.
  wifi_config_t cfg = {};
  esp_err_t rc = esp_wifi_get_config(WIFI_IF_AP, &cfg);
  if (rc != ESP_OK) {
    ESP_LOGW(TAG, "get AP config: %s; using fresh defaults",
             esp_err_to_name(rc));
    std::memset(&cfg, 0, sizeof cfg);
    cfg.ap.channel = 6;
    cfg.ap.max_connection = 4;
    cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
  }
  std::memset(cfg.ap.ssid, 0, sizeof cfg.ap.ssid);
  const size_t ssid_len = std::min(ssid.size(), sizeof cfg.ap.ssid);
  std::memcpy(cfg.ap.ssid, ssid.data(), ssid_len);
  cfg.ap.ssid_len = static_cast<uint8_t>(ssid_len);
  std::memset(cfg.ap.password, 0, sizeof cfg.ap.password);
  const size_t pass_len =
      std::min(password.size(), sizeof cfg.ap.password - 1);
  std::memcpy(cfg.ap.password, password.data(), pass_len);
  rc = esp_wifi_set_config(WIFI_IF_AP, &cfg);
  if (rc != ESP_OK) {
    ESP_LOGE(TAG, "apply AP config failed: %s; old AP unchanged",
             esp_err_to_name(rc));
    return false;
  }
  ESP_LOGI(TAG, "SoftAP reconfigured to %s", ssid.c_str());
  return true;
}
std::vector<WifiClient> wifi_scan_clients() {
  std::vector<WifiClient> out;
  if (!ap_netif)
    return out;
  wifi_sta_list_t sta = {};
  if (esp_wifi_ap_get_sta_list(&sta) != ESP_OK || sta.num <= 0)
    return out;
  wifi_sta_mac_ip_list_t ip_list = {};
  if (esp_wifi_ap_get_sta_list_with_ip(&sta, &ip_list) != ESP_OK)
    return out;
  for (int i = 0; i < ip_list.num; ++i) {
    if (!ip_list.sta[i].ip.addr)
      continue;
    char buf[16];
    snprintf(buf, sizeof buf, IPSTR, IP2STR(&ip_list.sta[i].ip));
    WifiClient c;
    memcpy(c.mac, ip_list.sta[i].mac, 6);
    c.ip = buf;
    out.push_back(c);
  }
  return out;
}
bool TcpTransport::open() {
  if (fd >= 0)
    return true;
  if (cancel && cancel->load())
    return false;
  sockaddr_in addr = {};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  if (inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1)
    return false;
  fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0)
    return false;
  fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
  int rc = ::connect(fd, (sockaddr *)&addr, sizeof addr);
  if (rc < 0 && errno != EINPROGRESS) {
    close();
    return false;
  }
  if (rc < 0) {
    auto deadline = std::chrono::steady_clock::now() +
                    std::chrono::milliseconds(connect_timeout_ms);
    for (;;) {
      if (cancel && cancel->load()) {
        close();
        return false;
      }
      auto now = std::chrono::steady_clock::now();
      if (now >= deadline) {
        close();
        return false;
      }
      auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(
                     deadline - now)
                     .count();
      int slice = rem > 100 ? 100 : int(rem);
      if (slice <= 0)
        slice = 1;
      fd_set set;
      FD_ZERO(&set);
      FD_SET(fd, &set);
      timeval tv = {slice / 1000, (slice % 1000) * 1000};
      int s = select(fd + 1, nullptr, &set, nullptr, &tv);
      if (s < 0) {
        if (errno == EINTR)
          continue;
        close();
        return false;
      }
      if (s > 0)
        break;
    }
    int err = 0;
    socklen_t len = sizeof err;
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) < 0 || err) {
      close();
      return false;
    }
  }
  return true;
}
void TcpTransport::close() {
  if (fd >= 0) {
    ::close(fd);
    fd = -1;
  }
}
int TcpTransport::io(void *b, size_t n, int ms, bool wr) {
  if (fd < 0 || ms < 0)
    return -1;
  auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  for (;;) {
    if (cancel && cancel->load()) {
      close();
      return -1;
    }
    auto now = std::chrono::steady_clock::now();
    auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(
                   deadline - now)
                   .count();
    if (ms > 0 && rem <= 0)
      return 0;
    int slice = ms == 0 ? 0 : (rem > 100 ? 100 : int(rem));
    if (ms > 0 && slice <= 0)
      return 0;
    fd_set s;
    FD_ZERO(&s);
    FD_SET(fd, &s);
    timeval tv = {slice / 1000, (slice % 1000) * 1000};
    int rc = select(fd + 1, wr ? nullptr : &s, wr ? &s : nullptr, nullptr, &tv);
    if (rc < 0)
      return -1;
    if (rc == 0) {
      if (ms == 0 || std::chrono::steady_clock::now() >= deadline)
        return 0;
      continue;
    }
    int r = wr ? send(fd, b, n, 0) : recv(fd, b, n, 0);
    if (r <= 0) {
      close();
      return -1;
    }
    return r;
  }
}

bool wifi_mdns_ready() { return mdns_ready; }

std::vector<MdnsService> wifi_mdns_query(const std::string &service,
                                         const std::string &proto,
                                         uint32_t timeout_ms,
                                         size_t max_results) {
  std::vector<MdnsService> out;
  if (!mdns_ready)
    return out;
  mdns_result_t *results = nullptr;
  esp_err_t rc = mdns_query_ptr(service.c_str(), proto.c_str(), timeout_ms,
                                max_results, &results);
  if (rc != ESP_OK || !results)
    return out;
  for (mdns_result_t *r = results; r; r = r->next) {
    MdnsService s;
    s.instance = r->instance_name ? r->instance_name : "";
    s.hostname = r->hostname ? r->hostname : "";
    s.port = r->port;
    for (mdns_ip_addr_t *a = r->addr; a; a = a->next) {
      if (a->addr.type == ESP_IPADDR_TYPE_V4) {
        char buf[16];
        snprintf(buf, sizeof buf, IPSTR, IP2STR(&a->addr.u_addr.ip4));
        s.ip = buf;
        break;
      }
    }
    if (s.ip.empty())
      continue;
    out.push_back(std::move(s));
  }
  mdns_query_results_free(results);
  return out;
}
