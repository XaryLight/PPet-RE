// PPet - C++ 移植版
// 托盘菜单：重建 / 回调处理 / 模型切换 / 配置保存（US-008 从 App.cpp 按职责切分）。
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
// 托盘菜单
// ---------------------------------------------------------------------------

void App::RebuildTrayMenu() {
    const auto& cfg = runtime_.configStore.config();
    runtime_.strings = GetStrings(cfg.language);

    tray_menu_builder::Input input;
    input.config = cfg;
    input.strings = runtime_.strings;
    input.showTool = ui_.showTool;
    input.moveMode = ui_.moveMode;
    input.bubbleEnabled = runtime_.dialogue.BubbleEnabled();
    input.hasModel = static_cast<bool>(runtime_.model);
    if (runtime_.model) {
        input.expressionIds = runtime_.model->ExpressionPresetIds();
        input.randomIdleExpression = runtime_.model->RandomIdleExpression();
    }
    runtime_.tray.UpdateMenu(tray_menu_builder::Build(input));
}

void App::OnTrayItem(const std::string& id, bool checked) {
    auto& cfg = runtime_.configStore.config();

    if (id == kIdAlwaysOnTop) {
        cfg.alwaysOnTop = checked;
        runtime_.window.SetAlwaysOnTop(checked);
    } else if (id == kIdShowTool) {
        ui_.showTool = checked;
        cfg.showTool = checked;
    } else if (id == kIdIgnoreMouse) {
        cfg.ignoreMouseEvents = checked;
        // 移动模式期间保持可交互，退出移动模式后再按配置恢复。
        runtime_.window.SetIgnoreMouseEvents(ui_.moveMode ? false : checked);
    } else if (id == kIdResetPosition) {
        ResetWindowPosition();
    } else if (id == kIdMoveWindow) {
        ui_.moveMode = checked;
        // 移动模式只是临时解除穿透：退出时按「当前配置」恢复，
        // 不用进入时的快照，避免覆盖用户在模式期间改过的设置。
        runtime_.window.SetIgnoreMouseEvents(ui_.moveMode ? false : cfg.ignoreMouseEvents);
        if (ui_.moveMode) {
            PPET_LOG_TAG("WINDOW",
                         "移动窗口模式已开启：按住窗口拖动即可移动；再次点击托盘菜单结束");
        } else {
            ClampWindowToDesktop();
            SaveConfig();
            PPET_LOG_TAG("WINDOW", "移动窗口模式已结束，已恢复点击穿透并保存位置");
        }
    } else if (id == kIdSettings) {
        // 设置界面为独立 Qt 窗口，直接弹出。
        ui_.settingsPanel.Toggle();
    } else if (id == kIdPrevModel) {
        SwitchModel(-1);
    } else if (id == kIdNextModel) {
        SwitchModel(1);
    } else if (id == kIdImportModel) {
        // 用 Qt 原生文件对话框选模型文件（.pmx / .vrm / .json / .zip）。
        // 压缩包会先解压到缓存目录，再自动定位其中的模型文件。
        ui_.settingsPanel.OpenImportDialog();
    } else if (id == kIdImportModelBatch) {
        // 批量导入（仅 Live2D）：选一个文件夹，扫描其中的 .model3.json。
        ui_.settingsPanel.OpenBatchImportDialog();
    } else if (id.rfind(kExprPrefix, 0) == 0) {
        // 表情预设：id 形如 "expr:<presetId>"。
        if (runtime_.model) {
            const std::string presetId = id.substr(std::strlen(kExprPrefix));
            if (runtime_.model->SetExpressionPreset(presetId)) {
                PPET_LOG_TAG("EXPRESSION", "切换表情预设：%s", presetId.c_str());
            } else {
                PPET_LOG_TAG("EXPRESSION", "表情预设不可用：%s", presetId.c_str());
            }
        }
    } else if (id == kIdRandomExpr) {
        // 待机随机表情开关。
        if (runtime_.model) {
            const bool enabled = !runtime_.model->RandomIdleExpression();
            runtime_.model->SetRandomIdleExpression(enabled);
            PPET_LOG_TAG("DIALOGUE", "待机随机表情：%s", enabled ? "开" : "关");
            RebuildTrayMenu();
        }
    } else if (id == kIdRandomExprNow) {
        if (runtime_.model && runtime_.model->TriggerRandomExpression()) {
            PPET_LOG_TAG("DIALOGUE", "手动随机一个表情");
        }
    } else if (id == kIdSayPhrase) {
        // 随机挑一种状态说一句（比固定档位更鲜活）。
        // 用固定种子：同一会话内顺序可复现，便于排查问题时对照日志。
        static const agent::AgentStateKind kKinds[] = {
            agent::AgentStateKind::Idle,     agent::AgentStateKind::Thinking,
            agent::AgentStateKind::Working,  agent::AgentStateKind::Waiting,
            agent::AgentStateKind::Success,  agent::AgentStateKind::Error,
            agent::AgentStateKind::Greeting,
        };
        static std::mt19937 rng(20240101u);
        std::uniform_int_distribution<std::size_t> dist(
            0, sizeof(kKinds) / sizeof(kKinds[0]) - 1);
        const agent::AgentStateKind kind = kKinds[dist(rng)];
        SayState(kind, 1);
        PPET_LOG_TAG("DIALOGUE", "手动说一句：%s", agent::AgentStateName(kind));
    } else if (id == kIdBubble) {
        runtime_.dialogue.SetBubbleEnabled(checked);
        PPET_LOG_TAG("DIALOGUE", "台词气泡：%s", checked ? "开启" : "关闭");
    } else if (id == kIdLangZh) {
        cfg.language = Language::Chinese;
        ui_.currentLanguage = Language::Chinese;
        runtime_.strings = GetStrings(ui_.currentLanguage);
        ui_.settingsPanel.Refresh();
        ui_.debugPanel.Refresh();
        RebuildTrayMenu();
    } else if (id == kIdLangEn) {
        cfg.language = Language::English;
        ui_.currentLanguage = Language::English;
        runtime_.strings = GetStrings(ui_.currentLanguage);
        ui_.settingsPanel.Refresh();
        ui_.debugPanel.Refresh();
        RebuildTrayMenu();
    } else if (id == kIdReload) {
        // 重新渲染：重新加载当前模型以重置骨骼与表情状态。
        if (!cfg.modelPath.empty()) {
            ModelLoadError err;
            if (!LoadModel(cfg.modelPath, err, true)) {
                PPET_LOG_ERR("%s\n", err.ToString().c_str());
            }
        }
    } else if (id == kIdDebugPanel) {
        // 合并后的唯一「模型诊断」入口：打开 Qt 诊断面板（模型部分/参数/性质/
        // 渲染状态/动作系统一目了然），同时把关键诊断摘要写入 last.log，
        // 保留原「调试 Ctrl+D」无界面场景下也能排查的能力。
        ui_.debugPanel.Toggle();
        PPET_LOG_TAG_DEBUG("DEBUG", "模型诊断面板：%s",
                           ui_.debugPanel.IsVisible() ? "已打开" : "已关闭");
        const auto desktop = runtime_.cursorTracker.Desktop();
        PPET_LOG_TAG("DEBUG",
                     "桌面 %dx%d+%d+%d | 全屏追踪 %s | 视口 %dx%d | 渲染缩放 %.2f | "
                     "帧数 %llu | FPS %.1f | 当前模型 %s",
                     desktop.width, desktop.height, desktop.x, desktop.y,
                     runtime_.cursorTracker.IsRunning() ? "运行中" : "关闭",
                     static_cast<int>(runtime_.window.Size().x), static_cast<int>(runtime_.window.Size().y),
                     static_cast<double>(runtime_.configStore.config().renderScale),
                     static_cast<unsigned long long>(render_.frameCount),
                     static_cast<double>(render_.frameMsSmoothed > 0.0f ? 1000.0f / render_.frameMsSmoothed
                                                                 : 0.0f),
                     runtime_.model ? runtime_.model->DisplayName().c_str() : runtime_.strings.noModel.c_str());
        if (runtime_.model) {
            const ModelDebugInfo info = runtime_.model->DebugInfo();
            PPET_LOG_TAG("DEBUG",
                         "模型诊断：%s | %s | 顶点 %zu / 三角形 %zu / 贴图 %zu(已加载 %zu) | "
                         "缺失资源 %zu | 动作 | %s | %s",
                         info.formatVersion.c_str(), info.renderStatus.c_str(),
                         info.vertexCount, info.triangleCount, info.textureReferenced,
                         info.textureLoaded, info.missingResources.size(),
                         info.motionStatus.empty() ? "-" : info.motionStatus.c_str(),
                         info.path.c_str());
        }
    } else if (id == kIdOpenAtLogin) {
        cfg.openAtLogin = checked;
        std::string err;
        if (!SetAutoStart(checked, err)) {
            PPET_LOG_ERR("%s\n", err.c_str());
            cfg.openAtLogin = !checked;  // 设置失败则回滚勾选状态
        }
    } else if (id == kIdFeedback) {
        std::string openError;
        if (!OpenExternalUrl("https://github.com/XaryLight/PPet-RE/issues", openError)) {
            PPET_LOG_ERR("%s\n", openError.c_str());
        }
    } else if (id == kIdAbout) {
        // 「关于」打开设置窗口（面板内含「关于」标签页）。
        ui_.settingsPanel.Show();
    } else if (id == kIdQuit) {
        runtime_.running = false;
        runtime_.window.RequestClose();
    }

    RebuildTrayMenu();
    SaveConfig();
}

