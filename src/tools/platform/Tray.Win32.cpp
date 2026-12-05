// PPet - C++ 移植版
// 系统托盘层 - Windows 实现（US-002 从 Tray.cpp 切分）。
#include <src/tools/platform/Tray.hpp>
#include <src/tools/platform/TrayMenuTree.hpp>
#include <src/tools/platform/TrayShared.hpp>

#include <algorithm>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <shellapi.h>
#ifndef MF_RADIOCHECK
#define MF_RADIOCHECK 0x0200
#endif

namespace ppet {
namespace {
using ppet::tray_shared::LoadPngFile;
/// UTF-8 → UTF-16（Win32 的宽字符 API 使用 UTF-16）。
std::wstring ToWide(const std::string& text) {
    if (text.empty()) return std::wstring();
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.c_str(),
                                         static_cast<int>(text.size()), nullptr, 0);
    if (size <= 0) return std::wstring();
    std::wstring result(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), &result[0],
                        size);
    return result;
}

constexpr UINT kTrayCallbackMessage = WM_APP + 1;
constexpr int kCommandBase = 1000;
const wchar_t* const kTrayClassName = L"PPetTrayWindow";

/// Win32 托盘的进程级状态。
///
/// 之所以放在文件作用域而不是 Tray::Impl 里：窗口过程是 C 风格回调，
/// 无法访问 Tray 的私有嵌套类型。这里通过 std::function 把事件转交给 Impl。
struct Win32TrayState {
    HWND hwnd = nullptr;
    NOTIFYICONDATAW nid{};
    bool iconAdded = false;
    std::function<void()> onIconEvent;       ///< 图标被点击（弹出菜单）
    std::function<void()> onTaskbarCreated;  ///< 资源管理器重启后重新添加图标
};

Win32TrayState* g_win32State = nullptr;

// 「任务栏已重建」并非 Windows 预定义消息，必须向系统注册（消息值为系统级、
// 跨进程一致），因此无法作为编译期常量出现在 switch 的 case 标签里，
// 只能在窗口过程里用 if 比较。
UINT g_wmTaskbarCreated = 0;

LRESULT CALLBACK Win32TrayWindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    Win32TrayState* state = g_win32State;
    if (g_wmTaskbarCreated != 0 && message == g_wmTaskbarCreated) {
        // 资源管理器（explorer.exe）重启后会丢失托盘图标，需要重新添加。
        if (state && state->onTaskbarCreated) state->onTaskbarCreated();
        return 0;
    }
    switch (message) {
        case kTrayCallbackMessage: {
            if (state && state->onIconEvent) {
                const UINT event = LOWORD(lparam);
                // 右键弹出菜单（与 Electron 的 setContextMenu 行为一致）；
                // 左键双击也弹出，方便没有其它交互入口时使用。
                if (event == WM_RBUTTONUP || event == WM_CONTEXTMENU ||
                    event == WM_LBUTTONDBLCLK) {
                    state->onIconEvent();
                }
            }
            return 0;
        }
        default:
            break;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

/// 从 RGBA 像素构造 HICON（32bpp BGRA + 1bpp 掩码）。
HICON CreateIconFromRgba(const unsigned char* rgba, int width, int height) {
    if (!rgba || width <= 0 || height <= 0) return nullptr;

    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    if (!dc) {
        ReleaseDC(nullptr, screen);
        return nullptr;
    }

    BITMAPINFO colorInfo{};
    colorInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    colorInfo.bmiHeader.biWidth = width;
    colorInfo.bmiHeader.biHeight = -height;  // 负值表示自上而下
    colorInfo.bmiHeader.biPlanes = 1;
    colorInfo.bmiHeader.biBitCount = 32;
    colorInfo.bmiHeader.biCompression = BI_RGB;

    void* colorBits = nullptr;
    HBITMAP colorBitmap = CreateDIBSection(dc, &colorInfo, DIB_RGB_COLORS, &colorBits, nullptr, 0);

    BITMAPINFO maskInfo{};
    maskInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    maskInfo.bmiHeader.biWidth = width;
    maskInfo.bmiHeader.biHeight = -height;
    maskInfo.bmiHeader.biPlanes = 1;
    maskInfo.bmiHeader.biBitCount = 1;
    maskInfo.bmiHeader.biCompression = BI_RGB;

    void* maskBits = nullptr;
    HBITMAP maskBitmap = CreateDIBSection(dc, &maskInfo, DIB_RGB_COLORS, &maskBits, nullptr, 0);

    if (!colorBitmap || !maskBitmap || !colorBits || !maskBits) {
        if (colorBitmap) DeleteObject(colorBitmap);
        if (maskBitmap) DeleteObject(maskBitmap);
        DeleteDC(dc);
        ReleaseDC(nullptr, screen);
        return nullptr;
    }

    auto* dst = static_cast<unsigned char*>(colorBits);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const unsigned char* src = rgba + (static_cast<std::size_t>(y) * width + x) * 4;
            unsigned char* out = dst + (static_cast<std::size_t>(y) * width + x) * 4;
            out[0] = src[2];  // B
            out[1] = src[1];  // G
            out[2] = src[0];  // R
            out[3] = src[3];  // A
        }
    }

    // 单色掩码：alpha 超过阈值视为不透明（0 = 不透明，1 = 透明）。
    auto* mask = static_cast<unsigned char*>(maskBits);
    const int stride = ((width + 31) / 32) * 4;
    std::memset(mask, 0, static_cast<std::size_t>(stride) * height);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const unsigned char alpha = rgba[(static_cast<std::size_t>(y) * width + x) * 4 + 3];
            if (alpha <= 128) mask[y * stride + x / 8] |= (0x80u >> (x % 8));
        }
    }

    ICONINFO iconInfo{};
    iconInfo.fIcon = TRUE;
    iconInfo.hbmColor = colorBitmap;
    iconInfo.hbmMask = maskBitmap;
    HICON icon = CreateIconIndirect(&iconInfo);

    DeleteObject(colorBitmap);
    DeleteObject(maskBitmap);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
    return icon;
}
}  // namespace

