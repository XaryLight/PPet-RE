// PPet - C++ 移植版
// 对话编排（US-005）：持有 PhraseBook / SpeechController / 气泡开关 / 说话状态，
// 对外暴露 Say / SayText / Tick / SetBubbleEnabled。纯逻辑，不碰 Qt / 模型 / 气泡窗口。
#pragma once

#include <optional>
#include <string>
#include <utility>

#include <src/tools/agent/DialogueSystem.hpp>

namespace ppet::app {

/// Tick 输出：App 据此驱动口型、行为状态机与气泡 UI。
struct DialogueTickResult {
    bool speaking = false;                    ///< 当前是否正在说话
    std::optional<bool> speakingEdge;         ///< 说话状态边沿（有值=本帧发生切换）
    std::string text;                         ///< 当前台词（已截断）
    agent::AgentStateKind emotion;            ///< 最近一次主动台词情绪（口型用）
    float progress = 0.0f;                    ///< [0,1] 说话进度
    bool bubbleVisibleCandidates = false;     ///< 有台词文本（气泡显隐条件之一）
};

class DialogueDirector {
public:
    explicit DialogueDirector(std::uint32_t seed = 4242u)
        : phraseBook_(agent::DefaultPhraseBook()), speech_(seed, &phraseBook_) {}

    /// 按状态说一句（从台词库抽取）。
    bool Say(agent::AgentStateKind kind, int priority = 1);

    /// 直接说指定文本。
    bool SayText(const std::string& text, int priority = 1);

    /// 每帧推进台词状态机。idleTalk 由气泡开关控制。
    DialogueTickResult Tick(float dt);

    void SetBubbleEnabled(bool enabled) { bubbleEnabled_ = enabled; }
    bool BubbleEnabled() const { return bubbleEnabled_; }

    /// 语言切换后重建台词库：重置 PhraseBook，SpeechController 仍指向它。
    void SetPhraseBook(agent::PhraseBook book) { phraseBook_ = std::move(book); }
    const agent::PhraseBook& PhraseBookRef() const { return phraseBook_; }

    /// 最近一次主动台词情绪（口型用）。
    agent::AgentStateKind Emotion() const { return lastSpeechKind_; }

    /// 当前是否正在说话（供外部即时查询）。
    bool IsSpeaking() const { return speech_.IsSpeaking(); }

    /// 当前说话进度 [0,1]（诊断面板显示用）。
    float Progress() const { return speech_.Progress(); }

private:
    agent::PhraseBook phraseBook_;
    agent::SpeechController speech_;
    bool bubbleEnabled_ = true;
    agent::AgentStateKind lastSpeechKind_ = agent::AgentStateKind::Idle;
    bool speakingSent_ = false;
};

}  // namespace ppet::app
