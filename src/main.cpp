// Janela principal.
#include <windows.h>
#include <windowsx.h>

#include <objidl.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <string>
#include <vector>

namespace Gdiplus {
using std::max;
using std::min;
} // namespace Gdiplus
#include <commctrl.h>
#include <gdiplus.h>
#include <shellapi.h>

#include "engine.h"
#include "link.h"

namespace {

using namespace s2;
using Gdiplus::Color;
using Gdiplus::RectF;

constexpr wchar_t kTitle[] = L"Pro2PC";
constexpr wchar_t kWindowClass[] = L"Pro2PCWindow";
constexpr wchar_t kPanelClass[] = L"Pro2PCPanel";
constexpr UINT kTrayMessage = WM_APP + 1;
constexpr UINT_PTR kTimer = 1;
constexpr int kClientWidth = 880, kClientHeight = 560;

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
};

struct Placement {
    HWND window;
    int x, y, w, h;
    bool title;
};

struct App {
    HINSTANCE instance = nullptr;
    HWND window = nullptr, panel = nullptr;
    HWND status = nullptr, detail = nullptr, xboxStatus = nullptr, dsuStatus = nullptr;
    HWND connect = nullptr;
    HWND deadzoneText = nullptr, rumbleText = nullptr, gyroText = nullptr;
    HFONT font = nullptr, titleFont = nullptr;
    std::vector<Placement> placements;
    Engine engine;
    Settings settings;
    Snapshot snapshot;
    std::wstring iniPath, logPath;
    bool inTray = false;
    bool loading = true;
    bool saveFailed = false;
} g;

int Scale(int value) {
    return MulDiv(value, static_cast<int>(GetDpiForWindow(g.window)), 96);
}

void SetTextIfChanged(HWND window, const std::wstring& text) {
    // Evita piscar e não repete anúncios em leitores de tela.
    std::wstring current(GetWindowTextLengthW(window) + 1, L'\0');
    current.resize(GetWindowTextW(window, current.data(), static_cast<int>(current.size())));
    if (current != text) {
        SetWindowTextW(window, text.c_str());
    }
}

HWND Add(const wchar_t* cls, const std::wstring& text, DWORD style, int id, int x, int y, int w,
         int h, bool title = false) {
    HWND window = CreateWindowExW(0, cls, text.c_str(), WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0,
                                  g.window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                  g.instance, nullptr);
    g.placements.push_back({window, x, y, w, h, title});
    return window;
}

HWND AddLabel(const std::wstring& text, int x, int y, int w, int h = 20, bool title = false) {
    return Add(L"STATIC", text, SS_NOPREFIX, -1, x, y, w, h, title);
}

HWND AddCheck(const std::wstring& text, int id, int x, int y, int w, bool on) {
    HWND window = Add(L"BUTTON", text, BS_AUTOCHECKBOX | WS_TABSTOP, id, x, y, w, 22);
    Button_SetCheck(window, on ? BST_CHECKED : BST_UNCHECKED);
    return window;
}

HWND AddCombo(int id, int x, int y, int w, const std::vector<const wchar_t*>& items, int selected) {
    HWND window = Add(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, id, x, y, w, 300);
    for (const wchar_t* item : items) {
        ComboBox_AddString(window, item);
    }
    ComboBox_SetCurSel(window, selected);
    return window;
}

HWND AddSlider(int id, int x, int y, int w, int max, int value) {
    HWND window = Add(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_NOTICKS | WS_TABSTOP, id, x, y, w, 28);
    SendMessageW(window, TBM_SETRANGE, TRUE, MAKELPARAM(0, max));
    SendMessageW(window, TBM_SETPOS, TRUE, value);
    return window;
}

void Layout() {
    if (g.font) {
        DeleteObject(g.font);
        DeleteObject(g.titleFont);
    }
    LOGFONTW lf{};
    SystemParametersInfoForDpi(SPI_GETICONTITLELOGFONT, sizeof(lf), &lf, 0,
                               GetDpiForWindow(g.window));
    g.font = CreateFontIndirectW(&lf);
    lf.lfWeight = FW_SEMIBOLD;
    lf.lfHeight = MulDiv(lf.lfHeight, 5, 4);
    g.titleFont = CreateFontIndirectW(&lf);
    for (const Placement& p : g.placements) {
        SendMessageW(p.window, WM_SETFONT, reinterpret_cast<WPARAM>(p.title ? g.titleFont : g.font),
                     TRUE);
        MoveWindow(p.window, Scale(p.x), Scale(p.y), Scale(p.w), Scale(p.h), TRUE);
    }
}

const wchar_t* ConnectLabel() {
    return g.engine.IsPaused() ? L"Conectar" : g.snapshot.connected ? L"Desconectar" : L"Parar busca";
}

