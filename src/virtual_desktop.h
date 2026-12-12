#pragma once

#include <windows.h>
#include <servprov.h>
#include <unknwn.h>

#include <string>
#include <vector>

struct DesktopInfo {
    GUID id{};
    std::wstring name;
    bool isActive = false;
};

class VirtualDesktopService {
public:
    VirtualDesktopService() = default;
    ~VirtualDesktopService();

    VirtualDesktopService(const VirtualDesktopService&) = delete;
    VirtualDesktopService& operator=(const VirtualDesktopService&) = delete;

    // Initializes COM interfaces for virtual desktop control and registers
    // for change notifications posted to notifyHwnd with notifyMsg.
    // Returns true if desktop enumeration & switching are available.
    bool Initialize(HWND notifyHwnd, UINT notifyMsg);
    void Shutdown();

    bool IsConnected() const { return connected_; }
    bool HasNotifications() const { return notificationCookie_ != 0; }

    // Queries the current list of virtual desktops and marks the active one.
    bool GetDesktops(std::vector<DesktopInfo>& outDesktops);

    // Switches to the desktop at the given 0-based index (or matching GUID).
    bool SwitchToDesktop(const GUID& desktopId);
    bool SwitchToIndex(size_t index);

private:
    enum class ApiVariant {
        None,
        Win11_23H2_24H2, // 53F5CA0B-..., no HMONITOR
        Win11_22H2,      // A3175F2D-..., with HMONITOR
        Win11_21H2,      // B2F925B9-..., with HMONITOR
        Win10,           // F31574D6-..., no HMONITOR
    };

    bool ConnectInternalManager();
    bool RegisterNotifications(HWND notifyHwnd, UINT notifyMsg);
    void UnregisterNotifications();
    std::wstring ReadDesktopName(IUnknown* desktopObj) const;

    IServiceProvider* serviceProvider_ = nullptr;
    IUnknown* managerInternal_ = nullptr;
    IUnknown* notificationService_ = nullptr;
    IUnknown* notificationSink_ = nullptr;
    DWORD notificationCookie_ = 0;

    ApiVariant variant_ = ApiVariant::None;
    GUID iidVirtualDesktop_{};
    bool connected_ = false;
};
