// PPet - C++ 移植版
// 模型生命周期：缓存目录 / 加载 / 错误报告（US-008 从 App.cpp 按职责切分）。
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
// 模型生命周期（加载 / 错误报告 / 切换）
// ---------------------------------------------------------------------------

std::string App::ModelCacheDirectory() const {
    // 与配置文件同级的 models 目录：Windows 下是 %APPDATA%/PPet/models。
    const std::string configDir = ParentDirectory(runtime_.configPath);
    if (configDir.empty()) return "models";
    return JoinPath(configDir, "models");
}

bool App::LoadModel(const std::string& path, std::string& error) {
    ModelLoadError detailed;
    const bool ok = LoadModel(path, detailed, false);
    error = detailed.ToString();
    return ok;
}

void App::ReportModelProblem(const ModelLoadError& error, bool showDialog) {
    if (error.ok()) return;
    if (error.warningOnly) {
        PPET_LOG_TAG_WARN("MODEL", "%s", error.ToString().c_str());
    } else {
        PPET_LOG_TAG_ERR("MODEL", "%s", error.ToString().c_str());
    }
    // ToReport() 是多行的；日志系统会把内部换行转义，仍保持「一行一条」。
    PPET_LOG_TAG_DEBUG("MODEL", "%s", error.ToReport().c_str());
    if (showDialog) {
        ShowModelErrorDialog(error, runtime_.strings, Logger::Path());
    }
}

