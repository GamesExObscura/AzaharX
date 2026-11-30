// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "WindowsUsb.h"

namespace gamepad::detail {
// Internal use only after a fresh identity-checked enumeration.
std::unique_ptr<ByteTransport> OpenSelectedSerial(const std::wstring& path,const std::atomic_bool& cancel,
                                                  std::wstring& error);
}