void CreateControls() {
    const Settings& s = g.settings;

    g.status = AddLabel(L"Iniciando…", 20, 16, 440, 46, true);
    g.detail = AddLabel(L"", 20, 64, 440);
    g.panel = Add(kPanelClass, L"Visualização do controle", 0, -1, 20, 92, 440, 330);
    AddLabel(L"Xbox 360 virtual:", 20, 436, 130);
    g.xboxStatus = AddLabel(L"", 150, 436, 310, 36);
    AddLabel(L"Giroscópio (DSU):", 20, 474, 130);
    g.dsuStatus = AddLabel(L"", 150, 474, 310, 36);
    g.connect = Add(L"BUTTON", ConnectLabel(), WS_TABSTOP, IdConnect, 20, 516, 130, 28);
    Add(L"BUTTON", L"Abrir registro", WS_TABSTOP, IdLog, 160, 516, 120, 28);

    const int x = 490, w = 370;
    AddLabel(L"Conexão", x, 16, w, 24, true);
    AddCombo(IdConnection, x, 44, w,
             {L"Automática (USB, senão Bluetooth)", L"Somente USB", L"Somente Bluetooth"},
             std::min(static_cast<int>(s.connection), 2));
    AddCheck(L"Lembrar este PC no controle (desfaz o vínculo com o console)", IdRegisterHost, x, 74,
             w, s.registerHost);

    AddLabel(L"Controles", x, 112, w, 24, true);
    AddCheck(L"Criar controle Xbox 360 virtual", IdXbox, x, 138, w, s.xboxEnabled);
    AddCheck(L"Usar as letras impressas (A é A, B é B)", IdLetters, x, 162, w,
             s.mapping.matchLetters);
    std::vector<const wchar_t*> targets;
    for (const ExtraButtonTarget& t : ExtraButtonTargets()) {
        targets.push_back(t.label);
    }
    const auto extra = [&](const wchar_t* label, int id, int cx, int cy, int value) {
        AddLabel(label, cx, cy + 4, 54);
        AddCombo(id, cx + 54, cy, 120, targets, value);
    };
    extra(L"GL", IdGL, x, 192, s.mapping.gl);
    extra(L"GR", IdGR, x + 194, 192, s.mapping.gr);
    extra(L"C", IdC, x, 222, s.mapping.c);
    extra(L"Captura", IdCapture, x + 194, 222, s.mapping.capture);
    AddLabel(L"Zona morta", x, 260, 90);
    AddSlider(IdDeadzone, x + 90, 256, 220, 30, static_cast<int>(std::lround(s.mapping.deadzone * 100)));
    g.deadzoneText = AddLabel(L"", x + 320, 260, 50);

    AddLabel(L"Vibração", x, 304, w, 24, true);
    AddLabel(L"Intensidade", x, 336, 90);
    AddSlider(IdRumble, x + 90, 332, 220, 100, static_cast<int>(std::lround(s.rumble * 100)));
    g.rumbleText = AddLabel(L"", x + 320, 336, 50);
    Add(L"BUTTON", L"Testar vibração", WS_TABSTOP, IdRumbleTest, x, 364, 130, 28);

    AddLabel(L"Giroscópio", x, 412, w, 24, true);
    AddCheck(L"Enviar movimento para emuladores (DSU/Cemuhook)", IdDsu, x, 438, w, s.dsuEnabled);
    Add(L"BUTTON", L"Calibrar", WS_TABSTOP, IdGyro, x, 466, 100, 28);
    g.gyroText = AddLabel(L"Apoie o controle numa mesa antes de calibrar.", x + 110, 464, 260, 40);
}

void UpdateSliderTexts() {
    SetTextIfChanged(g.deadzoneText,
                     std::to_wstring(std::lround(g.settings.mapping.deadzone * 100)) + L"%");
    SetTextIfChanged(g.rumbleText, std::to_wstring(std::lround(g.settings.rumble * 100)) + L"%");
}

void Commit() {
    g.saveFailed = !SaveSettings(g.iniPath, g.settings);
    g.engine.Apply(g.settings);
    UpdateSliderTexts();
}

// ---- Desenho do controle ----

struct Painter {
    Gdiplus::Graphics& graphics;
    float scale;
    const Snapshot& s;
    Gdiplus::Font& font;

    const Color ink{255, 60, 64, 72}, idle{255, 226, 229, 234}, active{255, 0, 120, 212},
        body{255, 246, 247, 249}, white{255, 255, 255, 255};

    bool On(uint32_t button) const { return (s.pad.buttons & button) != 0; }

