// PPet - C++ 移植版
// 真实内容帧 / 动态像素比（Live2DFrame.hpp）单元测试。
//
// 覆盖需求 3：模型真实渲染像素 2000x600、窗口 600x600 时横向不能截断。
// 纯逻辑、零依赖，可在无 GL / 无 Cubism SDK 环境运行。
#include <api/live2d/Live2DFrame.hpp>

#include <cmath>
#include <cstdio>

namespace {

int failures = 0;
int checks = 0;

void Check(bool cond, const char* what) {
    ++checks;
    if (!cond) {
        ++failures;
        std::printf("  [FAIL] %s\n", what);
    }
}
bool Near(float a, float b, float eps = 1e-4f) {
    return std::fabs(a - b) <= eps;
}

using namespace ppet::live2d;

void TestContentFrameBuilder() {
    std::printf("-- 内容包围盒累加 --\n");
    ContentFrameBuilder b;
    Check(!b.Frame().valid, "空 builder 无效");

    // 一个宽幅部件：x[-10,10] y[-3,3]（模拟 2000x600 的真实内容）。
    const float wide[] = {-10, -3, 10, -3, 10, 3, -10, 3};
    b.AddDrawable(wide, 4, true);
    Check(b.Frame().valid, "加入可见部件后有效");
    Check(Near(b.Frame().Width(), 20.0f) && Near(b.Frame().Height(), 6.0f),
          "宽 20 高 6");
    Check(Near(b.Frame().Aspect(), 20.0f / 6.0f), "宽高比 3.333");
    Check(Near(b.Frame().CenterX(), 0.0f) && Near(b.Frame().CenterY(), 0.0f),
          "居中内容中心为 0");

    // 偏心内容：中心 (5, 8)。
    ContentFrameBuilder off;
    const float tri[] = {4, 7, 6, 7, 5, 9};
    off.AddDrawable(tri, 3, true);
    Check(Near(off.Frame().CenterX(), 5.0f) && Near(off.Frame().CenterY(), 8.0f),
          "偏心内容中心正确（居中 fit 的依据）");

    // 无贴图纯遮罩（include=false）不得撑大包围盒。
    ContentFrameBuilder masked;
    const float huge[] = {-1000, -1000, 1000, 1000};
    masked.AddDrawable(wide, 4, true);
    masked.AddDrawable(huge, 2, false);
    Check(Near(masked.Frame().Width(), 20.0f), "跳过纯遮罩后包围盒不变");

    // NaN / Inf 顶点不得污染包围盒。
    ContentFrameBuilder nan;
    const float bad[] = {0, 0, NAN, INFINITY, 2, 2};
    nan.AddDrawable(bad, 3, true);
    Check(Near(nan.Frame().maxX, 2.0f) && Near(nan.Frame().maxY, 2.0f),
          "非有限顶点被忽略");
}

void TestFitWindowSize() {
    std::printf("-- 动态像素比（窗口自适应）--\n");
    // 用户场景：真实内容 2000x600 => aspect 3.333，窗口高 600。
    const float aspect = 2000.0f / 600.0f;
    const int w = FitWindowWidth(aspect, 600);
    Check(w == 2000, "高 600 时窗口宽自动变 2000（不截断横向内容）");
    Check(FitWindowWidth(0.0f, 600) == 0, "非法 aspect 返回 0");
    Check(FitWindowWidth(100.0f, 600) == 0, "超范围 aspect 返回 0");
    // 竖向内容 600x2000 => aspect 0.3，窗口宽 600 时高度自适应。
    const int h = FitWindowHeight(0.3f, 600);
    Check(h == 2000, "竖向内容窗口高度自适应");
    // 上限保护。
    Check(FitWindowWidth(3.333f, 5000, 64, 2048) == 2048, "宽度上限钳制生效");
}

void TestFitMatrixNoClipping() {
    std::printf("-- contain fit 不截断 + 居中 --\n");
    // 宽幅内容 x[-10,10] y[-3,3]，窗口 600x600（用户说的方形框）。
    ContentFrame f;
    f.minX = -10; f.maxX = 10; f.minY = -3; f.maxY = 3; f.valid = true;
    float m[16];
    Check(ComputeFitMatrix(f, 600.0f, 600.0f, 1.0f, 1.0f, m), "有效帧返回 true");

    auto xf = [&](float x, float y, float& ox, float& oy) {
        // 列主序：m[col*4+row]；这里 z=0,w=1。
        ox = m[0] * x + m[4] * y + m[12];
        oy = m[1] * x + m[5] * y + m[13];
    };
    float x0, y0, x1, y1;
    xf(-10, -3, x0, y0);
    xf(10, 3, x1, y1);
    Check(x0 >= -1.0001f && x1 <= 1.0001f && y0 >= -1.0001f && y1 <= 1.0001f,
          "四角都落在 NDC [-1,1] 内（不截断）");
    Check(Near(x0, -1.0f) && Near(x1, 1.0f), "横向铺满（contain 取较小边）");
    Check(y1 - y0 < 1.0f, "纵向留白（宽幅内容在方窗口里上下留边）");
    Check(Near(x0 + x1, 0.0f) && Near(y0 + y1, 0.0f), "内容在视口居中");

    // 偏心内容中心 (5,8) 也必须被平移到视口中心。
    ContentFrame off;
    off.minX = 4; off.maxX = 6; off.minY = 7; off.maxY = 9; off.valid = true;
    float mo[16];
    Check(ComputeFitMatrix(off, 400.0f, 400.0f, 1.0f, 1.0f, mo), "偏心帧有效");
    float cx = mo[0] * 5.0f + mo[4] * 8.0f + mo[12];
    float cy = mo[1] * 5.0f + mo[5] * 8.0f + mo[13];
    Check(Near(cx, 0.0f) && Near(cy, 0.0f), "偏心内容中心被移到视口中心");

    // 非法帧 / 非法视口回退 false。
    float bad[16];
    Check(!ComputeFitMatrix(ContentFrame{}, 600, 600, 1, 1, bad), "空帧返回 false");
    Check(!ComputeFitMatrix(f, 0, 600, 1, 1, bad), "零宽视口返回 false");
    Check(Near(bad[0], 1.0f) && Near(bad[5], 1.0f) && Near(bad[12], 0.0f),
          "失败时输出单位矩阵（调用方可安全回退）");
}

void TestAspectDeviation() {
    std::printf("-- 内容/画布宽高比偏差诊断 --\n");
    Check(Near(AspectDeviation(3.333f, 1.0f), 2.333f, 0.01f),
          "偏差 233%（说明必须用内容帧而非画布）");
    Check(Near(AspectDeviation(0.0f, 1.0f), 0.0f), "无效输入返回 0");
}

/// nengdai_2 回归：画布外的四条黑色边框（opacity=1）不得撑大内容帧。
void TestFrameCanvasFilter() {
    std::printf("-- 画布外屏幕黑边排除（nengdai_2 回归）--\n");
    // 画布 6489x7439 / ppu 259.56 = 25.0 x 28.66 单位 -> 半宽 12.5 半高 14.33。
    const float halfW = 12.5f, halfH = 14.33f;
    Check(FrameIntersectsCanvas(-10, 9, -13, 12, halfW, halfH), "画布内角色与画布相交");
    Check(!FrameIntersectsCanvas(47.15f, 48.58f, -36.36f, 38.51f, halfW, halfH),
          "右侧黑边 ArtMesh91 完全在画布外 -> 排除");
    Check(!FrameIntersectsCanvas(-50.89f, -49.46f, -36.48f, 38.39f, halfW, halfH),
          "左侧黑边 ArtMesh97 完全在画布外 -> 排除");
    Check(!FrameIntersectsCanvas(-36.43f, 38.44f, -44.12f, -42.69f, halfW, halfH),
          "底部黑边 ArtMesh98 完全在画布外 -> 排除");
    Check(!FrameIntersectsCanvas(-31.35f, 43.52f, 42.79f, 44.22f, halfW, halfH),
          "顶部黑边 ArtMesh99 完全在画布外 -> 排除");
    Check(FrameIntersectsCanvas(-20, 5, -5, 5, halfW, halfH), "部分越界但与画布相交 -> 保留");
    Check(FrameIntersectsCanvas(-100, 100, -100, 100, 0, 0), "画布无效时不做过滤");

    // 端到端：角色本体 19.53x25.15 单位（aspect 0.7765） + 四条 ±50 黑边。
    const float character[] = {-10.15f, -13.29f, 9.38f, -13.29f, 9.38f, 11.86f, -10.15f, 11.86f};
    const float leftBar[] = {-50.89f, -36.48f, -49.46f, -36.48f, -49.46f, 38.39f, -50.89f, 38.39f};
    const float rightBar[] = {47.15f, -36.36f, 48.58f, -36.36f, 48.58f, 38.51f, 47.15f, 38.51f};
    const float histOpaqueAmbig[] = {-38.87f, -36.86f, 36.0f, -36.86f, 36.0f, 37.76f, -38.87f, 37.76f};
    ContentFrameBuilder b;
    b.AddDrawableWithinCanvas(character, 4, true, halfW, halfH);
    b.AddDrawableWithinCanvas(leftBar, 4, true, halfW, halfH);
    b.AddDrawableWithinCanvas(rightBar, 4, true, halfW, halfH);
    // 隐藏特效层 opacity=5e-5 -> include=false，不进入包围盒。
    b.AddDrawableWithinCanvas(histOpaqueAmbig, 4, FrameIncludeDrawable(true, 0.00005f, true),
                              halfW, halfH);
    Check(Near(b.Frame().Width(), 19.53f, 0.011f) && Near(b.Frame().Height(), 25.15f, 0.011f),
          "只由画布内角色决定包围盒（19.53x25.15），黑边与 5e-5 特效层不入帧");
    Check(Near(b.Frame().Aspect(), 0.776f, 0.01f), "宽高比回归角色本体 0.776（不再是 1.126）");
    Check(Near(b.Frame().CenterX(), -0.385f, 0.01f) && Near(b.Frame().CenterY(), -0.715f, 0.01f),
          "内容中心由角色决定（居中 fit）");

    // xixuegui_4 回归：屏幕特效层部分越界（延伸到 x≈20.58、y≈13.86，画布只有
    // ±8.65 × ±9.61），顶点被裁剪到画布边界，内容帧不再被撑到 27.8×22.3、
    // 中心也不再偏到 (6.7, 2.7)。
    const float canvasHalfW2 = 8.65f, canvasHalfH2 = 9.61f;
    const float body[] = {-5.0f, -5.0f, 5.0f, -5.0f, 5.0f, 5.0f, -5.0f, 5.0f};
    const float effect[] = {2.63f, -1.37f, 20.58f, -1.37f, 20.58f, 13.48f, 2.63f, 13.48f};
    ContentFrameBuilder xb;
    xb.AddDrawableWithinCanvas(body, 4, true, canvasHalfW2, canvasHalfH2);
    xb.AddDrawableWithinCanvas(effect, 4, true, canvasHalfW2, canvasHalfH2);
    Check(xb.Frame().maxX <= canvasHalfW2 + 1e-4f, "部分越界特效 x 被裁剪到画布边界");
    Check(xb.Frame().maxY <= canvasHalfH2 + 1e-4f, "部分越界特效 y 被裁剪到画布边界");
    Check(xb.Frame().maxX == 8.65f, "特效画布内部分保留到右边界 8.65");
    Check(xb.Frame().maxY == 9.61f, "特效画布内部分保留到上边界 9.61");
    Check(Near(xb.Frame().Aspect(), 0.934f, 0.05f),
          "裁剪后宽高比回归本体附近（约 0.93，而非被撑成 1.25）");
    Check(Near(xb.Frame().CenterX(), 1.825f, 0.05f) && Near(xb.Frame().CenterY(), 2.305f, 0.05f),
          "内容中心由「本体 + 特效画布内部分」决定，不再偏到 (6.7, 2.7)");
}

/// Q3 回归：默认姿势里隐藏的部件（备用身体 / 全屏特效黑幕）绝不能计入
/// 内容包围盒，否则包围盒虚大数十倍，contain fit 把角色缩到极小。
void TestFrameIncludeDrawable() {
    std::printf("-- 内容帧部件筛选（Q3 回归）--\n");
    Check(FrameIncludeDrawable(true, 1.0f, true), "可见+不透明+有贴图 -> 计入");
    Check(!FrameIncludeDrawable(true, 0.0f, true),
          "默认姿势隐藏（opacity=0）-> 排除：特效黑幕不撑大取景框");
    Check(!FrameIncludeDrawable(true, 0.00005f, true),
          "Core 对隐藏部件返回的 5e-5 占位 opacity -> 排除（nengdai_2 特效黑幕）");
    Check(!FrameIncludeDrawable(true, -0.1f, true), "负 opacity -> 排除");
    Check(!FrameIncludeDrawable(false, 1.0f, true), "不可见 -> 排除");
    Check(!FrameIncludeDrawable(true, 1.0f, false), "纯几何遮罩无贴图 -> 排除");
    Check(FrameIncludeDrawable(true, 0.01f, true), "极淡但仍可见 -> 计入");

    // 端到端量化：一个 97x78 的隐藏特效方块 + 13x13 的角色本体，
    // 若错误地把特效计入，包围盒面积会虚大 ~45 倍（真实模型实测值）。
    const float character[] = {-6.5f, -6.4f, 6.5f, -6.4f, 6.5f, 6.4f, -6.5f, 6.4f};
    const float overlay[] = {-47.8f, -38.2f, 49.3f, -38.2f,
                             49.3f, 40.0f, -47.8f, 40.0f};
    ContentFrameBuilder wrong;
    wrong.AddDrawable(character, 4, true);
    wrong.AddDrawable(overlay, 4, true);  // 旧实现：默认参数下 opacity=1 误计入
    ContentFrameBuilder right;
    right.AddDrawable(character, 4, FrameIncludeDrawable(true, 1.0f, true));
    right.AddDrawable(overlay, 4, FrameIncludeDrawable(true, 0.0f, true));
    const float wa = wrong.Frame().Width() * wrong.Frame().Height();
    const float ra = right.Frame().Width() * right.Frame().Height();
    Check(ra > 0.0f && wa / ra > 40.0f,
          "排除隐藏特效后包围盒面积缩小 40 倍以上（对应 aierdeliqi_5 实测 45.6x）");
    Check(Near(right.Frame().Aspect(), 13.0f / 12.8f, 0.01f),
          "修复后宽高比回归角色本体（约 1.0）");
}

}  // namespace

int main() {
    std::printf("=== Live2DFrame 单元测试 ===\n");
    TestContentFrameBuilder();
    TestFitWindowSize();
    TestFitMatrixNoClipping();
    TestAspectDeviation();
    TestFrameCanvasFilter();
    TestFrameIncludeDrawable();
    std::printf("=== %d 项检查，失败 %d ===\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
