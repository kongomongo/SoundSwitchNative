#pragma once
#include <windows.h>
#include <string>

enum class ToastKind { Playback, Capture, Error };

enum class ToastPosition {
    TopLeft, TopCenter, TopRight,
    BottomLeft, BottomCenter, BottomRight
};

// User options, stored in the [Toast] section of config.ini.
// Sizes are logical pixels at 100% display scaling.
struct ToastSettings {
    bool          enabled    = true;   // errors are shown even when false
    int           width      = 640;    // 280 to 900
    ToastPosition position   = ToastPosition::TopCenter;
    int           margin     = 32;     // distance from the screen edge, 0 to 500
    int           durationMs = 2000;   // 500 to 10000
    int           opacity    = 100;    // percent, 20 to 100
    COLORREF      accent     = RGB(34, 245, 232);  // device icon
};

// Shows (or replaces) the overlay card. It hides itself after a while.
void ShowToast(HINSTANCE instance, const ToastSettings& settings,
               ToastKind kind, const std::wstring& text);

// Call once before the program exits.
void ShutdownToast();
