// SPDX-License-Identifier: MIT
#pragma once
#include <array>
namespace doubleshot::menu {
struct Rect {long left,top,right,bottom;constexpr bool Has(long x,long y)const{return x>=left&&x<right&&y>=top&&y<bottom;}};
inline constexpr std::array<Rect,3> Hosts{{{24,123,284,211},{297,123,557,211},{570,123,830,211}}};
inline constexpr Rect Nfc{24,229,417,295},Folders{437,229,830,295};
inline constexpr Rect Controls{24,311,213,363},Mic{229,311,418,363},Camera{437,311,626,363},Rumble{642,311,830,363};
inline constexpr Rect Reconnect{24,380,284,430},Pair{297,380,557,430},Resume{570,380,830,430};
inline constexpr Rect Back{696,24,830,72};
inline constexpr std::array<Rect,4> FolderRows{{{24,122,830,182},{24,197,830,257},{24,272,830,332},{24,347,830,407}}};
inline constexpr unsigned WakeMessage=0x8000+60;
}
