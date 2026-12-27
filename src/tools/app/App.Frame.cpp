// PPet - C++ 移植版
// 渲染循环：上下文 / 帧证据 / 输入 / 分步推进 / 软限帧（US-008 从 App.cpp 按职责切分）。
#include <src/tools/app/App.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <random>
#include <thread>

#include <GLFW/glfw3.h>

#include <QApplication>
#include <QInputDialog>
#include <QLineEdit>
#include <QString>

#include <src/tools/app/ModelLoader.hpp>
#include <src/tools/app/TrayMenuBuilder.hpp>
#include <src/tools/core/AdaptiveFps.hpp>
#include <src/tools/core/DpiLayout.hpp>
#include <src/tools/core/WindowFit.hpp>
#include <src/tools/core/Math.hpp>
#include <src/tools/core/FileIO.hpp>
#include <src/tools/core/LanguageDetect.hpp>
#include <src/tools/core/Log.hpp>
#include <src/tools/core/ModelPackage.hpp>
#include <src/tools/core/ModelNaming.hpp>
#include <src/tools/core/Stability.hpp>
#include <src/tools/core/TrackingPolicy.hpp>
#include <src/tools/core/WindowPlacement.hpp>
#include <src/tools/plugin/BuiltinPlugins.hpp>
#include <src/tools/plugin/DynamicPluginLoader.hpp>
#include <src/tools/render/FrameCapture.hpp>
#include <src/ui/ErrorDialog.hpp>
#include <src/tools/platform/AutoStart.hpp>
#include <src/tools/platform/OpenExternal.hpp>
#include <src/tools/platform/WindowGeometry.hpp>
#include <src/tools/render/RenderUtils.hpp>
#include <src/tools/app/AppInternal.hpp>

using namespace ppet::app_internal;  // 菜单 id 常量 / MakeModelId / kEvidenceProbeFrames

