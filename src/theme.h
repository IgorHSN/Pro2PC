// Colors and shapes of the interface.
#pragma once

#include <windows.h>

#include <objidl.h>

#include <algorithm>

namespace Gdiplus {
using std::max;
using std::min;
} // namespace Gdiplus
#include <gdiplus.h>

namespace s2 {

enum class ThemeMode { Auto, Light, Dark };

struct Palette {
    COLORREF background, card, body, idle, ink, muted, accent, onAccent, line, connected, searching;
    bool dark;
    bool highContrast;
};

// Auto follows Windows. The system high contrast always takes precedence.
Palette ResolvePalette(ThemeMode mode);
void ApplyTitleBar(HWND window, const Palette& palette);

inline Gdiplus::Color ToColor(COLORREF c) {
    return Gdiplus::Color(255, GetRValue(c), GetGValue(c), GetBValue(c));
}

void FillRound(Gdiplus::Graphics& g, Gdiplus::RectF r, float radius, COLORREF color);
// Multicolored ring of the highlighted item; high contrast uses a single color.
void DrawRing(Gdiplus::Graphics& g, Gdiplus::RectF r, float radius, float width,
              const Palette& palette);

enum class Icon { Rumble, Gyro, Theme, Log, Power };
void DrawIcon(Gdiplus::Graphics& g, Icon icon, float cx, float cy, float size, COLORREF color);
void DrawLogo(Gdiplus::Graphics& g, float x, float y, float size, const Palette& palette);

} // namespace s2
