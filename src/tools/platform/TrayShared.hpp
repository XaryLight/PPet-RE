// PPet - C++ 移植版
// 托盘层公共约定（US-002）。平台 TU 与公共 TU 共享，无平台 API 依赖。
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace ppet::tray_shared {

/// 托盘图标的约定尺寸（像素）。平台可按 DPI 放大，但基准尺寸一致。
constexpr int kIconSize = 32;

/// 读取 PNG 文件并解码为 RGBA 像素（Win32 构造 HICON / X11 绘制图标共用）。
/// 实现在 Tray.cpp（stb_image 实现只保留一份）。
bool LoadPngFile(const std::string& path, std::vector<unsigned char>* outRgba, int* outWidth,
                 int* outHeight);

}  // namespace ppet::tray_shared