namespace ppet {

// ---------------------------------------------------------------------------
// 渲染上下文与帧证据
// ---------------------------------------------------------------------------

RenderContext App::BuildRenderContext(float deltaTime) const {
    RenderContext ctx;
    // 【Q4 / HiDPI】两套坐标必须严格分开：
    //   - size：窗口**逻辑**尺寸（屏幕坐标），用于配置、位置、鼠标归一化；
    //   - fb：framebuffer **物理像素**（x1.06 / x2.13 下约为 size 的倍数），
    //     用于 glViewport 与投影矩阵。
    // 早期把 viewportWidth/Height 填成逻辑尺寸，而 GL 默认视口是物理像素，
    // 于是「矩阵按 840x600 算、视口按 1789x1278 画」，模型被放大/偏移，
    // 超出窗口客户区的像素被直接截断。
    const Vec2 size = runtime_.window.Size();
    const Vec2 fb = runtime_.window.FramebufferSize();
    const ViewportSize vp =
        ResolveViewportSize(static_cast<int>(fb.x), static_cast<int>(fb.y),
                            static_cast<int>(size.x), static_cast<int>(size.y));
    ctx.viewportWidth = vp.width;
    ctx.viewportHeight = vp.height;
    ctx.deltaTime = deltaTime;
    // 渲染缩放（面积倍率）：App 已据此绝对计算窗口尺寸；
    // 模型取景恒按 1.0 倍，此字段保留给运行时诊断与插件读取。
    ctx.renderScale = runtime_.configStore.config().renderScale;

    const Vec2 pos = runtime_.window.Position();
    ctx.windowOrigin = pos;
    ctx.windowSize = size;

    // 模型在屏幕上的中心与半径。
    // 3D 模型按窗口中心计算；Live2D 同样以窗口中心近似。
    ctx.modelScreenCenter = Vec2(pos.x + size.x * 0.5f, pos.y + size.y * 0.5f);
    ctx.modelScreenRadius = std::max(size.x, size.y) * 0.5f;

    // 【全屏追踪开启时光标位置与窗口是否接收鼠标事件无关】
    // 点击穿透开启后窗口收不到任何 GLFW 鼠标事件，但 OS 级查询
    // （GetCursorPos / XQueryPointer / NSEvent.mouseLocation）仍可拿到整个虚拟
    // 桌面的绝对坐标，不受窗口边界、穿透设置与其它应用遮挡影响。
    // 全屏追踪关闭后**不再**做这类查询：只用窗口内光标，没有就不追。
    // 【Q5】严格按 ResolveTrackingSource 的三分支执行，不再用
    // `else if (ui_.hasWindowCursor)` 绕过判定：旧写法在「全屏追踪关闭、
    // 但 ui_.hasWindowCursor 因未处理鼠标离开而残留 true」时仍会驱动视线，
    // 表现为「关了全屏追踪却依然跟着鼠标」。
    //   - Global：OS 级全局光标（整个虚拟桌面）
    //   - Window：仅窗口内光标，且用配置的「追踪半径」归一化
    //   - None  ：不写任何光标字段，RenderContext::HasCursorTarget() 为 false，
    //             模型头部 / 眼睛平滑回正
    const bool fullscreen = runtime_.configStore.config().fullscreenTracking;
    const TrackingSource trackingSource = ResolveTrackingSource(fullscreen, ui_.hasWindowCursor);
    // 窗口内追踪也用同一个「追踪半径」配置；配置异常时回退到窗口半对角线。
    const float radius = EffectiveTrackingRadius(
        runtime_.configStore.config().trackingRadius, std::max(size.x, size.y) * 0.5f);

    switch (trackingSource) {
        case TrackingSource::Global: {
            Vec2 cursor;
            bool hasCursor = false;
            if (runtime_.cursorTracker.IsRunning() && runtime_.cursorTracker.HasPosition()) {
                cursor = runtime_.cursorTracker.Position();
                hasCursor = true;
            } else if (GlobalCursorTracker::QueryCursor(cursor)) {
                // 追踪器启动失败时仍可用 OS 级查询兜底（不需要 Start / 钩子）。
                hasCursor = true;
            }
            if (hasCursor) {
                ctx.hasGlobalCursor = true;
                ctx.globalCursor = cursor;
                GlobalCursorTracker::NormalizeAround(cursor, ctx.modelScreenCenter, radius,
                                                     &ctx.localCursor);
            }
            break;
        }
        case TrackingSource::Window: {
            ctx.windowCursor = ui_.windowCursor;
            ctx.hasWindowCursor = true;
            NormalizeWindowCursor(ui_.windowCursor.x, ui_.windowCursor.y, size.x, size.y,
                                  radius, &ctx.localCursor.x, &ctx.localCursor.y);
            break;
        }
        case TrackingSource::None:
        default:
            // 不驱动视线：所有光标字段保持默认（HasCursorTarget() == false）。
            break;
    }

    return ctx;
}

void App::CollectFrameEvidence(bool wantPreview) {
    std::string shotPath;
    if (wantPreview) {
        shotPath =
            (std::filesystem::temp_directory_path() / "ppet_render_preview.png").string();
    }
    int width = 0;
    int height = 0;
    std::string error;
    FramePixelStats stats;
    // pngPath 为空时只统计不写图；抓帧内部会清掉 glReadPixels 自身产生的
    // GL 错误，本帧真正的错误已在调用前由 ConsumeGlErrors() 采集完毕。
    if (!CaptureRenderFrame(shotPath, width, height, error, &stats)) {
        render_.lastEvidenceError = error;
        if (wantPreview) render_.lastPreviewPath.clear();
        PPET_LOG_TAG_DEBUG("RENDER", "帧像素证据采集失败：%s", error.c_str());
        return;
    }

    render_.lastEvidenceFrame = render_.frameCount;
    render_.hasFrameEvidence = true;
    render_.lastFrameStats = stats;
    render_.lastEvidenceError.clear();
    if (wantPreview) render_.lastPreviewPath = shotPath;

    // 只在健康状态翻转时记一条，避免每 2 秒刷一行日志。
    const bool healthy = stats.coveragePercent > 0.0;
    if (healthy == render_.lastEvidenceLoggedHealthy) return;
    render_.lastEvidenceLoggedHealthy = healthy;
    if (healthy) {
        PPET_LOG_TAG("RENDER",
                     "渲染像素证据恢复正常：%lld / %lld 非透明像素（%.2f%%），"
                     "有效矩形 %dx%d（%lld px²）",
                     stats.nonTransparent, stats.totalPixels, stats.coveragePercent,
                     stats.ContentWidth(), stats.ContentHeight(), stats.ContentArea());
    } else {
        PPET_LOG_TAG_ERR("RENDER",
                         "渲染像素证据异常：帧缓冲 %d x %d 内 0 个非透明像素，"
                         "模型虽在绘制但未出图 —— 检查每帧清屏、glDepthMask 与视口",
                         stats.width, stats.height);
    }
}

// ---------------------------------------------------------------------------
// 主循环与退出
// ---------------------------------------------------------------------------

void App::ProcessInput() {
    // 按键处理：保留原项目的快捷键习惯。
    // GLFW 的键盘回调已由平台层分发，这里通过轮询补充处理。
    //
    // 控制台命令必须在主线程执行（要访问模型 / 配置 / Qt 气泡），
    // 后台线程只负责把 stdin 的行放进队列，这里取出来跑。
    runtime_.console.Poll();
}

void App::StepFrameStart(float rawDt, std::chrono::steady_clock::time_point now) {
    // 帧统计用真实 dt（不 clamp），指数平滑后给诊断面板算 FPS / 帧时。
    const float frameMs = rawDt * 1000.0f;
    render_.frameMsSmoothed = render_.frameMsSmoothed <= 0.0f
                           ? frameMs
                           : render_.frameMsSmoothed * 0.9f + frameMs * 0.1f;
    // 饱和递增：即使极端情况下到达 uint64 上限也不回绕，
    // 否则「每 N 帧自检」的差值判断会瞬间变成天文数字。
    render_.frameCount = stability::SaturatingIncrement(render_.frameCount);

    // 需求 6：节流后的「帧心跳」事件（每秒一次），供插件做周期性逻辑，
    // 避免每帧广播造成刷屏。fps 由平滑帧时换算。
    if (std::chrono::duration<double>(now - runtime_.lastPluginTick).count() >= 1.0) {
        runtime_.lastPluginTick = now;
        const float fps = render_.frameMsSmoothed > 0.0f ? (1000.0f / render_.frameMsSmoothed) : 0.0f;
        EmitPluginEvent(plugin::PluginEventKind::FrameTick, std::string(),
                        {{"fps", std::to_string(static_cast<int>(fps))},
                         {"frame", std::to_string(render_.frameCount)}});
    }
}

void App::StepScene(float deltaTime, const RenderContext& ctx) {
    runtime_.window.PollEvents();
    // 维持置顶：在独占全屏游戏中窗口会被压到后面，需要周期性提升。
    runtime_.window.UpdatePlatformState();
    // Linux 托盘运行在独立线程，需要每帧把事件投递回主线程。
    runtime_.tray.PumpEvents();

    // 【Q5】全屏追踪关闭时不再轮询 OS 光标（Update 内部也有 runtime_.running 守卫，
    // 这里是第二道防线，避免任何无谓的跨进程查询）。
    if (runtime_.configStore.config().fullscreenTracking) runtime_.cursorTracker.Update();

    ProcessInput();

    // 【Q4】每帧显式把 glViewport 设为 framebuffer 物理像素，且与
    // ctx.viewportWidth/Height 严格一致。GL 默认视口是「上下文创建时」的
    // framebuffer 尺寸，DPI / 窗口尺寸变化后不会自动跟着更新；早期主循环
    // 从不设置 glViewport，导致投影矩阵（按逻辑尺寸算）与实际视口不一致。
    // 必须在 ClearTransparent() 与 IModel::Render() 之前设置。
    SetViewport(ctx.viewportWidth, ctx.viewportHeight);
    // 每帧必须先清屏（颜色 + 深度），与 IModel::Render 的契约一致。
    // 双缓冲交换后 back buffer 内容按 GL 规范是未定义的，深度缓冲也会
    // 残留上一帧的值；不清屏时下一帧所有片元因深度相等被 GL_LESS 剔除，
    // 结果是 draw calls / FPS / GL 错误全部正常，画面却全空。
    // ClearTransparent() 内部会复位 colorMask / depthMask（半透明材质会
    // 把 depthMask 留成 GL_FALSE，否则 glClear 清不掉深度）。
    ClearTransparent();
    // 先推进语言系统（台词/气泡/口型），把口型权重写进模型，
    // 再 Update 让本帧的表情/口型生效。
    TickDialogue(deltaTime);
    // 缺陷 4 窗口坐姿：每帧查询前台窗口几何，喂给坐姿控制器做防抖决策；
    // 上升/下降沿驱动模型状态机进入/退出 Sitting。窗口几何不可用（Wayland /
    // 无前台窗口）时控制器自动站起，坐姿行为随之禁用。
    {
        Vec2 cursor{0.0f, 0.0f};
        const bool haveCursor = GlobalCursorTracker::QueryCursor(cursor);
        const WindowRect fg = WindowGeometry::ForegroundWindow();
        const model::SitTarget target{fg.x, fg.y, fg.width, fg.height, fg.valid};
        // 拿不到光标时给一个远离所有窗口的坐标，保证 NearTopEdge 恒为 false。
        runtime_.sittingController.Update(target,
                                  haveCursor ? cursor : Vec2(-1e9f, -1e9f),
                                  deltaTime);
        if (runtime_.model) {
            if (runtime_.sittingController.JustSat()) runtime_.model->SetSitting(true);
            else if (runtime_.sittingController.JustStood()) runtime_.model->SetSitting(false);
        }
    }
    // 缺陷 5 行为契约：每帧收集插件请求的行为状态覆盖并仲裁，喂给模型状态机。
    // 插件间冲突由 PluginManager 取最高优先级；与内置状态的最终仲裁由状态机完成。
    if (runtime_.model) {
        const auto override = runtime_.pluginManager.CollectBehaviorOverride();
        if (override.has_value()) {
            runtime_.model->SetBehaviorOverride(override->state, override->priority);
        } else {
            runtime_.model->ClearBehaviorOverride();
        }
        runtime_.model->Update(ctx);
        runtime_.model->Render(ctx);
    }
}

void App::StepPanel(const RenderContext& ctx, float deltaTime) {
    // 先消费本帧 GL 错误：下面的帧像素读回内部会清空错误队列，
    // 若放到读回之后再采集，真实错误会被吞掉。
    const unsigned int frameGlError = ConsumeGlErrors();

    // 帧像素证据：面板可见时每 200 ms 抓帧（顺带统计），面板不可见时
    // 每 kEvidenceProbeFrames 帧做一次轻量读回自检，结果也写日志。
    // 这样「draw calls 正常但帧缓冲全空」不打开面板也能被发现。
    const bool refreshPanel = ui_.debugPanel.ShouldRefresh();
    // safeMode 下不做 glReadPixels：它是同步阻塞 GPU 的调用，渲染异常或
    // 第三方 overlay 注入时可能长时间挂住主线程，反而放大卡顿。
    if (!runtime_.safeMode &&
        (refreshPanel ||
         stability::SafeDelta(render_.frameCount, render_.lastEvidenceFrame) >= kEvidenceProbeFrames)) {
        CollectFrameEvidence(refreshPanel);
    }

    // 诊断面板：只有在可见且到达刷新时刻（200 ms）时才采集快照。
    // IModel::DebugInfo() 会检查贴图文件是否存在，每帧做会有不必要的 IO。
    if (refreshPanel) {
        RuntimeStats stats;
        stats.fps = render_.frameMsSmoothed > 0.0f ? 1000.0f / render_.frameMsSmoothed : 0.0f;
        stats.frameMs = render_.frameMsSmoothed;
        stats.deltaTime = deltaTime;
        stats.frameCount = render_.frameCount;
        stats.viewportWidth = ctx.viewportWidth;
        stats.viewportHeight = ctx.viewportHeight;
        stats.renderScale = ctx.renderScale;
        stats.globalCursor = ctx.globalCursor;
        stats.localCursor = ctx.localCursor;
        stats.hasGlobalCursor = ctx.hasGlobalCursor;
        stats.trackerRunning = runtime_.cursorTracker.IsRunning();
        const auto desktop = runtime_.cursorTracker.Desktop();
        stats.desktopWidth = desktop.width;
        stats.desktopHeight = desktop.height;
        stats.logPath = Logger::Path();
        stats.glError = frameGlError;

        // 语言系统运行时数据（供「表情与说话」诊断页签）。
        if (runtime_.dialogue.BubbleEnabled() && !runtime_.currentPhrase.empty()) {
            char dbuf[96];
            std::snprintf(dbuf, sizeof(dbuf), "「%s」 %.0f%%",
                          runtime_.currentPhrase.c_str(),
                          static_cast<double>(runtime_.dialogue.Progress()) * 100.0);
            stats.dialogueStatus = dbuf;
        } else if (!runtime_.dialogue.BubbleEnabled()) {
            stats.dialogueStatus = "台词气泡已关闭";
        } else {
            stats.dialogueStatus = "（沉默）";
        }
        stats.lipOpen = runtime_.lipSync.MouthOpen();
        stats.lipForm = runtime_.lipSync.MouthForm();

        // 帧缓冲像素证据：让「正常渲染」结论建立在真实像素上。
        if (render_.hasFrameEvidence) {
            stats.hasFrameEvidence = true;
            stats.frameCoveragePercent = render_.lastFrameStats.coveragePercent;
            stats.frameNonTransparent = render_.lastFrameStats.nonTransparent;
            stats.frameTotalPixels = render_.lastFrameStats.totalPixels;
            stats.frameEvidenceWidth = render_.lastFrameStats.width;
            stats.frameEvidenceHeight = render_.lastFrameStats.height;
        }
        if (!render_.lastPreviewPath.empty()) {
            stats.renderPreviewPath = render_.lastPreviewPath;
            char note[160];
            std::snprintf(note, sizeof(note),
                          "渲染帧 %d x %d（非透明像素 %.2f%%，每 200 ms 抓取）",
                          render_.lastFrameStats.width, render_.lastFrameStats.height,
                          render_.lastFrameStats.coveragePercent);
            stats.renderPreviewNote = note;
        } else if (!render_.lastEvidenceError.empty()) {
            stats.renderPreviewNote = "渲染帧抓取失败：" + render_.lastEvidenceError;
        }

        ModelDebugInfo info = runtime_.model ? runtime_.model->DebugInfo() : ModelDebugInfo();
        info.sourceArchive = runtime_.lastFromZip ? runtime_.lastPackage.sourceArchive : std::string();
        info.glError = frameGlError;
        // 稳定 ID + 最近一次加载的详细错误（供诊断面板对照日志）。
        info.modelId = runtime_.model ? MakeModelId(info.path, info.type) : std::string();
        if (!runtime_.lastLoadError.ok()) {
            info.errorCategory = runtime_.lastLoadError.CategoryName();
            info.errorDetails = runtime_.lastLoadError.details;
            info.errorDetails.insert(info.errorDetails.begin(),
                                     runtime_.lastLoadError.summary);
        }
        if (frameGlError != 0 && runtime_.model) {
            info.renderingOk = false;
            char buf[64];
            std::snprintf(buf, sizeof(buf), "GL 错误码 %u", frameGlError);
            info.renderStatus = buf;
        }
        // 模型后端的 renderingOk 只看「网格/GPU/GL 错误」，无法证明有像素。
        // 这里用读回结果做最终裁决：一个非透明像素都没有 = 没出图。
        if (render_.hasFrameEvidence && runtime_.model && render_.lastFrameStats.coveragePercent <= 0.0) {
            info.renderingOk = false;
            info.renderStatus = "帧缓冲为空：模型未出图（0% 覆盖率）";
            info.errorCategory = "渲染无输出";
            info.errorDetails = {
                "帧缓冲读回 0 个非透明像素：draw calls、贴图、FPS 与 GL 错误"
                "都可能正常，但屏幕上没有画面。",
                "常见原因：渲染前未清屏（尤其深度缓冲 / glDepthMask 被半透明"
                "材质置为 GL_FALSE）、视口为 0、窗口透明合成丢失 alpha。",
                "排查：确认主循环每帧调用 ClearTransparent()，"
                "并用 ppet_render_verify 对该模型做离屏渲染验证。",
            };
        }
        ui_.debugPanel.Update(info, stats);
    }
}

void App::StepPacing(std::chrono::steady_clock::time_point frameStart) {
    // 软限帧：glfwSwapInterval(1) 在部分驱动 / overlay 注入下会失效
    // （实测 xvfb 下 200+ FPS）。高频刷新透明分层窗口会持续占用 DWM
    // 合成与 GPU，一旦渲染异常就可能拖慢整个桌面，故按配置压到 60 FPS。
    // 分场景自适应帧率（报告 4.1.3）：窗口隐藏/最小化时降到心跳帧率，
    // 其余场景与既有逻辑一致。判断用 GLFW_VISIBLE，跨平台语义可靠。
    const adaptive_fps::Scene scene =
        (runtime_.window.Handle() != nullptr &&
         glfwGetWindowAttrib(runtime_.window.Handle(), GLFW_VISIBLE) == GLFW_FALSE)
            ? adaptive_fps::Scene::Hidden
            : adaptive_fps::Scene::Active;
    const int effectiveFps = adaptive_fps::EffectiveAdaptiveFps(
        runtime_.configuredMaxFps, runtime_.safeMode, scene, render_.adaptiveFpsEnabled);
    const double budget = stability::FrameBudgetSeconds(effectiveFps);
    if (budget > 0.0) {
        const double spent =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - frameStart).count();
        if (spent < budget) {
            std::this_thread::sleep_for(
                std::chrono::duration<double>(budget - spent));
        }
    }
}

