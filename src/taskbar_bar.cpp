#include "taskbar_bar.h"

#include <dwmapi.h>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace {

constexpr wchar_t kBarClassName[] = L"VDesktopSelectorTaskbarBar";

constexpr float kDotDiameterDip = 10.0f;
constexpr float kDotSpacingDip = 8.0f;
constexpr float kStrokeWidthDip = 1.6f;
constexpr float kPadXDip = 6.0f;
constexpr float kPadYDip = 6.0f;
constexpr int kEdgeMarginDip = 14;

inline float Clamp01(float v) {
    return std::clamp(v, 0.0f, 1.0f);
}

inline uint8_t Premul(uint8_t channel, uint8_t alpha) {
    return static_cast<uint8_t>((static_cast<uint32_t>(channel) * alpha + 127) / 255);
}

bool IsShellWindowClass(HWND hwnd) {
    wchar_t cls[64]{};
    if (!GetClassNameW(hwnd, cls, static_cast<int>(std::size(cls)))) {
        return false;
    }
    return lstrcmpW(cls, L"Shell_TrayWnd") == 0 ||
           lstrcmpW(cls, L"Shell_SecondaryTrayWnd") == 0 ||
           lstrcmpW(cls, L"Progman") == 0 ||
           lstrcmpW(cls, L"WorkerW") == 0;
}

bool IsWindowCloaked(HWND hwnd) {
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked)))) {
        return cloaked != 0;
    }
    return false;
}

// Returns true if 'target' appears above 'hwnd' in the Z-order.
bool IsWindowBehind(HWND hwnd, HWND target) {
    for (HWND cur = GetWindow(hwnd, GW_HWNDPREV); cur != nullptr; cur = GetWindow(cur, GW_HWNDPREV)) {
        if (cur == target) {
            return true;
        }
    }
    return false;
}

UINT QueryWindowDpi(HWND hwnd) {
    if (hwnd) {
        UINT dpi = GetDpiForWindow(hwnd);
        if (dpi > 0) {
            return dpi;
        }
    }
    return 96;
}

} // namespace

COLORREF QuerySystemAccentColor() {
    // Primary: HKCU\Software\Microsoft\Windows\DWM\AccentColor (0xAABBGGRR)
    DWORD accent = 0;
    DWORD size = sizeof(accent);
    if (RegGetValueW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\DWM",
            L"AccentColor",
            RRF_RT_REG_DWORD,
            nullptr,
            &accent,
            &size) == ERROR_SUCCESS) {
        return RGB(accent & 0xFF, (accent >> 8) & 0xFF, (accent >> 16) & 0xFF);
    }

    // Fallback: DwmGetColorizationColor (0xAARRGGBB)
    DWORD colorization = 0;
    BOOL opaque = FALSE;
    if (SUCCEEDED(DwmGetColorizationColor(&colorization, &opaque))) {
        return RGB((colorization >> 16) & 0xFF, (colorization >> 8) & 0xFF, colorization & 0xFF);
    }

    return GetSysColor(COLOR_HIGHLIGHT);
}

HICON CreateTrayAccentIcon(COLORREF accentColor) {
    constexpr int kSize = 32;

    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = kSize;
    bi.bV5Height = -kSize; // top-down
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    void* bits = nullptr;
    HDC screenDc = GetDC(nullptr);
    HBITMAP colorBmp = CreateDIBSection(
        screenDc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screenDc);

    if (!colorBmp || !bits) {
        if (colorBmp) {
            DeleteObject(colorBmp);
        }
        return nullptr;
    }

    auto* pixels = static_cast<uint32_t*>(bits);
    std::memset(pixels, 0, kSize * kSize * sizeof(uint32_t));

    const uint8_t r = GetRValue(accentColor);
    const uint8_t g = GetGValue(accentColor);
    const uint8_t b = GetBValue(accentColor);

    // Draw two crisp dots: left filled, right outlined
    const float cy = kSize * 0.5f;
    const float cx1 = 9.0f;
    const float cx2 = 23.0f;
    const float radius = 6.0f;
    const float stroke = 2.0f;

    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            const float px = x + 0.5f;
            const float py = y + 0.5f;

            const float d1 = std::hypotf(px - cx1, py - cy);
            const float cov1 = Clamp01(radius + 0.5f - d1);

            const float d2 = std::hypotf(px - cx2, py - cy);
            const float outer2 = Clamp01(radius + 0.5f - d2);
            const float inner2 = Clamp01((radius - stroke) + 0.5f - d2);
            const float cov2 = std::max(0.0f, outer2 - inner2);

            const float cov = std::max(cov1, cov2);
            if (cov > 0.0f) {
                const uint8_t a = static_cast<uint8_t>(std::lround(cov * 255.0f));
                // Non-premultiplied BGRA for HICON alpha bitmap
                pixels[y * kSize + x] =
                    (static_cast<uint32_t>(a) << 24) |
                    (static_cast<uint32_t>(r) << 16) |
                    (static_cast<uint32_t>(g) << 8) |
                    static_cast<uint32_t>(b);
            }
        }
    }

    HBITMAP maskBmp = CreateBitmap(kSize, kSize, 1, 1, nullptr);
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmColor = colorBmp;
    ii.hbmMask = maskBmp;

    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(colorBmp);
    DeleteObject(maskBmp);
    return icon;
}

