// PPet - C++ 移植版
// 应用主控制器实现。
#include <src/tools/app/App.hpp>
#include <src/tools/app/AppInternal.hpp>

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
#include <QMessageBox>
#include <QString>

#include <vector>

#include <src/tools/agent/DialoguePack.hpp>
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

namespace ppet {

using namespace ppet::app_internal;

// ---------------------------------------------------------------------------
// 构造 / 析构
// ---------------------------------------------------------------------------

App::~App() { Shutdown(); }

// ---------------------------------------------------------------------------
// 初始化
// ---------------------------------------------------------------------------

bool App::Initialize(std::string& error) {
    // --- 配置 ---
    // main 可能在 Initialize 之前已通过 SetConfigPath() 指定了路径
    // （--config= / ppet.ini 的 config_location），不能无条件覆盖。
    if (runtime_.configPath.empty()) {
        runtime_.configPath = ConfigStore::DefaultConfigPath();
    }
    // 首次启动（配置文件不存在）时自动弹出设置面板，
    // 否则新用户面对的是一个透明的空窗口，不知道该做什么。
    const bool firstLaunch = !std::filesystem::exists(ToFsPath(runtime_.configPath));
    if (!runtime_.configStore.Load(runtime_.configPath, error)) {
        // 配置损坏不应阻止启动：记录错误并使用默认配置继续。
        PPET_LOG_ERR("%s\n", error.c_str());
        error.clear();
    }
    // 界面语言决策（报告 4.1.5）：
    //   优先级 --lang 覆盖 > 配置文件显式语言 > 首次启动系统语言自动检测 > 默认中文。
    // 仅「首次启动」才自动检测，后续尊重用户在托盘里切换后写入配置的选择。
    {
        Language chosen = runtime_.configStore.config().language;
        if (runtime_.autoDetectLanguage && firstLaunch && !runtime_.hasLanguageOverride) {
            chosen = DetectSystemLanguage();
            runtime_.configStore.config().language = chosen;  // 让托盘勾选状态与之一致
        }
        if (runtime_.hasLanguageOverride) {
            chosen = runtime_.languageOverride;
            runtime_.configStore.config().language = chosen;
        }
        runtime_.strings = GetStrings(chosen);
        ui_.currentLanguage = chosen;
    }
    ui_.showTool = runtime_.configStore.config().showTool;

    // 运行时兼容选项：命令行 --safe-mode / --max-fps= 优先于配置文件，
    // 但只作用于本次运行，不写回磁盘。
    runtime_.safeMode = runtime_.hasSafeModeOverride ? runtime_.safeModeOverride
                                    : runtime_.configStore.config().safeMode;
    runtime_.configuredMaxFps = runtime_.hasMaxFpsOverride ? runtime_.maxFpsOverride
                                          : runtime_.configStore.config().maxFps;
    if (runtime_.safeMode) {
        PPET_LOG("已启用兼容模式（--safe-mode）：帧率上限 30、跳过 glReadPixels "
                 "帧读回自检，用于排查第三方 overlay 注入导致的卡顿 / 崩溃");
    }

    // 虚拟桌面几何要尽早取到：加载配置、托盘重置、拖动结束都靠它把窗口钳制在
    // 可见范围内。追踪器不一定启动（fullscreenTracking 可能关闭），所以这里显式
    // 刷新一次，不能依赖 Start() 里的那次。
    runtime_.cursorTracker.RefreshDesktop();

    // --- 插件系统（需求 6）---
    // 记录启动时刻（给插件事件打时间戳），注入配置快照，注册内置插件。
    runtime_.appStartTime = std::chrono::steady_clock::now();
    runtime_.lastPluginTick = runtime_.appStartTime;
    runtime_.pluginManager.SetConfigSource(&runtime_.configStore.config());
    runtime_.pluginManager.Register(std::make_shared<plugin::GreeterPlugin>());
    runtime_.pluginManager.Register(std::make_shared<plugin::CounterPlugin>());
    // 【2.3.3】扫描 exe 同目录 plugins/ 加载第三方动态插件（内置插件仍保留）。
    // ABI 不匹配 / 缺符号 / 坏库会被加载器静默跳过，不影响内置插件与主程序。
    {
        const std::string exeDir = ExecutableDir();
        if (!exeDir.empty()) {
            const std::string pluginsDir =
                exeDir + "/" + plugin::DefaultPluginDirectoryName();
            const auto loaded = plugin::LoadPluginsFromDirectory(runtime_.pluginManager, pluginsDir);
            if (!loaded.empty()) {
                std::string names;
                for (std::size_t i = 0; i < loaded.size(); ++i) {
                    if (i) names += ", ";
                    names += loaded[i];
                }
                PPET_LOG_TAG("PLUGIN", "已从 %s 加载 %zu 个动态插件：%s",
                             pluginsDir.c_str(), loaded.size(), names.c_str());
            }
        }
    }
    EmitPluginEvent(plugin::PluginEventKind::AppStart);
    PPET_LOG_TAG("PLUGIN", "插件系统就绪：已注册 %zu 个插件（内置 + 动态）",
                 runtime_.pluginManager.List().size());

    // --- 窗口 ---
    WindowOptions opts;
    opts.width = runtime_.configStore.config().windowWidth;
    opts.height = runtime_.configStore.config().windowHeight;
    // 旧版 Windows 上 Window::Position() 曾返回约 2 倍的坐标，配置里可能已经存了
    // 把窗口顶出屏幕的坏值。这里统一钳制，保证每次启动都能看见窗口。
    const IntRect safePos = ClampRectInside(
        IntRect{runtime_.configStore.config().windowX, runtime_.configStore.config().windowY,
                opts.width, opts.height},
        DesktopRect());
    opts.x = safePos.x;
    opts.y = safePos.y;
    opts.title = "PPet";
    opts.alwaysOnTop = runtime_.configStore.config().alwaysOnTop;
    opts.transparent = true;
    opts.resizable = false;
    opts.skipTaskbar = true;

    if (!runtime_.window.Create(opts, error)) return false;

    // 窗口尺寸按面积公式（WindowSizeForArea）绝对计算；把当前倍率记为基准，
    // 避免首次 ApplyConfig() 因倍率无变化却重复触发重算。
    render_.appliedRenderScale = runtime_.configStore.config().renderScale;

    // --- 输入回调 ---
    runtime_.window.onMouseButton = [this](int button, int action) {
        if (button != GLFW_MOUSE_BUTTON_LEFT) return;

        if (action == GLFW_PRESS) {
            // 点击穿透开启时默认收不到鼠标事件；「移动窗口」模式会临时解除穿透，
            // 让平时穿透的窗口也能被拖回来。
            if (runtime_.configStore.config().ignoreMouseEvents && !ui_.moveMode) return;
            double cx = 0.0;
            double cy = 0.0;
            glfwGetCursorPos(runtime_.window.Handle(), &cx, &cy);
            // A = 抓取点在窗口内的偏移，之后 W' = W + L - A = G - A。
            ui_.dragGrabX = cx;
            ui_.dragGrabY = cy;
            ui_.dragging = true;
            // 行为状态机：拖拽期间为 Interacting，压低待机微摆并优先让位。
            if (runtime_.model) runtime_.model->SetInteracting(true);
        } else if (action == GLFW_RELEASE) {
            if (!ui_.dragging) return;
            ui_.dragging = false;
            if (runtime_.model) runtime_.model->SetInteracting(false);
            // 松手时兜底钳制，避免最后一次移动把窗口带出可视范围。
            ClampWindowToDesktop();
            if (ui_.windowMovedByUser) {
                ui_.windowMovedByUser = false;
                SaveConfig();
            } else if (!ui_.moveMode && runtime_.model) {
                // 按下后没有拖动 = 一次点击：交给模型做互动（Live2D 按命中区
                // 触发 TapHead/TapBody 等动作）。移动窗口模式下只拖动，不触发。
                // 归一化坐标：ui_.dragGrabX/Y_ 是按下时光标在窗口内的像素位置。
                const Vec2 size = runtime_.window.Size();
                if (size.x > 0.0f && size.y > 0.0f) {
                    const float nx = std::clamp(
                        static_cast<float>(ui_.dragGrabX / size.x), 0.0f, 1.0f);
                    const float ny = std::clamp(
                        static_cast<float>(ui_.dragGrabY / size.y), 0.0f, 1.0f);
                    // 区域判定复用 Model.hpp 的 RegionFromPoint（与 NormalizedFromRegion
                    // 互为反查），保证各处「坐标 → 分区」口径一致。
                    const std::string region = RegionFromPoint(nx, ny);
                    // 缺陷 5 行为契约：先询问插件是否拦截该交互语义事件；
                    // 被拦截则跳过默认触摸行为（由插件接管反馈）。
                    plugin::PluginEvent interEvent;
                    interEvent.kind = plugin::PluginEventKind::Interaction;
                    interEvent.payload["region"] = region;
                    if (!runtime_.pluginManager.AnyPluginIntercepts(interEvent)) {
                        runtime_.model->OnInteract(nx, ny);
                    }
                    // 需求 6：广播「用户互动」事件（通知性质，无论是否拦截都广播）。
                    EmitPluginEvent(plugin::PluginEventKind::Interaction,
                                    std::string(), {{"region", region}});
                    // 点击角色时来一句问候，配合口型让桌宠更有回应感。
                    SayState(agent::AgentStateKind::Greeting, 2);
                }
            }
        }
    };

    runtime_.window.onMouseMove = [this](double xpos, double ypos) {
        // 记录窗口内鼠标位置：作为「全屏追踪不可用时」的视线追踪兜底。
        // 桌宠窗口通常开启了点击穿透，全局钩子拿不到位置，但窗口内的
        // 鼠标移动事件仍然会送达——至少让模型能看向窗口内的鼠标。
        ui_.windowCursor = Vec2(static_cast<float>(xpos), static_cast<float>(ypos));
        ui_.hasWindowCursor = true;

        if (!ui_.dragging) return;
        // 绝对定位：记 W = 窗口左上角、L = 光标在窗口内坐标，则全局光标
        // G = W + L 恒成立（窗口移动会等量反向改变 L）。令 W' = G - A，
        // 窗口精确跟随光标，且不会因为 W 变化反过来改变 L 而产生正反馈漂移。
        //
        // 旧实现用「L 的增量」去移动 W，且按下时把偏移清成 0：首次移动窗口就会
        // 跳一个窗口内坐标的距离，随后反复震荡、越拖越远，最终飞出桌面。
        const Vec2 cur = runtime_.window.Position();
        const double gx = static_cast<double>(cur.x) + xpos;
        const double gy = static_cast<double>(cur.y) + ypos;
        runtime_.window.SetPosition(static_cast<int>(std::lround(gx - ui_.dragGrabX)),
                            static_cast<int>(std::lround(gy - ui_.dragGrabY)));
        ui_.windowMovedByUser = true;
    };

    runtime_.window.onResize = [this](int fbWidth, int fbHeight) {
        // 回调参数就是 framebuffer 物理像素尺寸（见 Window::onResize 契约）。
        // 模型内部缓存的 viewportWidth_/Height_ 必须与 ctx.viewportWidth/Height
        // 同源，否则回退取景仍按逻辑尺寸算，HiDPI 下会再次错位。
        const Vec2 size = runtime_.window.Size();
        const ViewportSize vp =
            ResolveViewportSize(fbWidth, fbHeight, static_cast<int>(size.x),
                                static_cast<int>(size.y));
        if (runtime_.model) runtime_.model->OnResize(vp.width, vp.height);
    };

    runtime_.window.onContentScale = [this](float xScale, float yScale) {
        // 窗口被拖到不同 DPI 的显示器 / 系统缩放改变：Window 层已经兜底
        // 再发一次 onResize(fbW, fbH)，这里只记录便于对照排查的日志。
        const Vec2 fb = runtime_.window.FramebufferSize();
        PPET_LOG_TAG("WINDOW",
                     "内容缩放变化：%.2fx%.2f，渲染视口 -> %dx%d（framebuffer 物理像素）",
                     static_cast<double>(xScale), static_cast<double>(yScale),
                     static_cast<int>(fb.x), static_cast<int>(fb.y));
    };

    runtime_.window.onMouseLeave = [this]() {
        // 【Q5】鼠标离开窗口后必须立刻失效窗口内光标：旧实现从未绑定该回调，
        // ui_.hasWindowCursor 一旦置 true 就永远为 true，模型会一直看着最后位置。
        ui_.hasWindowCursor = false;
        ui_.windowCursor = Vec2(0.0f, 0.0f);
    };

    runtime_.window.onClose = [this]() { runtime_.running = false; };

    // --- 全局鼠标追踪（全屏追踪的核心）---
    if (runtime_.configStore.config().fullscreenTracking) {
        std::string cursorError;
        if (!runtime_.cursorTracker.Start(cursorError)) {
            // 追踪失败不应阻止启动，降级为窗口内追踪。
            PPET_LOG_ERR("全局鼠标追踪不可用：%s\n", cursorError.c_str());
            runtime_.configStore.config().fullscreenTracking = false;
        }
    }

    // --- 托盘 ---
    std::string trayError;
    if (!runtime_.tray.Create(trayError)) {
        // Linux 下没有托盘宿主是正常情况，程序继续运行。
        PPET_LOG_ERR("%s\n", trayError.c_str());
    }
    runtime_.tray.SetItemCallback([this](const std::string& id, bool checked) {
        OnTrayItem(id, checked);
    });

    ApplyConfig();
    RebuildTrayMenu();

    // --- 设置界面（独立 Qt 6 窗口）---
    std::string settingsError;
    ui_.settingsPanel.config = &runtime_.configStore.config();
    ui_.settingsPanel.strings = &runtime_.strings;
    ui_.settingsPanel.onConfigChanged = [this]() {
        SaveConfig();
        ApplyConfig();
        RefreshLanguageIfNeeded();
    };
    ui_.settingsPanel.onImportModel = [this](const std::string& path) {
        ImportModelPaths({path}, false);
    };
    ui_.settingsPanel.onImportModels = [this](const std::vector<std::string>& paths) {
        ImportModelPaths(paths, true);
    };
    ui_.settingsPanel.onRemoveModel = [this](int index) {
        auto& cfg = runtime_.configStore.config();
        if (index >= 0 && index < static_cast<int>(cfg.modelList.size())) {
            cfg.modelList.erase(cfg.modelList.begin() + index);
            // 名字列表必须同步删除，否则后续模型会显示成别人的名字。
            if (index < static_cast<int>(cfg.modelNames.size())) {
                cfg.modelNames.erase(cfg.modelNames.begin() + index);
            }
            SaveConfig();
            RebuildTrayMenu();
        }
    };
    ui_.settingsPanel.onSelectModel = [this](int index) {
        const auto& list = runtime_.configStore.config().modelList;
        if (index >= 0 && index < static_cast<int>(list.size())) {
            ModelLoadError err;
            if (!LoadModel(list[index], err, true)) {
                PPET_LOG_ERR("%s: %s\n", runtime_.strings.modelLoadFailed.c_str(),
                             err.ToString().c_str());
            }
        }
    };
    ui_.settingsPanel.onClearSettings = [this]() {
        // 保留当前模型与模型列表/名字，其余配置恢复默认。
        const AppConfig previous = runtime_.configStore.config();
        runtime_.configStore.config() = AppConfig();
        runtime_.configStore.config().modelPath = previous.modelPath;
        runtime_.configStore.config().modelList = previous.modelList;
        runtime_.configStore.config().modelNames = previous.modelNames;
        ui_.currentLanguage = runtime_.configStore.config().language;
        runtime_.strings = GetStrings(ui_.currentLanguage);
        ui_.settingsPanel.Refresh();
        SaveConfig();
        ApplyConfig();
        RebuildTrayMenu();
    };
    if (!ui_.settingsPanel.Initialize(settingsError)) {
        // 设置界面不可用不应阻止启动：记录错误并继续。
        PPET_LOG_ERR("%s: %s\n", runtime_.strings.settings.c_str(), settingsError.c_str());
    } else if (firstLaunch) {
        ui_.settingsPanel.Show();
    }

    // --- 模型调试/诊断面板（独立 Qt 6 窗口）---
    // 与设置面板共用同一个 QApplication 和主循环事件泵，不额外开线程。
    std::string debugError;
    ui_.debugPanel.strings = &runtime_.strings;
    if (!ui_.debugPanel.Initialize(debugError)) {
        // 诊断界面不可用也不应阻止启动。
        PPET_LOG_WARN("%s: %s\n", runtime_.strings.debugPanel.c_str(), debugError.c_str());
    }

    // --- 台词气泡窗口（独立 Qt 窗口，默认不置顶）---
    // 跟随桌宠窗口上方显示当前台词；托盘「台词气泡」可开关。
    std::string bubbleError;
    runtime_.bubble = std::make_unique<BubbleWidget>();
    if (!runtime_.bubble->Initialize(bubbleError)) {
        // 气泡不可用不应阻止启动（无气泡只是看不到台词文字）。
        PPET_LOG_WARN("%s: %s\n", runtime_.strings.bubble.c_str(), bubbleError.c_str());
        runtime_.bubble.reset();
    }

    // 语言系统：对话编排器 DialogueDirector 已在构造时绑定默认台词库（US-005）。
    // US-012/US-013：按当前语言加载外部台词包，缺失/损坏时回落到对应语言的内置库。
    ReloadDialoguePack("startup");

    // --- 模型 ---
    const auto& cfg = runtime_.configStore.config();
    if (!cfg.modelPath.empty()) {
        ModelLoadError modelError;
        // 启动时的自动加载不弹窗（避免每次开机弹）；失败信息仍写入 last.log，
        // 并可在「模型诊断」面板的「错误与警告」页查看。
        if (!LoadModel(cfg.modelPath, modelError, false)) {
            PPET_LOG_ERR("%s: %s\n", runtime_.strings.modelLoadFailed.c_str(),
                         modelError.ToString().c_str());
        }
    }

    // 没有任何模型可渲染时，透明主窗口在桌面上完全不可见。
    // 为避免「程序启动了却什么都没有」的困惑，这里保证设置窗口可见，
    // 让用户有入口去导入模型。设置面板初始化失败时 Show() 会自动 no-op，安全。
    if (runtime_.configStore.config().modelPath.empty()) {
        ui_.settingsPanel.Show();
    }

    // 交互式控制台：后台线程读 stdin，命令在主循环 ProcessInput() 里执行。
    SetupConsole();

    runtime_.running = true;
    return true;
}

void App::ImportModelPaths(const std::vector<std::string>& paths, bool batch) {
    auto& cfg = runtime_.configStore.config();
    // 单个导入且开启「导入时命名询问」、且处于交互模式时才逐个弹命名框。
    // 批量导入不逐个询问（会连续弹 N 个框），直接采用默认名（Save 时自动去重）。
    const bool interactiveNaming =
        !batch && cfg.askModelNameOnImport && runtime_.consoleScript.empty() &&
        !runtime_.consoleForce && QApplication::instance() != nullptr;

    std::size_t okCount = 0;
    std::vector<std::string> failures;
    for (const std::string& path : paths) {
        ModelLoadError err;
        // 单个导入由 LoadModel 统一弹失败/隐患框；批量导入不弹，改用末尾汇总。
        if (!LoadModel(path, err, /*notifyUser=*/ !batch)) {
            PPET_LOG_ERR("%s: %s\n", runtime_.strings.importFailed.c_str(),
                         err.ToString().c_str());
            failures.push_back(path);
            continue;
        }
        ++okCount;

        if (interactiveNaming) {
            const QString defaultName =
                QString::fromStdString(model_naming::FileStem(path));
            bool accepted = false;
            const QString chosen = QInputDialog::getText(
                nullptr, QString::fromUtf8("模型名称"),
                QString::fromUtf8("给新模型起个名字（留空则使用默认名）："),
                QLineEdit::Normal, defaultName, &accepted);
            if (accepted && !chosen.isEmpty()) {
                cfg.modelNames = model_naming::ResolveNames(
                    cfg.modelList, cfg.modelNames, runtime_.strings.modelNamePrefix);
                for (std::size_t i = 0; i < cfg.modelList.size(); ++i) {
                    if (cfg.modelList[i] != cfg.modelPath) continue;
                    std::vector<std::string> others;
                    for (std::size_t j = 0; j < cfg.modelNames.size(); ++j) {
                        if (j != i) others.push_back(cfg.modelNames[j]);
                    }
                    cfg.modelNames[i] =
                        model_naming::UniqueName(chosen.toStdString(), others);
                    break;
                }
            }
        }
    }

    SaveConfig();
    RebuildTrayMenu();

    if (!batch) return;

    // 批量导入：只在日志里逐条记录失败，再用一个汇总弹窗告知结果。
    const std::size_t failCount = failures.size();
    PPET_LOG_TAG("MODEL", "批量导入完成：成功 %zu / 失败 %zu", okCount, failCount);
    for (const std::string& f : failures) {
        PPET_LOG_TAG_WARN("MODEL", "批量导入失败：%s", f.c_str());
    }
    if (QApplication::instance() != nullptr) {
        QString body = QString::fromStdString(runtime_.strings.batchImportResult)
                           .arg(static_cast<int>(okCount))
                           .arg(static_cast<int>(failCount));
        auto* box = new QMessageBox(QMessageBox::Information,
                                    QString::fromStdString(runtime_.strings.batchImportModel),
                                    body, QMessageBox::Ok);
        box->setAttribute(Qt::WA_DeleteOnClose, true);
        box->show();
    }
}

void App::EmitPlugin(const plugin::PluginEvent& event) {
    runtime_.pluginManager.Emit(event);
}

void App::EmitPluginEvent(plugin::PluginEventKind kind, std::string source,
                          std::map<std::string, std::string> payload) {
    plugin::PluginEvent event;
    event.kind = kind;
    event.source = std::move(source);
    event.payload = std::move(payload);
    const auto now = std::chrono::steady_clock::now();
    event.timestamp =
        std::chrono::duration<double>(now - runtime_.appStartTime).count();
    runtime_.pluginManager.Emit(event);
}

// ---------------------------------------------------------------------------
// 配置应用与语言
// ---------------------------------------------------------------------------

WindowSize App::ComputeWindowSizeForScale(float scale) {
    // 1) 主显示器尺寸（「显示屏有多大」）。查询失败回退到虚拟桌面矩形。
    int screenW = 0, screenH = 0;
    if (!GlobalCursorTracker::QueryPrimaryDisplay(screenW, screenH) ||
        screenW <= 0 || screenH <= 0) {
        const IntRect desk = DesktopRect();
        screenW = desk.width;
        screenH = desk.height;
    }

    // 2) 内容宽高比：优先模型内容帧，否则沿用当前窗口宽高比。
    float aspect = 0.0f;
    if (runtime_.model) aspect = runtime_.model->PreferredFrameAspect();
    if (!(aspect > 0.05f && aspect < 20.0f)) {
        const Vec2 size = runtime_.window.Size();
        if (size.y > 0.0f) aspect = size.x / size.y;
    }

    // 3) 取景边距：有效内容占窗口的线性比例，按后端区分。
    const float contentMargin =
        (runtime_.model && runtime_.model->Type() == ModelType::Live2D)
            ? kRenderContentMarginLive2D
            : kRenderContentMarginMesh;

    // 4) 桌面可用范围（窗口尺寸上限），并保底最小尺寸。
    const IntRect desk = DesktopRect();
    const int maxW = std::max(160, desk.width - 24);
    const int maxH = std::max(200, desk.height - 24);
    return WindowSizeForArea(static_cast<float>(screenW), static_cast<float>(screenH),
                             aspect, scale, kRenderBaseFraction, contentMargin, 160, 200,
                             maxW, maxH);
}

void App::ApplyConfig() {
    auto& cfg = runtime_.configStore.config();
    runtime_.window.SetAlwaysOnTop(cfg.alwaysOnTop);
    runtime_.window.SetIgnoreMouseEvents(cfg.ignoreMouseEvents);

    if (cfg.fullscreenTracking && !runtime_.cursorTracker.IsRunning()) {
        std::string err;
        runtime_.cursorTracker.Start(err);
    } else if (!cfg.fullscreenTracking && runtime_.cursorTracker.IsRunning()) {
        runtime_.cursorTracker.Stop();
    }

    // 【Q5】配置变化后立即作废窗口内光标：关闭全屏追踪、或开启点击穿透时，
    // 窗口可能再也不会收到 onMouseLeave（GLFW 在穿透下会跳过 enter/leave 派发），
    // 残留的旧坐标会让模型一直看着某处，看起来像「开关没生效」。
    if (!cfg.fullscreenTracking || cfg.ignoreMouseEvents) {
        ui_.hasWindowCursor = false;
        ui_.windowCursor = Vec2(0.0f, 0.0f);
    }

    // 需求 7 修复：把「最大偏转角度」配置实时回写到模型。
    // 此前该值从未落地到模型，拖动滑块毫无反应、且模型永远停在默认 30°（偏大）。
    // 钳制统一走 TrackingPolicy::ClampTrackingAngle（[0,90]），模型内部是第二道防线。
    if (runtime_.model) runtime_.model->SetMaxTrackingAngle(ClampTrackingAngle(cfg.maxTrackingAngle));

    // 【渲染倍率 = 窗口面积】1.0x 的窗口面积 = 主显示器总像素 × 5%，
    // 倍率 scale 时面积等比缩放（线性尺寸乘 sqrt(scale)），宽高比取模型内容帧。
    // 每次按绝对公式重算窗口尺寸，不依赖上一次尺寸，因此无漂移问题。
    const float targetScale = cfg.renderScale;
    if (std::fabs(targetScale - render_.appliedRenderScale) > 0.001f) {
        const float previousScale = render_.appliedRenderScale;
        const Vec2 before = runtime_.window.Size();
        const WindowSize target = ComputeWindowSizeForScale(targetScale);
        if (target.width > 0 && target.height > 0 &&
            (target.width != static_cast<int>(before.x) ||
             target.height != static_cast<int>(before.y))) {
            runtime_.window.SetSize(target.width, target.height);
            ClampWindowToDesktop();
            const Vec2 after = runtime_.window.Size();
            // 把实际生效的窗口尺寸写回内存配置，下次启动沿用。
            cfg.windowWidth = static_cast<int>(after.x);
            cfg.windowHeight = static_cast<int>(after.y);
            PPET_LOG_TAG("WINDOW",
                         "渲染倍率 %.2fx -> %.2fx，窗口 %dx%d -> %dx%d（面积 %d px²）",
                         static_cast<double>(previousScale), static_cast<double>(targetScale),
                         static_cast<int>(before.x), static_cast<int>(before.y),
                         static_cast<int>(after.x), static_cast<int>(after.y),
                         target.width * target.height);
        }
        render_.appliedRenderScale = targetScale;
    }

    // 需求 6：广播「配置变更」事件（含本次变化的关键字段），插件可据此响应。
    EmitPluginEvent(plugin::PluginEventKind::ConfigChanged, std::string(),
                    {{"fullscreenTracking", cfg.fullscreenTracking ? "1" : "0"},
                     {"maxTrackingAngle", std::to_string(cfg.maxTrackingAngle)},
                     {"trackingRadius", std::to_string(cfg.trackingRadius)}});
}

void App::RefreshLanguageIfNeeded() {
    if (runtime_.configStore.config().language == ui_.currentLanguage) return;
    ui_.currentLanguage = runtime_.configStore.config().language;
    runtime_.strings = GetStrings(ui_.currentLanguage);
    // 语言变了，台词库也必须跟着换：否则英文界面下桌宠还在说中文（US-013）。
    // 外部台词包优先；包缺失/损坏时回落到「新语言」对应的内置库。
    ReloadDialoguePack("language");
    // 设置面板与诊断面板直接用最新 runtime_.strings 重绘文案。
    ui_.settingsPanel.Refresh();
    ui_.debugPanel.Refresh();
    RebuildTrayMenu();
}

std::string App::ReloadDialoguePack(const char* reason) {
    const Language language = runtime_.configStore.config().language;
    const std::string configDir = std::filesystem::path(runtime_.configPath).parent_path().string();

    agent::PhraseBook book;
    const agent::DialoguePackResult pack =
        agent::LoadDialoguePackForLanguage(configDir, language, &book);
    runtime_.dialogue.SetPhraseBook(std::move(book));

    const std::size_t total = runtime_.dialogue.PhraseBookRef().Count();
    if (pack.usedExternal) {
        PPET_LOG_TAG("DIALOGUE", "[%s] 已加载外部台词包：%s（%zu 条）", reason, pack.path.c_str(),
                     pack.loaded);
        if (pack.warnLimitOnce) {
            PPET_LOG_WARN("台词包超过 %zu 条上限，多余条目已丢弃\n", agent::kDialoguePackMaxPhrases);
        }
        if (pack.skippedState + pack.skippedInvalid + pack.truncatedText > 0) {
            PPET_LOG_TAG("DIALOGUE", "台词包有 %zu 条未知状态、%zu 条无效、%zu 条超长被处理",
                         pack.skippedState, pack.skippedInvalid, pack.truncatedText);
        }
        return runtime_.strings.dialogueSourceExternal + " " + pack.path + " " +
               std::to_string(pack.loaded) + runtime_.strings.dialogueCountSuffix;
    }

    // 降级：文件缺失是常态（用户没用台词包），只记一行日志，不算错误。
    PPET_LOG_TAG("DIALOGUE", "[%s] 未使用外部台词包（%s），回落到%s内置台词库（%zu 条）", reason,
                 pack.reason.c_str(),
                 language == Language::English ? runtime_.strings.dialogueLangEn.c_str()
                                               : runtime_.strings.dialogueLangZh.c_str(),
                 total);
    return runtime_.strings.dialogueSourceBuiltin + " " + std::to_string(total) +
           runtime_.strings.dialogueCountSuffix + "（" + pack.reason + "）";
}

// ---------------------------------------------------------------------------
// 语言功能（台词 / 气泡 / 口型）
// ---------------------------------------------------------------------------

void App::SayState(agent::AgentStateKind kind, int priority) {
    runtime_.dialogue.Say(kind, priority);
}

void App::TickDialogue(float dt) {
    if (!runtime_.model) return;

    // 对话编排器推进台词状态机（US-005）：产出说话边沿/文本/情绪/进度。
    const app::DialogueTickResult dlg = runtime_.dialogue.Tick(dt);

    // 口型：情绪跟随最近一次主动触发的台词（待机碎碎念为 Idle，嘴形偏中性）；
    // 说话强度跟随「是否正在说话」，让开口度随音节起伏而不是匀速张嘴。
    runtime_.lipSync.SetEmotion(dlg.emotion);
    runtime_.lipSync.SetIntensity(dlg.speaking ? 1.0f : 0.0f);
    runtime_.lipSync.Tick(dt);

    // 行为状态机：说话的上升 / 下降沿 → 进入 / 退出 Talking。
    if (dlg.speakingEdge.has_value()) {
        runtime_.model->SetSpeaking(*dlg.speakingEdge);
    }

    // 口型写入模型：
    //   - Live2D 走 SetLipSync（ParamMouthOpenY / ParamMouthForm）；
    //   - PMX / VRM 走元音 morph 叠加层（SetExpressionWeights 的 aa/ih/ou/ee/oh）。
    const float open = runtime_.lipSync.MouthOpen();
    const float form = runtime_.lipSync.MouthForm();
    const agent::LipSync::Vowels& vowels = runtime_.lipSync.GetVowels();
    runtime_.model->SetLipSync(open, form);
    runtime_.model->SetExpressionWeights({
        {"aa", vowels.aa},
        {"ih", vowels.ih},
        {"ou", vowels.ou},
        {"ee", vowels.ee},
        {"oh", vowels.oh},
    });

    // 气泡：把当前台词推给气泡窗口，并让它跟随桌宠窗口上方。
    const std::string text = dlg.text;
    runtime_.currentPhrase = text;
    if (runtime_.bubble) {
        runtime_.bubble->SetText(text);
        // 显隐由「有台词 + 托盘开关」共同决定：
        // 关掉气泡后桌宠照常动嘴、台词照常推进，只是不显示文字。
        runtime_.bubble->SetVisible(runtime_.dialogue.BubbleEnabled() && !text.empty());
        if (!text.empty()) {
            const Vec2 size = runtime_.window.Size();
            const Vec2 pos = runtime_.window.Position();
            // 【气泡随渲染窗口缩放】窗口变宽后，固定 280px 的气泡会显得又小又挤。
            // 最大宽度按窗口宽度按比例给（并留出 15% 余量），字号同步放大；
            // 位置用气泡实际宽高居中、贴在窗口顶边上方，并钳制在虚拟桌面内。
            const int bubbleMaxW =
                static_cast<int>(std::clamp(size.x * 1.15f, 160.0f, 720.0f));
            runtime_.bubble->SetMaxWidth(bubbleMaxW);
            const int bubbleW = runtime_.bubble->Width();
            const int bubbleH = runtime_.bubble->Height();
            const int bx = static_cast<int>(pos.x + size.x * 0.5f - bubbleW * 0.5f);
            const IntRect desk = DesktopRect();
            const int by = std::max(desk.y + 4, static_cast<int>(pos.y) - bubbleH - 8);
            runtime_.bubble->MoveTo(bx, by);
        }
    }
}


IntRect App::DesktopRect() const {
    const VirtualDesktop d = runtime_.cursorTracker.Desktop();
    return IntRect{d.x, d.y, d.width, d.height};
}

void App::ClampWindowToDesktop() {
    const Vec2 pos = runtime_.window.Position();
    const Vec2 size = runtime_.window.Size();
    const IntRect before{static_cast<int>(pos.x), static_cast<int>(pos.y),
                         static_cast<int>(size.x), static_cast<int>(size.y)};
    const IntRect after = window_placement::Clamp(before, DesktopRect());
    if (after.x == before.x && after.y == before.y) return;

    runtime_.window.SetPosition(after.x, after.y);
    PPET_LOG_TAG("WINDOW", "窗口位置已钳制回可见区域：%d,%d -> %d,%d",
                 before.x, before.y, after.x, after.y);
}

void App::ResetWindowPosition() {
    const Vec2 size = runtime_.window.Size();
    // 用户指定的 (0,0) 即主显示器左上角；在虚拟桌面坐标系里它恒为有效可见点。
    // WindowPlacement::Reset 仍过一次钳制，兼容「窗口比屏幕还大」等极端配置。
    const IntRect target =
        window_placement::Reset(IntRect{0, 0, static_cast<int>(size.x),
                                        static_cast<int>(size.y)}, DesktopRect());
    runtime_.window.SetPosition(target.x, target.y);
    SaveConfig();
    PPET_LOG_TAG("WINDOW", "窗口位置已重置到 (%d,%d)（主显示器左上角）",
                 target.x, target.y);
}


void App::Shutdown() {
    runtime_.console.Stop();
    runtime_.cursorTracker.Stop();
    ui_.debugPanel.Shutdown();
    ui_.settingsPanel.Shutdown();
    if (runtime_.bubble) {
        runtime_.bubble->Shutdown();
        runtime_.bubble.reset();
    }
    runtime_.tray.Destroy();
    runtime_.window.Destroy();
    runtime_.model.reset();
    runtime_.running = false;
}

}  // namespace ppet