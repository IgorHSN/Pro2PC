// Main window.
//
// The controls are native, to keep keyboard and screen reader support; only the look is ours:
// buttons through NM_CUSTOMDRAW, the rest through ControlProc.
#include <windows.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <string>
#include <vector>

#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>

#include "engine.h"
#include "link.h"
#include "theme.h"

namespace {

using namespace s2;
using Gdiplus::Graphics;
using Gdiplus::RectF;

constexpr wchar_t kTitle[] = L"Pro2PC";
constexpr wchar_t kWindowClass[] = L"Pro2PCWindow";
constexpr wchar_t kPanelClass[] = L"Pro2PCPanel";
constexpr UINT kTrayMessage = WM_APP + 1;
constexpr UINT_PTR kTimer = 1;
constexpr int kClientWidth = 920, kClientHeight = 600;
constexpr int kAppIcon = 1; // app.rc

enum ControlId {
    IdConnection = 100,
    IdRegisterHost,
    IdXbox,
    IdLetters,
    IdDeadzone,
    IdRumble,
    IdRumbleTest,
    IdGL,
    IdGR,
    IdC,
    IdCapture,
    IdDsu,
    IdGyro,
    IdLog,
    IdTrayOpen,
    IdTrayExit,
    IdConnect,
    IdTheme,
};

// How a text looks; stored in the control's GWLP_USERDATA.
enum class TextStyle { Normal, Muted, Accent, Title, Status, Detail };

struct Placement {
    HWND window;
    int x, y, w, h;
};

struct App {
    HINSTANCE instance = nullptr;
    HWND window = nullptr, panel = nullptr;
    HWND status = nullptr, detail = nullptr, xboxStatus = nullptr, dsuStatus = nullptr;
    HWND connect = nullptr, themeButton = nullptr;
    HWND deadzoneText = nullptr, rumbleText = nullptr, gyroText = nullptr;
    HFONT font = nullptr, smallFont = nullptr, titleFont = nullptr, nameFont = nullptr;
    HBRUSH cardBrush = nullptr;
    Palette palette{};
    std::vector<Placement> placements;
    Engine engine;
    Settings settings;
    Snapshot snapshot;
    std::wstring iniPath, logPath;
    bool inTray = false;
    bool saveFailed = false;
    bool simulate = false; // --simulate, to test without a controller
} g;

// Window cards, in 96 DPI units. The controller card is drawn by the panel itself.
constexpr RECT kCards[] = {
    {24, 390, 464, 474},  // status
    {24, 484, 464, 588},  // actions
    {480, 62, 896, 168},  // connection
    {480, 178, 896, 386}, // controls
    {480, 396, 896, 466}, // rumble
    {480, 476, 896, 588}, // gyro
};
constexpr int kActionsCard = 1;
constexpr int kSeparators[] = {128, 244, 278, 312, 346}; // between the rows of the right column

int Scale(int value) {
    return MulDiv(value, static_cast<int>(GetDpiForWindow(g.window)), 96);
}

std::wstring TextOf(HWND window) {
    std::wstring text(GetWindowTextLengthW(window) + 1, L'\0');
    text.resize(GetWindowTextW(window, text.data(), static_cast<int>(text.size())));
    return text;
}

void SetTextIfChanged(HWND window, const std::wstring& text) {
    // Avoids flicker and repeated screen reader announcements.
    if (TextOf(window) != text) {
        SetWindowTextW(window, text.c_str());
    }
}

// ---- Control drawing ----

template <class Draw>
void Buffered(HDC dc, const RECT& rc, COLORREF background, Draw draw) {
    HDC memory = CreateCompatibleDC(dc);
    // With a DIB, GDI+ writes straight to memory; with a device bitmap it copies back and forth.
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), std::max<LONG>(rc.right, 1), -std::max<LONG>(rc.bottom, 1),
                      1, 32, BI_RGB};
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    const HGDIOBJ oldBitmap = SelectObject(memory, bitmap);
    const HGDIOBJ oldFont = SelectObject(memory, g.font);
    SetBkMode(memory, TRANSPARENT);
    SetDCBrushColor(memory, background);
    FillRect(memory, &rc, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    draw(memory);
    BitBlt(dc, 0, 0, rc.right, rc.bottom, memory, 0, 0, SRCCOPY);
    SelectObject(memory, oldFont);
    SelectObject(memory, oldBitmap);
    DeleteObject(bitmap);
    DeleteDC(memory);
}

template <class Draw>
void Shapes(HDC dc, Draw draw) {
    Graphics graphics(dc);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    draw(graphics);
}

void Text(HDC dc, const std::wstring& text, RECT rc, COLORREF color, UINT flags) {
    SetTextColor(dc, color);
    DrawTextW(dc, text.c_str(), -1, &rc, flags | DT_NOPREFIX | DT_END_ELLIPSIS);
}

RectF Inset(const RECT& rc, float by) {
    return {by, by, rc.right - by * 2, rc.bottom - by * 2};
}

