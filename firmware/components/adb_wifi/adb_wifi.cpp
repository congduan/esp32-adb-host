#include "adb_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "lwip/sockets.h"
#include <cerrno>
#include <cstring>
#include <fcntl.h>
void wifi_start() {
  esp_err_t rc = esp_netif_init();
  if (rc != ESP_OK) {
    ESP_LOGE("wifi", "netif: %s", esp_err_to_name(rc));
    return;
  }
  rc = esp_event_loop_create_default();
  if (rc != ESP_OK && rc != ESP_ERR_INVALID_STATE)
    return;
  if (!esp_netif_create_default_wifi_ap())
    return;
  wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
  if (esp_wifi_init(&cfg) != ESP_OK)
    return;
  wifi_config_t ap = {};
  strncpy((char *)ap.ap.ssid, CONFIG_ADB_AP_SSID, sizeof ap.ap.ssid - 1);
  strncpy((char *)ap.ap.password, CONFIG_ADB_AP_PASSWORD,
          sizeof ap.ap.password - 1);
  ap.ap.ssid_len = strlen((char *)ap.ap.ssid);
  ap.ap.channel = 6;
  ap.ap.max_connection = 4;
  ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
  if (strlen(CONFIG_ADB_AP_PASSWORD) < 8) {
    ESP_LOGE("wifi", "AP password must be 8-63 chars");
    return;
  }
  rc = esp_wifi_set_mode(WIFI_MODE_AP);
  if (rc == ESP_OK)
    rc = esp_wifi_set_config(WIFI_IF_AP, &ap);
  if (rc == ESP_OK)
    rc = esp_wifi_start();
  ESP_LOGI("wifi", "SoftAP %s: %s", CONFIG_ADB_AP_SSID, esp_err_to_name(rc));
}
bool TcpTransport::open() {
  close();
  sockaddr_in addr = {};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  if (inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1)
    return false;
  fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0)
    return false;
  fcntl(fd, F_SETFL, O_NONBLOCK);
  int rc = ::connect(fd, (sockaddr *)&addr, sizeof addr);
  if (rc < 0 && errno != EINPROGRESS) {
    close();
    return false;
  }
  fd_set set;
  FD_ZERO(&set);
  FD_SET(fd, &set);
  timeval tv = {5, 0};
  if (select(fd + 1, nullptr, &set, nullptr, &tv) <= 0) {
    close();
    return false;
  }
  int err = 0;
  socklen_t len = sizeof err;
  if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) < 0 || err) {
    close();
    return false;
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
  fd_set s;
  FD_ZERO(&s);
  FD_SET(fd, &s);
  timeval tv = {ms / 1000, (ms % 1000) * 1000};
  int rc = select(fd + 1, wr ? nullptr : &s, wr ? &s : nullptr, nullptr, &tv);
  if (rc <= 0)
    return rc;
  rc = wr ? send(fd, b, n, 0) : recv(fd, b, n, 0);
  if (rc <= 0) {
    close();
    return -1;
  }
  return rc;
}
