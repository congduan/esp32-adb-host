#include "app_state.h"
DeviceManager::DeviceManager() { scan(); }
void DeviceManager::scan() {
  std::lock_guard<std::mutex> g(lock);
  devices = {Device{"Pixel 9", "Wi-Fi", "192.168.4.23:5555"},
             Device{"OPPO Find X8", "USB", "mock"},
             Device{"Redmi K70", "Wi-Fi", "未连接"}};
  selected = -1;
}
std::vector<Device> DeviceManager::snapshot() {
  std::lock_guard<std::mutex> g(lock);
  if (selected >= 0 && devices[selected].state == DeviceState::connecting &&
      std::chrono::steady_clock::now() >= completion)
    devices[selected].state = DeviceState::connected;
  return devices;
}
bool DeviceManager::connect(int n) {
  std::lock_guard<std::mutex> g(lock);
  if (n < 0 || n >= 3)
    return false;
  selected = n;
  devices[n].state = DeviceState::connecting;
  completion =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
  return true;
}

void DeviceManager::fail(int n) {
  std::lock_guard<std::mutex> g(lock);
  if (n >= 0 && size_t(n) < devices.size())
    devices[n].state = DeviceState::error;
}