struct Tray::Impl {
    Win32TrayState state{};
    HMENU menu = nullptr;
    std::vector<TrayMenuItem> items;
    std::vector<int> topLevelIndices;
    std::string iconPath;
    std::string tooltip;

    /// 递归构建 Win32 菜单。indices 给出每一项对应的扁平索引。
    HMENU BuildMenu(HMENU parent, const std::vector<TrayMenuItem>& list,
                    const std::vector<int>& indices) {
        HMENU result = parent ? parent : CreatePopupMenu();
        for (std::size_t i = 0; i < list.size(); ++i) {
            const TrayMenuItem& item = list[i];
            const int flatIndex = i < indices.size() ? indices[i] : static_cast<int>(i);

            if (item.type == TrayMenuItem::Type::Separator) {
                AppendMenuW(result, MF_SEPARATOR, 0, nullptr);
                continue;
            }
            if (item.type == TrayMenuItem::Type::Submenu) {
                HMENU sub = BuildMenu(nullptr, item.subItems,
                                      tray_menu::ComputeSubmenuIndices(
                                          flatIndex, item.subItems.size()));
                std::wstring label = ToWide(item.label);
                AppendMenuW(result, MF_POPUP | (item.enabled ? 0u : MF_GRAYED),
                           reinterpret_cast<UINT_PTR>(sub), label.c_str());
                continue;
            }

            UINT flags = MF_STRING;
            if (item.type == TrayMenuItem::Type::Checkbox ||
                item.type == TrayMenuItem::Type::Toggle) {
                if (item.checked) flags |= MF_CHECKED;
            } else if (item.type == TrayMenuItem::Type::Radio) {
                flags |= MF_RADIOCHECK;
                if (item.checked) flags |= MF_CHECKED;
            }
            if (!item.enabled) flags |= MF_GRAYED;

            std::wstring label = ToWide(item.label);
            if (!item.accelerator.empty()) {
                // Win32 用制表符分隔快捷键，显示在菜单右侧。
                label += L"\t";
                label += ToWide(item.accelerator);
            }
            AppendMenuW(result, flags, static_cast<UINT_PTR>(kCommandBase + flatIndex),
                        label.c_str());
        }
        return result;
    }

    void RebuildMenu() {
        if (menu) {
            DestroyMenu(menu);
            menu = nullptr;
        }
        topLevelIndices = tray_menu::ComputeTopLevelIndices(items);
        menu = BuildMenu(nullptr, items, topLevelIndices);
    }

    void ShowMenu() {
        if (!menu) return;
        POINT cursor{};
        GetCursorPos(&cursor);
        // 弹出菜单前必须让窗口获得前台焦点，否则菜单在失去焦点后会立刻消失。
        SetForegroundWindow(state.hwnd);
        const UINT command = TrackPopupMenu(
            menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY, cursor.x, cursor.y, 0,
            state.hwnd, nullptr);
        // 标准做法：弹出结束后投递一个空消息，避免菜单异常残留。
        PostMessage(state.hwnd, WM_NULL, 0, 0);
        if (command == 0) return;
        const int index = static_cast<int>(command) - kCommandBase;
        if (owner) owner->NotifyItemSelected(index);
    }

    void ApplyTooltip() {
        if (!state.iconAdded) return;
        state.nid.uFlags = NIF_TIP;
        const std::wstring text = ToWide(tooltip);
        wcsncpy(state.nid.szTip, text.c_str(), 127);
        state.nid.szTip[127] = L'\0';
        Shell_NotifyIconW(NIM_MODIFY, &state.nid);
    }

