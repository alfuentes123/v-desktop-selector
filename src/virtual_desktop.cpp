#include "virtual_desktop.h"

#include <objectarray.h>
#include <objbase.h>
#include <winstring.h>

#include <atomic>
#include <cstring>

namespace {

// Shell service CLSIDs & IIDs
constexpr CLSID kClsidImmersiveShell = {
    0xC2F03A33, 0x21F5, 0x47FA, {0xB4, 0xBB, 0x15, 0x63, 0x62, 0xA2, 0xF2, 0x39}};

constexpr CLSID kClsidVirtualDesktopManagerInternal = {
    0xC5E0CDCA, 0x7B6E, 0x41B2, {0x9F, 0xC4, 0xD9, 0x39, 0x75, 0xCC, 0x46, 0x7B}};

constexpr CLSID kClsidVirtualNotificationService = {
    0xA501FDEC, 0x4A09, 0x464C, {0xAE, 0x4E, 0x1B, 0x9C, 0x21, 0xB8, 0x49, 0x18}};

constexpr IID kIidVirtualDesktopNotificationService = {
    0x0CD45E71, 0xD927, 0x4F15, {0x8B, 0x0A, 0x8F, 0xEF, 0x52, 0x53, 0x37, 0xBF}};

// IVirtualDesktopManagerInternal IIDs across Windows versions
constexpr IID kIidVdmiWin11_23H2_24H2 = {
    0x53F5CA0B, 0x158F, 0x4124, {0x90, 0x0C, 0x05, 0x71, 0x58, 0x06, 0x0B, 0x27}};

constexpr IID kIidVdmiWin11_22H2 = {
    0xA3175F2D, 0x239C, 0x4BD2, {0x8A, 0xA0, 0xEE, 0xBA, 0x8B, 0x0B, 0x13, 0x8E}};

constexpr IID kIidVdmiWin11_21H2 = {
    0xB2F925B9, 0x5A0F, 0x4D2E, {0x9F, 0x4D, 0x2B, 0x15, 0x07, 0x59, 0x3C, 0x10}};

constexpr IID kIidVdmiWin10 = {
    0xF31574D6, 0xB682, 0x4CDC, {0xBD, 0x56, 0x18, 0x27, 0x86, 0x0A, 0xBE, 0xC6}};

// IVirtualDesktop IIDs across Windows versions
constexpr IID kIidVdWin11_23H2_24H2 = {
    0x3F07F4BE, 0xB107, 0x441A, {0xAF, 0x0F, 0x39, 0xD8, 0x25, 0x29, 0x07, 0x2C}};

constexpr IID kIidVdWin11_21H2 = {
    0x536D3495, 0xB208, 0x4CC9, {0xAE, 0x26, 0xDE, 0x81, 0x11, 0x27, 0x5B, 0xF8}};

constexpr IID kIidVdWin10 = {
    0xFF72FFDD, 0xBE7E, 0x43FC, {0x9C, 0x03, 0xAD, 0x81, 0x68, 0x1E, 0x88, 0xE4}};

// IVirtualDesktopNotification IIDs across Windows versions
constexpr IID kIidVdnWin11_24H2 = {
    0xB9E5E94D, 0x233E, 0x49AB, {0xAF, 0x5C, 0x2B, 0x45, 0x41, 0xC3, 0xAA, 0xDE}};

constexpr IID kIidVdnWin11_23H2 = {
    0xB287FA1C, 0x7771, 0x471A, {0xA2, 0xDF, 0x9B, 0x6B, 0x21, 0xF0, 0xD6, 0x75}};

constexpr IID kIidVdnWin11_21H2 = {
    0xCD403E52, 0xDEED, 0x4C13, {0xB4, 0x37, 0xB9, 0x83, 0x80, 0xF2, 0xB1, 0xE8}};

constexpr IID kIidVdnWin10 = {
    0xC179334C, 0x4295, 0x40D3, {0xBE, 0xA1, 0xC6, 0x54, 0xD9, 0x65, 0x60, 0x5A}};

// Minimal COM interface definitions matching Windows vtable layouts.
struct IVirtualDesktopBase : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE IsViewVisible(IUnknown* pView, int* pfVisible) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetID(GUID* pGuid) = 0;
};

struct IVirtualDesktopWin11_23H2 : public IVirtualDesktopBase {
    virtual HRESULT STDMETHODCALLTYPE GetName(HSTRING* pStr) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetWallpaper(HSTRING* pStr) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsRemote(BOOL* pfRemote) = 0;
};

