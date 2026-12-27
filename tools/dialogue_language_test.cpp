// PPet - C++ 移植版
// 台词库语言切换单元测试（US-013）。
//
// 覆盖：
//   · 内置英文库 DefaultPhraseBookEn 的结构（7 档各 >= 3 句、合计 >= 25 条、
//     每句不超过气泡字数上限、纯 ASCII）；
//   · 按语言降级（外部包缺失/损坏时回落到「对应语言」的内置库）；
//   · 状态名白名单 AgentStateFromName 的往返与拒绝；
//   · 语言切换后 DialogueDirector 说出的台词不再含中文（把「英文界面下不再说中文」
//     这条验收标准固化成断言）；
//   · 运行期追加台词 AddPhrase 的容错（空文本 / 超长截断 / 非法 UTF-8 净化）；
//   · 控制台 `dialogue add <state> <text>` 的分词契约（复用 ConsoleCommand）。
#include <src/tools/agent/DialoguePack.hpp>
#include <src/tools/app/ConsoleCommand.hpp>
#include <src/tools/app/DialogueDirector.hpp>

#include <src/tools/core/Utf8.hpp>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace ppet;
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

/// 是否含 CJK 统一表意文字（UTF-8 三字节：E4..E9 开头 + 两个续字节）。
/// 用来判断「这句台词是不是中文」。
bool ContainsCjk(const std::string& s) {
    for (std::size_t i = 0; i + 2 < s.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0xE4 || c > 0xE9) continue;
        const unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
        const unsigned char c2 = static_cast<unsigned char>(s[i + 2]);
        if ((c1 & 0xC0) == 0x80 && (c2 & 0xC0) == 0x80) return true;
    }
    return false;
}

/// 是否纯 ASCII（英文库必须如此：混入中文就说明串库了）。
bool IsAscii(const std::string& s) {
    for (char c : s) {
        if (static_cast<unsigned char>(c) >= 0x80) return false;
    }
    return true;
}

const AgentStateKind kAllStates[] = {
    AgentStateKind::Idle,     AgentStateKind::Thinking, AgentStateKind::Working,
    AgentStateKind::Waiting,  AgentStateKind::Success,  AgentStateKind::Error,
    AgentStateKind::Greeting,
};

/// 气泡字数上限（SpeechController::Options::maxChars 的默认值）。
constexpr std::size_t kBubbleMaxChars = 24;

// --- 内置英文库结构 -----------------------------------------------------
void TestEnglishBook() {
    const PhraseBook en = DefaultPhraseBookEn();
    Check(en.Count() >= 25, "英文库合计应不少于 25 条");
    for (AgentStateKind kind : kAllStates) {
        Check(en.CountOf(kind) >= 3, "英文库每档应不少于 3 句");
    }
    for (const Phrase& p : en.All()) {
        Check(!p.text.empty(), "英文台词不应为空");
        Check(IsAscii(p.text), "英文台词应纯 ASCII（不串中文库）");
        Check(!ContainsCjk(p.text), "英文台词不应含中文");
        // 超过气泡字数上限会被截断成「…」，读起来像坏掉。
        Check(CountUtf8CodePoints(p.text) <= kBubbleMaxChars, "英文台词不应超过气泡字数上限");
    }

    // 中文库同结构校验。
    const PhraseBook zh = DefaultPhraseBook();
    Check(zh.Count() >= 25, "中文库合计应不少于 25 条");
    for (AgentStateKind kind : kAllStates) {
        Check(zh.CountOf(kind) >= 3, "中文库每档应不少于 3 句");
    }
    bool anyCjk = false;
    for (const Phrase& p : zh.All()) {
        if (ContainsCjk(p.text)) anyCjk = true;
    }
    Check(anyCjk, "中文库应确实含中文台词");

    // 按语言取内置库。
    Check(DefaultPhraseBookForLanguage(Language::English).Count() == en.Count(),
          "English 应取到英文库");
    Check(DefaultPhraseBookForLanguage(Language::Chinese).Count() == zh.Count(),
          "Chinese 应取到中文库");
}

// --- 语言代码映射 -------------------------------------------------------
void TestLanguageMapping() {
    Check(LanguageFromPackName("en-US") == Language::English, "en-US 应判为英文");
    Check(LanguageFromPackName("en") == Language::English, "en 应判为英文");
    Check(LanguageFromPackName("EN-gb") == Language::English, "大小写不敏感");
    Check(LanguageFromPackName("zh-CN") == Language::Chinese, "zh-CN 应判为中文");
    Check(LanguageFromPackName("") == Language::Chinese, "空语言应回落到中文");
    Check(LanguageFromPackName("ja-JP") == Language::Chinese, "未知语言应回落到中文");
    Check(LanguageFromPackName("e") == Language::Chinese, "过短代码不应误判为英文");

    Check(DialoguePackFileNameForLanguage(Language::English) == "en-US.json", "英文包名");
    Check(DialoguePackFileNameForLanguage(Language::Chinese) == "zh-CN.json", "中文包名");
}

