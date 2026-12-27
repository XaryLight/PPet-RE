// PPet - C++ 移植版
// 外部台词包解析实现（US-012）。
#include <src/tools/agent/DialoguePack.hpp>

#include <cctype>
#include <cstdio>
#include <filesystem>
#include <utility>

#include <nlohmann/json.hpp>

#include <src/tools/core/FileIO.hpp>
#include <src/tools/core/Utf8.hpp>

namespace ppet::agent {

std::string DialoguePackFileName(const std::string& language) {
    if (language.empty()) return "zh-CN.json";
    // 只允许安全的文件名片段：字母、数字、连字符、下划线、点。
    // 防止 language 里带路径分隔符导致读到配置目录之外。
    for (char c : language) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                        c == '-' || c == '_' || c == '.';
        if (!ok) return "zh-CN.json";
    }
    if (language.find("..") != std::string::npos) return "zh-CN.json";
    return language + ".json";
}

std::string DialoguePackFileNameForLanguage(Language language) {
    return language == Language::English ? "en-US.json" : "zh-CN.json";
}

Language LanguageFromPackName(const std::string& language) {
    // 只看前两个字符：en / EN / en-US / en_GB 都算英文，其余一律中文。
    if (language.size() >= 2) {
        const char a = static_cast<char>(std::tolower(static_cast<unsigned char>(language[0])));
        const char b = static_cast<char>(std::tolower(static_cast<unsigned char>(language[1])));
        if (a == 'e' && b == 'n') return Language::English;
    }
    return Language::Chinese;
}

PhraseBook DefaultPhraseBookForLanguage(Language language) {
    return language == Language::English ? DefaultPhraseBookEn() : DefaultPhraseBook();
}

bool AgentStateFromName(const std::string& name, AgentStateKind* out) {
    // 7 档状态白名单。未知 state 一律拒绝，绝不猜（猜错会让桌宠在错误时机说错话）。
    static const struct {
        const char* key;
        AgentStateKind kind;
    } kTable[] = {
        {"idle", AgentStateKind::Idle},          {"thinking", AgentStateKind::Thinking},
        {"working", AgentStateKind::Working},    {"waiting", AgentStateKind::Waiting},
        {"success", AgentStateKind::Success},    {"error", AgentStateKind::Error},
        {"greeting", AgentStateKind::Greeting},
    };
    if (out == nullptr) return false;
    for (const auto& entry : kTable) {
        if (name == entry.key) {
            *out = entry.kind;
            return true;
        }
    }
    return false;
}

DialoguePackResult ParseDialoguePack(const std::string& jsonText, PhraseBook* out) {
    DialoguePackResult result;
    if (out == nullptr) {
        result.reason = "内部错误：台词库指针为空";
        return result;
    }

    nlohmann::json root;
    try {
        root = nlohmann::json::parse(jsonText);
    } catch (const std::exception& e) {
        result.reason = std::string("JSON 语法错误：") + e.what();
        return result;
    }
    if (!root.is_object()) {
        result.reason = "根结构不是 JSON 对象";
        return result;
    }
    const auto it = root.find("phrases");
    if (it == root.end() || !it->is_array()) {
        result.reason = "缺少 phrases 数组";
        return result;
    }

    for (const auto& item : *it) {
        // 总条数上限：超出后丢弃，并只 WARN 一次。
        if (result.loaded >= kDialoguePackMaxPhrases) {
            ++result.truncatedTotal;
            result.warnLimitOnce = true;
            continue;
        }
        if (!item.is_object()) {
            ++result.skippedInvalid;
            continue;
        }
        const auto textIt = item.find("text");
        if (textIt == item.end() || !textIt->is_string()) {
            ++result.skippedInvalid;
            continue;
        }
        std::string text = SanitizeUtf8(textIt->get<std::string>());
        if (text.empty()) {
            ++result.skippedInvalid;
            continue;
        }
        if (CountUtf8CodePoints(text) > kDialoguePackMaxCodePoints) {
            text = TruncateUtf8(text, kDialoguePackMaxCodePoints);
            ++result.truncatedText;
        }

        const auto stateIt = item.find("state");
        AgentStateKind kind = AgentStateKind::Idle;
        if (stateIt == item.end() || !stateIt->is_string() ||
            !AgentStateFromName(stateIt->get<std::string>(), &kind)) {
            ++result.skippedState;
            continue;
        }

        out->Add(text, kind);
        ++result.loaded;
    }

    // 一条都没解析出来等同于「包不可用」，走降级路径，避免把台词库清空。
    if (result.loaded == 0) {
        result.reason = "台词包里没有可用条目";
        return result;
    }
    result.usedExternal = true;
    return result;
}

DialoguePackResult LoadDialoguePack(const std::string& path, PhraseBook* out, Language fallback) {
    DialoguePackResult result;
    result.path = path;
    if (out == nullptr) {
        result.reason = "内部错误：台词库指针为空";
        return result;
    }

    std::string text;
    std::string error;
    if (!ReadFileText(path, text, &error)) {
        // 文件缺失是最常见情况（用户没用台词包），不算错误，只降级。
        result.reason = "读取失败：" + error;
        *out = DefaultPhraseBookForLanguage(fallback);
        return result;
    }

    // 先解析到临时库，成功才覆盖：避免「解析到一半失败」把现有台词清空。
    PhraseBook staged;
    DialoguePackResult parsed = ParseDialoguePack(text, &staged);
    parsed.path = path;
    if (!parsed.usedExternal) {
        *out = DefaultPhraseBookForLanguage(fallback);
        return parsed;
    }
    *out = std::move(staged);
    return parsed;
}

DialoguePackResult LoadDialoguePackForLanguage(const std::string& configDir,
                                               const std::string& language, PhraseBook* out) {
    // 路径按语言代码原样拼（保留「用户自定义语言包名」的能力），
    // 降级时用哪种内置库则由 LanguageFromPackName 推断。
    std::string path;
    if (configDir.empty()) {
        path = "dialogues/" + DialoguePackFileName(language);
    } else {
        std::filesystem::path dir(configDir);
        dir /= "dialogues";
        dir /= DialoguePackFileName(language);
        path = dir.string();
    }
    return LoadDialoguePack(path, out, LanguageFromPackName(language));
}

DialoguePackResult LoadDialoguePackForLanguage(const std::string& configDir, Language language,
                                               PhraseBook* out) {
    std::string path;
    if (configDir.empty()) {
        path = "dialogues/" + DialoguePackFileNameForLanguage(language);
    } else {
        std::filesystem::path dir(configDir);
        dir /= "dialogues";
        dir /= DialoguePackFileNameForLanguage(language);
        path = dir.string();
    }
    return LoadDialoguePack(path, out, language);
}

}  // namespace ppet::agent
