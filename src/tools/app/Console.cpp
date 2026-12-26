// PPet - C++ 移植版
// 交互式控制台实现。
#include <src/tools/app/Console.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <exception>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <src/tools/core/Log.hpp>

#if defined(_WIN32)
#include <io.h>
#include <windows.h>
#define PPET_ISATTY _isatty
#define PPET_FILENO _fileno
#else
#include <unistd.h>
#define PPET_ISATTY isatty
#define PPET_FILENO fileno
#endif

namespace ppet {
namespace {

// 缺陷 2.4.4：后台读线程的 prompt 与主线程 Print 都写 stdout，
// 无锁会交错成乱码。用进程级互斥串行化所有控制台输出。
std::mutex& OutputMutex() {
    static std::mutex m;
    return m;
}

/// 【2.4.1】从 stdin 读取一个原始字节，不经过任何 C++ iostream 全局对象。
int ReadStdinByte(char* out) {
#if defined(_WIN32)
    HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
    if (h == INVALID_HANDLE_VALUE || h == nullptr) return 0;
    DWORD got = 0;
    if (!ReadFile(h, out, 1, &got, nullptr)) return -1;
    return got == 0 ? 0 : 1;
#else
    const ssize_t n = ::read(STDIN_FILENO, out, 1);
    if (n > 0) return 1;
    if (n == 0) return 0;
    return (errno == EINTR) ? -1 : -2;
#endif
}

// ---------------------------------------------------------------------------
// Tab 补全
// ---------------------------------------------------------------------------

/// 所有顶层命令（小写，用于补全第一词）。
const char* const kVerbs[] = {
    "list",   "add",    "select",  "remove", "rename",
    "debug",  "re",     "action",  "expression",
    "speak",  "status", "help",    "quit",   "exit",
    "plugin",
};

/// 子命令 / 子参数（按动词）。
const char* const kDebugSections[] = {"status", "res", "params", "bones", "parts",
                                      "motion", "expression", "error", "all"};
const char* const kReSubs[] = {"model", "draw", "all"};
const char* const kActionSubs[] = {"list", "random", "touch", "do", "stop"};
const char* const kPluginSubs[] = {"list", "enable", "disable"};

/// 把 words[0..prefixLen-1] 与候选列表做前缀匹配，返回匹配项（最多 20 项）。
/// 如果只剩一项，直接把完成后的内容写回 *line。
std::vector<std::string> FindCompletions(const char* const* candidates, std::size_t count,
                                         const std::string& prefix) {
    std::vector<std::string> out;
    const std::string lower = [&] {
        std::string s = prefix;
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    }();
    for (std::size_t i = 0; i < count; ++i) {
        std::string c = candidates[i];
        std::string cl = c;
        for (char& ch : cl) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (cl.starts_with(lower)) out.push_back(std::move(c));
    }
    return out;
}

/// 对已输入的部分行做补全。返回：空串 = 无匹配；"BEEP" = 有匹配但多项（回调负责打印候选列表）；
/// 否则返回替换后的完整行。
std::string CompleteLine(const std::string& line) {
    // 只处理非空行
    const std::size_t first = line.find_first_not_of(" \t");
    if (first == std::string::npos) return {};

    // 按空白分词
    std::vector<std::string> words;
    {
        std::istringstream is(line);
        std::string w;
        while (is >> w) words.push_back(w);
    }
    if (words.empty()) return {};

    if (words.size() == 1) {
        // 补全动词
        auto matches = FindCompletions(kVerbs, sizeof(kVerbs) / sizeof(kVerbs[0]), words[0]);
        if (matches.empty()) return {};
        if (matches.size() == 1) {
            // 唯一匹配：替换
            std::string result = matches[0];
            // 保留尾部空格（如有）
            if (line.size() > first + words[0].size()) {
                result += line.substr(first + words[0].size());
            }
            return result;
        }
        // 多个匹配：打印候选列表
        return "BEEP";
    }

    // 第二个词补全
    const std::string& verb = words[0];
    std::string verbLower = verb;
    for (char& c : verbLower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const std::string& arg = words[1];

    const char* const* subs = nullptr;
    std::size_t subCount = 0;
    if (verbLower == "debug") { subs = kDebugSections; subCount = sizeof(kDebugSections) / sizeof(kDebugSections[0]); }
    else if (verbLower == "re") { subs = kReSubs; subCount = sizeof(kReSubs) / sizeof(kReSubs[0]); }
    else if (verbLower == "action") { subs = kActionSubs; subCount = sizeof(kActionSubs) / sizeof(kActionSubs[0]); }
    else if (verbLower == "plugin") { subs = kPluginSubs; subCount = sizeof(kPluginSubs) / sizeof(kPluginSubs[0]); }

    if (subs && subCount > 0) {
        auto matches = FindCompletions(subs, subCount, arg);
        if (matches.empty()) return {};
        if (matches.size() == 1) {
            std::string result = verb + " " + matches[0];
            if (line.size() > first + words[0].size() + 1 + words[1].size()) {
                result += line.substr(first + words[0].size() + 1 + words[1].size());
            }
            return result;
        }
        return "BEEP";
    }

    return {};
}

/// 返回当前输入的所有补全候选（用于 Tab 多项匹配时展示）。
std::vector<std::string> CompletionCandidates(const std::string& line) {
    std::vector<std::string> words;
    {
        std::istringstream is(line);
        std::string w;
        while (is >> w) words.push_back(w);
    }
    if (words.empty()) return {};
    if (words.size() == 1) {
        return FindCompletions(kVerbs, sizeof(kVerbs) / sizeof(kVerbs[0]), words[0]);
    }
    std::string verbLower = words[0];
    for (char& c : verbLower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const char* const* subs = nullptr;
    std::size_t subCount = 0;
    if (verbLower == "debug") { subs = kDebugSections; subCount = sizeof(kDebugSections) / sizeof(kDebugSections[0]); }
    else if (verbLower == "re") { subs = kReSubs; subCount = sizeof(kReSubs) / sizeof(kReSubs[0]); }
    else if (verbLower == "action") { subs = kActionSubs; subCount = sizeof(kActionSubs) / sizeof(kActionSubs[0]); }
    else if (verbLower == "plugin") { subs = kPluginSubs; subCount = sizeof(kPluginSubs) / sizeof(kPluginSubs[0]); }
    if (!subs) return {};
    return FindCompletions(subs, subCount, words[1]);
}

/// 当前是否正在交互式读取（供 Logger 查询，避免日志打断输入行）。
std::atomic<bool> g_console_active{false};
/// 当前 prompt + 已输入文本的快照（供 Logger 在输出日志后恢复输入行）。
std::string g_active_line;
std::mutex g_active_mutex;

void SetActiveLine(const std::string& prompt, const std::string& line) {
    std::lock_guard<std::mutex> lock(g_active_mutex);
    g_active_line = prompt + line;
}

std::string GetActiveLine() {
    std::lock_guard<std::mutex> lock(g_active_mutex);
    return g_active_line;
}

/// 重新绘制 prompt + 输入行（调用方不能持有 OutputMutex）。
/// 注意：OutputMutex 是普通 std::mutex —— 在已持锁时调用本函数会自死锁。
/// 所以所有会写输出的公共函数（Print / Logger 回调）必须只锁一次，
/// 在锁内完成「清行 → 写文本 → 重绘输入行」全部动作。
void RedrawLine() {
    const std::string line = GetActiveLine();
    std::lock_guard<std::mutex> lock(OutputMutex());
    std::fputs("\r\033[K", stdout);  // 回车 + 清行
    std::fputs(line.c_str(), stdout);
    std::fflush(stdout);
}

/// 输出一段文本块（可能已带换行）：交互输入中时先清掉当前输入行，
/// 输出文本，再把 prompt + 当前输入重绘到下一行 —— 保证输入内容不被打断。
void WriteBlock(const std::string& text) {
    std::lock_guard<std::mutex> lock(OutputMutex());
    const bool active = g_console_active.load();
    if (active) std::fputs("\r\033[K", stdout);
    std::fputs(text.c_str(), stdout);
    if (text.empty() || text.back() != '\n') std::fputc('\n', stdout);
    if (active) {
        const std::string line = GetActiveLine();
        std::fputs(line.c_str(), stdout);
    }
    std::fflush(stdout);
}

}  // namespace

// ---------------------------------------------------------------------------
// Console 公共 API
// ---------------------------------------------------------------------------

void Console::Print(const std::string& text) {
    WriteBlock(text);
}

Console::~Console() { Stop(); }

bool Console::Start(bool force) {
    if (state_ && state_->running.load()) return true;
    const bool interactive = PPET_ISATTY(PPET_FILENO(stdin)) != 0;
    if (!interactive && !force) return false;

    if (!state_) state_ = std::make_shared<State>();
    interactive_ = true;
    state_->running.store(true);
    state_->stop.store(false);

    std::shared_ptr<State> state = state_;
    const std::string prompt = interactive ? prompt_ : std::string();
    thread_ = std::thread([state, prompt, interactive]() {
        std::string line;
        line.reserve(256);

        // 非交互模式（--console 强制但 stdin 是管道）：保持原来的纯行读取，
        // 不做本地回显/ANSI 重绘，避免污染管道输出。
        if (!interactive) {
            for (;;) {
                if (state->stop.load()) break;
                char ch = 0;
                const int r = ReadStdinByte(&ch);
                if (r == 0) {
                    if (!line.empty()) {
                        std::lock_guard<std::mutex> lock(state->mutex);
                        if (state->pending.size() < State::kMaxPending) {
                            state->pending.push_back(line);
                        } else {
                            ++state->dropped;
                        }
                    }
                    break;
                }
                if (r == -1) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                    continue;
                }
                if (r < 0) break;
                if (ch == '\r') continue;
                if (ch == '\n') {
                    std::lock_guard<std::mutex> lock(state->mutex);
                    if (state->pending.size() < State::kMaxPending) {
                        state->pending.push_back(line);
                    } else {
                        ++state->dropped;
                    }
                    line.clear();
                } else {
                    line.push_back(ch);
                    if (line.size() > State::kMaxLineBytes) line.clear();
                }
            }
            state->running.store(false);
            return;
        }

        // 交互模式：本地回显 + Tab 补全 + 退格；每次写屏都从行首清行重画，
        // 因此日志 / 命令结果插入时输入的文字不会被打断（见 WriteBlock）。
        for (;;) {
            if (state->stop.load()) break;
            g_console_active.store(true);
            SetActiveLine(prompt, line);
            RedrawLine();  // 画出 prompt + 当前输入

            char ch = 0;
            const int r = ReadStdinByte(&ch);
            if (r == 0) {
                g_console_active.store(false);
                SetActiveLine("", "");
                if (!line.empty()) {
                    std::lock_guard<std::mutex> lock(state->mutex);
                    if (state->pending.size() < State::kMaxPending) {
                        state->pending.push_back(line);
                    } else {
                        ++state->dropped;
                    }
                }
                break;
            }
            if (r == -1) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }
            if (r < 0) { g_console_active.store(false); break; }

            if (ch == '\r') continue;

            if (ch == '\t') {
                const std::string completed = CompleteLine(line);
                if (completed == "BEEP") {
                    // 多项匹配：列出候选到当前行下方，再重绘输入行。
                    const std::vector<std::string> candidates = CompletionCandidates(line);
                    if (!candidates.empty()) {
                        std::string list;
                        for (std::size_t i = 0; i < candidates.size(); ++i) {
                            if (i) list += "  ";
                            list += candidates[i];
                        }
                        std::lock_guard<std::mutex> lock(OutputMutex());
                        std::fputs("\r\033[K", stdout);
                        std::fputs((prompt + line).c_str(), stdout);
                        std::fputc('\n', stdout);
                        std::fputs(list.c_str(), stdout);
                        std::fputc('\n', stdout);
                        std::fflush(stdout);
                    }
                } else if (!completed.empty()) {
                    line = completed;  // 唯一匹配：替换整行
                }
                continue;  // 回到循环顶部重绘
            }

            if (ch == '\n') {
                // 提交输入：保留回显并换行。
                {
                    std::lock_guard<std::mutex> lock(OutputMutex());
                    std::fputs("\r\033[K", stdout);
                    std::fputs((prompt + line).c_str(), stdout);
                    std::fputc('\n', stdout);
                    std::fflush(stdout);
                }
                g_console_active.store(false);
                SetActiveLine("", "");
                if (state->stop.load()) break;
                {
                    std::lock_guard<std::mutex> lock(state->mutex);
                    if (state->pending.size() < State::kMaxPending) {
                        state->pending.push_back(line);
                    } else {
                        ++state->dropped;
                    }
                }
                line.clear();
                continue;  // 回到循环顶部画新的 prompt
            }

            if (ch == '\b' || ch == 0x7f) {
                if (!line.empty()) line.pop_back();
                continue;
            }
            if (ch >= ' ') {
                line.push_back(ch);
                if (line.size() > State::kMaxLineBytes) line.clear();
            }
            // 其它控制字符忽略；循环顶部统一重绘
        }
        state->running.store(false);
    });

