// PPet - C++ 移植版
// 托盘菜单树构建器实现（US-003）。纯逻辑，逐项照搬原 App::RebuildTrayMenu，
// 保证菜单项文案/状态/id 与拆分前逐条一致。
#include <src/tools/app/TrayMenuBuilder.hpp>

namespace ppet::tray_menu_builder {

std::string ExpressionPresetLabel(const Strings& s, const std::string& id) {
    if (id == "neutral") return s.expressionNeutral;
    if (id == "happy") return s.expressionHappy;
    if (id == "relaxed") return s.expressionRelaxed;
    if (id == "angry") return s.expressionAngry;
    if (id == "sad") return s.expressionSad;
    if (id == "surprised") return s.expressionSurprised;
    return id;
}

std::vector<TrayMenuItem> Build(const Input& in) {
    using Item = TrayMenuItem;
    const AppConfig& cfg = in.config;
    const Strings& s = in.strings;

    std::vector<Item> items;
    // 字段顺序：type, label, id, checked, enabled, subItems, accelerator
    items.push_back({Item::Type::Checkbox, s.alwaysOnTop, kIdAlwaysOnTop,
                     cfg.alwaysOnTop, true, {}, "Ctrl+T"});
    items.push_back({Item::Type::Checkbox, s.tools, kIdShowTool, in.showTool, true, {},
                     "Ctrl+B"});
    items.push_back({Item::Type::Checkbox, s.ignoreMouseEvents, kIdIgnoreMouse,
                     cfg.ignoreMouseEvents, true, {}, "Ctrl+I"});
    items.push_back({Item::Type::Action, s.settings, kIdSettings, false, true, {}, "Ctrl+,"});
    items.push_back({Item::Type::Action, s.resetPosition, kIdResetPosition, false, true, {}, ""});
    items.push_back({Item::Type::Checkbox, s.moveWindow, kIdMoveWindow, in.moveMode, true, {}, ""});
    items.push_back({Item::Type::Separator, "", "", false, true, {}, ""});
    items.push_back({Item::Type::Action, s.prevModel, kIdPrevModel, false, true, {}, "Ctrl+P"});
    items.push_back({Item::Type::Action, s.nextModel, kIdNextModel, false, true, {}, "Ctrl+N"});
    items.push_back({Item::Type::Action, s.importModel, kIdImportModel, false, true, {}, "Ctrl+O"});
    items.push_back({Item::Type::Action, s.batchImportModel, kIdImportModelBatch, false, true, {}, ""});

    // 表情子菜单。
    {
        std::vector<Item> exprItems;
        if (in.hasModel) {
            if (in.expressionIds.empty()) {
                exprItems.push_back({Item::Type::Action, s.noExpressions, kIdExpressions,
                                     false, false, {}, ""});
            } else {
                for (const std::string& id : in.expressionIds) {
                    exprItems.push_back({Item::Type::Action, ExpressionPresetLabel(s, id),
                                         std::string(kExprPrefix) + id, false, true, {}, ""});
                }
            }
        } else {
            exprItems.push_back({Item::Type::Action, s.noExpressions, kIdExpressions,
                                 false, false, {}, ""});
        }
        items.push_back({Item::Type::Submenu, s.expressionMenu, kIdExpressions,
                         false, true, exprItems, ""});
    }
    items.push_back({Item::Type::Checkbox, s.randomExpression, kIdRandomExpr,
                     in.hasModel && in.randomIdleExpression, true, {}, ""});
    items.push_back({Item::Type::Action, s.randomExpressionNow, kIdRandomExprNow,
                     false, true, {}, ""});
    items.push_back({Item::Type::Action, s.sayPhrase, kIdSayPhrase, false, true, {}, ""});
    items.push_back({Item::Type::Checkbox, s.bubble, kIdBubble, in.bubbleEnabled, true, {}, ""});

    items.push_back({Item::Type::Separator, "", "", false, true, {}, ""});

    // 语言子菜单
    {
        std::vector<Item> langItems;
        langItems.push_back({Item::Type::Radio, "简体中文", kIdLangZh,
                             cfg.language == Language::Chinese, true, {}, ""});
        langItems.push_back({Item::Type::Radio, "English", kIdLangEn,
                             cfg.language == Language::English, true, {}, ""});
        items.push_back({Item::Type::Submenu, s.language, kIdLanguage, false, true, langItems, ""});
    }

    items.push_back({Item::Type::Separator, "", "", false, true, {}, ""});
    items.push_back({Item::Type::Action, s.reRender, kIdReload, false, true, {}, "Ctrl+R"});
    items.push_back({Item::Type::Action, s.debugPanel, kIdDebugPanel, false, true, {},
                     "Ctrl+Shift+D"});
    items.push_back({Item::Type::Separator, "", "", false, true, {}, ""});
    items.push_back({Item::Type::Action, s.openAtLogin, kIdOpenAtLogin, cfg.openAtLogin, true,
                     {}, ""});
    items.push_back({Item::Type::Separator, "", "", false, true, {}, ""});
    items.push_back({Item::Type::Action, s.feedback, kIdFeedback, false, true, {}, ""});
    items.push_back({Item::Type::Action, s.about, kIdAbout, false, true, {}, ""});
    items.push_back({Item::Type::Separator, "", "", false, true, {}, ""});
    items.push_back({Item::Type::Action, s.quit, kIdQuit, false, true, {}, ""});

    return items;
}

}  // namespace ppet::tray_menu_builder
