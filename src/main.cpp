#include "taskbar_bar.h"
#include "virtual_desktop.h"

#include <objbase.h>
#include <shellapi.h>
#include <windows.h>

#include <cwchar>
#include <string>
#include <vector>

namespace {

constexpr wchar_t kMutexName[] = L"Local\\VDesktopSelector_SingleInstance";
constexpr wchar_t kHostClassName[] = L"VDesktopSelectorTrayHost";

constexpr UINT kTrayIconId = 1;
constexpr UINT kMsgTrayIcon = WM_APP + 1;
constexpr UINT kMsgDesktopChanged = WM_APP + 2;
constexpr UINT kMsgTaskbarSync = WM_APP + 3;

constexpr UINT_PTR kTimerPollId = 1;
constexpr UINT_PTR kTimerReconnectId = 2;
constexpr UINT_PTR kTimerSettleId = 3;

#ifndef EVENT_OBJECT_CLOAKED
constexpr DWORD EVENT_OBJECT_CLOAKED = 0x8017;
#endif
#ifndef EVENT_OBJECT_UNCLOAKED
constexpr DWORD EVENT_OBJECT_UNCLOAKED = 0x8018;
#endif

constexpr UINT kCmdDesktopBase = 1000;
constexpr UINT kCmdAutoStart = 2000;
constexpr UINT kCmdRefresh = 2001;
constexpr UINT kCmdExit = 2002;
constexpr UINT kCmdAlignRight = 2003;

constexpr wchar_t kRunKeyPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValueName[] = L"VDesktopSelector";
constexpr wchar_t kSettingsKeyPath[] = L"Software\\VDesktopSelector";
constexpr wchar_t kAlignRightValueName[] = L"AlignRight";

std::wstring GetCurrentExePath() {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        DWORD len = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (len == 0) {
            return {};
        }
        if (len < path.size()) {
            path.resize(len);
            return path;
        }
        if (path.size() >= 32768) {
            return {};
        }
        path.resize(path.size() * 2);
    }
}

bool IsAutoStartEnabled() {
    DWORD size = 0;
    LSTATUS st = RegGetValueW(
        HKEY_CURRENT_USER,
        kRunKeyPath,
        kRunValueName,
        RRF_RT_REG_SZ,
        nullptr,
        nullptr,
        &size);
    return st == ERROR_SUCCESS && size > sizeof(wchar_t);
}

bool SetAutoStartEnabled(bool enable) {
    HKEY key = nullptr;
    LSTATUS st = RegCreateKeyExW(
        HKEY_CURRENT_USER,
        kRunKeyPath,
        0,
        nullptr,
        0,
        KEY_SET_VALUE,
        nullptr,
        &key,
        nullptr);
    if (st != ERROR_SUCCESS || !key) {
        return false;
    }

    bool ok = false;
    if (enable) {
        std::wstring exePath = GetCurrentExePath();
        if (!exePath.empty()) {
            std::wstring value = L"\"" + exePath + L"\"";
            const DWORD bytes = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
            ok = (RegSetValueExW(
                      key,
                      kRunValueName,
                      0,
                      REG_SZ,
                      reinterpret_cast<const BYTE*>(value.c_str()),
                      bytes) == ERROR_SUCCESS);
        }
    } else {
        LSTATUS del = RegDeleteValueW(key, kRunValueName);
        ok = (del == ERROR_SUCCESS || del == ERROR_FILE_NOT_FOUND);
    }

    RegCloseKey(key);
    return ok;
}

bool IsRightAlignmentEnabled() {
    DWORD value = 0;
    DWORD size = sizeof(value);
    return RegGetValueW(
               HKEY_CURRENT_USER,
               kSettingsKeyPath,
               kAlignRightValueName,
               RRF_RT_REG_DWORD,
               nullptr,
               &value,
               &size) == ERROR_SUCCESS &&
           value != 0;
}

