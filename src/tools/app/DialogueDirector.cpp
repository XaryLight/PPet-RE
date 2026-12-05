// PPet - C++ 移植版
// 对话编排实现（US-005）。纯逻辑，逐项保持原 App 的台词状态语义。
#include <src/tools/app/DialogueDirector.hpp>

#include <utility>

namespace ppet::app {

bool DialogueDirector::Say(agent::AgentStateKind kind, int priority) {
    lastSpeechKind_ = kind;
    return speech_.SayState(kind, priority);
}

bool DialogueDirector::SayText(const std::string& text, int priority) {
    return speech_.Say(text, priority);
}

DialogueTickResult DialogueDirector::Tick(float dt) {
    // 气泡开关同时控制「是否允许待机碎碎念」与「气泡可见性」。
    speech_.Tick(dt, bubbleEnabled_);

    DialogueTickResult out;
    out.speaking = speech_.IsSpeaking();
    if (out.speaking != speakingSent_) {
        speakingSent_ = out.speaking;
        out.speakingEdge = out.speaking;
    }
    out.text = speech_.CurrentText();
    out.emotion = lastSpeechKind_;
    out.progress = speech_.Progress();
    out.bubbleVisibleCandidates = !out.text.empty();
    return out;
}

}  // namespace ppet::app