TaskbarBar::~TaskbarBar() {
    Destroy();
}

bool TaskbarBar::Create(HINSTANCE instance, SelectCallback onSelect, ContextMenuCallback onContextMenu) {
    instance_ = instance;
    onSelect_ = std::move(onSelect);
    onContextMenu_ = std::move(onContextMenu);
    accentColor_ = QuerySystemAccentColor();

    if (!EnsureWindow()) {
        return false;
    }

    HWND taskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (taskbar) {
        EnsureTaskbarOwner(taskbar);
    }
    return true;
}

bool TaskbarBar::EnsureWindow() {
    if (hwnd_ && IsWindow(hwnd_)) {
        return true;
    }
    hwnd_ = nullptr;
    visible_ = false;
    trackingMouse_ = false;
    hoveredIndex_ = -1;

    if (!instance_) {
        return false;
    }

    if (!classRegistered_) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = &TaskbarBar::WndProc;
        wc.hInstance = instance_;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kBarClassName;
        if (RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
            classRegistered_ = true;
        }
    }

    hwnd_ = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
        kBarClassName,
        L"",
        WS_POPUP,
        0,
        0,
        1,
        1,
        nullptr,
        nullptr,
        instance_,
        this);

    return hwnd_ != nullptr;
}

bool TaskbarBar::EnsureTaskbarOwner(HWND taskbar) {
    if (!hwnd_ || !taskbar || !IsWindow(taskbar)) {
        return false;
    }
    if (GetWindow(hwnd_, GW_OWNER) == taskbar) {
        return false;
    }

    SetLastError(0);
    SetWindowLongPtrW(hwnd_, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(taskbar));
    return GetWindow(hwnd_, GW_OWNER) == taskbar;
}

void TaskbarBar::DetachOwner() {
    if (hwnd_ && IsWindow(hwnd_) && GetWindow(hwnd_, GW_OWNER) != nullptr) {
        SetWindowLongPtrW(hwnd_, GWLP_HWNDPARENT, 0);
    }
}

void TaskbarBar::Destroy() {
    DetachOwner();
    if (hwnd_) {
        HWND h = hwnd_;
        hwnd_ = nullptr;
        DestroyWindow(h);
    }
    visible_ = false;
    trackingMouse_ = false;
    hoveredIndex_ = -1;
}

void TaskbarBar::SetDesktops(const std::vector<DesktopInfo>& desktops) {
    desktops_ = desktops;
    if (hoveredIndex_ >= static_cast<int>(desktops_.size())) {
        hoveredIndex_ = -1;
    }
    SyncWithTaskbar(true, true);
}

void TaskbarBar::RefreshAccentColor() {
    COLORREF next = QuerySystemAccentColor();
    if (next != accentColor_) {
        accentColor_ = next;
        RenderLayered();
    }
}

void TaskbarBar::SetRightAligned(bool rightAligned) {
    if (rightAligned_ == rightAligned) {
        return;
    }
    rightAligned_ = rightAligned;
    SyncWithTaskbar(true);
}

