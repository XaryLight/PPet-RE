// PPet - C++ 移植版
// 窗口几何与拖拽编排实现（US-006）。纯计算，复用现有 Math/WindowFit 原语。
#include <src/tools/core/WindowPlacement.hpp>

#include <algorithm>
#include <limits>

namespace ppet::window_placement {

IntRect Clamp(const IntRect& window, const IntRect& desktop) {
    return ClampRectInside(window, desktop);
}

IntRect ApplyDrag(const IntRect& window, int dx, int dy, const IntRect& desktop) {
    IntRect moved = window;
    // 用 int64 中转，避免极端坐标加法溢出（与 Math.hpp 的防护一致）。
    const std::int64_t nx = static_cast<std::int64_t>(window.x) + dx;
    const std::int64_t ny = static_cast<std::int64_t>(window.y) + dy;
    moved.x = static_cast<int>(std::max<std::int64_t>(
        std::numeric_limits<int>::min(),
        std::min<std::int64_t>(std::numeric_limits<int>::max(), nx)));
    moved.y = static_cast<int>(std::max<std::int64_t>(
        std::numeric_limits<int>::min(),
        std::min<std::int64_t>(std::numeric_limits<int>::max(), ny)));
    return ClampRectInside(moved, desktop);
}

IntRect Reset(const IntRect& windowSize, const IntRect& desktop) {
    IntRect target{0, 0, windowSize.width, windowSize.height};
    return ClampRectInside(target, desktop);
}

IntRect ScaleThenClamp(int width, int height, float scale, const IntRect& desktop) {
    if (!(scale > 0.0f)) scale = 1.0f;
    const int w = static_cast<int>(width * scale);
    const int h = static_cast<int>(height * scale);
    IntRect sized{0, 0, w > 0 ? w : 1, h > 0 ? h : 1};
    return ClampRectInside(sized, desktop);
}

}  // namespace ppet::window_placement