    void Text(const wchar_t* text, RectF r, Color color,
              Gdiplus::StringAlignment align = Gdiplus::StringAlignmentCenter) const {
        Gdiplus::StringFormat format;
        format.SetAlignment(align);
        format.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        format.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
        Gdiplus::SolidBrush brush(color);
        graphics.DrawString(text, -1, &font, r, &format, &brush);
    }

    void Rounded(RectF r, float radius, Color fill) const {
        Gdiplus::GraphicsPath path;
        const float d = radius * 2;
        path.AddArc(r.X, r.Y, d, d, 180, 90);
        path.AddArc(r.GetRight() - d, r.Y, d, d, 270, 90);
        path.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0, 90);
        path.AddArc(r.X, r.GetBottom() - d, d, d, 90, 90);
        path.CloseFigure();
        Gdiplus::SolidBrush brush(fill);
        graphics.FillPath(&brush, &path);
    }

    void Pill(const wchar_t* label, uint32_t button, float x, float y, float w, float h) const {
        Rounded({x, y, w, h}, h / 2.2f, On(button) ? active : idle);
        Text(label, {x, y, w, h}, On(button) ? white : ink);
    }

    void Round(const wchar_t* label, uint32_t button, float cx, float cy, float r) const {
        Gdiplus::SolidBrush brush(On(button) ? active : idle);
        graphics.FillEllipse(&brush, cx - r, cy - r, r * 2, r * 2);
        Text(label, {cx - r - 6, cy - r, r * 2 + 12, r * 2}, On(button) ? white : ink);
    }

    void Stick(const StickValue& v, uint32_t button, float cx, float cy) const {
        constexpr float kRange = 34, kDot = 13;
        Gdiplus::SolidBrush base(idle), dot(On(button) ? active : ink);
        graphics.FillEllipse(&base, cx - kRange, cy - kRange, kRange * 2, kRange * 2);
        const float reach = kRange - kDot;
        graphics.FillEllipse(&dot, cx + v.x * reach - kDot, cy - v.y * reach - kDot, kDot * 2,
                             kDot * 2);
    }

    void MotionBar(const wchar_t* label, float dps, float y) const {
        constexpr float kLeft = 130, kWidth = 220, kFull = 360;
        Text(label, {20, y, 105, 14}, ink, Gdiplus::StringAlignmentNear);
        Rounded({kLeft, y + 3, kWidth, 8}, 4, idle);
        const float center = kLeft + kWidth / 2;
        const float size = std::clamp(dps / kFull, -1.0f, 1.0f) * kWidth / 2;
        Gdiplus::SolidBrush brush(active);
        graphics.FillRectangle(&brush, std::min(center, center + size), y + 3, std::fabs(size), 8.0f);
        wchar_t value[32];
        swprintf_s(value, L"%.0f°/s", dps);
        Text(value, {kLeft + kWidth + 5, y, 65, 14}, ink, Gdiplus::StringAlignmentFar);
    }

    void Draw() const {
        Rounded({0, 0, 440, 330}, 10, white);
        Pill(L"ZL", BtnZL, 40, 12, 70, 20);
        Pill(L"L", BtnL, 116, 12, 60, 20);
        Pill(L"R", BtnR, 264, 12, 60, 20);
        Pill(L"ZR", BtnZR, 330, 12, 70, 20);
        Rounded({24, 40, 392, 186}, 46, body);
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
            Text(L"Sem dados: nenhum controle conectado", {0, 252, 440, 40}, ink);
        } else if (!s.pad.hasMotion) {
            Text(s.note.empty() ? L"O controle ainda não enviou dados de movimento" : s.note.c_str(),
                 {0, 252, 440, 40}, ink);
        } else {
            const DsuMotion m = ToDsuMotion(s.pad);
            MotionBar(L"Subir/descer", m.pitch, 244);
            MotionBar(L"Virar", m.yaw, 268);
            MotionBar(L"Inclinar", m.roll, 292);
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
        Gdiplus::Bitmap bitmap(std::max<LONG>(rc.right, 1), std::max<LONG>(rc.bottom, 1));
        Gdiplus::Graphics graphics(&bitmap);
        graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
        Color background;
        background.SetFromCOLORREF(GetSysColor(COLOR_BTNFACE));
        graphics.Clear(background);
        const float scale = rc.right / 440.0f;
        graphics.ScaleTransform(scale, scale);
        Gdiplus::Font font(L"Segoe UI", 11, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Painter{graphics, scale, g.snapshot, font}.Draw();
        Gdiplus::Graphics(dc).DrawImage(&bitmap, 0, 0, rc.right, rc.bottom);
        EndPaint(window, &ps);
        return 0;
    }
    return DefWindowProcW(window, message, w, l);
}

// ---- Janela ----