void App::Run() {
    using clock = std::chrono::steady_clock;
    auto last = clock::now();
    render_.lastFrameTime = 0.0f;

    while (runtime_.running && !runtime_.window.ShouldClose()) {
        const auto now = clock::now();
        const float dt = std::chrono::duration<float>(now - last).count();
        last = now;
        // 限制 dt 上限，避免窗口被拖动/挂起后出现跳变；
        // 同时把 NaN / 负数 / Inf 收敛掉，防止长期运行中出现一次坏帧污染姿态。
        const float deltaTime = stability::ClampDelta(dt);
        StepFrameStart(dt, now);

        const RenderContext ctx = BuildRenderContext(deltaTime);
        StepScene(deltaTime, ctx);

        // 设置界面是独立 Qt 窗口；每帧手动驱动 Qt 事件分发，
        // 与 GLFW 主循环共用同一条主线程（无需独立 Qt 线程）。
        ui_.settingsPanel.PumpEvents();

        StepPanel(ctx, deltaTime);
        // 缺陷 2.4.6：SettingsPanel::PumpEvents() 已在本帧早些时候驱动全局 Qt
        // 事件队列（QApplication::processEvents 是全局泵，不分面板）。这里再调
        // DebugPanel::PumpEvents() 是同一队列的第二次泵，基本空转；保留单一
        // 泵点即可，面板的 queued 信号顺延到下一帧处理，无可见影响。

        runtime_.window.SwapBuffers();

        StepPacing(now);
    }
}
}  // namespace ppet
