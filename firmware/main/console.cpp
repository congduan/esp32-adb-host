#include "console.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <cstdio>
#include <sstream>
static void task(void *arg) {
  auto &m = *static_cast<DeviceManager *>(arg);
  std::string line;
  for (;;) {
    int c = getchar();
    if (c == EOF) {
      clearerr(stdin);
      vTaskDelay(pdMS_TO_TICKS(20));
      continue;
    }
    if (c == '\r')
      c = '\n';
    if (c != '\n') {
      if (line.size() < 512)
        line += char(c);
      continue;
    }
    if (line.empty())
      continue;
    std::istringstream in(line);
    std::string cmd;
    in >> cmd;
    if (cmd == "help")
      puts("help | list | scan | connect <1..3> | shell <cmd> (MOCK)");
    else if (cmd == "scan") {
      m.scan();
      puts("mock scan complete");
    } else if (cmd == "list") {
      int i = 1;
      for (auto &d : m.snapshot())
        printf("%d %s %s %s state=%d [mock]\n", i++, d.name.c_str(),
               d.transport.c_str(), d.endpoint.c_str(), int(d.state));
    } else if (cmd == "connect") {
      int n = 0;
      in >> n;
      puts(m.connect(n - 1) ? "mock connecting" : "invalid index");
    } else if (cmd == "shell")
      puts("[mock] shell operation placeholder");
    else
      puts("unknown command; type help");
    line.clear();
  }
}
void console_start(DeviceManager &m) {
  xTaskCreate(task, "console", 4096, &m, 2, nullptr);
}