bool SetRightAlignmentEnabled(bool enable) {
    const DWORD value = enable ? 1u : 0u;
    return RegSetKeyValueW(
               HKEY_CURRENT_USER,
               kSettingsKeyPath,
               kAlignRightValueName,
               REG_DWORD,
               &value,
               static_cast<DWORD>(sizeof(value))) == ERROR_SUCCESS;
}

bool DesktopsEqual(const std::vector<DesktopInfo>& a, const std::vector<DesktopInfo>& b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        if (!IsEqualGUID(a[i].id, b[i].id) ||
            a[i].isActive != b[i].isActive ||
            a[i].name != b[i].name) {
            return false;
        }
    }
    return true;
}

class TrayApp {
public:
    bool Init(HINSTANCE instance) {
        instance_ = instance;
        msgTaskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = &TrayApp::WndProc;
        wc.hInstance = instance_;
        wc.lpszClassName = kHostClassName;
        RegisterClassExW(&wc);

        hostHwnd_ = CreateWindowExW(
            0,
            kHostClassName,
            L"Virtual Desktop Selector",
            0,
            0,
            0,
            0,
            0,
            nullptr,
            nullptr,
            instance_,
            this);
        if (!hostHwnd_) {
            return false;
        }

        if (!bar_.Create(
                instance_,
                [this](size_t index) { OnSelectDesktop(index); },
                [this](POINT pt) { ShowContextMenu(pt); })) {
            return false;
        }
        bar_.SetRightAligned(IsRightAlignmentEnabled());

        AddTrayIcon();
        ConnectVirtualDesktops();
        InstallWinEventHooks();

        const UINT pollMs = vd_.HasNotifications() ? 500 : 250;
        SetTimer(hostHwnd_, kTimerPollId, pollMs, nullptr);

        return true;
    }

    int Run() {
        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return static_cast<int>(msg.wParam);
    }

    void Cleanup() {
        RemoveWinEventHooks();
        if (hostHwnd_) {
            KillTimer(hostHwnd_, kTimerPollId);
            KillTimer(hostHwnd_, kTimerReconnectId);
            KillTimer(hostHwnd_, kTimerSettleId);
        }
        RemoveTrayIcon();
        bar_.Destroy();
        vd_.Shutdown();
        if (trayIcon_ && ownsTrayIcon_) {
            DestroyIcon(trayIcon_);
        }
        trayIcon_ = nullptr;
        ownsTrayIcon_ = false;
        if (hostHwnd_) {
            DestroyWindow(hostHwnd_);
            hostHwnd_ = nullptr;
        }
    }

private:
    static TrayApp* s_instance;

    static void CALLBACK WinEventProc(
        HWINEVENTHOOK /*hook*/,
        DWORD event,
        HWND hwnd,
        LONG idObject,
        LONG /*idChild*/,
        DWORD /*threadId*/,
        DWORD /*time*/) {
        if (!s_instance || !s_instance->hostHwnd_) {
            return;
        }
        if (event == EVENT_SYSTEM_FOREGROUND || event == EVENT_SYSTEM_MENUPOPUPEND) {
            PostMessageW(s_instance->hostHwnd_, kMsgTaskbarSync, 1, 0);
        } else if ((event == EVENT_OBJECT_CLOAKED || event == EVENT_OBJECT_UNCLOAKED) &&
                   idObject == OBJID_WINDOW) {
            PostMessageW(s_instance->hostHwnd_, kMsgTaskbarSync, 1, 0);
        } else if (event == EVENT_OBJECT_LOCATIONCHANGE && idObject == OBJID_WINDOW) {
            HWND taskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
            if (hwnd && hwnd == taskbar) {
                PostMessageW(s_instance->hostHwnd_, kMsgTaskbarSync, 1, 0);
            }
        }
    }

