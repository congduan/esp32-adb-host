#pragma once
#include <chrono>
#include <mutex>
#include <string>
#include <vector>
enum class DeviceState { discovered, connecting, connected, error };
struct Device {
  std::string name, transport, endpoint;
  DeviceState state = DeviceState::discovered;
};
class DeviceManager {
  std::mutex lock;
  std::vector<Device> devices;
  int selected = -1;
  std::chrono::steady_clock::time_point completion;

public:
  DeviceManager();
  std::vector<Device> snapshot();
  void scan();
  bool connect(int);
  void fail(int);
};