// --- 状态名白名单 -------------------------------------------------------
void TestStateNames() {
    for (AgentStateKind kind : kAllStates) {
        AgentStateKind parsed = AgentStateKind::Idle;
        const bool ok = AgentStateFromName(AgentStateName(kind), &parsed);
        Check(ok, "状态名应能解析");
        Check(parsed == kind, "状态名解析应往返一致");
    }
    AgentStateKind out = AgentStateKind::Greeting;
    Check(!AgentStateFromName("dancing", &out), "未知状态应被拒绝");
    Check(out == AgentStateKind::Greeting, "拒绝时不应修改 out");
    Check(!AgentStateFromName("idle", nullptr), "空指针应安全返回 false");
    Check(!AgentStateFromName("IDLE", &out), "状态名区分大小写（白名单是小写）");
}

// --- 按语言降级 ---------------------------------------------------------
void TestFallbackByLanguage() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "ppet_dialogue_lang_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "dialogues", ec);

    // 1) 文件缺失：英文回落英文库，中文回落中文库。
    PhraseBook en;
    const auto r1 = LoadDialoguePack((dir / "dialogues" / "none.json").string(), &en,
                                     Language::English);
    Check(!r1.usedExternal, "缺失文件应降级");
    Check(en.Count() == DefaultPhraseBookEn().Count(), "英文降级应回落英文库");
    Check(!ContainsCjk(en.Pick(AgentStateKind::Idle)), "英文降级后不应说中文");

    PhraseBook zh;
    const auto r2 = LoadDialoguePack((dir / "dialogues" / "none.json").string(), &zh,
                                     Language::Chinese);
    Check(!r2.usedExternal, "缺失文件应降级");
    Check(zh.Count() == DefaultPhraseBook().Count(), "中文降级应回落中文库");
    Check(ContainsCjk(zh.Pick(AgentStateKind::Idle)), "中文降级后应是中文台词");

    // 2) 坏 JSON：同样按语言回落。
    {
        std::ofstream ofs(dir / "dialogues" / "broken.json", std::ios::binary);
        ofs << "{ 坏掉的 JSON";
    }
    PhraseBook broken;
    const auto r3 = LoadDialoguePack((dir / "dialogues" / "broken.json").string(), &broken,
                                     Language::English);
    Check(!r3.usedExternal, "坏 JSON 应降级");
    Check(broken.Count() == DefaultPhraseBookEn().Count(), "坏 JSON 应回落到英文库");

    // 3) 枚举入口：英文包存在时应优先用外部包。
    {
        std::ofstream ofs(dir / "dialogues" / "en-US.json", std::ios::binary);
        ofs << R"({"version":1,"phrases":[{"text":"External hello","state":"greeting"}]})";
    }
    PhraseBook ext;
    const auto r4 = LoadDialoguePackForLanguage(dir.string(), Language::English, &ext);
    Check(r4.usedExternal, "存在的英文包应被加载");
    Check(ext.Count() == 1, "外部包应覆盖内置库");
    Check(ext.CountOf(AgentStateKind::Greeting) == 1, "greeting 档应有 1 条");

    // 4) 字符串入口：语言代码决定文件名与降级语言。
    PhraseBook byCode;
    const auto r5 = LoadDialoguePackForLanguage(dir.string(), "en-US", &byCode);
    Check(r5.usedExternal, "字符串入口也应命中 en-US.json");
    PhraseBook byUnknown;
    const auto r6 = LoadDialoguePackForLanguage(dir.string(), "ja-JP", &byUnknown);
    Check(!r6.usedExternal, "未知语言包缺失应降级");
    Check(byUnknown.Count() == DefaultPhraseBook().Count(), "未知语言应回落到中文库");

    fs::remove_all(dir, ec);
}