    void InstallWinEventHooks() {
        s_instance = this;
        fgHook_ = SetWinEventHook(
            EVENT_SYSTEM_FOREGROUND,
            EVENT_SYSTEM_FOREGROUND,
            nullptr,
            &TrayApp::WinEventProc,
            0,
            0,
            WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);

        menuHook_ = SetWinEventHook(
            EVENT_SYSTEM_MENUPOPUPEND,
            EVENT_SYSTEM_MENUPOPUPEND,
            nullptr,
            &TrayApp::WinEventProc,
            0,
            0,
            WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);

        cloakHook_ = SetWinEventHook(
            EVENT_OBJECT_CLOAKED,
            EVENT_OBJECT_UNCLOAKED,
            nullptr,
            &TrayApp::WinEventProc,
            0,
            0,
            WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);

        locHook_ = SetWinEventHook(
            EVENT_OBJECT_LOCATIONCHANGE,
            EVENT_OBJECT_LOCATIONCHANGE,
            nullptr,
            &TrayApp::WinEventProc,
            0,
            0,
            WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    }

    void RemoveWinEventHooks() {
        if (fgHook_) {
            UnhookWinEvent(fgHook_);
            fgHook_ = nullptr;
        }
        if (menuHook_) {
            UnhookWinEvent(menuHook_);
            menuHook_ = nullptr;
        }
        if (cloakHook_) {
            UnhookWinEvent(cloakHook_);
            cloakHook_ = nullptr;
        }
        if (locHook_) {
            UnhookWinEvent(locHook_);
            locHook_ = nullptr;
        }
        if (s_instance == this) {
            s_instance = nullptr;
        }
    }

    void ScheduleSettleSync() {
        if (hostHwnd_ && !inContextMenu_) {
            SetTimer(hostHwnd_, kTimerSettleId, 150, nullptr);
        }
    }

    void ConnectVirtualDesktops() {
        if (vd_.Initialize(hostHwnd_, kMsgDesktopChanged)) {
            RefreshDesktops(true);
            const UINT pollMs = vd_.HasNotifications() ? 500 : 250;
            SetTimer(hostHwnd_, kTimerPollId, pollMs, nullptr);
        } else {
            SetTimer(hostHwnd_, kTimerReconnectId, 1500, nullptr);
        }
    }

    void RefreshDesktops(bool forceBarUpdate) {
        if (!vd_.IsConnected()) {
            ConnectVirtualDesktops();
            return;
        }

        std::vector<DesktopInfo> next;
        if (!vd_.GetDesktops(next)) {
            // Explorer may have restarted; schedule reconnect
            vd_.Shutdown();
            SetTimer(hostHwnd_, kTimerReconnectId, 1000, nullptr);
            return;
        }

        const bool changed = !DesktopsEqual(desktops_, next);
        if (changed || forceBarUpdate) {
            desktops_ = std::move(next);
            bar_.SetDesktops(desktops_);
            UpdateTrayTooltip();
        }
    }

    void OnSelectDesktop(size_t index) {
        if (index >= desktops_.size()) {
            return;
        }
        if (vd_.SwitchToDesktop(desktops_[index].id)) {
            RefreshDesktops(false);
            bar_.SyncWithTaskbar(true);
            ScheduleSettleSync();
        }
    }

    void AddTrayIcon() {
        if (trayIcon_ && ownsTrayIcon_) {
            DestroyIcon(trayIcon_);
        }
        trayIcon_ = CreateTrayAccentIcon(QuerySystemAccentColor());
        ownsTrayIcon_ = (trayIcon_ != nullptr);
        if (!trayIcon_) {
            trayIcon_ = LoadIconW(nullptr, IDI_APPLICATION);
        }

        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = hostHwnd_;
        nid.uID = kTrayIconId;
        nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        nid.uCallbackMessage = kMsgTrayIcon;
        nid.hIcon = trayIcon_;
        wcscpy_s(nid.szTip, L"Virtual Desktop Selector");

        trayAdded_ = (Shell_NotifyIconW(NIM_ADD, &nid) != FALSE);
    }

    void UpdateTrayIconAppearance() {
        if (!trayAdded_) {
            return;
        }
        HICON newIcon = CreateTrayAccentIcon(QuerySystemAccentColor());
        if (!newIcon) {
            return;
        }
        if (trayIcon_ && ownsTrayIcon_) {
            DestroyIcon(trayIcon_);
        }
        trayIcon_ = newIcon;
        ownsTrayIcon_ = true;

        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = hostHwnd_;
        nid.uID = kTrayIconId;
        nid.uFlags = NIF_ICON;
        nid.hIcon = trayIcon_;
        Shell_NotifyIconW(NIM_MODIFY, &nid);
    }

    void UpdateTrayTooltip() {
        if (!trayAdded_) {
            return;
        }

        std::wstring tip = L"Virtual Desktop Selector";
        if (!desktops_.empty()) {
            size_t activeIdx = 0;
            for (size_t i = 0; i < desktops_.size(); ++i) {
                if (desktops_[i].isActive) {
                    activeIdx = i;
                    break;
                }
            }
            tip = desktops_[activeIdx].name + L" (" +
                  std::to_wstring(activeIdx + 1) + L"/" +
                  std::to_wstring(desktops_.size()) + L")";
        }

        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = hostHwnd_;
        nid.uID = kTrayIconId;
        nid.uFlags = NIF_TIP;
        wcsncpy_s(nid.szTip, tip.c_str(), _TRUNCATE);
        Shell_NotifyIconW(NIM_MODIFY, &nid);
    }

    void RemoveTrayIcon() {
        if (!trayAdded_) {
            return;
        }
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = hostHwnd_;
        nid.uID = kTrayIconId;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        trayAdded_ = false;
    }

    void ShowContextMenu(POINT pt) {
        if (inContextMenu_) {
            return;
        }
        RefreshDesktops(false);

        HMENU menu = CreatePopupMenu();
        if (!menu) {
            return;
        }

        for (size_t i = 0; i < desktops_.size(); ++i) {
            UINT flags = MF_STRING | (desktops_[i].isActive ? MF_CHECKED : MF_UNCHECKED);
            AppendMenuW(menu, flags, kCmdDesktopBase + static_cast<UINT>(i), desktops_[i].name.c_str());
        }

        if (!desktops_.empty()) {
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        }

        const bool alignRight = bar_.IsRightAligned();
        AppendMenuW(
            menu,
            MF_STRING | (alignRight ? MF_CHECKED : MF_UNCHECKED),
            kCmdAlignRight,
            L"Align buttons to right");

        const bool autoStart = IsAutoStartEnabled();
        AppendMenuW(
            menu,
            MF_STRING | (autoStart ? MF_CHECKED : MF_UNCHECKED),
            kCmdAutoStart,
            L"Start with Windows");
        AppendMenuW(menu, MF_STRING, kCmdRefresh, L"Refresh");
        AppendMenuW(menu, MF_STRING, kCmdExit, L"Exit");

        inContextMenu_ = true;
        KillTimer(hostHwnd_, kTimerSettleId);
        bar_.DetachOwner();
        SetForegroundWindow(hostHwnd_);
        const UINT cmd = TrackPopupMenu(
            menu,
            TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
            pt.x,
            pt.y,
            0,
            hostHwnd_,
            nullptr);
        PostMessageW(hostHwnd_, WM_NULL, 0, 0);
        DestroyMenu(menu);
        inContextMenu_ = false;

        if (cmd == kCmdExit) {
            PostQuitMessage(0);
            return;
        }

        if (cmd == kCmdAlignRight) {
            const bool enable = !bar_.IsRightAligned();
            bar_.SetRightAligned(enable);
            SetRightAlignmentEnabled(enable);
        } else if (cmd == kCmdAutoStart) {
            SetAutoStartEnabled(!autoStart);
        } else if (cmd == kCmdRefresh) {
            bar_.RefreshAccentColor();
            UpdateTrayIconAppearance();
            RefreshDesktops(true);
        } else if (cmd >= kCmdDesktopBase && cmd < kCmdDesktopBase + desktops_.size()) {
            OnSelectDesktop(cmd - kCmdDesktopBase);
        }
        bar_.SyncWithTaskbar(true);
    }

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        TrayApp* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = static_cast<TrayApp*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            self->hostHwnd_ = hwnd;
        } else {
            self = reinterpret_cast<TrayApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }

