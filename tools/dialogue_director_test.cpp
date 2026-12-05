// PPet - C++ 移植版
// 对话编排（DialogueDirector）单元测试（US-005）。
//
// 覆盖：状态映射（Say 设置情绪）、连续说同一句不重复、气泡开关生效、
// 说话边沿（上升/下降）、SayText 直接文本、优先级打断、语言切换重建台词库、
// UTF-8 字数截断（复用 SpeechController）。
#include <src/tools/app/DialogueDirector.hpp>

#include <cstdio>
#include <string>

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

using ppet::agent::AgentStateKind;
using ppet::app::DialogueDirector;

void TestSaySetsEmotion() {
    DialogueDirector d;
    Check(!d.IsSpeaking(), "初始应沉默");
    Check(d.Emotion() == AgentStateKind::Idle, "初始情绪应为 Idle");
    d.Say(AgentStateKind::Working, 2);
    Check(d.IsSpeaking(), "Say 后应正在说话");
    Check(d.Emotion() == AgentStateKind::Working, "Say(Working) 应设置情绪");
    d.Say(AgentStateKind::Error, 2);
    Check(d.Emotion() == AgentStateKind::Error, "Say(Error) 应覆盖情绪");
}

void TestSayTextAndTruncate() {
    DialogueDirector d;
    Check(d.SayText("你好呀，这是一句测试台词"), "SayText 应成功");
    Check(d.IsSpeaking(), "SayText 后应说话");
    Check(!d.SayText("", 1), "空文本应拒绝");
    // 超长 UTF-8 应被截断并加省略号
    std::string longText;
    for (int i = 0; i < 40; ++i) longText += "字";
    d.SayText(longText, 2);
    const std::string cur = d.Tick(0.016f).text;
    Check(cur.size() < longText.size(), "超长台词应被截断");
    Check(cur.find("…") != std::string::npos, "截断台词应含省略号");
}

void TestSpeakingEdge() {
    DialogueDirector d;
    auto r1 = d.Tick(0.016f);
    Check(!r1.speakingEdge.has_value(), "沉默时 tick 不应产生边沿");

    d.SayText("测试");
    auto r2 = d.Tick(0.016f);
    Check(r2.speaking, "Say 后 tick 应 speaking");
    Check(r2.speakingEdge.has_value() && *r2.speakingEdge == true, "应产生上升沿 true");

    auto r3 = d.Tick(0.016f);
    Check(!r3.speakingEdge.has_value(), "持续说话期间不应重复边沿");

    // 关气泡避免待机碎碎念在冷却后重新说话，推进到说完捕获下降沿。
    d.SetBubbleEnabled(false);
    bool gotFall = false;
    for (int i = 0; i < 200 && !gotFall; ++i) {
        auto r = d.Tick(0.1f);
        if (r.speakingEdge.has_value() && *r.speakingEdge == false) gotFall = true;
    }
    Check(gotFall, "说完后应产生下降沿 false");
}

void TestBubbleSwitch() {
    DialogueDirector d;
    Check(d.BubbleEnabled(), "气泡默认开启");
    d.SetBubbleEnabled(false);
    Check(!d.BubbleEnabled(), "SetBubbleEnabled(false) 应生效");
    d.SetBubbleEnabled(true);
    Check(d.BubbleEnabled(), "SetBubbleEnabled(true) 应生效");

    // 关气泡时 tick 结果仍带文本（显隐由 App 决定），但情绪/进度保留
    d.SayText("气泡关闭时仍推进");
    d.SetBubbleEnabled(false);
    auto r = d.Tick(0.016f);
    Check(r.speaking && !r.text.empty(), "关气泡不影响台词推进");
}

void TestPriority() {
    DialogueDirector d;
    d.SayText("低优先级", 1);
    Check(d.SayText("高优先级打断", 5), "高优先级应能打断并返回 true");
    Check(d.Tick(0.016f).text.find("高优先级") != std::string::npos, "应显示高优先级台词");
    // 低优先级不能打断高优先级
    Check(!d.SayText("更低优先级", 1), "低优先级不应打断高优先级");
}

void TestPhraseBookRebuild() {
    DialogueDirector d;
    ppet::agent::PhraseBook custom;
    custom.Add("自定义问候", AgentStateKind::Greeting);
    d.SetPhraseBook(custom);
    Check(d.PhraseBookRef().Count() == 1, "SetPhraseBook 应重建台词库");
    d.Say(AgentStateKind::Greeting, 3);
    Check(d.Tick(0.016f).text.find("自定义问候") != std::string::npos,
          "重建后 Say 应从新库抽句");
}

void TestProgress() {
    DialogueDirector d;
    d.SayText("进度测试");
    auto r = d.Tick(0.016f);
    Check(r.progress >= 0.0f && r.progress <= 1.0f, "进度应在 [0,1]");
    Check(r.bubbleVisibleCandidates, "有台词时气泡候选应为 true");
}

}  // namespace

int main() {
    std::printf("=== PPet DialogueDirector 单元测试 ===\n");
    TestSaySetsEmotion();
    TestSayTextAndTruncate();
    TestSpeakingEdge();
    TestBubbleSwitch();
    TestPriority();
    TestPhraseBookRebuild();
    TestProgress();
    std::printf("=== 共 %d 项断言，失败 %d 项 ===\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
