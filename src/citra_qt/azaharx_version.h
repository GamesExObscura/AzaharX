// Copyright Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the license.txt file included.

#pragma once

// AzaharX release number. The update check compares it with the newest release on
// https://github.com/GamesExObscura/AzaharX, so raise it before building each release
// and tag that release "v" + this number (e.g. v1.1.0).
#define AZAHARX_RELEASE_VERSION "1.3.1"
#define AZAHARX_RELEASE_VERSION_RC 1,3,1,0
#ifndef RC_INVOKED
constexpr char AZAHARX_VERSION[] = AZAHARX_RELEASE_VERSION;
#endif