bool TaskbarBar::ShouldBeVisible(HWND taskbar, RECT& outTaskbarRect) const {
    if (!taskbar || !IsWindowVisible(taskbar) || desktops_.empty()) {
        return false;
    }

    if (!GetWindowRect(taskbar, &outTaskbarRect)) {
        return false;
    }

    HMONITOR mon = MonitorFromWindow(taskbar, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) {
        return false;
    }

    // Detect auto-hidden taskbar (collapsed or slid off monitor)
    RECT visiblePart{};
    if (!IntersectRect(&visiblePart, &outTaskbarRect, &mi.rcMonitor)) {
        return false;
    }
    const int visW = visiblePart.right - visiblePart.left;
    const int visH = visiblePart.bottom - visiblePart.top;
    if (visW <= 6 || visH <= 6) {
        return false;
    }

    // Hide during D3D fullscreen or presentation mode
    QUERY_USER_NOTIFICATION_STATE quns = QUNS_ACCEPTS_NOTIFICATIONS;
    if (SUCCEEDED(SHQueryUserNotificationState(&quns))) {
        if (quns == QUNS_RUNNING_D3D_FULL_SCREEN) {
            return false;
        }
    }

    // Hide if a foreground non-shell window covers the entire monitor AND sits
    // above the taskbar (e.g. borderless fullscreen / video / Win10 Task View).
    // When the taskbar remains above the foreground window (e.g. Win11 Task View
    // or taskbar revealed over a fullscreen window), keep the buttons visible.
    HWND fg = GetForegroundWindow();
    if (fg && fg != hwnd_ && !IsShellWindowClass(fg) && IsWindowVisible(fg) && !IsWindowCloaked(fg)) {
        if (MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST) == mon) {
            RECT fgRect{};
            if (GetWindowRect(fg, &fgRect)) {
                const bool coversMonitor =
                    fgRect.left <= mi.rcMonitor.left &&
                    fgRect.top <= mi.rcMonitor.top &&
                    fgRect.right >= mi.rcMonitor.right &&
                    fgRect.bottom >= mi.rcMonitor.bottom;
                if (coversMonitor && IsWindowBehind(taskbar, fg)) {
                    return false;
                }
            }
        }
    }

    return true;
}

void TaskbarBar::SyncWithTaskbar(bool forceZOrder, bool forceRedraw) {
    if (!EnsureWindow()) {
        return;
    }

    HWND taskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
    RECT tbRect{};
    if (!ShouldBeVisible(taskbar, tbRect)) {
        if (visible_ || IsWindowVisible(hwnd_)) {
            ShowWindow(hwnd_, SW_HIDE);
            visible_ = false;
        }
        return;
    }

    // Bind Shell_TrayWnd as Win32 owner so DWM keeps our top-level WS_POPUP
    // strictly above the taskbar even when Windows promotes Shell_TrayWnd to
    // ZBID_IMMERSIVE_MOGO (e.g. Task View, Start Menu, Search).
    const bool ownerChanged = EnsureTaskbarOwner(taskbar);

    const UINT newDpi = QueryWindowDpi(taskbar);
    const bool dpiChanged = (newDpi != dpi_);
    if (dpiChanged) {
        dpi_ = newDpi;
    }

    const float scale = static_cast<float>(dpi_) / 96.0f;
    const int count = static_cast<int>(desktops_.size());
    const float dotsSpan = count * (kDotDiameterDip * scale) +
                           std::max(0, count - 1) * (kDotSpacingDip * scale);
    const int newW = std::max(1, static_cast<int>(std::ceil(dotsSpan + 2.0f * kPadXDip * scale)));
    const int newH = std::max(1, static_cast<int>(std::ceil(kDotDiameterDip * scale + 2.0f * kPadYDip * scale)));

    const int tbW = tbRect.right - tbRect.left;
    const int tbH = tbRect.bottom - tbRect.top;
    const int edgeMargin = MulDiv(kEdgeMarginDip, static_cast<int>(dpi_), 96);

    int newX = tbRect.left + edgeMargin;
    int newY = tbRect.top + (tbH - newH) / 2;

    if (rightAligned_) {
        // Right-align before the notification area rather than covering its icons.
        int rightEdge = tbRect.right;
        HWND trayNotify = FindWindowExW(taskbar, nullptr, L"TrayNotifyWnd", nullptr);
        RECT trayRect{};
        if (trayNotify && IsWindowVisible(trayNotify) && GetWindowRect(trayNotify, &trayRect) &&
            trayRect.left > tbRect.left && trayRect.left < tbRect.right) {
            rightEdge = trayRect.left;
        }
        newX = std::max(static_cast<int>(tbRect.left), rightEdge - newW - edgeMargin);
    }

    // Keep within taskbar bounds for narrow vertical taskbars on Windows 10
    if (tbW < tbH) {
        newX = tbRect.left + std::max(0, (tbW - newW) / 2);
        newY = tbRect.top + edgeMargin;
    }

    const bool sizeChanged = (newW != width_ || newH != height_);
    const bool posChanged = (newX != lastX_ || newY != lastY_);
    width_ = newW;
    height_ = newH;
    lastX_ = newX;
    lastY_ = newY;

    const bool actuallyVisible = (IsWindowVisible(hwnd_) != FALSE);
    if (!actuallyVisible) {
        visible_ = false;
    }

    if (forceRedraw || sizeChanged || dpiChanged || !visible_) {
        RenderLayered();
    }

    const bool behindTaskbar = visible_ && IsWindowBehind(hwnd_, taskbar);
    const bool needZOrder = !visible_ || ownerChanged || forceZOrder || behindTaskbar;
    if (needZOrder || posChanged || sizeChanged) {
        UINT flags = SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOOWNERZORDER;
        if (!needZOrder) {
            flags |= SWP_NOZORDER;
        }
        SetWindowPos(
            hwnd_,
            HWND_TOPMOST,
            lastX_,
            lastY_,
            width_,
            height_,
            flags);
        visible_ = true;
    }
}

