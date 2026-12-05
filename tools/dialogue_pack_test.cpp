// PPet - C++ 移植版
// 外部台词包单元测试（US-012）。
#include <src/tools/agent/DialoguePack.hpp>

#include <src/tools/core/Utf8.hpp>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

using namespace ppet::agent;

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const char* what) {
    ++g_checks;
    if (ok) return;
    ++g_failures;
    std::printf("[FAIL] %s\n", what);
}

// --- 正常解析 -----------------------------------------------------------
void TestNormal() {
    PhraseBook book;
    const auto r = ParseDialoguePack(R"({
        "version": 1,
        "phrases": [
            {"text": "你好呀", "state": "greeting"},
            {"text": "在忙呢", "state": "working"},
            {"text": "发呆中", "state": "idle"}
        ]
    })", &book);
    Check(r.usedExternal, "正常包应标记 usedExternal");
    Check(r.reason.empty(), "成功时 reason 应为空");
    Check(r.loaded == 3, "应加载 3 条");
    Check(r.skippedState == 0 && r.skippedInvalid == 0, "不应有跳过");
    Check(r.truncatedText == 0 && r.truncatedTotal == 0, "不应有截断");
    Check(!r.warnLimitOnce, "不应触发上限 WARN");
    Check(r.Clean(), "Clean() 应为 true");
    Check(book.Count() == 3, "台词库应有 3 条");
    Check(book.CountOf(AgentStateKind::Greeting) == 1, "greeting 档应有 1 条");
    Check(book.CountOf(AgentStateKind::Working) == 1, "working 档应有 1 条");
    Check(book.CountOf(AgentStateKind::Idle) == 1, "idle 档应有 1 条");
}

// --- 未知 state / 非法条目 ----------------------------------------------
void TestSkips() {
    PhraseBook book;
    const auto r = ParseDialoguePack(R"({
        "phrases": [
            {"text": "保留", "state": "idle"},
            {"text": "未知档", "state": "dancing"},
            {"text": "缺 state"},
            {"state": "idle"},
            {"text": "", "state": "idle"},
            {"text": 123, "state": "idle"},
            "不是对象",
            {"text": "也保留", "state": "success"}
        ]
    })", &book);
    Check(r.usedExternal, "有可用条目时应成功");
    Check(r.loaded == 2, "应只加载 2 条");
    Check(r.skippedState == 2, "未知 state + 缺 state 应计 2 次");
    Check(r.skippedInvalid == 4, "缺 text / 空 text / 非字符串 text / 非对象 应计 4 次");
    Check(!r.Clean(), "有跳过时 Clean() 应为 false");
    Check(book.Count() == 2, "台词库应只有 2 条");
}

// --- 全部无效 → 降级 ----------------------------------------------------
void TestAllInvalid() {
    PhraseBook book;
    book.Add("原有台词", AgentStateKind::Idle);
    const auto r = ParseDialoguePack(R"({"phrases":[{"state":"idle"}]})", &book);
    Check(!r.usedExternal, "无可用条目应降级");
    Check(!r.reason.empty(), "降级应写明原因");
    Check(book.Count() == 1, "解析失败不应修改既有台词库");
}

// --- 坏 JSON / 根结构错误 ----------------------------------------------
void TestBadJson() {
    PhraseBook book;
    const auto r1 = ParseDialoguePack("{ 这不是 JSON", &book);
    Check(!r1.usedExternal, "坏 JSON 应降级");
    Check(r1.reason.find("JSON") != std::string::npos, "原因应提到 JSON");
    Check(book.Count() == 0, "坏 JSON 不应写入任何条目");

    const auto r2 = ParseDialoguePack("[1,2,3]", &book);
    Check(!r2.usedExternal, "根结构非对象应降级");

    const auto r3 = ParseDialoguePack(R"({"version":1})", &book);
    Check(!r3.usedExternal, "缺 phrases 应降级");

    const auto r4 = ParseDialoguePack(R"({"phrases":"不是数组"})", &book);
    Check(!r4.usedExternal, "phrases 非数组应降级");

    const auto r5 = ParseDialoguePack("", &book);
    Check(!r5.usedExternal, "空文本应降级");

    Check(!ParseDialoguePack(R"({"phrases":[{"text":"x","state":"idle"}]})", nullptr).usedExternal,
          "空指针应安全降级");
}