// The ring only shows for keyboard users, like the Windows focus outline.
bool ShowsFocus(HWND window) {
    return GetFocus() == window && !(SendMessageW(window, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS);
}

void FocusRing(HDC dc, HWND window, const RECT& rc, int radius) {
    if (ShowsFocus(window)) {
        const float width = static_cast<float>(Scale(5)) / 2;
        Shapes(dc, [&](Graphics& gr) {
            DrawRing(gr, Inset(rc, width / 2 + 0.5f), static_cast<float>(Scale(radius)), width, g.palette);
        });
    }
}

void PaintToggle(HWND window, HDC dc, const RECT& rc, bool hot) {
    const Palette& p = g.palette;
    Buffered(dc, rc, p.card, [&](HDC mem) {
        if (hot) {
            Shapes(mem, [&](Graphics& gr) {
                FillRound(gr, Inset(rc, 0), static_cast<float>(Scale(8)), p.body);
            });
        }
        const bool on = Button_GetCheck(window) == BST_CHECKED;
        RECT r{Scale(12), 0, rc.right - Scale(12), rc.bottom};
        Text(mem, on ? L"On" : L"Off", r, on ? p.accent : p.muted,
             DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        r.right -= Scale(66);
        Text(mem, TextOf(window), r, p.ink, DT_VCENTER | DT_SINGLELINE);
        FocusRing(mem, window, rc, 8);
    });
}

struct Action {
    int id;
    Icon icon;
    COLORREF onDark, onLight;
};
constexpr Action kActions[] = {
    {IdRumbleTest, Icon::Rumble, RGB(245, 176, 65), RGB(176, 106, 0)},
    {IdGyro, Icon::Gyro, RGB(86, 211, 150), RGB(24, 128, 88)},
    {IdTheme, Icon::Theme, RGB(108, 182, 255), RGB(28, 110, 190)},
    {IdLog, Icon::Log, RGB(205, 205, 210), RGB(95, 95, 102)},
    {IdConnect, Icon::Power, RGB(255, 122, 128), RGB(196, 48, 62)},
};

void PaintAction(HWND window, const Action& action, HDC dc, const RECT& rc, bool hot, bool pressed) {
    const Palette& p = g.palette;
    // While disconnected, "Connect" is the next step, so it gets the accent color.
    const bool call = action.id == IdConnect && g.engine.IsPaused();
    Buffered(dc, rc, p.card, [&](HDC mem) {
        Shapes(mem, [&](Graphics& gr) {
            const float size = static_cast<float>(Scale(pressed ? 46 : 50));
            const float cx = rc.right / 2.0f, cy = static_cast<float>(Scale(35));
            FillRound(gr, {cx - size / 2, cy - size / 2, size, size}, size / 2,
                      call ? p.accent : hot ? p.idle : p.body);
            const COLORREF color = call             ? p.onAccent
                                   : p.highContrast ? p.ink
                                   : p.dark         ? action.onDark
                                                    : action.onLight;
            DrawIcon(gr, action.icon, cx, cy, static_cast<float>(Scale(25)), color);
        });
        SelectObject(mem, g.smallFont);
        Text(mem, TextOf(window), {0, Scale(64), rc.right, rc.bottom - Scale(3)},
             hot || call ? p.accent : p.ink, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        FocusRing(mem, window, rc, 12);
    });
}

LRESULT OnButtonDraw(const NMCUSTOMDRAW& draw) {
    if (draw.dwDrawStage != CDDS_PREERASE && draw.dwDrawStage != CDDS_PREPAINT) {
        return CDRF_DODEFAULT;
    }
    HWND window = draw.hdr.hwndFrom;
    RECT rc;
    GetClientRect(window, &rc);
    const bool hot = (draw.uItemState & CDIS_HOT) != 0;
    for (const Action& action : kActions) {
        if (action.id == static_cast<int>(draw.hdr.idFrom)) {
            PaintAction(window, action, draw.hdc, rc, hot, (draw.uItemState & CDIS_SELECTED) != 0);
            return CDRF_SKIPDEFAULT;
        }
    }
    PaintToggle(window, draw.hdc, rc, hot);
    return CDRF_SKIPDEFAULT;
}

void PaintLabel(HWND window, HDC dc, const RECT& rc) {
    const Palette& p = g.palette;
    const auto style = static_cast<TextStyle>(GetWindowLongPtrW(window, GWLP_USERDATA));
    const bool header = style == TextStyle::Status || style == TextStyle::Detail;
    const bool right = (GetWindowLongPtrW(window, GWL_STYLE) & SS_TYPEMASK) == SS_RIGHT;
    const std::wstring text = TextOf(window);
    Buffered(dc, rc, header ? p.background : p.card, [&](HDC mem) {
        if (style == TextStyle::Title || style == TextStyle::Status) {
            SelectObject(mem, g.titleFont);
        } else if (style == TextStyle::Detail) {
            SelectObject(mem, g.smallFont);
        }
        const UINT flags = (right ? DT_RIGHT : DT_LEFT) | DT_WORDBREAK;
        RECT size{0, 0, rc.right, 0}; // DT_VCENTER does not apply to wrapped text
        DrawTextW(mem, text.c_str(), -1, &size, flags | DT_CALCRECT | DT_NOPREFIX);
        const LONG top = std::max<LONG>(0, (rc.bottom - size.bottom) / 2);
        const COLORREF color = style == TextStyle::Accent ? p.accent
                               : style == TextStyle::Muted || style == TextStyle::Detail ? p.muted
                                                                                         : p.ink;
        Text(mem, text, {0, top, rc.right, rc.bottom}, color, flags | DT_EDITCONTROL);
        if (style == TextStyle::Status) {
            Shapes(mem, [&](Graphics& gr) {
                const float d = static_cast<float>(Scale(10));
                FillRound(gr, {rc.right - size.right - d * 2, (rc.bottom - d) / 2, d, d}, d / 2,
                          g.snapshot.connected    ? p.connected
                          : g.engine.IsPaused() ? p.idle
                                                : p.searching);
            });
        }
    });
}

void PaintCombo(HWND window, HDC dc, const RECT& rc) {
    const Palette& p = g.palette;
    Buffered(dc, rc, p.card, [&](HDC mem) {
        const float s = static_cast<float>(Scale(100)) / 100;
        Shapes(mem, [&](Graphics& gr) {
            FillRound(gr, Inset(rc, 0), 8 * s, p.highContrast ? p.idle : p.body);
            Gdiplus::Pen pen(ToColor(p.muted), 1.6f * s);
            const float x = rc.right - 16 * s, y = rc.bottom / 2.0f;
            const Gdiplus::PointF arrow[] = {{x - 4 * s, y - 2 * s}, {x, y + 2 * s}, {x + 4 * s, y - 2 * s}};
            gr.DrawLines(&pen, arrow, 3);
        });
        Text(mem, TextOf(window), {Scale(11), 0, rc.right - Scale(26), rc.bottom}, p.accent,
             DT_VCENTER | DT_SINGLELINE);
        FocusRing(mem, window, rc, 8);
    });
}

void PaintSlider(HWND window, HDC dc, const RECT& rc) {
    const Palette& p = g.palette;
    RECT channel, thumb;
    SendMessageW(window, TBM_GETCHANNELRECT, 0, reinterpret_cast<LPARAM>(&channel));
    SendMessageW(window, TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(&thumb));
    Buffered(dc, rc, p.card, [&](HDC mem) {
        Shapes(mem, [&](Graphics& gr) {
            const float h = static_cast<float>(Scale(6)), d = static_cast<float>(Scale(16));
            const float left = static_cast<float>(channel.left), y = rc.bottom / 2.0f;
            const float x = (thumb.left + thumb.right) / 2.0f;
            FillRound(gr, {left, y - h / 2, static_cast<float>(channel.right - channel.left), h}, h / 2, p.idle);
            if (x - left > h) {
                FillRound(gr, {left, y - h / 2, x - left, h}, h / 2, p.accent);
            }
            FillRound(gr, {x - d / 2, y - d / 2, d, d}, d / 2, p.accent);
        });
        FocusRing(mem, window, rc, 8);
    });
}

enum ControlKind : UINT_PTR { KindLabel = 1, KindCombo, KindSlider };

LRESULT CALLBACK ControlProc(HWND window, UINT message, WPARAM w, LPARAM l, UINT_PTR kind, DWORD_PTR) {
    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        InvalidateRect(window, nullptr, FALSE); // always the whole control
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(window, &ps);
        RECT rc;
        GetClientRect(window, &rc);
        (kind == KindLabel ? PaintLabel : kind == KindCombo ? PaintCombo : PaintSlider)(window, dc, rc);
        EndPaint(window, &ps);
        return 0;
    }
    case WM_NCDESTROY:
        RemoveWindowSubclass(window, ControlProc, kind);
        break;
    case WM_SETTEXT:
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
    case WM_UPDATEUISTATE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_KEYDOWN:
    case CB_SETCURSEL:
    case CB_SHOWDROPDOWN:
    case TBM_SETPOS: {
        // On these messages Windows may draw directly, without WM_PAINT. Without WS_VISIBLE it does
        // not draw; texts only, because on other controls it would disturb the focus.
        const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
        const bool hide = message == WM_SETTEXT && (style & WS_VISIBLE);
        if (hide) {
            SetWindowLongPtrW(window, GWL_STYLE, style & ~static_cast<LONG_PTR>(WS_VISIBLE));
        }
        const LRESULT result = DefSubclassProc(window, message, w, l);
        if (hide) {
            SetWindowLongPtrW(window, GWL_STYLE, style);
        }
        InvalidateRect(window, nullptr, FALSE);
        return result;
    }
    }
    return DefSubclassProc(window, message, w, l);
}

void OnDrawListItem(const DRAWITEMSTRUCT& item) {
    if (item.itemState & ODS_COMBOBOXEDIT) {
        InvalidateRect(item.hwndItem, nullptr, FALSE); // PaintCombo handles the closed part
        return;
    }
    if (item.itemID == static_cast<UINT>(-1)) {
        return;
    }
    const Palette& p = g.palette;
    const bool selected = (item.itemState & ODS_SELECTED) != 0;
    std::wstring text(SendMessageW(item.hwndItem, CB_GETLBTEXTLEN, item.itemID, 0) + 1, L'\0');
    SendMessageW(item.hwndItem, CB_GETLBTEXT, item.itemID, reinterpret_cast<LPARAM>(text.data()));
    SetDCBrushColor(item.hDC, selected ? p.accent : p.card);
    FillRect(item.hDC, &item.rcItem, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    SetBkMode(item.hDC, TRANSPARENT);
    RECT rc = item.rcItem;
    rc.left += Scale(10);
    Text(item.hDC, text, rc, selected ? p.onAccent : p.ink, DT_VCENTER | DT_SINGLELINE);
}

// ---- Window setup ----

HWND Add(const wchar_t* cls, const std::wstring& text, DWORD style, int id, int x, int y, int w,
         int h, UINT_PTR kind = 0) {
    HWND window = CreateWindowExW(0, cls, text.c_str(), WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0,
                                  g.window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                  g.instance, nullptr);
    if (kind) {
        SetWindowSubclass(window, ControlProc, kind, 0);
    }
    g.placements.push_back({window, x, y, w, h});
    return window;
}

HWND AddLabel(const std::wstring& text, int x, int y, int w, int h,
              TextStyle style = TextStyle::Normal, bool right = false) {
    HWND window = Add(L"STATIC", text, SS_NOPREFIX | (right ? SS_RIGHT : SS_LEFT), -1, x, y, w, h, KindLabel);
    SetWindowLongPtrW(window, GWLP_USERDATA, static_cast<LONG_PTR>(style));
    return window;
}

void AddToggle(const std::wstring& text, int id, int y, bool on) {
    HWND window = Add(L"BUTTON", text, BS_AUTOCHECKBOX | WS_TABSTOP, id, 488, y + 2, 400, 30);
    Button_SetCheck(window, on ? BST_CHECKED : BST_UNCHECKED);
}

void AddCombo(int id, int x, int y, int w, const std::vector<const wchar_t*>& items, int selected) {
    HWND window = Add(L"COMBOBOX", L"",
                      CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL | WS_TABSTOP,
                      id, x, y + 3, w, 400, KindCombo);
    for (const wchar_t* item : items) {
        ComboBox_AddString(window, item);
    }
    ComboBox_SetCurSel(window, selected);
}

HWND AddSlider(const wchar_t* label, int id, int y, int max, int value) {
    AddLabel(label, 500, y + 2, 90, 30);
    HWND window = Add(TRACKBAR_CLASSW, label, TBS_HORZ | TBS_NOTICKS | WS_TABSTOP, id, 588, y + 3, 236, 28,
                      KindSlider);
    SendMessageW(window, TBM_SETRANGE, TRUE, MAKELPARAM(0, max));
    SendMessageW(window, TBM_SETPOS, TRUE, value);
    return AddLabel(L"", 828, y + 2, 48, 30, TextStyle::Accent, true);
}

void Layout() {
    for (HFONT font : {g.font, g.smallFont, g.titleFont, g.nameFont}) {
        if (font) {
            DeleteObject(font);
        }
    }
    LOGFONTW lf{};
    SystemParametersInfoForDpi(SPI_GETICONTITLELOGFONT, sizeof(lf), &lf, 0, GetDpiForWindow(g.window));
    const auto font = [&](int size, LONG weight) {
        lf.lfHeight = -Scale(size);
        lf.lfWeight = weight;
        return CreateFontIndirectW(&lf);
    };
    g.font = font(13, FW_NORMAL);
    g.smallFont = font(12, FW_NORMAL);
    g.titleFont = font(14, FW_SEMIBOLD);
    g.nameFont = font(19, FW_SEMIBOLD);
    for (const Placement& p : g.placements) {
        SendMessageW(p.window, WM_SETFONT, reinterpret_cast<WPARAM>(g.font), TRUE);
        SendMessageW(p.window, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), Scale(22)); // only lists understand it
        SendMessageW(p.window, CB_SETITEMHEIGHT, 0, Scale(26));
        MoveWindow(p.window, Scale(p.x), Scale(p.y), Scale(p.w), Scale(p.h), TRUE);
    }
}

void ApplyTheme() {
    g.palette = ResolvePalette(static_cast<ThemeMode>(g.settings.theme));
    if (g.cardBrush) {
        DeleteObject(g.cardBrush);
    }
    g.cardBrush = CreateSolidBrush(g.palette.card);
    ApplyTitleBar(g.window, g.palette);
    RedrawWindow(g.window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

const wchar_t* ConnectLabel() {
    return g.engine.IsPaused() ? L"Connect" : g.snapshot.connected ? L"Disconnect" : L"Stop search";
}

const wchar_t* ThemeLabel() {
    constexpr const wchar_t* labels[] = {L"Theme: auto", L"Theme: light", L"Theme: dark"};
    return labels[g.settings.theme];
}

void CreateControls() {
    const Settings& s = g.settings;

    g.status = AddLabel(L"Starting…", 190, 10, 706, 24, TextStyle::Status, true);
    g.detail = AddLabel(L"", 190, 33, 706, 18, TextStyle::Detail, true);
    g.panel = Add(kPanelClass, L"Controller view", 0, -1, 18, 56, 452, 330);
    AddLabel(L"Virtual Xbox 360", 40, 395, 120, 36, TextStyle::Muted);
    g.xboxStatus = AddLabel(L"", 164, 395, 284, 36, TextStyle::Normal, true);
    AddLabel(L"Emulators (DSU)", 40, 433, 120, 36, TextStyle::Muted);
    g.dsuStatus = AddLabel(L"", 164, 433, 284, 36, TextStyle::Normal, true);

    AddLabel(L"Connection", 500, 69, 376, 24, TextStyle::Title);
    AddLabel(L"Search over", 500, 96, 100, 30);
    AddCombo(IdConnection, 612, 94, 268,
             {L"Automatic (USB, else Bluetooth)", L"USB only", L"Bluetooth only"},
             std::min(static_cast<int>(s.connection), 2));
    AddToggle(L"Remember this PC (unpairs the console)", IdRegisterHost, 128, s.registerHost);

    AddLabel(L"Controls", 500, 185, 376, 24, TextStyle::Title);
    AddToggle(L"Create a virtual Xbox 360 controller", IdXbox, 210, s.xboxEnabled);
    AddToggle(L"Use the printed letters (A is A, B is B)", IdLetters, 244, s.mapping.matchLetters);
    std::vector<const wchar_t*> targets;
    for (const ExtraButtonTarget& t : ExtraButtonTargets()) {
        targets.push_back(t.label);
    }
    const auto extra = [&](const wchar_t* label, int id, int x, int y, int value) {
        AddLabel(label, x, y + 2, 52, 30);
        AddCombo(id, x + 52, y, 130, targets, value);
    };
    extra(L"GL", IdGL, 500, 278, s.mapping.gl);
    extra(L"GR", IdGR, 698, 278, s.mapping.gr);
    extra(L"C", IdC, 500, 312, s.mapping.c);
    extra(L"Capture", IdCapture, 698, 312, s.mapping.capture);
    g.deadzoneText = AddSlider(L"Deadzone", IdDeadzone, 346, 30,
                               static_cast<int>(std::lround(s.mapping.deadzone * 100)));

    AddLabel(L"Rumble", 500, 403, 376, 24, TextStyle::Title);
    g.rumbleText = AddSlider(L"Strength", IdRumble, 428, 100, static_cast<int>(std::lround(s.rumble * 100)));

    AddLabel(L"Gyro", 500, 483, 376, 24, TextStyle::Title);
    AddToggle(L"Send motion to emulators (DSU)", IdDsu, 508, s.dsuEnabled);
    g.gyroText = AddLabel(L"To calibrate, rest the controller on a table and click Calibrate.", 500, 543, 376,
                          38, TextStyle::Muted);

    const auto action = [](const wchar_t* label, int id, int index) {
        return Add(L"BUTTON", label, WS_TABSTOP, id, 34 + index * 84, 491, 84, 90);
    };
    action(L"Rumble", IdRumbleTest, 0);
    action(L"Calibrate", IdGyro, 1);
    g.themeButton = action(ThemeLabel(), IdTheme, 2);
    action(L"Log", IdLog, 3);
    g.connect = action(ConnectLabel(), IdConnect, 4);
}

void PaintWindow(HDC dc, const RECT& rc) {
    const Palette& p = g.palette;
    Buffered(dc, rc, p.background, [&](HDC mem) {
        Shapes(mem, [&](Graphics& gr) {
            const float s = GetDpiForWindow(g.window) / 96.0f;
            gr.ScaleTransform(s, s);
            DrawLogo(gr, 24, 12, 36, p);
            for (int i = 0; i < static_cast<int>(std::size(kCards)); ++i) {
                const RECT& c = kCards[i];
                const RectF r(static_cast<float>(c.left), static_cast<float>(c.top),
                              static_cast<float>(c.right - c.left), static_cast<float>(c.bottom - c.top));
                const float radius = i == kActionsCard ? 28.0f : 18.0f;
                FillRound(gr, r, radius, p.card);
                if (p.highContrast) { // otherwise the cards would vanish into the background
                    Gdiplus::Pen pen(ToColor(p.line), 1);
                    gr.DrawRectangle(&pen, r);
                }
            }
            Gdiplus::Pen line(ToColor(p.line), 1);
            for (int y : kSeparators) {
                gr.DrawLine(&line, 500.0f, y + 0.5f, 876.0f, y + 0.5f);
            }
        });
        SelectObject(mem, g.nameFont);
        Text(mem, kTitle, {Scale(72), Scale(12), Scale(190), Scale(48)}, p.ink, DT_VCENTER | DT_SINGLELINE);
    });
}

void UpdateSliderTexts() {
    SetTextIfChanged(g.deadzoneText,
                     std::to_wstring(std::lround(g.settings.mapping.deadzone * 100)) + L"%");
    SetTextIfChanged(g.rumbleText, std::to_wstring(std::lround(g.settings.rumble * 100)) + L"%");
}

Settings EngineSettings() {
    Settings s = g.settings;
    if (g.simulate) {
        s.connection = Connection::Simulated; // never goes to the .ini
    }
    return s;
}

void Commit() {
    g.saveFailed = !SaveSettings(g.iniPath, g.settings);
    g.engine.Apply(EngineSettings());
    UpdateSliderTexts();
}

// ---- Controller drawing ----

struct Painter {
    Graphics& graphics;
    const Snapshot& s;
    const Palette& p;
    Gdiplus::Font& font;
    bool ring;

    bool On(uint32_t button) const { return (s.pad.buttons & button) != 0; }

    void Text(const wchar_t* text, RectF r, COLORREF color,
              Gdiplus::StringAlignment align = Gdiplus::StringAlignmentCenter) const {
        Gdiplus::StringFormat format;
        format.SetAlignment(align);
        format.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        format.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
        Gdiplus::SolidBrush brush(ToColor(color));
        graphics.DrawString(text, -1, &font, r, &format, &brush);
    }

    void Circle(float cx, float cy, float r, COLORREF color) const {
        Gdiplus::SolidBrush brush(ToColor(color));
        graphics.FillEllipse(&brush, cx - r, cy - r, r * 2, r * 2);
    }

    void Pill(const wchar_t* label, uint32_t button, float x, float y, float w, float h) const {
        FillRound(graphics, {x, y, w, h}, h / 2.2f, On(button) ? p.accent : p.idle);
        Text(label, {x, y, w, h}, On(button) ? p.onAccent : p.ink);
    }

    void Round(const wchar_t* label, uint32_t button, float cx, float cy, float r) const {
        Circle(cx, cy, r, On(button) ? p.accent : p.idle);
        Text(label, {cx - r - 6, cy - r, r * 2 + 12, r * 2}, On(button) ? p.onAccent : p.ink);
    }

    void Stick(const StickValue& v, uint32_t button, float cx, float cy) const {
        constexpr float kRange = 34, kDot = 13, kReach = kRange - kDot;
        Circle(cx, cy, kRange, p.idle);
        Circle(cx + v.x * kReach, cy - v.y * kReach, kDot, On(button) ? p.accent : p.ink);
    }

    // Between the shoulder buttons, 176..264. Hidden until the controller tells the level.
    void Battery() const {
        if (!s.connected || s.batteryPercent < 0) {
            return;
        }
        constexpr float kWidth = 24, kHeight = 12, kTop = 16;
        const float left = s.charging ? 198.0f : 192.0f;
        if (s.charging) {
            const Gdiplus::PointF bolt[] = {{left - 6, kTop - 1}, {left - 14, kTop + 7},
                                            {left - 10, kTop + 7}, {left - 12, kTop + 13},
                                            {left - 4, kTop + 5}, {left - 8, kTop + 5}};
            Gdiplus::SolidBrush brush(ToColor(p.accent));
            graphics.FillPolygon(&brush, bolt, static_cast<INT>(std::size(bolt)));
        }
        const bool low = s.batteryPercent <= 20 && !s.charging;
        FillRound(graphics, {left, kTop, kWidth, kHeight}, 3.5f, p.ink);
        FillRound(graphics, {left + kWidth + 0.8f, kTop + 3.5f, 2, 5}, 1, p.ink);
        FillRound(graphics, {left + 1.5f, kTop + 1.5f, kWidth - 3, kHeight - 3}, 2.2f, p.card);
        FillRound(graphics, {left + 3, kTop + 3, (kWidth - 6) * s.batteryPercent / 100, kHeight - 6},
                  1.2f, low ? p.searching : p.accent);
        Text((std::to_wstring(s.batteryPercent) + L"%").c_str(), {left + 31, 12, 40, 20}, p.ink,
             Gdiplus::StringAlignmentNear);
    }

    void MotionBar(const wchar_t* label, float dps, float y) const {
        constexpr float kLeft = 118, kWidth = 238, kFull = 360;
        Text(label, {24, y, 90, 14}, p.muted, Gdiplus::StringAlignmentNear);
        FillRound(graphics, {kLeft, y + 4, kWidth, 6}, 3, p.idle);
        const float center = kLeft + kWidth / 2;
        const float size = std::clamp(dps / kFull, -1.0f, 1.0f) * kWidth / 2;
        if (std::fabs(size) >= 0.5f) {
            FillRound(graphics, {std::min(center, center + size), y + 4, std::fabs(size), 6}, 3, p.accent);
        }
        wchar_t value[32];
        swprintf_s(value, L"%.0f°/s", dps == 0 ? 0.0f : dps);
        Text(value, {kLeft + kWidth, y, 60, 14}, p.ink, Gdiplus::StringAlignmentFar);
    }

    void Draw() const { // 440x318 card
        FillRound(graphics, {0, 0, 440, 318}, 20, p.card);
        if (ring && (s.connected || p.highContrast)) {
            DrawRing(graphics, {-3.75f, -3.75f, 447.5f, 325.5f}, 23.75f, 3, p);
        }
        Pill(L"ZL", BtnZL, 40, 12, 70, 20);
        Pill(L"L", BtnL, 116, 12, 60, 20);
        Pill(L"R", BtnR, 264, 12, 60, 20);
        Pill(L"ZR", BtnZR, 330, 12, 70, 20);
        Battery();
        FillRound(graphics, {24, 40, 392, 186}, 46, p.body);
        Stick(s.pad.left, BtnLStick, 92, 98);
        Stick(s.pad.right, BtnRStick, 270, 170);
        Round(L"X", BtnX, 348, 72, 13);
        Round(L"B", BtnB, 348, 124, 13);
        Round(L"Y", BtnY, 322, 98, 13);
        Round(L"A", BtnA, 374, 98, 13);
        Pill(L"↑", BtnUp, 159, 130, 22, 24);
        Pill(L"↓", BtnDown, 159, 184, 22, 24);
        Pill(L"←", BtnLeft, 133, 157, 24, 22);
        Pill(L"→", BtnRight, 183, 157, 24, 22);
        Round(L"−", BtnMinus, 166, 66, 10);
        Round(L"+", BtnPlus, 274, 66, 10);
        Pill(L"Capt.", BtnCapture, 162, 92, 40, 20);
        Pill(L"Home", BtnHome, 232, 92, 46, 20);
        Pill(L"C", BtnC, 207, 92, 20, 20);
        Pill(L"GL", BtnGL, 44, 180, 44, 22);
        Pill(L"GR", BtnGR, 352, 180, 44, 22);
        if (!s.connected) {
            Text(L"No controller connected", {0, 252, 440, 40}, p.muted);
        } else if (!s.pad.hasMotion) {
            Text(s.note.empty() ? L"The controller has not sent motion data yet" : s.note.c_str(),
                 {0, 252, 440, 40}, p.ink);
        } else {
            const DsuMotion m = ToDsuMotion(s.pad);
            MotionBar(L"Pitch", m.pitch, 240);
            MotionBar(L"Yaw", m.yaw, 264);
            MotionBar(L"Roll", m.roll, 288);
        }
    }
};

LRESULT CALLBACK PanelProc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_ERASEBKGND) {
        return 1;
    }
    if (message == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(window, &ps);
        RECT rc;
        GetClientRect(window, &rc);
        Buffered(dc, rc, g.palette.background, [&](HDC mem) {
            Shapes(mem, [&](Graphics& graphics) {
                graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
                const float scale = rc.right / 452.0f;
                graphics.ScaleTransform(scale, scale);
                graphics.TranslateTransform(6, 6); // room for the ring
                Gdiplus::Font font(L"Segoe UI", 11, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
                Painter{graphics, g.snapshot, g.palette, font, ps.rcPaint.left == 0}.Draw();
            });
        });
        EndPaint(window, &ps);
        return 0;
    }
    return DefWindowProcW(window, message, w, l);
}

// ---- Window ----

void Refresh() {
    const bool wasConnected = g.snapshot.connected;
    g.snapshot = g.engine.GetSnapshot();
    const Snapshot& s = g.snapshot;

    Vec3 bias;
    switch (g.engine.PollGyroCalibration(bias)) {
    case GyroCalibration::Done:
        g.settings.gyroBias = bias;
        Commit();
        SetTextIfChanged(g.gyroText, L"Gyro calibrated.");
        break;
    case GyroCalibration::Moved:
        SetTextIfChanged(g.gyroText, s.connected
                                         ? L"The controller moved. Rest it and try again."
                                         : L"Connect the controller before calibrating.");
        break;
    default:
        break;
    }

    if (!IsWindowVisible(g.window)) {
        return; // nothing to draw while in the tray
    }
    SetTextIfChanged(g.status, s.status);
    SetTextIfChanged(g.connect, ConnectLabel());
    std::wstring detail;
    if (g.saveFailed) {
        detail = L"Could not save the settings in this folder.";
    } else if (s.connected) {
        detail = std::to_wstring(std::lround(s.reportsPerSecond)) + L" reports/s  ·  sticks: " +
                 (s.factoryCalibration ? L"factory calibration" : L"default calibration");
    }
    SetTextIfChanged(g.detail, detail);
    SetTextIfChanged(g.xboxStatus, !g.settings.xboxEnabled ? L"Off"
                                   : s.connected           ? s.xboxStatus
                                   : g.engine.IsPaused()   ? L"Removed"
                                                           : L"Waiting for the controller");
    SetTextIfChanged(g.dsuStatus,
                     s.dsuReady ? s.dsuStatus + (s.dsuClients ? L"  ·  connected"
                                                              : L"  ·  none connected")
                                : s.dsuStatus);
    if (s.connected != wasConnected) {
        InvalidateRect(g.panel, nullptr, FALSE);
    } else if (s.connected) {
        // Only the inside: the ring does not change and is the most expensive part to draw.
        RECT inner;
        GetClientRect(g.panel, &inner);
        InflateRect(&inner, -Scale(12), -Scale(12));
        InvalidateRect(g.panel, &inner, FALSE);
    }
}

void RemoveTrayIcon() {
    NOTIFYICONDATAW data{sizeof(data)};
    data.hWnd = g.window;
    data.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &data);
    g.inTray = false;
}

void HideToTray() {
    NOTIFYICONDATAW data{sizeof(data)};
    data.hWnd = g.window;
    data.uID = 1;
    data.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    data.uCallbackMessage = kTrayMessage;
    data.hIcon = LoadIconW(g.instance, MAKEINTRESOURCEW(kAppIcon));
    wcscpy_s(data.szTip, kTitle);
    // Without the icon the window would be unreachable; in that case, just minimize.
    if (Shell_NotifyIconW(NIM_ADD, &data)) {
        g.inTray = true;
        ShowWindow(g.window, SW_HIDE);
    }
}

void Restore() {
    if (g.inTray) {
        RemoveTrayIcon();
    }
    ShowWindow(g.window, SW_SHOW);
    ShowWindow(g.window, SW_RESTORE);
    SetForegroundWindow(g.window);
}

void OnCommand(int id, int code) {
    HWND control = GetDlgItem(g.window, id);
    Settings& s = g.settings;
    const auto checked = [&] { return Button_GetCheck(control) == BST_CHECKED; };
    const bool combo = code == CBN_SELCHANGE;
    switch (id) {
    case IdConnection:
        if (combo) {
            s.connection = static_cast<Connection>(ComboBox_GetCurSel(control));
            Commit();
        }
        break;
    case IdRegisterHost:
        if (checked() &&
            MessageBoxW(g.window,
                        L"On the next Bluetooth connection with SYNC, the controller will save this PC "
                        L"as its owner. Your Switch 2 will stop recognizing it until you pair it with "
                        L"the console again.\n\nThe benefit is reconnecting without holding SYNC every "
                        L"time. This feature is experimental.\n\nTurn it on?",
                        kTitle, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
            Button_SetCheck(control, BST_UNCHECKED);
            break;
        }
        s.registerHost = checked();
        Commit();
        break;
    case IdXbox:
        s.xboxEnabled = checked();
        Commit();
        break;
    case IdLetters:
        s.mapping.matchLetters = checked();
        Commit();
        break;
    case IdDsu:
        s.dsuEnabled = checked();
        Commit();
        break;
    case IdGL:
    case IdGR:
    case IdC:
    case IdCapture:
        if (combo) {
            int& target = id == IdGL   ? s.mapping.gl
                          : id == IdGR ? s.mapping.gr
                          : id == IdC  ? s.mapping.c
                                       : s.mapping.capture;
            target = ComboBox_GetCurSel(control);
            Commit();
        }
        break;
    case IdConnect:
        if (g.engine.IsPaused()) {
            g.engine.Resume();
        } else {
            g.engine.Pause();
        }
        Refresh();
        break;
    case IdTheme:
        s.theme = (s.theme + 1) % 3;
        Commit();
        SetTextIfChanged(g.themeButton, ThemeLabel());
        ApplyTheme();
        break;
    case IdRumbleTest:
        g.engine.TestRumble();
        break;
    case IdGyro:
        SetTextIfChanged(g.gyroText, L"Calibrating… do not move the controller.");
        g.engine.StartGyroCalibration();
        break;
    case IdLog:
        ShellExecuteW(g.window, L"open", L"notepad.exe", (L"\"" + g.logPath + L"\"").c_str(),
                      nullptr, SW_SHOWNORMAL);
        break;
    case IdTrayOpen:
        Restore();
        break;
    case IdTrayExit:
        DestroyWindow(g.window);
        break;
    }
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM w, LPARAM l) {
    static const UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    if (message == taskbarCreated && g.inTray) {
        HideToTray(); // Explorer restarted and lost the icon
        return 0;
    }
    switch (message) {
    case WM_CREATE:
        g.window = window;
        CreateControls();
        UpdateSliderTexts();
        Layout();
        ApplyTheme();
        SetTimer(window, kTimer, 33, nullptr);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(window, &ps);
        RECT rc;
        GetClientRect(window, &rc);
        PaintWindow(dc, rc);
        EndPaint(window, &ps);
        return 0;
    }
    case WM_NOTIFY: {
        const NMHDR* header = reinterpret_cast<const NMHDR*>(l);
        if (header->code == NM_CUSTOMDRAW && header->idFrom != IdDeadzone && header->idFrom != IdRumble) {
            return OnButtonDraw(*reinterpret_cast<const NMCUSTOMDRAW*>(l));
        }
        break;
    }
    case WM_DRAWITEM:
        OnDrawListItem(*reinterpret_cast<const DRAWITEMSTRUCT*>(l));
        return TRUE;
    case WM_CTLCOLORLISTBOX:
        return reinterpret_cast<LRESULT>(g.cardBrush);
    case WM_SETTINGCHANGE: // includes switching between light and dark in Windows
    case WM_SYSCOLORCHANGE:
        ApplyTheme();
        break;
    case WM_TIMER:
        Refresh();
        return 0;
    case WM_COMMAND:
        OnCommand(LOWORD(w), HIWORD(w));
        return 0;
    case WM_HSCROLL: {
        const HWND slider = reinterpret_cast<HWND>(l);
        const int value = static_cast<int>(SendMessageW(slider, TBM_GETPOS, 0, 0));
        if (GetDlgCtrlID(slider) == IdDeadzone) {
            g.settings.mapping.deadzone = value / 100.0f;
        } else {
            g.settings.rumble = value / 100.0f;
        }
        Commit();
        return 0;
    }
    case WM_SYSCOMMAND:
        if ((w & 0xFFF0) == SC_MINIMIZE) {
            HideToTray();
            if (g.inTray) {
                return 0;
            }
        }
        break;
    case kTrayMessage:
        if (l == WM_LBUTTONUP || l == WM_LBUTTONDBLCLK) {
            Restore();
        } else if (l == WM_RBUTTONUP) {
            HMENU menu = CreatePopupMenu();
            AppendMenuW(menu, MF_STRING, IdTrayOpen, L"Open");
            AppendMenuW(menu, MF_STRING, IdConnect, ConnectLabel());
            AppendMenuW(menu, MF_STRING, IdTrayExit, L"Exit");
            POINT p;
            GetCursorPos(&p);
            SetForegroundWindow(window);
            TrackPopupMenu(menu, TPM_RIGHTBUTTON, p.x, p.y, 0, window, nullptr);
            DestroyMenu(menu);
        }
        return 0;
    case WM_DPICHANGED: {
        const RECT* r = reinterpret_cast<const RECT*>(l);
        SetWindowPos(window, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        Layout();
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    }
    case WM_DESTROY:
        if (g.inTray) {
            RemoveTrayIcon();
        }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, w, l);
}

// Path of the .ini and .log, without extension. They sit next to the executable, so the
// portable version carries everything along; in a protected folder like Program Files, they go to
// the user profile.
std::wstring DataPath() {
    wchar_t module[MAX_PATH];
    GetModuleFileNameW(nullptr, module, MAX_PATH);
    std::wstring base = module;
    base.resize(base.find_last_of(L'.'));
    HANDLE probe = CreateFileW((base + L".tmp").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (probe != INVALID_HANDLE_VALUE) {
        CloseHandle(probe);
        return base;
    }
    PWSTR profile = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &profile))) {
        const std::wstring folder = std::wstring(profile) + L"\\Pro2PC";
        if (CreateDirectoryW(folder.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS) {
            base = folder + L"\\Pro2PC";
        }
    }
    CoTaskMemFree(profile);
    return base;
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR commandLine, int show) {
    g.simulate = wcsstr(commandLine, L"--simulate") != nullptr;
    HANDLE single = CreateMutexW(nullptr, TRUE, L"Pro2PC.SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS && !g.simulate) { // simulation is only for tests
        if (HWND other = FindWindowW(kWindowClass, nullptr)) {
            SetForegroundWindow(other);
            PostMessageW(other, WM_COMMAND, IdTrayOpen, 0);
        }
        return 0;
    }

    const std::wstring base = DataPath();
    g.instance = instance;
    g.iniPath = base + L".ini";
    g.logPath = base + L".log";
    SetLogFile(g.logPath);
    g.settings = LoadSettings(g.iniPath);

    const INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_STANDARD_CLASSES | ICC_BAR_CLASSES};
    InitCommonControlsEx(&controls);
    ULONG_PTR gdiplus = 0;
    const Gdiplus::GdiplusStartupInput input;
    Gdiplus::GdiplusStartup(&gdiplus, &input, nullptr);

    WNDCLASSEXW wc{sizeof(wc)};
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpfnWndProc = PanelProc;
    wc.lpszClassName = kPanelClass;
    RegisterClassExW(&wc);
    wc.lpfnWndProc = WindowProc;
    wc.lpszClassName = kWindowClass;
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(kAppIcon));
    RegisterClassExW(&wc);

    constexpr DWORD style = (WS_OVERLAPPEDWINDOW & ~(WS_THICKFRAME | WS_MAXIMIZEBOX)) | WS_CLIPCHILDREN;
    const UINT dpi = GetDpiForSystem();
    RECT r{0, 0, MulDiv(kClientWidth, dpi, 96), MulDiv(kClientHeight, dpi, 96)};
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, dpi);
    if (!CreateWindowExW(0, kWindowClass, kTitle, style, CW_USEDEFAULT, CW_USEDEFAULT,
                         r.right - r.left, r.bottom - r.top, nullptr, nullptr, instance, nullptr)) {
        return 1;
    }
    g.engine.Start(EngineSettings());
    ShowWindow(g.window, show);

    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(g.window, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    g.engine.Stop();
    Gdiplus::GdiplusShutdown(gdiplus);
    CloseHandle(single);
    return 0;
}