struct IVirtualDesktopWin11_21H2 : public IVirtualDesktopBase {
    virtual HRESULT STDMETHODCALLTYPE Unknown1(HSTRING* pStr) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetName(HSTRING* pStr) = 0;
};

// No-HMONITOR layout (Windows 11 23H2/24H2/25H2/26300 and Windows 10)
struct IVirtualDesktopManagerInternalFlat : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetCount(UINT* pCount) = 0;
    virtual HRESULT STDMETHODCALLTYPE MoveViewToDesktop(IUnknown* pView, IUnknown* pDesktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE CanViewMoveDesktops(IUnknown* pView, int* pfCanViewMove) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentDesktop(IUnknown** ppDesktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDesktops(IObjectArray** ppDesktops) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAdjacentDesktop(IUnknown* pRef, int direction, IUnknown** ppAdjacent) = 0;
    virtual HRESULT STDMETHODCALLTYPE SwitchDesktop(IUnknown* pDesktop) = 0;
};

// HMONITOR layout (Windows 11 21H2 and 22H2)
struct IVirtualDesktopManagerInternalMonitor : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetCount(HMONITOR hMon, UINT* pCount) = 0;
    virtual HRESULT STDMETHODCALLTYPE MoveViewToDesktop(IUnknown* pView, IUnknown* pDesktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE CanViewMoveDesktops(IUnknown* pView, int* pfCanViewMove) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentDesktop(HMONITOR hMon, IUnknown** ppDesktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDesktops(HMONITOR hMon, IObjectArray** ppDesktops) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAdjacentDesktop(IUnknown* pRef, int direction, IUnknown** ppAdjacent) = 0;
    virtual HRESULT STDMETHODCALLTYPE SwitchDesktop(HMONITOR hMon, IUnknown* pDesktop) = 0;
};

struct IVirtualDesktopNotificationService : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Register(IUnknown* pNotification, DWORD* pdwCookie) = 0;
    virtual HRESULT STDMETHODCALLTYPE Unregister(DWORD dwCookie) = 0;
};

// Notification sink interface with enough slots to cover Win10 through Win11 24H2+.
// Every callback simply posts a message to the UI thread and returns S_OK.
struct IVirtualDesktopNotificationGeneric : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE OnEvent0(void*, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnEvent1(void*, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnEvent2(void*, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnEvent3(void*, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnEvent4(void*, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnEvent5(void*, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnEvent6(void*, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnEvent7(void*, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnEvent8(void*, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnEvent9(void*, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnEvent10(void*, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnEvent11(void*, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnEvent12(void*, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnEvent13(void*, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnEvent14(void*, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnEvent15(void*, void*, void*) = 0;
};

class DesktopNotificationSink final : public IVirtualDesktopNotificationGeneric {
public:
    DesktopNotificationSink(HWND targetHwnd, UINT msg)
        : targetHwnd_(targetHwnd), msg_(msg) {}

    void Detach() {
        targetHwnd_.store(nullptr, std::memory_order_release);
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override {
        if (!ppvObject) {
            return E_POINTER;
        }
        *ppvObject = nullptr;

        if (IsEqualIID(riid, IID_IUnknown) ||
            IsEqualIID(riid, kIidVdnWin11_24H2) ||
            IsEqualIID(riid, kIidVdnWin11_23H2) ||
            IsEqualIID(riid, kIidVdnWin11_21H2) ||
            IsEqualIID(riid, kIidVdnWin10)) {
            *ppvObject = static_cast<IVirtualDesktopNotificationGeneric*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return refCount_.fetch_add(1, std::memory_order_relaxed) + 1;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        ULONG count = refCount_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (count == 0) {
            delete this;
        }
        return count;
    }

    HRESULT STDMETHODCALLTYPE OnEvent0(void*, void*, void*) override { return Notify(); }
    HRESULT STDMETHODCALLTYPE OnEvent1(void*, void*, void*) override { return Notify(); }
    HRESULT STDMETHODCALLTYPE OnEvent2(void*, void*, void*) override { return Notify(); }
    HRESULT STDMETHODCALLTYPE OnEvent3(void*, void*, void*) override { return Notify(); }
    HRESULT STDMETHODCALLTYPE OnEvent4(void*, void*, void*) override { return Notify(); }
    HRESULT STDMETHODCALLTYPE OnEvent5(void*, void*, void*) override { return Notify(); }
    HRESULT STDMETHODCALLTYPE OnEvent6(void*, void*, void*) override { return Notify(); }
    HRESULT STDMETHODCALLTYPE OnEvent7(void*, void*, void*) override { return Notify(); }
    HRESULT STDMETHODCALLTYPE OnEvent8(void*, void*, void*) override { return Notify(); }
    HRESULT STDMETHODCALLTYPE OnEvent9(void*, void*, void*) override { return Notify(); }
    HRESULT STDMETHODCALLTYPE OnEvent10(void*, void*, void*) override { return Notify(); }
    HRESULT STDMETHODCALLTYPE OnEvent11(void*, void*, void*) override { return Notify(); }
    HRESULT STDMETHODCALLTYPE OnEvent12(void*, void*, void*) override { return Notify(); }
    HRESULT STDMETHODCALLTYPE OnEvent13(void*, void*, void*) override { return Notify(); }
    HRESULT STDMETHODCALLTYPE OnEvent14(void*, void*, void*) override { return Notify(); }
    HRESULT STDMETHODCALLTYPE OnEvent15(void*, void*, void*) override { return Notify(); }

private:
    HRESULT Notify() {
        HWND hwnd = targetHwnd_.load(std::memory_order_acquire);
        if (hwnd && IsWindow(hwnd)) {
            PostMessageW(hwnd, msg_, 0, 0);
        }
        return S_OK;
    }

    std::atomic<ULONG> refCount_{1};
    std::atomic<HWND> targetHwnd_{nullptr};
    UINT msg_ = 0;
};

// Dynamic combase.dll helpers so we don't need runtimeobject.lib
using FnWindowsGetStringRawBuffer = PCWSTR(WINAPI*)(HSTRING, UINT32*);
using FnWindowsDeleteString = HRESULT(WINAPI*)(HSTRING);

struct HStringApi {
    FnWindowsGetStringRawBuffer getRawBuffer = nullptr;
    FnWindowsDeleteString deleteString = nullptr;

    HStringApi() {
        HMODULE combase = GetModuleHandleW(L"combase.dll");
        if (!combase) {
            combase = LoadLibraryW(L"combase.dll");
        }
        if (combase) {
            getRawBuffer = reinterpret_cast<FnWindowsGetStringRawBuffer>(
                GetProcAddress(combase, "WindowsGetStringRawBuffer"));
            deleteString = reinterpret_cast<FnWindowsDeleteString>(
                GetProcAddress(combase, "WindowsDeleteString"));
        }
    }
};

const HStringApi& GetHStringApi() {
    static const HStringApi api;
    return api;
}

template <typename T>
void SafeRelease(T*& ptr) {
    if (ptr) {
        ptr->Release();
        ptr = nullptr;
    }
}

} // namespace

VirtualDesktopService::~VirtualDesktopService() {
    Shutdown();
}

bool VirtualDesktopService::Initialize(HWND notifyHwnd, UINT notifyMsg) {
    Shutdown();

    HRESULT hr = CoCreateInstance(
        kClsidImmersiveShell,
        nullptr,
        CLSCTX_LOCAL_SERVER,
        IID_IServiceProvider,
        reinterpret_cast<void**>(&serviceProvider_));

    if (FAILED(hr) || !serviceProvider_) {
        return false;
    }

    if (!ConnectInternalManager()) {
        Shutdown();
        return false;
    }

    connected_ = true;

    // Best-effort notification registration; app still works via fallback polling if unavailable.
    if (notifyHwnd && notifyMsg) {
        RegisterNotifications(notifyHwnd, notifyMsg);
    }

    return true;
}

void VirtualDesktopService::Shutdown() {
    UnregisterNotifications();
    SafeRelease(managerInternal_);
    SafeRelease(serviceProvider_);
    variant_ = ApiVariant::None;
    iidVirtualDesktop_ = {};
    connected_ = false;
}

bool VirtualDesktopService::ConnectInternalManager() {
    struct Candidate {
        ApiVariant variant;
        IID vdmiIid;
        IID vdIid;
    };

    constexpr Candidate kCandidates[] = {
        {ApiVariant::Win11_23H2_24H2, kIidVdmiWin11_23H2_24H2, kIidVdWin11_23H2_24H2},
        {ApiVariant::Win11_22H2, kIidVdmiWin11_22H2, kIidVdWin11_21H2},
        {ApiVariant::Win11_21H2, kIidVdmiWin11_21H2, kIidVdWin11_21H2},
        {ApiVariant::Win10, kIidVdmiWin10, kIidVdWin10},
    };

    for (const auto& candidate : kCandidates) {
        IUnknown* mgr = nullptr;
        HRESULT hr = serviceProvider_->QueryService(
            kClsidVirtualDesktopManagerInternal,
            candidate.vdmiIid,
            reinterpret_cast<void**>(&mgr));
        if (SUCCEEDED(hr) && mgr) {
            managerInternal_ = mgr;
            variant_ = candidate.variant;
            iidVirtualDesktop_ = candidate.vdIid;
            return true;
        }
    }

    return false;
}

bool VirtualDesktopService::RegisterNotifications(HWND notifyHwnd, UINT notifyMsg) {
    if (!serviceProvider_) {
        return false;
    }

    IVirtualDesktopNotificationService* notifSvc = nullptr;
    HRESULT hr = serviceProvider_->QueryService(
        kClsidVirtualNotificationService,
        kIidVirtualDesktopNotificationService,
        reinterpret_cast<void**>(&notifSvc));
    if (FAILED(hr) || !notifSvc) {
        return false;
    }

    auto* sink = new DesktopNotificationSink(notifyHwnd, notifyMsg);
    DWORD cookie = 0;
    hr = notifSvc->Register(sink, &cookie);
    if (SUCCEEDED(hr) && cookie != 0) {
        notificationService_ = notifSvc;
        notificationSink_ = sink;
        notificationCookie_ = cookie;
        return true;
    }

    sink->Detach();
    sink->Release();
    notifSvc->Release();
    return false;
}

void VirtualDesktopService::UnregisterNotifications() {
    if (notificationSink_) {
        static_cast<DesktopNotificationSink*>(notificationSink_)->Detach();
    }
    if (notificationService_ && notificationCookie_ != 0) {
        static_cast<IVirtualDesktopNotificationService*>(notificationService_)
            ->Unregister(notificationCookie_);
        notificationCookie_ = 0;
    }
    SafeRelease(notificationSink_);
    SafeRelease(notificationService_);
}

std::wstring VirtualDesktopService::ReadDesktopName(IUnknown* desktopObj) const {
    if (!desktopObj) {
        return {};
    }

    const auto& api = GetHStringApi();
    if (!api.getRawBuffer || !api.deleteString) {
        return {};
    }

    HSTRING hstr = nullptr;
    HRESULT hr = E_NOTIMPL;

    if (variant_ == ApiVariant::Win11_23H2_24H2) {
        hr = static_cast<IVirtualDesktopWin11_23H2*>(desktopObj)->GetName(&hstr);
    } else if (variant_ == ApiVariant::Win11_22H2 || variant_ == ApiVariant::Win11_21H2) {
        hr = static_cast<IVirtualDesktopWin11_21H2*>(desktopObj)->GetName(&hstr);
    }

    std::wstring result;
    if (SUCCEEDED(hr) && hstr) {
        UINT32 length = 0;
        PCWSTR buf = api.getRawBuffer(hstr, &length);
        if (buf && length > 0) {
            result.assign(buf, length);
        }
        api.deleteString(hstr);
    }
    return result;
}

bool VirtualDesktopService::GetDesktops(std::vector<DesktopInfo>& outDesktops) {
    outDesktops.clear();
    if (!connected_ || !managerInternal_) {
        return false;
    }

    IUnknown* currentDesktop = nullptr;
    IObjectArray* desktopsArray = nullptr;
    HRESULT hrCur = E_FAIL;
    HRESULT hrAll = E_FAIL;

    if (variant_ == ApiVariant::Win11_23H2_24H2 || variant_ == ApiVariant::Win10) {
        auto* mgr = static_cast<IVirtualDesktopManagerInternalFlat*>(managerInternal_);
        hrCur = mgr->GetCurrentDesktop(&currentDesktop);
        hrAll = mgr->GetDesktops(&desktopsArray);
    } else if (variant_ == ApiVariant::Win11_22H2 || variant_ == ApiVariant::Win11_21H2) {
        auto* mgr = static_cast<IVirtualDesktopManagerInternalMonitor*>(managerInternal_);
        hrCur = mgr->GetCurrentDesktop(nullptr, &currentDesktop);
        hrAll = mgr->GetDesktops(nullptr, &desktopsArray);
    }

    if (FAILED(hrAll) || !desktopsArray) {
        SafeRelease(currentDesktop);
        SafeRelease(desktopsArray);
        return false;
    }

    GUID activeId{};
    if (SUCCEEDED(hrCur) && currentDesktop) {
        IVirtualDesktopBase* curTyped = nullptr;
        if (SUCCEEDED(currentDesktop->QueryInterface(iidVirtualDesktop_, reinterpret_cast<void**>(&curTyped))) && curTyped) {
            curTyped->GetID(&activeId);
            curTyped->Release();
        }
    }
    SafeRelease(currentDesktop);

    UINT count = 0;
    if (SUCCEEDED(desktopsArray->GetCount(&count))) {
        outDesktops.reserve(count);
        for (UINT i = 0; i < count; ++i) {
            IVirtualDesktopBase* vd = nullptr;
            if (SUCCEEDED(desktopsArray->GetAt(i, iidVirtualDesktop_, reinterpret_cast<void**>(&vd))) && vd) {
                DesktopInfo info;
                if (SUCCEEDED(vd->GetID(&info.id))) {
                    info.isActive = (IsEqualGUID(info.id, activeId) != FALSE);
                    info.name = ReadDesktopName(vd);
                    if (info.name.empty()) {
                        info.name = L"Desktop " + std::to_wstring(i + 1);
                    }
                    outDesktops.push_back(std::move(info));
                }
                vd->Release();
            }
        }
    }

    SafeRelease(desktopsArray);
    return !outDesktops.empty();
}

bool VirtualDesktopService::SwitchToDesktop(const GUID& desktopId) {
    if (!connected_ || !managerInternal_) {
        return false;
    }

    IObjectArray* desktopsArray = nullptr;
    HRESULT hr = E_FAIL;

    if (variant_ == ApiVariant::Win11_23H2_24H2 || variant_ == ApiVariant::Win10) {
        hr = static_cast<IVirtualDesktopManagerInternalFlat*>(managerInternal_)->GetDesktops(&desktopsArray);
    } else if (variant_ == ApiVariant::Win11_22H2 || variant_ == ApiVariant::Win11_21H2) {
        hr = static_cast<IVirtualDesktopManagerInternalMonitor*>(managerInternal_)->GetDesktops(nullptr, &desktopsArray);
    }

    if (FAILED(hr) || !desktopsArray) {
        SafeRelease(desktopsArray);
        return false;
    }

    bool switched = false;
    UINT count = 0;
    if (SUCCEEDED(desktopsArray->GetCount(&count))) {
        for (UINT i = 0; i < count; ++i) {
            IVirtualDesktopBase* vd = nullptr;
            if (SUCCEEDED(desktopsArray->GetAt(i, iidVirtualDesktop_, reinterpret_cast<void**>(&vd))) && vd) {
                GUID id{};
                if (SUCCEEDED(vd->GetID(&id)) && IsEqualGUID(id, desktopId)) {
                    HRESULT swHr = E_FAIL;
                    if (variant_ == ApiVariant::Win11_23H2_24H2 || variant_ == ApiVariant::Win10) {
                        swHr = static_cast<IVirtualDesktopManagerInternalFlat*>(managerInternal_)->SwitchDesktop(vd);
                    } else {
                        swHr = static_cast<IVirtualDesktopManagerInternalMonitor*>(managerInternal_)->SwitchDesktop(nullptr, vd);
                    }
                    switched = SUCCEEDED(swHr);
                    vd->Release();
                    break;
                }
                vd->Release();
            }
        }
    }

    SafeRelease(desktopsArray);
    return switched;
}

bool VirtualDesktopService::SwitchToIndex(size_t index) {
    if (!connected_ || !managerInternal_) {
        return false;
    }

    IObjectArray* desktopsArray = nullptr;
    HRESULT hr = E_FAIL;

    if (variant_ == ApiVariant::Win11_23H2_24H2 || variant_ == ApiVariant::Win10) {
        hr = static_cast<IVirtualDesktopManagerInternalFlat*>(managerInternal_)->GetDesktops(&desktopsArray);
    } else if (variant_ == ApiVariant::Win11_22H2 || variant_ == ApiVariant::Win11_21H2) {
        hr = static_cast<IVirtualDesktopManagerInternalMonitor*>(managerInternal_)->GetDesktops(nullptr, &desktopsArray);
    }

    if (FAILED(hr) || !desktopsArray) {
        SafeRelease(desktopsArray);
        return false;
    }

    bool switched = false;
    UINT count = 0;
    if (SUCCEEDED(desktopsArray->GetCount(&count)) && index < count) {
        IVirtualDesktopBase* vd = nullptr;
        if (SUCCEEDED(desktopsArray->GetAt(static_cast<UINT>(index), iidVirtualDesktop_, reinterpret_cast<void**>(&vd))) && vd) {
            HRESULT swHr = E_FAIL;
            if (variant_ == ApiVariant::Win11_23H2_24H2 || variant_ == ApiVariant::Win10) {
                swHr = static_cast<IVirtualDesktopManagerInternalFlat*>(managerInternal_)->SwitchDesktop(vd);
            } else {
                swHr = static_cast<IVirtualDesktopManagerInternalMonitor*>(managerInternal_)->SwitchDesktop(nullptr, vd);
            }
            switched = SUCCEEDED(swHr);
            vd->Release();
        }
    }

    SafeRelease(desktopsArray);
    return switched;
}