void TaskbarBar::RenderLayered() {
    if (!hwnd_ || width_ <= 0 || height_ <= 0 || desktops_.empty()) {
        return;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = width_;
    bmi.bmiHeader.biHeight = -height_; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    HDC screenDc = GetDC(nullptr);
    HDC memDc = CreateCompatibleDC(screenDc);

    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib || !bits) {
        if (dib) {
            DeleteObject(dib);
        }
        DeleteDC(memDc);
        ReleaseDC(nullptr, screenDc);
        return;
    }

    HGDIOBJ oldBmp = SelectObject(memDc, dib);
    auto* pixels = static_cast<uint32_t*>(bits);
    std::memset(pixels, 0, static_cast<size_t>(width_) * height_ * sizeof(uint32_t));

    const float scale = static_cast<float>(dpi_) / 96.0f;
    const float diameter = kDotDiameterDip * scale;
    const float radius = diameter * 0.5f;
    const float spacing = kDotSpacingDip * scale;
    const float pitch = diameter + spacing;
    const float stroke = std::max(1.25f, kStrokeWidthDip * scale);
    const float startX = kPadXDip * scale + radius;
    const float centerY = height_ * 0.5f;

    const uint8_t ar = GetRValue(accentColor_);
    const uint8_t ag = GetGValue(accentColor_);
    const uint8_t ab = GetBValue(accentColor_);

    const int count = static_cast<int>(desktops_.size());

    for (int y = 0; y < height_; ++y) {
        const float py = y + 0.5f;
        for (int x = 0; x < width_; ++x) {
            const float px = x + 0.5f;

            float alpha = 0.0f;
            for (int i = 0; i < count; ++i) {
                const float cx = startX + i * pitch;
                const float dx = px - cx;
                if (std::fabs(dx) > radius + 1.5f) {
                    continue;
                }
                const float dy = py - centerY;
                const float dist = std::hypotf(dx, dy);
                if (dist > radius + 1.5f) {
                    continue;
                }

                const bool isActive = desktops_[i].isActive;
                const bool isHovered = (i == hoveredIndex_);

                if (isActive) {
                    const float cov = Clamp01(radius + 0.5f - dist);
                    alpha = std::max(alpha, cov);
                } else {
                    const float outer = Clamp01(radius + 0.5f - dist);
                    const float inner = Clamp01((radius - stroke) + 0.5f - dist);
                    const float ring = std::max(0.0f, outer - inner);
                    const float ringOpacity = isHovered ? 1.0f : 0.78f;
                    const float fillOpacity = isHovered ? 0.28f : 0.0f;
                    const float cov = std::min(1.0f, ring * ringOpacity + inner * fillOpacity);
                    alpha = std::max(alpha, cov);
                }
            }

            uint8_t a = static_cast<uint8_t>(std::lround(Clamp01(alpha) * 255.0f));
            if (a == 0) {
                // Invisible alpha=1 hit target so small dots are effortless to click/hover
                pixels[y * width_ + x] = 0x01000000u;
            } else {
                const uint8_t pr = Premul(ar, a);
                const uint8_t pg = Premul(ag, a);
                const uint8_t pb = Premul(ab, a);
                pixels[y * width_ + x] =
                    (static_cast<uint32_t>(a) << 24) |
                    (static_cast<uint32_t>(pr) << 16) |
                    (static_cast<uint32_t>(pg) << 8) |
                    static_cast<uint32_t>(pb);
            }
        }
    }

    POINT ptDst{lastX_, lastY_};
    SIZE szWnd{width_, height_};
    POINT ptSrc{0, 0};
    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.SourceConstantAlpha = 255;
    blend.AlphaFormat = AC_SRC_ALPHA;

    UpdateLayeredWindow(hwnd_, screenDc, &ptDst, &szWnd, memDc, &ptSrc, 0, &blend, ULW_ALPHA);

    SelectObject(memDc, oldBmp);
    DeleteObject(dib);
    DeleteDC(memDc);
    ReleaseDC(nullptr, screenDc);
}