// --- 英文界面下不再说中文（DialogueDirector）-----------------------------
void TestEnglishDirector() {
    app::DialogueDirector d;
    // 模拟「设置面板把语言切成英文」：按语言重建台词库。
    d.SetPhraseBook(DefaultPhraseBookForLanguage(Language::English));
    d.SetBubbleEnabled(false);  // 关掉待机碎碎念，避免干扰断言

    // 库里不能残留任何中文（切语言前的台词必须被整体换掉）。
    for (const Phrase& p : d.PhraseBookRef().All()) {
        Check(!ContainsCjk(p.text), "英文台词库中不应残留中文台词");
    }

    // 真正「说出来」的文本也必须是英文：每档连说 8 次，覆盖随机抽取。
    for (AgentStateKind kind : kAllStates) {
        for (int i = 0; i < 8; ++i) {
            d.Say(kind, 2);
            const app::DialogueTickResult tick = d.Tick(0.0f);
            Check(!tick.text.empty(), "英文库各档都应说得出台词");
            Check(!ContainsCjk(tick.text), "英文界面下说出的台词不应含中文");
        }
    }

    // 反向：切回中文必须重新说中文（不能因为切过一次英文就再也回不来）。
    d.SetPhraseBook(DefaultPhraseBookForLanguage(Language::Chinese));
    d.Say(AgentStateKind::Greeting, 2);
    Check(ContainsCjk(d.Tick(0.0f).text), "切回中文后应重新说中文");
}

// --- 运行期追加台词 -----------------------------------------------------
void TestAddPhrase() {
    app::DialogueDirector d;
    const std::size_t before = d.PhraseBookRef().Count();

    Check(d.AddPhrase("runtime line", AgentStateKind::Working), "追加应成功");
    Check(d.PhraseBookRef().Count() == before + 1, "条数应 +1");
    Check(d.PhraseBookRef().CountOf(AgentStateKind::Working) >= 1, "应落在指定状态档");

    Check(!d.AddPhrase("", AgentStateKind::Idle), "空文本应被拒绝");
    Check(d.PhraseBookRef().Count() == before + 1, "被拒绝的追加不应增加条数");

    // 超长：按码点截断到台词包上限，不劈开多字节字符。
    std::string longText;
    for (std::size_t i = 0; i < kDialoguePackMaxCodePoints + 20; ++i) longText += "字";
    Check(d.AddPhrase(longText, AgentStateKind::Idle), "超长文本应截断后写入");
    const std::vector<Phrase>& all = d.PhraseBookRef().All();
    Check(CountUtf8CodePoints(all.back().text) == kDialoguePackMaxCodePoints,
          "应截断到码点上限");
    Check(SanitizeUtf8(all.back().text) == all.back().text, "截断结果应是合法 UTF-8");

    // 非法 UTF-8：净化后写入，不抛异常、不写坏库。
    // 注意写成两段字面量拼接："\xFEbytes" 会被当成一个十六进制转义（越界告警）。
    Check(d.AddPhrase(std::string("bad\xFF\xFE" "bytes"), AgentStateKind::Idle),
          "非法 UTF-8 应净化后写入");
    Check(SanitizeUtf8(all.back().text) == all.back().text, "写入的应是净化后的文本");
    Check(!ContainsCjk(all.back().text), "净化不应引入乱码中文");
}

// --- 控制台分词契约（dialogue add）--------------------------------------
void TestConsoleTokenize() {
    const console::Command cmd = console::ParseCommand("dialogue add greeting hello there");
    Check(cmd.ok, "指令应解析成功");
    Check(cmd.verb == "dialogue", "verb 应为 dialogue");
    Check(cmd.args.size() == 4, "应分出 4 个参数");
    Check(cmd.args[0] == "add" && cmd.args[1] == "greeting", "子命令与状态应正确");
    Check(cmd.args[2] == "hello" && cmd.args[3] == "there", "文本应按空白分词");
    Check(cmd.tail == "add greeting hello there", "tail 应保留原始剩余串");

    // 带引号的台词：空格保留在同一个参数里。
    const console::Command quoted = console::ParseCommand("dialogue add idle \"nice to meet you\"");
    Check(quoted.ok, "带引号指令应解析成功");
    Check(quoted.args.size() == 3, "带引号应分出 3 个参数");
    Check(quoted.args[2] == "nice to meet you", "引号内空格应保留");

    // 缺参数：调用方据此回用法提示。
    const console::Command shortCmd = console::ParseCommand("dialogue add");
    Check(shortCmd.args.size() == 1, "缺参数时 args 只有子命令");

    // 未知子命令/未知状态由 AppConsole 处理，这里只固化分词。
    const console::Command reload = console::ParseCommand("dialogue reload");
    Check(reload.args.size() == 1 && reload.args[0] == "reload", "reload 子命令");
}

}  // namespace

int main() {
    std::printf("=== 台词库语言切换（US-013）单元测试 ===\n");
    TestEnglishBook();
    TestLanguageMapping();
    TestStateNames();
    TestFallbackByLanguage();
    TestEnglishDirector();
    TestAddPhrase();
    TestConsoleTokenize();
    std::printf("%d 项断言，%d 项失败\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