        if (self) {
            return self->HandleMessage(msg, wParam, lParam);
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
        if (msgTaskbarCreated_ != 0 && msg == msgTaskbarCreated_) {
            AddTrayIcon();
            vd_.Shutdown();
            SetTimer(hostHwnd_, kTimerReconnectId, 500, nullptr);
            if (!inContextMenu_) {
                bar_.SyncWithTaskbar(true);
            }
            return 0;
        }

        switch (msg) {
            case kMsgTrayIcon:
                if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU || lParam == WM_LBUTTONUP) {
                    POINT pt{};
                    GetCursorPos(&pt);
                    ShowContextMenu(pt);
                }
                return 0;

            case kMsgDesktopChanged:
                if (!inContextMenu_) {
                    RefreshDesktops(false);
                    bar_.SyncWithTaskbar(true);
                    ScheduleSettleSync();
                }
                return 0;

            case kMsgTaskbarSync:
                if (!inContextMenu_) {
                    bar_.SyncWithTaskbar(wParam != 0);
                    if (wParam != 0) {
                        ScheduleSettleSync();
                    }
                }
                return 0;

            case WM_TIMER:
                if (wParam == kTimerPollId) {
                    if (!inContextMenu_) {
                        RefreshDesktops(false);
                        bar_.SyncWithTaskbar(false);
                    }
                } else if (wParam == kTimerSettleId) {
                    KillTimer(hostHwnd_, kTimerSettleId);
                    if (!inContextMenu_) {
                        bar_.SyncWithTaskbar(true);
                    }
                } else if (wParam == kTimerReconnectId) {
                    KillTimer(hostHwnd_, kTimerReconnectId);
                    ConnectVirtualDesktops();
                }
                return 0;

            case WM_DWMCOLORIZATIONCOLORCHANGED:
                bar_.RefreshAccentColor();
                UpdateTrayIconAppearance();
                return 0;

            case WM_SETTINGCHANGE:
                if (lParam && lstrcmpW(reinterpret_cast<LPCWSTR>(lParam), L"ImmersiveColorSet") == 0) {
                    bar_.RefreshAccentColor();
                    UpdateTrayIconAppearance();
                }
                if (!inContextMenu_) {
                    bar_.SyncWithTaskbar(false);
                }
                return 0;

            case WM_DISPLAYCHANGE:
                if (!inContextMenu_) {
                    bar_.SyncWithTaskbar(true);
                }
                return 0;

            case WM_DESTROY:
                PostQuitMessage(0);
                return 0;

            default:
                break;
        }