    void ApplyIcon() {
        if (!state.iconAdded) return;
        HICON icon = nullptr;
        if (!iconPath.empty()) {
            // 优先按 PNG 解析（与原项目使用的 tray.png 一致）；
            // 其它格式退回到系统的 LoadImage。
            std::vector<unsigned char> pixels;
            int width = 0;
            int height = 0;
            if (LoadPngFile(iconPath, &pixels, &width, &height)) {
                icon = CreateIconFromRgba(pixels.data(), width, height);
            } else {
                const std::wstring wide = ToWide(iconPath);
                icon = static_cast<HICON>(
                    LoadImageW(nullptr, wide.c_str(), IMAGE_ICON, 0, 0, LR_LOADFROMFILE));
            }
        }
        if (icon) {
            state.nid.uFlags = NIF_ICON;
            state.nid.hIcon = icon;
            Shell_NotifyIconW(NIM_MODIFY, &state.nid);
            // Shell_NotifyIcon 复制了图标句柄，本地这份可以释放。
            DestroyIcon(icon);
        }
    }

    Tray* owner = nullptr;
};
bool Tray::Create(std::string& error) {
    if (impl_) {
        error = "托盘已经创建";
        return false;
    }
    impl_ = new Impl();
    impl_->owner = this;

    // 注册「任务栏重建」消息（资源管理器重启后用于刷新托盘图标）。
    g_wmTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = Win32TrayWindowProc;
    windowClass.hInstance = GetModuleHandleW(nullptr);
    windowClass.lpszClassName = kTrayClassName;
    if (!RegisterClassExW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        error = "注册托盘窗口类失败";
        delete impl_;
        impl_ = nullptr;
        return false;
    }

    Win32TrayState& state = impl_->state;
    state.hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, kTrayClassName, L"PPet", WS_POPUP, 0, 0, 0, 0,
                                 nullptr, nullptr, windowClass.hInstance, nullptr);
    if (!state.hwnd) {
        error = "创建托盘窗口失败";
        delete impl_;
        impl_ = nullptr;
        return false;
    }
    g_win32State = &state;

    state.nid.cbSize = sizeof(NOTIFYICONDATAW);
    state.nid.hWnd = state.hwnd;
    state.nid.uID = 1;
    state.nid.uFlags = NIF_MESSAGE | NIF_TIP | NIF_ICON;
    state.nid.uCallbackMessage = kTrayCallbackMessage;
    // IDI_APPLICATION 是基于窄字符（LPSTR）的资源宏，必须使用 LoadIconA；
    // 若直接用 LoadIconW 会因字符串类型不匹配而无法编译。
    state.nid.hIcon = LoadIconA(nullptr, IDI_APPLICATION);
    wcsncpy(state.nid.szTip, L"PPet", 127);
    state.nid.szTip[127] = L'\0';

    if (!Shell_NotifyIconW(NIM_ADD, &state.nid)) {
        error = "添加系统托盘图标失败";
        Destroy();
        return false;
    }
    state.iconAdded = true;

    state.onIconEvent = [this]() {
        if (impl_) impl_->ShowMenu();
    };
    state.onTaskbarCreated = [this]() {
        if (!impl_) return;
        Win32TrayState& s = impl_->state;
        if (s.iconAdded) Shell_NotifyIconW(NIM_ADD, &s.nid);
    };

    impl_->RebuildMenu();
    available_ = true;
    return true;
}

void Tray::Destroy() {
    if (!impl_) return;
    Win32TrayState& state = impl_->state;
    if (state.iconAdded) {
        Shell_NotifyIconW(NIM_DELETE, &state.nid);
        state.iconAdded = false;
    }
    if (g_win32State == &state) g_win32State = nullptr;
    if (state.hwnd) {
        DestroyWindow(state.hwnd);
        state.hwnd = nullptr;
    }
    if (impl_->menu) {
        DestroyMenu(impl_->menu);
        impl_->menu = nullptr;
    }
    delete impl_;
    impl_ = nullptr;
    available_ = false;
}

void Tray::SetTooltip(const std::string& text) {
    if (!impl_) return;
    impl_->tooltip = text;
    impl_->ApplyTooltip();
}

void Tray::SetIcon(const std::string& path) {
    if (!impl_) return;
    impl_->iconPath = path;
    impl_->ApplyIcon();
}

void Tray::UpdateMenu(const std::vector<TrayMenuItem>& items) {
    items_ = items;
    RebuildFlatIndex();
    if (!impl_) return;
    impl_->items = items_;
    impl_->RebuildMenu();
}

void Tray::PopupMenu() {
    if (!impl_) return;
    impl_->ShowMenu();
}

void Tray::PumpEvents() {
    // Windows 的菜单事件由系统在主线程派发，无需额外处理。
}
}  // namespace ppet
