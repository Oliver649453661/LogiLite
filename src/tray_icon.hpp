#pragma once

#include "types.hpp"
#include <windows.h>

namespace checore {

// Pure zero-dependency 4x4 SSAA analytical SDF renderer for the monochrome
// horizontal mouse battery system tray icon (zero GDI+ / D2D overhead in daemon).
HICON CreateBatteryTrayIcon(const MouseSnapshot* snap, int lowThreshold);

} // namespace checore
