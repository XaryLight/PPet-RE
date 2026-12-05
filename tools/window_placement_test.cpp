// PPet - C++ 移植版
// 窗口几何与拖拽编排（WindowPlacement）单元测试（US-006）。
//
// 覆盖：跨屏负坐标、200% DPI 缩放、窗口大于桌面、拖拽出边界回弹、复位默认值、
// 拖拽增量 int 溢出防护。
#include <src/tools/core/WindowPlacement.hpp>

#include <cstdio>
#include <limits>

namespace {

int g_failures = 0;
int g_checks = 0;

void Check(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        std::printf("[FAIL] %s\n", message);
        ++g_failures;
    }
}

namespace w = ppet::window_placement;
using ppet::IntRect;

void TestClampCrossScreenNegative() {
    // 虚拟桌面从 (-1920,0) 到 (1920,1080)，宽 3840
    IntRect desktop{-1920, 0, 3840, 1080};
    IntRect w1{-3000, 500, 400, 300};
    IntRect r = w::Clamp(w1, desktop);
    Check(r.x == -1920, "跨屏负坐标：左边界应钳制到桌面左缘");
    Check(r.y == 500, "跨屏负坐标：y 在范围内不变");

    IntRect w2{2000, 500, 400, 300};  // 右缘 2400 > 1920
    r = w::Clamp(w2, desktop);
    Check(r.x == 1520, "跨屏：右缘应钳制到 1920-400=1520");
}

void TestClampWindowLargerThanDesktop() {
    IntRect desktop{0, 0, 1920, 1080};
    IntRect big{500, 500, 3000, 2000};
    IntRect r = w::Clamp(big, desktop);
    Check(r.x == 0 && r.y == 0, "窗口大于桌面：应退回桌面左上角");

    IntRect invalidDesktop{0, 0, 0, 0};
    r = w::Clamp(big, invalidDesktop);
    Check(r.x == 500 && r.y == 500, "无效桌面：应原样返回");
}

void TestApplyDrag() {
    IntRect desktop{0, 0, 1920, 1080};
    IntRect window{100, 100, 400, 300};
    IntRect r = w::ApplyDrag(window, 50, -30, desktop);
    Check(r.x == 150 && r.y == 70, "拖拽：正常增量应生效");

    r = w::ApplyDrag(window, -500, -500, desktop);  // 拖出左上
    Check(r.x == 0 && r.y == 0, "拖拽出边界：应回弹到桌面左上角");

    r = w::ApplyDrag(window, 5000, 5000, desktop);  // 拖出右下
    Check(r.x == 1520 && r.y == 780, "拖拽出右下：应回弹到 (1920-400,1080-300)");
}

void TestReset() {
    IntRect desktop{0, 0, 1920, 1080};
    IntRect size{0, 0, 840, 600};
    IntRect r = w::Reset(size, desktop);
    Check(r.x == 0 && r.y == 0, "复位：应到主显示器左上角");
    Check(r.width == 840 && r.height == 600, "复位：尺寸应保留");

    // 窗口大于桌面时复位仍钳制
    IntRect huge{0, 0, 3000, 2000};
    r = w::Reset(huge, desktop);
    Check(r.x == 0 && r.y == 0, "复位大窗口：位置仍为左上角");

    // 跨屏负坐标桌面：复位 (0,0) 仍有效
    IntRect vdesktop{-1920, 0, 3840, 1080};
    r = w::Reset(size, vdesktop);
    Check(r.x == 0 && r.y == 0, "复位：虚拟桌面负坐标下 (0,0) 仍有效");
}

void TestDpiScale() {
    IntRect desktop{0, 0, 1920, 1080};
    // 200% DPI：840x600 -> 1680x1200，但高度 1200 > 1080，钳制位置
    IntRect r = w::ScaleThenClamp(840, 600, 2.0f, desktop);
    Check(r.width == 1680 && r.height == 1200, "200% DPI：尺寸应翻倍");
    Check(r.x == 0 && r.y == 0, "200% DPI 超高：位置钳制到左上角");

    r = w::ScaleThenClamp(400, 300, 2.0f, desktop);
    Check(r.width == 800 && r.height == 600, "200% DPI：小窗尺寸翻倍");

    r = w::ScaleThenClamp(400, 300, 0.0f, desktop);  // 非法 scale
    Check(r.width == 400 && r.height == 300, "非法 scale：应视为 1.0 不缩放");
}

void TestDragOverflow() {
    IntRect desktop{0, 0, 1920, 1080};
    IntRect window{100, 100, 400, 300};
    // 极端增量不应触发 int 溢出 UB
    IntRect r = w::ApplyDrag(window, std::numeric_limits<int>::max(),
                             std::numeric_limits<int>::max(), desktop);
    Check(r.x == 1520 && r.y == 780, "拖拽增量溢出：应钳制到桌面右下可用位置");
    r = w::ApplyDrag(window, std::numeric_limits<int>::min(),
                     std::numeric_limits<int>::min(), desktop);
    Check(r.x == 0 && r.y == 0, "拖拽增量下溢：应钳制到桌面左上角");
}

}  // namespace

int main() {
    std::printf("=== PPet WindowPlacement 单元测试 ===\n");
    TestClampCrossScreenNegative();
    TestClampWindowLargerThanDesktop();
    TestApplyDrag();
    TestReset();
    TestDpiScale();
    TestDragOverflow();
    std::printf("=== 共 %d 项断言，失败 %d 项 ===\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
