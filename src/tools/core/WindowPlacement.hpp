// PPet - C++ 移植版
// 窗口几何与拖拽编排（US-006）：纯逻辑计算目标矩形，不直接调 GLFW / 窗口对象。
// App 只把计算结果交给 window_。可脱离平台与 GUI 单测（多屏负坐标 / 高 DPI）。
#pragma once

#include <src/tools/core/DpiLayout.hpp>
#include <src/tools/core/Math.hpp>
#include <src/tools/core/WindowFit.hpp>

namespace ppet::window_placement {

/// 把窗口矩形钳制进虚拟桌面（复用 Math::ClampRectInside）。
IntRect Clamp(const IntRect& window, const IntRect& desktop);

/// 拖拽增量后的目标位置：先按 delta 移动，再钳制进桌面（出边界回弹）。
IntRect ApplyDrag(const IntRect& window, int dx, int dy, const IntRect& desktop);

/// 复位到主显示器左上角 (0,0)，再钳制（兼容窗口比桌面大）。
IntRect Reset(const IntRect& windowSize, const IntRect& desktop);

/// 高 DPI / 按模型宽高比调整后的目标矩形：先按 scale 缩放窗口尺寸，再钳制。
/// scale<=0 视为 1.0（无缩放）。
IntRect ScaleThenClamp(int width, int height, float scale, const IntRect& desktop);

}  // namespace ppet::window_placement
