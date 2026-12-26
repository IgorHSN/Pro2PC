#include "theme.h"

#include <dwmapi.h>

#include <cmath>
#include <iterator>

namespace s2 {

using namespace Gdiplus;

namespace {

bool SystemUsesDark() {
    DWORD light = 1, size = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER,
                 L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
    return light == 0;
}

void RoundPath(GraphicsPath& path, RectF r, float radius) {
    const float d = std::min({radius * 2, r.Width, r.Height});
    path.AddArc(r.X, r.Y, d, d, 180, 90);
    path.AddArc(r.GetRight() - d, r.Y, d, d, 270, 90);
    path.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0, 90);
    path.AddArc(r.X, r.GetBottom() - d, d, d, 90, 90);
    path.CloseFigure();
}

Color RingColor(float turn) { // 0..1, uma volta completa
    constexpr COLORREF stops[] = {RGB(56, 182, 255),  RGB(122, 107, 255), RGB(255, 95, 162),
                                  RGB(255, 138, 76),  RGB(255, 210, 74),  RGB(71, 217, 160)};
    constexpr int count = static_cast<int>(std::size(stops));
    const float position = (turn - std::floor(turn)) * count;
    const int i = static_cast<int>(position) % count;
    const float t = position - std::floor(position);
    const COLORREF a = stops[i], b = stops[(i + 1) % count];
    const auto mix = [t](BYTE x, BYTE y) { return static_cast<BYTE>(x + (y - x) * t); };
    return Color(255, mix(GetRValue(a), GetRValue(b)), mix(GetGValue(a), GetGValue(b)),
                 mix(GetBValue(a), GetBValue(b)));
}

} // namespace

Palette ResolvePalette(ThemeMode mode) {
    HIGHCONTRASTW contrast{sizeof(contrast)};
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
        (contrast.dwFlags & HCF_HIGHCONTRASTON)) {
        const COLORREF back = GetSysColor(COLOR_WINDOW), ink = GetSysColor(COLOR_WINDOWTEXT),
                       accent = GetSysColor(COLOR_HIGHLIGHT);
        return {back, back, back, GetSysColor(COLOR_BTNFACE), ink, ink, ink, back, ink, accent,
                ink,  false, true};
    }
    if (mode == ThemeMode::Dark || (mode == ThemeMode::Auto && SystemUsesDark())) {
        return {RGB(43, 43, 45),    RGB(58, 58, 61),    RGB(72, 72, 76),   RGB(94, 94, 99),
                RGB(245, 245, 246), RGB(185, 185, 190), RGB(63, 224, 197), RGB(6, 37, 31),
                RGB(78, 78, 83),    RGB(63, 224, 197),  RGB(255, 190, 92), true, false};
    }
    return {RGB(235, 235, 237), RGB(255, 255, 255), RGB(237, 237, 240), RGB(211, 211, 216),
            RGB(43, 43, 46),    RGB(95, 95, 102),   RGB(47, 85, 224),   RGB(255, 255, 255),
            RGB(222, 222, 226), RGB(23, 138, 99),   RGB(214, 128, 10),  false, false};
}

void ApplyTitleBar(HWND window, const Palette& p) {
    // Atributos desconhecidos em versões antigas do Windows falham sem efeito.
    const BOOL dark = p.dark;
    DwmSetWindowAttribute(window, 20 /* USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
    const COLORREF caption = p.highContrast ? 0xFFFFFFFF : p.background;
    const COLORREF text = p.highContrast ? 0xFFFFFFFF : p.ink;
    DwmSetWindowAttribute(window, 35 /* CAPTION_COLOR */, &caption, sizeof(caption));
    DwmSetWindowAttribute(window, 36 /* TEXT_COLOR */, &text, sizeof(text));
}

void FillRound(Graphics& g, RectF r, float radius, COLORREF color) {
    GraphicsPath path;
    RoundPath(path, r, radius);
    SolidBrush brush(ToColor(color));
    g.FillPath(&brush, &path);
}

