// PPet - C++ 移植版
// 应用主控制器：管理窗口、托盘、模型生命周期与主循环。
#pragma once

#include <cstdint>
#include <chrono>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <src/tools/app/Console.hpp>
#include <src/tools/core/Config.hpp>
#include <src/tools/core/I18n.hpp>
#include <src/tools/core/ModelPackage.hpp>
#include <src/tools/core/WindowFit.hpp>
#include <src/tools/model/Model.hpp>
#include <src/tools/model/ModelError.hpp>
#include <src/tools/model/WindowSittingController.hpp>
#include <src/tools/agent/DialogueSystem.hpp>
#include <src/tools/app/DialogueDirector.hpp>
#include <src/tools/render/FrameCapture.hpp>
#include <src/tools/platform/GlobalCursorTracker.hpp>
#include <src/tools/platform/Tray.hpp>
#include <src/tools/platform/Window.hpp>
#include <src/tools/plugin/PluginManager.hpp>
#include <src/ui/BubbleWidget.hpp>
#include <src/ui/DebugPanel.hpp>
#include <src/ui/SettingsPanel.hpp>

namespace ppet {

/// 应用主体。
class App {
public:
    App() = default;
    ~App();

    /// 初始化（窗口、托盘、追踪器、配置）。失败时 error 写入原因。
    bool Initialize(std::string& error);

    /// 主循环，直到窗口关闭。
    void Run();

    /// 清理资源。
    void Shutdown();

    /// 配置控制台：由 main 解析 --console / --command= 后调用，须在 Initialize 之前。
    void SetConsoleOptions(bool force, std::string script);

    /// 运行时兼容选项：由 main 解析 --safe-mode / --max-fps= 后调用，
    /// 须在 Initialize 之前，且只在出现对应参数时调用；覆盖配置文件但不写回。
    void SetSafeMode(bool on) {
        runtime_.safeModeOverride = on;
        runtime_.hasSafeModeOverride = true;
    }
    void SetMaxFps(int fps) {
        runtime_.maxFpsOverride = fps;
        runtime_.hasMaxFpsOverride = true;
    }

    /// 界面语言覆盖（报告 4.1.5）：由 main 解析 --lang= 后调用，须在 Initialize 之前。
    /// 优先级：--lang 覆盖 > 配置文件显式语言 > 系统语言自动检测（可选）。
    void SetLanguageOverride(Language lang) {
        runtime_.languageOverride = lang;
        runtime_.hasLanguageOverride = true;
    }
    /// 是否允许在配置未显式设置语言时按系统语言自动选择（默认开启）。
    void SetAutoDetectLanguage(bool on) { runtime_.autoDetectLanguage = on; }

    /// 分场景自适应帧率（报告 4.1.3）：默认开启，仅在窗口隐藏/最小化时降心跳帧率。
    void SetAdaptiveFps(bool on) { render_.adaptiveFpsEnabled = on; }

    /// 配置文件路径覆盖：由 main 解析 ppet.ini 或 --config=<path> 后调用，须在 Initialize 之前。
    void SetConfigPath(const std::string& path) { runtime_.configPath = path; }

private:
    /// 加载指定路径的模型（精简版，只取字符串错误，不弹窗）。
    bool LoadModel(const std::string& path, std::string& error);

    /// 加载指定路径的模型（完整版）。
    /// @param error      结构化失败信息（分类 / 明细 / 建议）。
    /// @param notifyUser 是否把失败或隐患用 Qt 弹窗告知用户。
    ///                   启动时的自动加载传 false，避免每次启动弹窗；
    ///                   用户主动导入/切换/重载传 true。
    bool LoadModel(const std::string& path, ModelLoadError& error, bool notifyUser);

    /// 把失败/警告写日志，并在需要时弹 Qt 提示框。
    void ReportModelProblem(const ModelLoadError& error, bool showDialog);

    /// 导入一批模型（单个导入也走这里，paths.size()==1）。
    /// @param batch true 时逐项失败不弹窗（改为批量汇总弹窗），且不做逐个命名询问；
    ///               false 时保持原有的「失败弹窗 + 可选命名询问」行为。
    void ImportModelPaths(const std::vector<std::string>& paths, bool batch);

    /// 模型包解压缓存目录（与配置文件同级的 models 子目录）。
    std::string ModelCacheDirectory() const;

    /// 按当前配置重建托盘菜单。
    void RebuildTrayMenu();

    /// 处理托盘菜单回调。
    void OnTrayItem(const std::string& id, bool checked);

    /// 切换到列表中的下一个/上一个模型。
    void SwitchModel(int delta);

    /// 同步窗口状态到配置并保存。
    void SaveConfig();

    /// 当前虚拟桌面矩形（来自 GlobalCursorTracker，可能为负坐标）。
    IntRect DesktopRect() const;

