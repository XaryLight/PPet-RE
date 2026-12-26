// PPet - C++ 移植版
// 托盘菜单树构建器（TrayMenuBuilder）单元测试（US-003）。
//
// 覆盖：空/单/多表情列表、语言切换、表情项数量、开关态、行为等价快照
//（菜单项 id 序列 / 勾选状态 / accelerator 与拆分前逐项一致）。
#include <src/tools/app/TrayMenuBuilder.hpp>

#include <cstdio>
#include <string>
#include <vector>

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

namespace b = ppet::tray_menu_builder;
using ppet::TrayMenuItem;

/// 构造一份字段齐全的文案（字段值用 field 名本身，便于快照断言）。
ppet::Strings MakeStrings() {
    ppet::Strings s;
    s.alwaysOnTop = "置顶";
    s.tools = "小工具";
    s.ignoreMouseEvents = "忽略点击";
    s.settings = "配置";
    s.resetPosition = "复位";
    s.moveWindow = "移动窗口";
    s.prevModel = "上一个模型";
    s.nextModel = "下一个模型";
    s.importModel = "导入模型";
    s.batchImportModel = "批量导入（Live2D）";
    s.expressionMenu = "表情";
    s.noExpressions = "无表情";
    s.randomExpression = "随机表情";
    s.randomExpressionNow = "立刻换表情";
    s.sayPhrase = "说一句";
    s.bubble = "台词气泡";
    s.language = "语言";
    s.reRender = "重新渲染";
    s.debugPanel = "模型诊断";
    s.openAtLogin = "开机启动";
    s.feedback = "反馈";
    s.about = "关于";
    s.quit = "退出";
    s.expressionNeutral = "自然";
    s.expressionHappy = "开心";
    s.expressionRelaxed = "放松";
    s.expressionAngry = "生气";
    s.expressionSad = "悲伤";
    s.expressionSurprised = "惊讶";
    return s;
}

b::Input MakeInput() {
    b::Input in;
    in.strings = MakeStrings();
    in.config.language = ppet::Language::Chinese;
    return in;
}

const TrayMenuItem* FindById(const std::vector<TrayMenuItem>& items, const std::string& id) {
    for (const auto& it : items) if (it.id == id) return &it;
    return nullptr;
}

void TestSnapshotLayout() {
    auto in = MakeInput();
    auto items = b::Build(in);
    // 快照基准：拆分前 RebuildTrayMenu 逐项构建的顶层项共 27 条（含 6 条分隔符），
    // 新增「批量导入」后为 28 条。
    Check(items.size() == 28, "快照：顶层菜单应为 28 项");
    // id 序列（分隔符 id 为空）逐项锁定
    const std::vector<std::string> expected = {
        b::kIdAlwaysOnTop, b::kIdShowTool, b::kIdIgnoreMouse, b::kIdSettings,
        b::kIdResetPosition, b::kIdMoveWindow, "", b::kIdPrevModel, b::kIdNextModel,
        b::kIdImportModel, b::kIdImportModelBatch, b::kIdExpressions, b::kIdRandomExpr,
        b::kIdRandomExprNow, b::kIdSayPhrase, b::kIdBubble, "", b::kIdLanguage, "",
        b::kIdReload, b::kIdDebugPanel, "", b::kIdOpenAtLogin, "", b::kIdFeedback,
        b::kIdAbout, "", b::kIdQuit,
    };
    Check(expected.size() == items.size(), "快照：expected 数组应与实际项数一致");
    for (std::size_t i = 0; i < items.size(); ++i) {
        Check(items[i].id == expected[i], "快照：第 N 项 id 应匹配");
    }
    // accelerator 锁定
    Check(FindById(items, b::kIdAlwaysOnTop)->accelerator == "Ctrl+T", "置顶 accel=Ctrl+T");
    Check(FindById(items, b::kIdReload)->accelerator == "Ctrl+R", "重渲染 accel=Ctrl+R");
    Check(FindById(items, b::kIdDebugPanel)->accelerator == "Ctrl+Shift+D",
          "诊断 accel=Ctrl+Shift+D");
}

