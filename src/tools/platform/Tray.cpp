// PPet - C++ 移植版
// 系统托盘层 - 公共前置与图标解码。
//
// US-002：原 Tray.cpp 按平台切分为 Tray.Win32.cpp / Tray.Mac.mm / Tray.X11.cpp，
// 本文件保留平台中立的公共部分：PNG 图标解码（stb_image）与 Tray 公共方法。
// 菜单树扁平索引约定见 TrayMenuTree.hpp。

#include <src/tools/platform/Tray.hpp>
#include <src/tools/platform/TrayMenuTree.hpp>
#include <src/tools/platform/TrayShared.hpp>

#include <algorithm>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#if !defined(__APPLE__)
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "stb/stb_image.h"
#pragma GCC diagnostic pop
#include <fstream>
#include <iterator>
#endif

namespace ppet::tray_shared {

/// 读取 PNG 文件并解码为 RGBA 像素（Windows 用于构造 HICON，Linux 用于绘制托盘图标）。
bool LoadPngFile(const std::string& path, std::vector<unsigned char>* outRgba, int* outWidth,
                 int* outHeight) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    const std::vector<unsigned char> data(
        (std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (data.empty()) return false;

    int width = 0;
    int height = 0;
    int channels = 0;
    unsigned char* pixels = stbi_load_from_memory(data.data(), static_cast<int>(data.size()),
                                                  &width, &height, &channels, 4);
    if (!pixels || width <= 0 || height <= 0) return false;
    outRgba->assign(pixels, pixels + static_cast<std::size_t>(width) * height * 4);
    stbi_image_free(pixels);
    *outWidth = width;
    *outHeight = height;
    return true;
}


}  // namespace ppet::tray_shared

namespace ppet {

// ---------------------------------------------------------------------------
// Tray 公共接口
// ---------------------------------------------------------------------------

Tray::~Tray() { Destroy(); }

void Tray::RebuildFlatIndex() {
    flat_.clear();
    std::function<void(const std::vector<TrayMenuItem>&)> walk =
        [&](const std::vector<TrayMenuItem>& list) {
            for (const TrayMenuItem& item : list) {
                flat_.push_back(&item);
                if (item.type == TrayMenuItem::Type::Submenu) walk(item.subItems);
            }
        };
    walk(items_);
}

void Tray::NotifyItemSelected(int index) {
    if (index < 0 || index >= static_cast<int>(flat_.size())) return;
    const TrayMenuItem* item = flat_[static_cast<std::size_t>(index)];
    if (!item) return;
    // 分隔线不可被选中，直接忽略。
    if (item->type == TrayMenuItem::Type::Separator) return;
    // 未启用的菜单项不触发回调。
    if (!item->enabled) return;

    bool checked = item->checked;
    switch (item->type) {
        case TrayMenuItem::Type::Toggle:
        case TrayMenuItem::Type::Checkbox:
            checked = !item->checked;
            break;
        case TrayMenuItem::Type::Radio:
            checked = true;
            break;
        default:
            break;
    }
    if (callback_) callback_(item->id, checked);
}

void Tray::SetItemCallback(ItemCallback cb) { callback_ = std::move(cb); }

}  // namespace ppet
