// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "HostProtocol.h"
#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace gamepad {
struct UsbDevice { std::wstring path, instance, label; };
// The SDK's VID/PID is for private development only, not an assigned product ID.
bool IsPrototypeInstance(const std::wstring& instance);
std::vector<UsbDevice> EnumeratePrototypeUsb();
std::unique_ptr<ByteTransport> OpenPrototypeUsb(const UsbDevice& selected, const std::atomic_bool& cancel,
                                               std::wstring& error);
uint32_t RandomSessionToken();
bool GeneratePairSeed(std::span<uint8_t> seed);
}