    /// 按新渲染倍率语义（面积）计算目标窗口尺寸。
    /// 1.0x 的窗口面积 = 主显示器总像素 × 5%；倍率 scale 时面积等比缩放，
    /// 宽高比取模型内容帧（无模型则取当前窗口宽高比），再收缩到桌面可用范围。
    WindowSize ComputeWindowSizeForScale(float scale);

    /// 把窗口钳制回虚拟桌面可见范围并落位。
    /// 用于：加载配置后、拖动结束、托盘重置后 —— 杜绝「窗口跑到桌面外够不着」。
    void ClampWindowToDesktop();

    /// 托盘「重置窗口位置」：移到 (0,0)（主显示器左上角）并保存配置。
    void ResetWindowPosition();

    /// 应用配置到窗口与追踪器。
    void ApplyConfig();

    /// 每帧推进语言系统（台词/气泡/口型），并把口型写入当前模型。
    void TickDialogue(float dt);

    /// 触发一句指定状态的台词（互动/托盘「说一句」共用），并记住情绪供口型偏置。
    void SayState(agent::AgentStateKind kind, int priority = 1);

    /// 配置语言变化时刷新界面文案与托盘菜单（由设置面板回调触发）。
    void RefreshLanguageIfNeeded();

    /// 重建台词库（US-012/US-013）：外部台词包优先，缺失/损坏时回落到
    /// 「当前语言」对应的内置库。启动时与语言切换时共用，避免两处逻辑漂移。
    /// @param reason 触发原因（"startup" / "language" / "console"），只用于日志。
    /// @return 一行可读的结果摘要（控制台 `dialogue reload` 直接打印）。
    std::string ReloadDialoguePack(const char* reason);

    /// 广播一个插件事件（需求 6：插件系统事件总线）。
    /// 应用各处的「模型加载 / 动作播放 / 配置变更 / 互动 / 帧心跳」都会经此发出，
    /// 所有已启用且关心该类型的插件都会收到。
    void EmitPlugin(const plugin::PluginEvent& event);

    /// 便捷封装：用 kind + source + payload 构造并广播一个事件（时间戳自动填充）。
    void EmitPluginEvent(plugin::PluginEventKind kind,
                        std::string source = std::string(),
                        std::map<std::string, std::string> payload = {});

    /// 构建本帧的渲染上下文。
    RenderContext BuildRenderContext(float deltaTime) const;

    /// 读回当前帧缓冲，更新「像素证据」成员。
    /// @param wantPreview 是否同时把当前帧写成 PNG 供诊断面板预览。
    /// 面板可见时每 200 ms 调一次；不可见时每 120 帧调一次做运行时自检，
    /// 这样即使不打开面板也能在日志里发现「draw calls 正常但画面全空」。
    void CollectFrameEvidence(bool wantPreview);

    /// 每帧处理输入事件（含控制台命令队列）。
    void ProcessInput();

    // US-007：主循环分步。严格保持原有调用顺序与契约（清屏/单泵点/软限帧）。
    /// 帧起始：统计（真实 dt 平滑/FPS/帧计数）+ 节流插件心跳。
    void StepFrameStart(float rawDt, std::chrono::steady_clock::time_point now);

    /// 场景推进：平台事件→输入→视口/清屏→台词→坐姿→插件覆盖→模型更新/渲染。
    void StepScene(float deltaTime, const RenderContext& ctx);

    /// 面板刷新：GL 错误采集 + 帧像素证据 + 诊断面板快照。
    void StepPanel(const RenderContext& ctx, float deltaTime);

    /// 软限帧：按场景自适应帧率睡眠到预算。
    void StepPacing(std::chrono::steady_clock::time_point frameStart);

    /// 初始化控制台的处理器与 stdin 读取线程（在 Initialize 末尾调用）。
    void SetupConsole();

    /// 执行一条控制台指令，返回打印给用户的格式化结果。
    /// 定义放在 AppConsole.cpp，避免 App.cpp 继续膨胀。
    std::string ExecuteConsoleCommand(const console::Command& cmd);

    // --- 成员（US-008 按职责归入三个内嵌结构体）---
    //
    // 拆分前这些状态平铺在 App 里（55 个成员），任何方法都能随手读写，职责边界模糊。
    // 现在按「运行时资源 / 渲染循环 / 界面交互状态」分组：读写某个状态前能立刻看出
    // 它属于哪条职责线，新增状态也不容易放错位置。

    /// 运行时资源与启动期选项：窗口/托盘/模型/配置/插件等长生命周期对象，
    /// 以及 main 通过 SetXxx 注入的启动覆盖项。
    struct RuntimeState {
        Window window;
        Tray tray;
        GlobalCursorTracker cursorTracker;
        ConfigStore configStore;
        ModelPtr model;
        Strings strings;