void App::SwitchModel(int delta) {
    auto& cfg = runtime_.configStore.config();
    if (cfg.modelList.empty()) return;

    int idx = -1;
    for (std::size_t i = 0; i < cfg.modelList.size(); ++i) {
        if (cfg.modelList[i] == cfg.modelPath) {
            idx = static_cast<int>(i);
            break;
        }
    }
    if (idx < 0) idx = 0;
    else {
        idx += delta;
        if (idx < 0) idx = static_cast<int>(cfg.modelList.size()) - 1;
        if (idx >= static_cast<int>(cfg.modelList.size())) idx = 0;
    }

    const std::string path = cfg.modelList[static_cast<std::size_t>(idx)];
    ModelLoadError err;
    if (!LoadModel(path, err, true)) {
        PPET_LOG_ERR("%s\n", err.ToString().c_str());
        return;
    }
    SaveConfig();
}

// ---------------------------------------------------------------------------
// 配置保存与窗口位置
// ---------------------------------------------------------------------------

void App::SaveConfig() {
    auto& cfg = runtime_.configStore.config();
    const Vec2 pos = runtime_.window.Position();
    const Vec2 size = runtime_.window.Size();
    cfg.windowX = static_cast<int>(pos.x);
    cfg.windowY = static_cast<int>(pos.y);
    cfg.windowWidth = static_cast<int>(size.x);
    cfg.windowHeight = static_cast<int>(size.y);

    std::string err;
    if (!runtime_.configStore.Save(runtime_.configPath, err)) {
        PPET_LOG_ERR("%s\n", err.c_str());
        // 回退：目标位置不可写（如 %APPDATA% 指向只读的 A:\Roaming）时，
        // 改为保存到工作目录下的 ./ppet-config.json，保证设置不丢失。
        const bool alreadyLocal = runtime_.configPath == "ppet-config.json" ||
                                  runtime_.configPath == "./ppet-config.json";
        if (!alreadyLocal) {
            std::string fallbackErr;
            if (runtime_.configStore.Save("./ppet-config.json", fallbackErr)) {
                runtime_.configPath = "./ppet-config.json";
                PPET_LOG_TAG_WARN("CFG", "配置已改存到工作目录：./ppet-config.json");
            } else {
                PPET_LOG_ERR("%s\n", fallbackErr.c_str());
            }
        }
    }
}
}  // namespace ppet