        return DefWindowProcW(hostHwnd_, msg, wParam, lParam);
    }

    HINSTANCE instance_ = nullptr;
    HWND hostHwnd_ = nullptr;
    UINT msgTaskbarCreated_ = 0;

    HICON trayIcon_ = nullptr;
    bool ownsTrayIcon_ = false;
    bool trayAdded_ = false;
    bool inContextMenu_ = false;

    HWINEVENTHOOK fgHook_ = nullptr;
    HWINEVENTHOOK menuHook_ = nullptr;
    HWINEVENTHOOK cloakHook_ = nullptr;
    HWINEVENTHOOK locHook_ = nullptr;

    VirtualDesktopService vd_;
    TaskbarBar bar_;
    std::vector<DesktopInfo> desktops_;
};

TrayApp* TrayApp::s_instance = nullptr;

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE /*hPrevInstance*/, PWSTR /*lpCmdLine*/, int /*nCmdShow*/) {
    HANDLE mutex = CreateMutexW(nullptr, TRUE, kMutexName);
    if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (mutex) {
            CloseHandle(mutex);
        }
        return 0;
    }

    HRESULT hrCo = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(hrCo)) {
        CloseHandle(mutex);
        return 1;
    }

    int exitCode = 0;
    {
        TrayApp app;
        if (app.Init(hInstance)) {
            exitCode = app.Run();
        } else {
            exitCode = 1;
        }
        app.Cleanup();
    }

    CoUninitialize();
    CloseHandle(mutex);
    return exitCode;
}
