// PPet - C++ 移植版
// 托盘菜单树构建器（US-003）：纯逻辑，输入配置/文案/UI 状态/表情预设，
// 输出 TrayMenuItem 列表。不依赖 Qt / GL / 平台 API，可脱离后端单测。
#pragma once

#include <string>
#include <vector>

#include <src/tools/core/Config.hpp>
#include <src/tools/core/I18n.hpp>
#include <src/tools/platform/Tray.hpp>

namespace ppet::tray_menu_builder {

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
inline constexpr const char* kIdDebugPanel = "debugPanel";
inline constexpr const char* kIdOpenAtLogin = "openAtLogin";
inline constexpr const char* kIdFeedback = "feedback";
inline constexpr const char* kIdAbout = "about";
inline constexpr const char* kIdQuit = "quit";
inline constexpr const char* kIdExpressions = "expressions";
inline constexpr const char* kIdSayPhrase = "sayPhrase";
inline constexpr const char* kIdBubble = "bubble";
inline constexpr const char* kIdRandomExpr = "randomExpr";
inline constexpr const char* kIdRandomExprNow = "randomExprNow";
inline constexpr const char* kExprPrefix = "expr:";

/// 构建输入：把 App 的运行时状态快照成纯数据。
struct Input {
    AppConfig config;                       ///< 配置快照（勾选状态来源）
    Strings strings;                        ///< 当前语言的文案
    bool showTool = false;                  ///< 「小工具」窗口开关状态
    bool moveMode = false;                  ///< 「移动窗口」模式状态
    bool bubbleEnabled = true;              ///< 台词气泡开关状态
    bool hasModel = false;                  ///< 是否已加载模型
    std::vector<std::string> expressionIds; ///< 当前模型的表情预设 id 列表
    bool randomIdleExpression = false;      ///< 待机随机表情开关状态
};

/// 表情预设 id -> 本地化显示名（未知 id 原样返回）。
std::string ExpressionPresetLabel(const Strings& s, const std::string& id);

/// 按输入构建托盘菜单树。返回值顺序与原 App::RebuildTrayMenu 逐项一致。
std::vector<TrayMenuItem> Build(const Input& input);

}  // namespace ppet::tray_menu_builder
