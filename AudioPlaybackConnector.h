#pragma once

#include "resource.h"

constexpr UINT WM_NOTIFYICON = WM_APP + 1;
constexpr UINT WM_CONNECT_ON_STARTUP = WM_APP + 2;
constexpr UINT WM_PLAYBACK_STATE_CHANGED = WM_APP + 3;
constexpr UINT WM_SHOW_TRAY_MENU = WM_APP + 4;
constexpr UINT WM_RECEPTION_CHANGED = WM_APP + 5;

constexpr UINT_PTR TrayIconRetryTimer = 1;