void DrawRing(Graphics& g, RectF r, float radius, float width, const Palette& palette) {
    GraphicsPath path;
    RoundPath(path, r, radius);
    if (palette.highContrast) {
        Pen pen(ToColor(palette.connected), width);
        g.DrawPath(&pen, &path);
        return;
    }
    // O GDI+ não tem gradiente cônico: monta um pequeno, por ângulo, e o estica sobre o anel.
    constexpr int kSize = 48;
    Bitmap colors(kSize, kSize, PixelFormat32bppARGB);
    BitmapData data;
    const Rect all(0, 0, kSize, kSize);
    if (colors.LockBits(&all, ImageLockModeWrite, PixelFormat32bppARGB, &data) != Ok) {
        return;
    }
    for (int y = 0; y < kSize; ++y) {
        auto* row = reinterpret_cast<ARGB*>(static_cast<BYTE*>(data.Scan0) + y * data.Stride);
        for (int x = 0; x < kSize; ++x) {
            const float angle = std::atan2(y - (kSize - 1) / 2.0f, x - (kSize - 1) / 2.0f);
            row[x] = RingColor(angle / 6.2831853f + 0.8f).GetValue();
        }
    }
    colors.UnlockBits(&data);
    TextureBrush brush(&colors, WrapModeTileFlipXY);
    brush.TranslateTransform(r.X - width, r.Y - width);
    brush.ScaleTransform((r.Width + width * 2) / kSize, (r.Height + width * 2) / kSize);
    Pen pen(&brush, width);
    g.DrawPath(&pen, &path);
}

void DrawIcon(Graphics& g, Icon icon, float cx, float cy, float size, COLORREF color) {
    const GraphicsState state = g.Save();
    g.TranslateTransform(cx - size / 2, cy - size / 2);
    g.ScaleTransform(size / 24, size / 24); // desenhados em uma grade de 24x24
    Pen pen(ToColor(color), 2.1f);
    pen.SetStartCap(LineCapRound);
    pen.SetEndCap(LineCapRound);
    pen.SetLineJoin(LineJoinRound);
    SolidBrush brush(ToColor(color));
    GraphicsPath path;
    switch (icon) {
    case Icon::Rumble:
        RoundPath(path, {8, 5, 8, 14}, 2.5f);
        g.DrawPath(&pen, &path);
        g.DrawLine(&pen, 4.5f, 9.0f, 4.5f, 15.0f);
        g.DrawLine(&pen, 19.5f, 9.0f, 19.5f, 15.0f);
        break;
    case Icon::Gyro: {
        g.DrawArc(&pen, 4.0f, 4.0f, 16.0f, 16.0f, 0, 312);
        const PointF arrow[] = {{18.6f, 2.4f}, {18.6f, 6.8f}, {14.2f, 6.8f}};
        g.DrawLines(&pen, arrow, 3);
        g.FillEllipse(&brush, 10.0f, 10.0f, 4.0f, 4.0f);
        break;
    }
    case Icon::Theme:
        g.DrawEllipse(&pen, 4.0f, 4.0f, 16.0f, 16.0f);
        g.FillPie(&brush, 4.0f, 4.0f, 16.0f, 16.0f, -90, 180);
        break;
    case Icon::Log:
        RoundPath(path, {5, 4, 14, 16}, 2.5f);
        g.DrawPath(&pen, &path);
        g.DrawLine(&pen, 9.0f, 9.5f, 15.0f, 9.5f);
        g.DrawLine(&pen, 9.0f, 14.0f, 15.0f, 14.0f);
        break;
    case Icon::Power:
        g.DrawLine(&pen, 12.0f, 3.5f, 12.0f, 11.0f);
        g.DrawArc(&pen, 5.0f, 5.4f, 14.0f, 14.0f, -48, 276);
        break;
    }
    g.Restore(state);
}

void DrawLogo(Graphics& g, float x, float y, float size, const Palette& palette) {
    const float s = size / 38;
    SolidBrush accent(ToColor(palette.accent));
    g.FillEllipse(&accent, x, y, size, size);
    FillRound(g, {x + 7 * s, y + 12 * s, 24 * s, 14 * s}, 7 * s, palette.onAccent);
    g.FillEllipse(&accent, x + 11.2f * s, y + 15.2f * s, 5.2f * s, 5.2f * s);
    g.FillEllipse(&accent, x + 21.0f * s, y + 17.8f * s, 5.2f * s, 5.2f * s);
}

} // namespace s2