// --- 单条超长截断 -------------------------------------------------------
void TestTruncateText() {
    PhraseBook book;
    std::string longText;
    for (int i = 0; i < 100; ++i) longText += "字";  // 100 个汉字 = 300 字节
    const std::string json =
        R"({"phrases":[{"text":")" + longText + R"(","state":"idle"}]})";
    const auto r = ParseDialoguePack(json, &book);
    Check(r.usedExternal, "超长条目应截断而非丢弃");
    Check(r.truncatedText == 1, "应记录 1 次文本截断");
    Check(book.Count() == 1, "台词库应有 1 条");
    // 截断后按码点计不超过上限（从 All() 里读回验证）。
    Check(!book.All().empty(), "应能读回台词");
    // 60 个汉字 = 180 字节。
    Check(book.All()[0].text.size() == 60 * 3, "截断后应为 60 个汉字（180 字节）");
}

// --- 总条数上限 ---------------------------------------------------------
void TestTruncateTotal() {
    PhraseBook book;
    std::string json = R"({"phrases":[)";
    for (std::size_t i = 0; i < kDialoguePackMaxPhrases + 10; ++i) {
        if (i > 0) json += ",";
        json += R"({"text":"台词)" + std::to_string(i) + R"(","state":"idle"})";
    }
    json += "]}";
    const auto r = ParseDialoguePack(json, &book);
    Check(r.usedExternal, "超量包应截断而非整体失败");
    Check(r.loaded == kDialoguePackMaxPhrases, "应加载到上限条数");
    Check(r.truncatedTotal == 10, "应丢弃超出的 10 条");
    Check(r.warnLimitOnce, "超限应置 warnLimitOnce");
    Check(book.Count() == kDialoguePackMaxPhrases, "台词库条数应等于上限");
}

// --- 非法 UTF-8 ---------------------------------------------------------
void TestInvalidUtf8() {
    // 1) 含非法 UTF-8 的 JSON：nlohmann 在 parse 阶段就会拒绝，
    //    因此真实行为是「整体降级、绝不抛异常」，而不是「净化后加载」。
    PhraseBook book;
    std::string json = R"({"phrases":[{"text":"好)";
    json += "\xFF\xFE";
    json += R"(","state":"idle"}]})";
    const auto r = ParseDialoguePack(json, &book);
    Check(!r.usedExternal, "含非法 UTF-8 的 JSON 应降级而非崩溃");
    Check(!r.reason.empty(), "降级应写明原因");
    Check(book.Count() == 0, "降级时不应写入条目");

    // 2) 净化策略本身（与 Config 落盘共用 Utf8.hpp）：非法字节替换为 '?'。
    Check(ppet::SanitizeUtf8("好\xFF\xFE") == "好??", "非法字节应替换为 ?");
    Check(ppet::SanitizeUtf8("正常") == "正常", "合法 UTF-8 应原样保留");
    Check(ppet::SanitizeUtf8("") == "", "空串应原样返回");

    // 3) 码点计数与截断（台词长度上限按「字」而不是按字节）。
    Check(ppet::CountUtf8CodePoints("汉字") == 2, "两个汉字应计 2 个码点");
    Check(ppet::CountUtf8CodePoints("abc") == 3, "三个 ASCII 应计 3 个码点");
    Check(ppet::TruncateUtf8("汉字汉字", 2) == "汉字", "应按码点截断且不劈开汉字");
    Check(ppet::TruncateUtf8("汉字", 10) == "汉字", "未超限应原样返回");
}

