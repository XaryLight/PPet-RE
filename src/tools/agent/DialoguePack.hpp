// PPet - C++ 移植版
// 外部台词包（US-012）：用 <configDir>/dialogues/<lang>.json 替换内置台词。
//
// 【为什么需要】
//   内置台词库是硬编码的 25 条中文（DefaultPhraseBook），用户想改台词只能改代码。
//   台词包把「说什么」外置成可编辑的 JSON，让用户不改代码也能定制。
//
// 【schema】
//   {
//     "version": 1,
//     "phrases": [
//       { "text": "你好呀", "state": "greeting" },
//       { "text": "在忙",   "state": "working" }
//     ]
//   }
//
// 【容错原则（与 2.1.x 系列缺陷同一思路：永不因用户数据崩溃）】
//   · state 不在 7 档白名单内 → 跳过该条并计数，不整体失败；
//   · text 为空 / 非字符串 → 跳过并计数；
//   · 单条超过 60 字（按 UTF-8 码点）→ 截断并计数；
//   · 总条数超过 2000 → 截断，且只 WARN 一次（避免刷日志）；
//   · 非法 UTF-8 → 复用 Config 的净化策略（Utf8.hpp），不抛异常；
//   · 文件缺失 / JSON 语法错误 / 根结构不对 → 整体降级到内置库，绝不半加载。
#pragma once

#include <cstddef>
#include <string>

#include <src/tools/agent/DialogueSystem.hpp>
#include <src/tools/core/Config.hpp>

namespace ppet::agent {

/// 台词包的加载结果（供日志 / --doctor 报告）。
struct DialoguePackResult {
    /// 是否成功加载了外部包（false 表示降级到内置库）。
    bool usedExternal = false;
    /// 实际尝试读取的路径（供诊断显示）。
    std::string path;
    /// 降级原因（usedExternal=false 时可读；成功时为空）。
    std::string reason;

    std::size_t loaded = 0;         ///< 成功写入台词库的条数
    std::size_t skippedState = 0;   ///< state 不在白名单而跳过
    std::size_t skippedInvalid = 0; ///< text 缺失/非字符串/为空而跳过
    std::size_t truncatedText = 0;  ///< 单条超长被截断
    std::size_t truncatedTotal = 0; ///< 超出总条数上限被丢弃

    /// 是否需要打印一次「超出上限」的 WARN（调用方打印后应置 false，避免刷屏）。
    bool warnLimitOnce = false;

    /// 是否完全没有任何问题（成功且零跳过）。
    bool Clean() const {
        return usedExternal && skippedState == 0 && skippedInvalid == 0 &&
               truncatedText == 0 && truncatedTotal == 0;
    }
};

/// 单条台词的码点上限。
constexpr std::size_t kDialoguePackMaxCodePoints = 60;
/// 台词包的总条数上限。
constexpr std::size_t kDialoguePackMaxPhrases = 2000;

/// 语言代码 -> 台词包文件名（不含目录），如 "zh-CN" -> "zh-CN.json"。
/// language 为空或未知时回退到 "zh-CN.json"。
std::string DialoguePackFileName(const std::string& language);

/// 按应用语言枚举选择台词包文件名（Chinese -> zh-CN.json，English -> en-US.json）。
std::string DialoguePackFileNameForLanguage(Language language);

/// 台词包语言代码 -> 应用语言枚举（US-013）。
/// 以 "en" 开头（忽略大小写）视为英文，其余（含空串）一律视为中文，
/// 保证「包名不认识」时回落到与默认界面一致的中文库，而不是随机一种语言。
Language LanguageFromPackName(const std::string& language);

/// 按语言取内置台词库（Chinese -> DefaultPhraseBook，English -> DefaultPhraseBookEn）。
PhraseBook DefaultPhraseBookForLanguage(Language language);

/// 状态名（"idle"/"thinking"/... 共 7 档）-> 枚举。
/// 不在白名单内返回 false 且不修改 out（调用方据此跳过并计数）。
bool AgentStateFromName(const std::string& name, AgentStateKind* out);

/// 解析台词包 JSON 文本，写入 out（追加，不清空既有内容）。
///
/// 纯逻辑：不碰文件 IO / Qt / GL，可脱离后端单测。
/// JSON 语法错误或根结构不对时返回 usedExternal=false 且不修改 out。
DialoguePackResult ParseDialoguePack(const std::string& jsonText, PhraseBook* out);

/// 从文件加载台词包；失败时降级到 fallback 对应语言的内置库并覆盖 out。
///
/// 文件缺失 / 读取失败 / JSON 错误都走降级路径，reason 里写明原因，
/// 调用方据此打一行日志（或写进 --doctor 报告）。
/// @param fallback 降级时使用的内置库语言（默认中文，保持 US-012 行为）。
DialoguePackResult LoadDialoguePack(const std::string& path, PhraseBook* out,
                                    Language fallback = Language::Chinese);

/// 便捷入口：按语言代码从 <configDir>/dialogues/ 加载。
/// 外部包不存在时降级到对应语言的内置库（语言由 LanguageFromPackName 推断）。
DialoguePackResult LoadDialoguePackForLanguage(const std::string& configDir,
                                               const std::string& language, PhraseBook* out);

/// 便捷入口：按应用语言枚举从 <configDir>/dialogues/ 加载（US-013）。
DialoguePackResult LoadDialoguePackForLanguage(const std::string& configDir, Language language,
                                               PhraseBook* out);

}  // namespace ppet::agent