void TestToggleStates() {
    auto in = MakeInput();
    in.config.alwaysOnTop = true;
    in.config.ignoreMouseEvents = false;
    in.config.openAtLogin = true;
    in.showTool = true;
    in.moveMode = false;
    in.bubbleEnabled = false;
    auto items = b::Build(in);
    Check(FindById(items, b::kIdAlwaysOnTop)->checked, "置顶勾选态应反映配置");
    Check(!FindById(items, b::kIdIgnoreMouse)->checked, "忽略点击勾选态应反映配置");
    Check(FindById(items, b::kIdOpenAtLogin)->checked, "开机启动勾选态应反映配置");
    Check(FindById(items, b::kIdShowTool)->checked, "小工具勾选态应反映 UI 状态");
    Check(!FindById(items, b::kIdMoveWindow)->checked, "移动窗口勾选态应反映 UI 状态");
    Check(!FindById(items, b::kIdBubble)->checked, "气泡勾选态应反映 UI 状态");
    // 动作项恒为未勾选
    Check(!FindById(items, b::kIdQuit)->checked, "退出动作项不应勾选");
}

void TestExpressionSubmenu() {
    auto in = MakeInput();
    // 无模型 -> 禁用提示
    in.hasModel = false;
    auto items = b::Build(in);
    const TrayMenuItem* expr = FindById(items, b::kIdExpressions);
    Check(expr && expr->type == TrayMenuItem::Type::Submenu, "表情应为子菜单");
    Check(expr->subItems.size() == 1 && !expr->subItems[0].enabled,
          "无模型时表情子菜单应仅一条禁用项");

    // 有模型但无表情 -> 禁用提示
    in.hasModel = true;
    in.expressionIds.clear();
    items = b::Build(in);
    expr = FindById(items, b::kIdExpressions);
    Check(expr->subItems.size() == 1 && !expr->subItems[0].enabled,
          "空表情列表应仅一条禁用项");

    // 单表情
    in.expressionIds = {"neutral"};
    items = b::Build(in);
    expr = FindById(items, b::kIdExpressions);
    Check(expr->subItems.size() == 1, "单表情：子菜单应有 1 项");
    Check(expr->subItems[0].id == std::string(b::kExprPrefix) + "neutral",
          "单表情：id 应为 expr:neutral");
    Check(expr->subItems[0].label == "自然", "单表情：显示名应为本地化文案");

    // 多表情
    in.expressionIds = {"neutral", "happy", "angry", "custom"};
    items = b::Build(in);
    expr = FindById(items, b::kIdExpressions);
    Check(expr->subItems.size() == 4, "多表情：子菜单应有 4 项");
    Check(expr->subItems[3].id == std::string(b::kExprPrefix) + "custom",
          "多表情：自定义预设 id 应保留");
    Check(expr->subItems[3].label == "custom", "未知预设显示名应原样返回");
}

void TestLanguageSubmenu() {
    auto zh = MakeInput();
    zh.config.language = ppet::Language::Chinese;
    auto zhItems = b::Build(zh);
    const TrayMenuItem* lang = FindById(zhItems, b::kIdLanguage);
    Check(lang && lang->subItems.size() == 2, "语言子菜单应有 2 项");
    Check(FindById(lang->subItems, b::kIdLangZh)->checked, "中文：简体中文应选中");
    Check(!FindById(lang->subItems, b::kIdLangEn)->checked, "中文：English 应未选中");

    auto en = MakeInput();
    en.config.language = ppet::Language::English;
    en.strings = MakeStrings();  // 文案切换由上层 GetStrings 完成，builder 只消费
    auto enItems = b::Build(en);
    const TrayMenuItem* langEn = FindById(enItems, b::kIdLanguage);
    Check(!FindById(langEn->subItems, b::kIdLangZh)->checked, "英文：简体中文应未选中");
    Check(FindById(langEn->subItems, b::kIdLangEn)->checked, "英文：English 应选中");
}

void TestSeparatorCount() {
    auto in = MakeInput();
    auto items = b::Build(in);
    int seps = 0;
    for (const auto& it : items) {
        if (it.type == TrayMenuItem::Type::Separator) ++seps;
    }
    Check(seps == 6, "顶层分隔符应为 6 条");
}

}  // namespace

int main() {
    std::printf("=== PPet TrayMenuBuilder 单元测试 ===\n");
    TestSnapshotLayout();
    TestToggleStates();
    TestExpressionSubmenu();
    TestLanguageSubmenu();
    TestSeparatorCount();
    std::printf("=== 共 %d 项断言，失败 %d 项 ===\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