int TaskbarBar::HitTestDot(int clientX, int clientY) const {
    if (desktops_.empty() || clientY < 0 || clientY >= height_) {
        return -1;
    }

    const float scale = static_cast<float>(dpi_) / 96.0f;
    const float diameter = kDotDiameterDip * scale;
    const float radius = diameter * 0.5f;
    const float pitch = diameter + kDotSpacingDip * scale;
    const float startX = kPadXDip * scale + radius;
    const float halfHit = pitch * 0.5f;

    const float px = static_cast<float>(clientX);
    for (size_t i = 0; i < desktops_.size(); ++i) {
        const float cx = startX + static_cast<float>(i) * pitch;
        if (std::fabs(px - cx) <= halfHit) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void TaskbarBar::UpdateHover(int newHover) {
    if (newHover != hoveredIndex_) {
        hoveredIndex_ = newHover;
        RenderLayered();
    }
}

LRESULT CALLBACK TaskbarBar::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    TaskbarBar* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<TaskbarBar*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<TaskbarBar*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (msg == WM_NCDESTROY) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        if (self && self->hwnd_ == hwnd) {
            self->hwnd_ = nullptr;
            self->visible_ = false;
            self->trackingMouse_ = false;
            self->hoveredIndex_ = -1;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    if (self) {
        return self->HandleMessage(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT TaskbarBar::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;

        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            break;

        case WM_MOUSEMOVE: {
            if (!trackingMouse_) {
                TRACKMOUSEEVENT tme{};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd_;
                TrackMouseEvent(&tme);
                trackingMouse_ = true;
            }
            const int x = static_cast<short>(LOWORD(lParam));
            const int y = static_cast<short>(HIWORD(lParam));
            UpdateHover(HitTestDot(x, y));
            return 0;
        }

        case WM_MOUSELEAVE:
            trackingMouse_ = false;
            UpdateHover(-1);
            return 0;

        case WM_LBUTTONUP: {
            const int x = static_cast<short>(LOWORD(lParam));
            const int y = static_cast<short>(HIWORD(lParam));
            const int idx = HitTestDot(x, y);
            if (idx >= 0 && static_cast<size_t>(idx) < desktops_.size()) {
                if (!desktops_[idx].isActive && onSelect_) {
                    onSelect_(static_cast<size_t>(idx));
                }
            }
            return 0;
        }

        case WM_RBUTTONUP: {
            if (onContextMenu_) {
                POINT pt{};
                GetCursorPos(&pt);
                onContextMenu_(pt);
            }
            return 0;
        }

        case WM_DWMCOLORIZATIONCOLORCHANGED:
            RefreshAccentColor();
            return 0;

        case WM_SETTINGCHANGE:
            if (lParam && lstrcmpW(reinterpret_cast<LPCWSTR>(lParam), L"ImmersiveColorSet") == 0) {
                RefreshAccentColor();
            }
            SyncWithTaskbar(false);
            return 0;

        case WM_DISPLAYCHANGE:
        case WM_DPICHANGED:
            SyncWithTaskbar(true);
            return 0;

        default:
            break;
    }

    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}