void Refresh() {
    const bool wasConnected = g.snapshot.connected;
    g.snapshot = g.engine.GetSnapshot();
    const Snapshot& s = g.snapshot;

    Vec3 bias;
    switch (g.engine.PollGyroCalibration(bias)) {
    case GyroCalibration::Done:
        g.settings.gyroBias = bias;
        Commit();
        SetTextIfChanged(g.gyroText, L"Giroscópio calibrado.");
        break;
    case GyroCalibration::Moved:
        SetTextIfChanged(g.gyroText, s.connected
                                         ? L"O controle se moveu. Apoie-o e tente de novo."
                                         : L"Conecte o controle antes de calibrar.");
        break;
    default:
        break;
    }

    if (!IsWindowVisible(g.window)) {
        return; // na bandeja não há o que desenhar
    }
    SetTextIfChanged(g.status, s.status);
    SetTextIfChanged(g.connect, ConnectLabel());
    std::wstring detail;
    if (g.saveFailed) {
        detail = L"Não foi possível salvar as configurações nesta pasta.";
    } else if (s.connected) {
        detail = std::to_wstring(std::lround(s.reportsPerSecond)) + L" leituras/s  ·  analógicos: " +
                 (s.factoryCalibration ? L"calibração do controle" : L"calibração padrão");
        if (s.pad.batteryLevel >= 0) {
            detail += L"  ·  bateria " + std::to_wstring(s.pad.batteryLevel) + L"/9";
        }
    }
    SetTextIfChanged(g.detail, detail);
    SetTextIfChanged(g.xboxStatus, !g.settings.xboxEnabled ? L"Desligado"
                                   : s.connected           ? s.xboxStatus
                                   : g.engine.IsPaused()   ? L"Removido"
                                                           : L"Aguardando o controle");
    SetTextIfChanged(g.dsuStatus,
                     s.dsuReady ? s.dsuStatus + (s.dsuClients ? L"  ·  emulador conectado"
                                                              : L"  ·  nenhum emulador conectado")
                                : s.dsuStatus);
    if (s.connected || wasConnected) {
        InvalidateRect(g.panel, nullptr, FALSE);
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
    data.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(data.szTip, kTitle);
    // Sem o ícone a janela ficaria inalcançável; nesse caso, só minimiza.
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
                        L"Na próxima conexão por Bluetooth com SYNC, o controle vai gravar este PC "
                        L"como dono. Seu Switch 2 deixará de reconhecê-lo até você pareá-lo de novo "
                        L"no console.\n\nA vantagem é reconectar sem segurar SYNC toda vez. Este "
                        L"recurso é experimental.\n\nAtivar?",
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
    case IdRumbleTest:
        g.engine.TestRumble();
        break;
    case IdGyro:
        SetTextIfChanged(g.gyroText, L"Calibrando… não mexa no controle.");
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
        HideToTray(); // o Explorer reiniciou e perdeu o ícone
        return 0;
    }
    switch (message) {
    case WM_CREATE:
        g.window = window;
        CreateControls();
        UpdateSliderTexts();
        Layout();
        SetTimer(window, kTimer, 33, nullptr);
        return 0;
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
            AppendMenuW(menu, MF_STRING, IdTrayOpen, L"Abrir");
            AppendMenuW(menu, MF_STRING, IdConnect, ConnectLabel());
            AppendMenuW(menu, MF_STRING, IdTrayExit, L"Sair");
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

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR commandLine, int show) {
    const bool simulate = wcsstr(commandLine, L"--simulate") != nullptr;
    HANDLE single = CreateMutexW(nullptr, TRUE, L"Pro2PC.SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS && !simulate) { // a simulação é só para testes
        if (HWND other = FindWindowW(kWindowClass, nullptr)) {
            SetForegroundWindow(other);
            PostMessageW(other, WM_COMMAND, IdTrayOpen, 0);
        }
        return 0;
    }

    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring base = path;
    base.resize(base.find_last_of(L'.'));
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
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    RegisterClassExW(&wc);

    constexpr DWORD style = WS_OVERLAPPEDWINDOW & ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
    const UINT dpi = GetDpiForSystem();
    RECT r{0, 0, MulDiv(kClientWidth, dpi, 96), MulDiv(kClientHeight, dpi, 96)};
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, dpi);
    if (!CreateWindowExW(0, kWindowClass, kTitle, style, CW_USEDEFAULT, CW_USEDEFAULT,
                         r.right - r.left, r.bottom - r.top, nullptr, nullptr, instance, nullptr)) {
        return 1;
    }
    Settings initial = g.settings;
    if (simulate) {
        initial.connection = Connection::Simulated;
    }
    g.engine.Start(initial);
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
