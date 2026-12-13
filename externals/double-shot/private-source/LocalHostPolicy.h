// SPDX-License-Identifier: MIT
#pragma once
#include <string_view>
namespace doubleshot::local_host {
constexpr bool LocalOnly(std::string_view saved){return saved=="local"||saved=="local\n"||saved=="local\r\n";}
constexpr std::string_view Setting(bool local){return local?"local\n":"lan\n";}
constexpr std::string_view Loopback="127.0.0.1";
}
