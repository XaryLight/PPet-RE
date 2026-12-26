// PPet - C++ 移植版
// App 各编译单元共享的内部约定（US-008 从 App.cpp 匿名命名空间抽出）。
//
// App.cpp 已按职责拆为 App.cpp（生命周期与配置）、App.Model.cpp（模型加载）、
// App.Tray.cpp（托盘菜单）、App.Frame.cpp（渲染循环），这些 TU 共享的菜单 id
// 常量与模型 ID 生成函数集中在这里，避免每个 TU 各定义一份导致漂移。
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>

#include <src/tools/model/Model.hpp>

namespace ppet::app_internal {

/// 菜单项 id 约定（与原 Electron 版 tray.ts 保持一致）。
inline constexpr const char* kIdAlwaysOnTop = "alwaysOnTop";
inline constexpr const char* kIdShowTool = "showTool";
inline constexpr const char* kIdIgnoreMouse = "ignoreMouseEvents";
inline constexpr const char* kIdResetPosition = "resetPosition";
inline constexpr const char* kIdMoveWindow = "moveWindow";
inline constexpr const char* kIdSettings = "settings";
inline constexpr const char* kIdPrevModel = "prevModel";
inline constexpr const char* kIdNextModel = "nextModel";
inline constexpr const char* kIdImportModel = "importModel";
inline constexpr const char* kIdImportModelBatch = "importModelBatch";
inline constexpr const char* kIdLanguage = "language";
inline constexpr const char* kIdLangZh = "lang.zh";
inline constexpr const char* kIdLangEn = "lang.en";
inline constexpr const char* kIdReload = "reload";
// 「调试」(原 Ctrl+D，纯写日志) 与「模型分析」(原 Ctrl+Shift+D，Qt 面板) 已合并：
// 只保留 kIdDebugPanel 一个入口，打开诊断面板的同时把诊断摘要写入日志。
inline constexpr const char* kIdDebugPanel = "debugPanel";
inline constexpr const char* kIdOpenAtLogin = "openAtLogin";
inline constexpr const char* kIdFeedback = "feedback";
inline constexpr const char* kIdAbout = "about";
inline constexpr const char* kIdQuit = "quit";
// 表情与语言功能入口
inline constexpr const char* kIdExpressions = "expressions";     ///< 「表情」子菜单
inline constexpr const char* kIdSayPhrase = "sayPhrase";        ///< 「说一句」
inline constexpr const char* kIdBubble = "bubble";              ///< 台词气泡开关
inline constexpr const char* kIdRandomExpr = "randomExpr";      ///< 待机随机表情开关
inline constexpr const char* kIdRandomExprNow = "randomExprNow";  ///< 立即随机一个表情
/// expr:<presetId> 形式的菜单项：触发某个表情预设。
inline constexpr const char* kExprPrefix = "expr:";

/// 不打开诊断面板时，每隔多少帧做一次「帧缓冲是否有像素」的轻量自检。
/// 60 FPS 下约 2 秒一次；每次只读回一帧 RGBA，开销远小于一次贴图上传。
inline constexpr std::uint64_t kEvidenceProbeFrames = 120;

/// 由「路径 + 模型类型」生成稳定的短 ID（FNV-1a 64），
/// 供诊断面板与日志对照：同一个模型在任何机器上都是同一个 ID。
inline std::string MakeModelId(const std::string& path, ModelType type) {
    if (path.empty()) return {};
    std::uint64_t hash = 14695981039346656037ull;
    const std::string seed = path + "|" + std::to_string(static_cast<int>(type));
    for (unsigned char c : seed) {
        hash ^= c;
        hash *= 1099511628211ull;
    }
    char buf[32];
    std::snprintf(buf, sizeof(buf), "PPET-%016llX", static_cast<unsigned long long>(hash));
    return buf;
}

}  // namespace ppet::app_internal