        /// 语言系统：对话编排（US-005 抽出台词库/气泡状态机/情绪/边沿检测）+ 口型同步。
        /// 台词相关成员仅剩编排器与气泡显示缓存两个（PMX/VRM/Live2D 共用）。
        app::DialogueDirector dialogue;
        agent::LipSync lipSync;
        std::string currentPhrase;
        /// 台词气泡窗口（默认跟随主窗口，不随 Qt GUI 置顶）。
        /// 缺陷 2.4.7：用 unique_ptr 管理，避免裸 new/delete 在 Shutdown 双调用时泄漏/悬垂。
        std::unique_ptr<BubbleWidget> bubble;

        std::string configPath;
        bool running = false;

        /// 交互式控制台：后台线程读 stdin，主循环 Poll() 执行命令。
        Console console;
        bool consoleForce = false;
        std::string consoleScript;

        /// 运行时兼容模式：跳过帧读回自检、把帧率上限压到 30，减少与
        /// 第三方 overlay 注入层的交互面（GamePP / RTSS / MSI Afterburner 等）。
        bool safeMode = false;
        int configuredMaxFps = 60;
        bool safeModeOverride = false;
        bool hasSafeModeOverride = false;
        int maxFpsOverride = 0;
        bool hasMaxFpsOverride = false;
        Language languageOverride = Language::Chinese;
        bool hasLanguageOverride = false;
        bool autoDetectLanguage = true;

        /// 最近一次导入的模型包信息（单文件导入时为空），供诊断面板显示「来源」。
        ModelPackage lastPackage;
        bool lastFromZip = false;

        /// 最近一次加载的失败/警告信息，供诊断面板「错误与警告（详细）」显示。
        ModelLoadError lastLoadError;

        /// 插件管理器（需求 6）：注册内置插件、广播应用事件。
        plugin::PluginManager pluginManager;

        /// 窗口坐姿控制器（缺陷 4）：光标靠近前台窗口上边缘防抖坐下，窗口丢失站起。
        model::WindowSittingController sittingController;

        /// 应用启动时刻（steady_clock），用于给插件事件打时间戳。
        std::chrono::steady_clock::time_point appStartTime;

        /// 上一次向插件广播「帧心跳」的时刻（需求 6：节流到约 1 秒一次）。
        std::chrono::steady_clock::time_point lastPluginTick;
    };
    RuntimeState runtime_;

    /// 渲染循环状态：帧统计、帧缓冲像素证据、渲染倍率与自适应帧率开关。
    struct RenderLoopState {
        float lastFrameTime = 0.0f;

        /// 帧统计（供诊断面板的 FPS / 帧时）。
        std::uint64_t frameCount = 0;
        float frameMsSmoothed = 0.0f;

        /// 帧缓冲像素证据：判断「是否真的出图」，不靠 draw calls / GL 错误猜。
        bool hasFrameEvidence = false;
        FramePixelStats lastFrameStats;
        std::uint64_t lastEvidenceFrame = 0;
        /// 上一次写日志时的健康状态，用于只在状态翻转时记一条，避免刷日志。
        bool lastEvidenceLoggedHealthy = true;
        std::string lastPreviewPath;
        std::string lastEvidenceError;

        /// 最近一次已应用到窗口的渲染倍率，用于检测配置里的倍率是否变化。
        /// 窗口尺寸按绝对面积公式（WindowSizeForArea）重算，不依赖上一次尺寸，
        /// 因此无漂移问题。启动时初始化为 config.renderScale。
        float appliedRenderScale = 1.0f;

        bool adaptiveFpsEnabled = true;
    };
    RenderLoopState render_;

    /// 界面与交互状态：面板、拖拽、窗口内光标与「移动窗口」模式。
    struct UiState {
        bool showTool = true;
        Language currentLanguage = Language::Chinese;
        SettingsPanel settingsPanel;
        /// 调试/诊断面板（托盘菜单「模型诊断」打开）。
        DebugPanel debugPanel;

        // 拖动状态：用「抓取点偏移」做绝对定位，避免增量算法的正反馈漂移。
        //
        // 记 W = 窗口左上角（虚拟桌面坐标），L = 光标在窗口内的坐标，则全局光标
        // G = W + L 恒成立（窗口移动会等量反向改变 L）。按下时记录抓取偏移 A = L0，
        // 之后每次 mouse move 直接令 W' = W + L - A = G - A，窗口跟着光标走且不漂移。
        bool dragging = false;
        double dragGrabX = 0.0;
        double dragGrabY = 0.0;

        /// 窗口内鼠标位置（窗口局部坐标）与有效性标记。
        /// 用于全屏追踪不可用时的视线追踪兜底。
        Vec2 windowCursor{0.0f, 0.0f};
        bool hasWindowCursor = false;

        // 「移动窗口」模式：临时关闭点击穿透，让平时鼠标穿透的窗口也能被拖动。
        // 退出时按「当前配置」恢复穿透，不保存进入时的快照，避免覆盖用户中途的改动。
        bool moveMode = false;

        // 窗口是否真的被移动过（用于区分「用户拖动」与「程序设置位置」）。
        bool windowMovedByUser = false;
    };
    UiState ui_;
};

}  // namespace ppet