// --- 文件名安全 ---------------------------------------------------------
void TestFileName() {
    Check(DialoguePackFileName("zh-CN") == "zh-CN.json", "zh-CN 应映射到 zh-CN.json");
    Check(DialoguePackFileName("en-US") == "en-US.json", "en-US 应映射到 en-US.json");
    Check(DialoguePackFileName("") == "zh-CN.json", "空语言应回退 zh-CN.json");
    Check(DialoguePackFileName("../../etc/passwd") == "zh-CN.json", "路径穿越应回退");
    Check(DialoguePackFileName("a/b") == "zh-CN.json", "含分隔符应回退");
    Check(DialoguePackFileName("a\\b") == "zh-CN.json", "含反斜杠应回退");
}

// --- 文件加载与降级 -----------------------------------------------------
void TestFileLoad() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "ppet_dialogue_pack_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "dialogues", ec);

    // 1) 文件缺失 → 降级到内置库。
    PhraseBook missing;
    const auto r1 = LoadDialoguePack((dir / "dialogues" / "none.json").string(), &missing);
    Check(!r1.usedExternal, "文件缺失应降级");
    Check(!r1.path.empty(), "应记录尝试的路径");
    Check(missing.Count() > 0, "降级后应回落内置台词库");
    Check(missing.Count() == DefaultPhraseBook().Count(), "降级库应与内置库条数一致");

    // 2) 正常文件。
    {
        std::ofstream ofs(dir / "dialogues" / "zh-CN.json", std::ios::binary);
        ofs << R"({"version":1,"phrases":[{"text":"外部台词","state":"greeting"}]})";
    }
    PhraseBook loaded;
    const auto r2 = LoadDialoguePackForLanguage(dir.string(), "zh-CN", &loaded);
    Check(r2.usedExternal, "存在的台词包应被加载");
    Check(r2.loaded == 1, "应加载 1 条");
    Check(loaded.Count() == 1, "台词库应被外部包覆盖");
    Check(loaded.CountOf(AgentStateKind::Greeting) == 1, "greeting 档应有 1 条");

    // 3) 坏 JSON 文件 → 降级。
    {
        std::ofstream ofs(dir / "dialogues" / "broken.json", std::ios::binary);
        ofs << "{ 坏掉的 JSON";
    }
    PhraseBook broken;
    const auto r3 = LoadDialoguePack((dir / "dialogues" / "broken.json").string(), &broken);
    Check(!r3.usedExternal, "坏 JSON 文件应降级");
    Check(broken.Count() == DefaultPhraseBook().Count(), "坏文件应回落到内置库");

    // 4) 中文路径。
    const fs::path cnDir = dir / "中文目录";
    fs::create_directories(cnDir, ec);
    {
        std::ofstream ofs(cnDir / "zh-CN.json", std::ios::binary);
        ofs << R"({"phrases":[{"text":"中文路径台词","state":"idle"}]})";
    }
    PhraseBook cn;
    const auto r4 = LoadDialoguePack((cnDir / "zh-CN.json").string(), &cn);
    Check(r4.usedExternal, "中文路径下的台词包应能加载");

    // 5) 空指针安全。
    Check(!LoadDialoguePack("x.json", nullptr).usedExternal, "空指针应安全降级");

    fs::remove_all(dir, ec);
}

}  // namespace

int main() {
    std::printf("=== DialoguePack 单元测试 ===\n");
    TestNormal();
    TestSkips();
    TestAllInvalid();
    TestBadJson();
    TestTruncateText();
    TestTruncateTotal();
    TestInvalidUtf8();
    TestFileName();
    TestFileLoad();

    if (g_failures == 0) {
        std::printf("=== 全部通过：%d 项断言 ===\n", g_checks);
        return 0;
    }
    std::printf("=== 失败 %d / %d 项断言 ===\n", g_failures, g_checks);
    return 1;
}