    // Logger 在往 stderr 写日志时改走这个回调：若控制台正等待输入，
    // 先清行 → 写日志 → 重绘输入行，避免日志打断正在输入的文字。
    // （注意：回调本身负责写输出，不能再次调用 Console::Print，否则递归。）
    ppet::Logger::SetStderrCallback([](const char* entry) {
        if (!g_console_active.load()) {
            std::fputs(entry, stderr);
            std::fflush(stderr);
            return;
        }
        WriteBlock(std::string(entry));
    });

    // 控制台就绪提示：WriteBlock 会把它写在输入行之上并重绘 prompt。
    Print("PPet 控制台已就绪，输入 help 查看指令（Tab 补全）。");
    return true;
}

void Console::Stop() {
    if (!state_) return;
    state_->stop.store(true);
    state_->running.store(false);
    if (thread_.joinable()) {
        thread_.detach();
    }
    state_.reset();
    g_console_active.store(false);
}

void Console::SubmitLine(const std::string& line) {
    if (!state_) state_ = std::make_shared<State>();
    std::lock_guard<std::mutex> lock(state_->mutex);
    if (state_->pending.size() < State::kMaxPending) {
        state_->pending.push_back(line);
    } else {
        ++state_->dropped;
    }
}

std::size_t Console::DroppedLines() const {
    if (!state_) return 0;
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->dropped;
}

void Console::SubmitScript(const std::string& script) {
    std::istringstream is(script);
    std::string line;
    while (std::getline(is, line, ';')) {
        const std::size_t first = line.find_first_not_of(" \t\r\n");
        if (first == std::string::npos) continue;
        const std::size_t last = line.find_last_not_of(" \t\r\n");
        SubmitLine(line.substr(first, last - first + 1));
    }
}

void Console::Poll() {
    if (!state_ || !handler_) return;

    std::deque<std::string> lines;
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        while (!state_->pending.empty() && lines.size() < 32) {
            lines.push_back(std::move(state_->pending.front()));
            state_->pending.pop_front();
        }
    }

    for (const std::string& line : lines) {
        // 交互模式下命令已在读线程本地回显过，不再重复打印 prompt+line；
        // prompt 也由读线程在循环顶部重绘（Print 会保留它）。
        if (echo_ && !interactive_) Print(prompt_ + line);
        const console::Command cmd = console::ParseCommand(line);
        if (cmd.empty) continue;
        if (!cmd.ok) {
            Print("fail: " + cmd.error);
            continue;
        }
        std::string result;
        try {
            result = handler_(cmd);
        } catch (const std::exception& e) {
            result = std::string("fail: 指令执行异常：") + e.what();
        }
        if (!result.empty()) Print(result);
    }
}

// ---------------------------------------------------------------------------
// Logger 协调接口
// ---------------------------------------------------------------------------

bool Console::IsActive() {
    return g_console_active.load();
}

void Console::RedrawAfterLog() {
    if (g_console_active.load()) RedrawLine();
}

}  // namespace ppet