bool App::LoadModel(const std::string& path, ModelLoadError& out, bool notifyUser) {
    out.Clear();
    runtime_.lastLoadError.Clear();

    // 所有失败走同一个出口：填结构化错误 -> 记日志 -> 按需弹窗。
    auto fail = [&](ModelErrorCategory category, const std::string& why,
                    const std::string& where) -> bool {
        out.Fail(category, why, where);
        runtime_.lastLoadError = out;
        ReportModelProblem(out, notifyUser);
        return false;
    };

    if (path.empty()) {
        return fail(ModelErrorCategory::EmptyPath, "模型路径为空", std::string());
    }

    // 在线模型地址去掉查询参数后再判断类型（在线地址常带 ?token=xxx）。
    std::string cleanPath = model_loader::StripQuery(path);
    PPET_LOG_TAG_DEBUG("MODEL", "请求加载模型：%s", path.c_str());

    // 压缩包导入：先把 zip 解压到缓存目录，再定位其中的模型文件。
    // PMX 尤其需要这一步 —— .pmx 只记录贴图路径，不内嵌图形数据。
    if (FileExtension(cleanPath) == "zip") {
        ModelPackage package;
        std::string packageError;
        if (!ExtractModelPackage(cleanPath, ModelCacheDirectory(), package, packageError)) {
            const ModelLoadError classified = model_loader::PackageFailure(packageError, cleanPath);
            out = classified;
            runtime_.lastLoadError = out;
            ReportModelProblem(out, notifyUser);
            return false;
        }
        cleanPath = package.modelPath;
        runtime_.lastPackage = package;
        runtime_.lastFromZip = true;
        PPET_LOG_TAG("MODEL", "模型来自 ZIP 包：%s（%s / %zu 条目 / %zu 张贴图）",
                     package.sourceArchive.c_str(), PackageModelKindName(package.kind),
                     package.entryCount, package.textureCount);
    } else {
        runtime_.lastPackage = ModelPackage();
        runtime_.lastFromZip = false;
    }

    const ModelType type = DetectModelType(cleanPath);
    if (type == ModelType::Unknown) {
        out = model_loader::UnsupportedFormat(cleanPath);
        runtime_.lastLoadError = out;
        ReportModelProblem(out, notifyUser);
        return false;
    }

    ModelPtr model = CreateModel(type);
    if (!model) {
        out = model_loader::BackendUnavailable(type, cleanPath);
        runtime_.lastLoadError = out;
        ReportModelProblem(out, notifyUser);
        return false;
    }

    const auto loadStarted = std::chrono::steady_clock::now();
    std::string rawError;
    if (!model->Load(cleanPath, rawError)) {
        out = model_loader::ParseFailure(rawError, type, cleanPath);
        runtime_.lastLoadError = out;
        ReportModelProblem(out, notifyUser);
        return false;
    }
    const double loadMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - loadStarted)
            .count();

    const ModelDebugInfo info = model->DebugInfo();
    PPET_LOG_TAG("MODEL", "模型加载成功：%s（%s / %s / %.1f ms）",
                 info.displayName.c_str(), ModelTypeName(info.type),
                 info.formatVersion.c_str(), loadMs);
    PPET_LOG_TAG_DEBUG("MODEL", "规模：顶点 %zu / 三角形 %zu / 骨骼 %zu / 材质 %zu / 子网格 %zu",
                       info.vertexCount, info.triangleCount, info.boneCount,
                       info.materialCount, info.subMeshCount);

    // 引用了但磁盘上不存在的资源：PMX 单独导入时几乎必然触发。
    const std::vector<std::string> missing = model->MissingResources();
    if (!missing.empty()) {
        PPET_LOG_TAG_WARN("MODEL", "模型引用了 %zu 个不存在的资源文件：", missing.size());
        const std::size_t shown = std::min<std::size_t>(missing.size(), 5);
        for (std::size_t i = 0; i < shown; ++i) {
            PPET_LOG_TAG_WARN("MODEL", "  [%zu/%zu] %s", i + 1, missing.size(),
                              missing[i].c_str());
        }
        if (missing.size() > shown) {
            PPET_LOG_TAG_WARN("MODEL", "  ... 其余 %zu 个可在「模型诊断」面板查看",
                              missing.size() - shown);
        }
    }

    // 「加载成功但有隐患」：合并成一个 warningOnly 错误，用户主动导入时弹窗说明。
    // 这覆盖了「未找到有效骨架」「模型图片缺失」这两类最让用户困惑的情况 ——
    // 它们往往不会让 Load() 失败，但模型看起来就是不对。
    const ModelLoadError warning =
        model_loader::BuildWarning(missing, info.boneCount, type, cleanPath);
    if (!warning.ok()) {
        runtime_.lastLoadError = warning;
        ReportModelProblem(warning, notifyUser);
    }

    runtime_.model = model;
    auto& cfg = runtime_.configStore.config();
    runtime_.model->SetArmRestDrop(cfg.armRestDropDeg);
    // 需求 7：加载模型后同样把最大偏转角度落到模型，保证「换模型」后偏转设置不丢。
    runtime_.model->SetMaxTrackingAngle(ClampTrackingAngle(cfg.maxTrackingAngle));

    // 需求 6：广播「模型加载」事件，插件可据此做初始化 / 打招呼。
    EmitPluginEvent(plugin::PluginEventKind::ModelLoaded, cleanPath);

    // 【渲染窗口按实际帧宽高比自适应】
    // 3D 后端用包围盒 X/Y，Live2D 用 Cubism 画布尺寸。横向模型（宽 > 高）
    // 在固定的竖窗口里会被左右截断，或被迫整体缩小到看不清；按内容宽高比
    // 调整窗口后，模型既完整又占满画面。
    if (cfg.autoFitWindow) {
        const float aspect = runtime_.model->PreferredFrameAspect();
        if (aspect > 0.05f && aspect < 20.0f) {
            const Vec2 before = runtime_.window.Size();
            const IntRect desk = DesktopRect();
            const int maxW = std::max(160, desk.width - 24);
            const int maxH = std::max(200, desk.height - 24);
            int newH = std::clamp(static_cast<int>(before.y), 200, std::min(2000, maxH));
            int newW = std::clamp(static_cast<int>(static_cast<float>(newH) * aspect * 1.08f),
                                  160, maxW);
            // 宽度被桌面限制时等比压低高度，保持宽高比不失真。
            if (static_cast<float>(newW) / static_cast<float>(newH) < aspect) {
                newH = std::max(160, static_cast<int>(static_cast<float>(newW) / aspect));
            }
            const int dw = newW > static_cast<int>(before.x)
                               ? newW - static_cast<int>(before.x)
                               : static_cast<int>(before.x) - newW;
            const int dh = newH > static_cast<int>(before.y)
                               ? newH - static_cast<int>(before.y)
                               : static_cast<int>(before.y) - newH;
            if (dw > 8 || dh > 8) {
                runtime_.window.SetSize(newW, newH);
                const Vec2 after = runtime_.window.Size();
                cfg.windowWidth = static_cast<int>(after.x);
                cfg.windowHeight = static_cast<int>(after.y);
                ClampWindowToDesktop();
                PPET_LOG_TAG("WINDOW", "按模型帧宽高比 %.2f 调整渲染窗口：%dx%d -> %dx%d",
                             static_cast<double>(aspect), static_cast<int>(before.x),
                             static_cast<int>(before.y), cfg.windowWidth, cfg.windowHeight);
            }
        }
    }

    // 与 BuildRenderContext 同源：模型缓存的取景尺寸取 framebuffer 物理像素，
    // 避免 HiDPI 下加载模型瞬间按逻辑尺寸取景、随后每帧又按物理像素渲染。
    const Vec2 size = runtime_.window.Size();
    const Vec2 fb = runtime_.window.FramebufferSize();
    const ViewportSize vp =
        ResolveViewportSize(static_cast<int>(fb.x), static_cast<int>(fb.y),
                            static_cast<int>(size.x), static_cast<int>(size.y));
    runtime_.model->OnResize(vp.width, vp.height);

    // 保存「实际加载的模型文件」路径：zip 导入时这是解压后的模型文件，
    // 这样下次启动能直接加载，而不必再走一次解压。
    cfg.modelPath = cleanPath;
    model_loader::AppendToModelList(cfg, cleanPath);
    return true;
}

}  // namespace ppet
