#pragma once
#include "adb_transport.h"
#include <memory>
using UsbChangeCallback = void (*)(void *ctx, bool attached);
// Starts the USB host stack. Failures are logged and never abort the app.
void usb_start(UsbChangeCallback cb = nullptr, void *ctx = nullptr);
bool usb_is_attached();
// Returns a transport for the currently enumerated ADB interface, or nullptr.
std::unique_ptr<adb::ITransport> usb_create_transport();
