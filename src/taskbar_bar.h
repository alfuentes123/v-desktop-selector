#pragma once

#include "virtual_desktop.h"

#include <windows.h>

#include <functional>
#include <vector>

COLORREF QuerySystemAccentColor();
HICON CreateTrayAccentIcon(COLORREF accentColor);

class TaskbarBar {
public:
    using SelectCallback = std::function<void(size_t index)>;
    using ContextMenuCallback = std::function<void(POINT screenPt)>;

    TaskbarBar() = default;
    ~TaskbarBar();

    TaskbarBar(const TaskbarBar&) = delete;
    TaskbarBar& operator=(const TaskbarBar&) = delete;

    bool Create(HINSTANCE instance, SelectCallback onSelect, ContextMenuCallback onContextMenu);
    void Destroy();

    HWND Handle() const { return hwnd_; }

    void SetDesktops(const std::vector<DesktopInfo>& desktops);
    void RefreshAccentColor();
    void SetRightAligned(bool rightAligned);
    bool IsRightAligned() const { return rightAligned_; }
    void SyncWithTaskbar(bool forceZOrder = false, bool forceRedraw = false);
    void DetachOwner();

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    bool EnsureWindow();
    bool EnsureTaskbarOwner(HWND taskbar);
    void RenderLayered();
    int HitTestDot(int clientX, int clientY) const;
    bool ShouldBeVisible(HWND taskbar, RECT& outTaskbarRect) const;
    void UpdateHover(int newHover);

    HINSTANCE instance_ = nullptr;
    HWND hwnd_ = nullptr;
    bool classRegistered_ = false;

    SelectCallback onSelect_;
    ContextMenuCallback onContextMenu_;

    std::vector<DesktopInfo> desktops_;
    COLORREF accentColor_ = RGB(0, 120, 215);
    bool rightAligned_ = false;

    UINT dpi_ = 96;
    int width_ = 0;
    int height_ = 0;
    int lastX_ = 0;
    int lastY_ = 0;
    bool visible_ = false;
    bool trackingMouse_ = false;
    int hoveredIndex_ = -1;
};
