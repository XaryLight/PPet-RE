// PPet - C++ 移植版
// 交互式控制台实现。
#include <src/tools/app/Console.hpp>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <exception>
#include <sstream>
#include <string>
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

/// 不带换行的原始输出（prompt 用），同样受 OutputMutex 保护。
void WriteRaw(const char* text) {
    std::lock_guard<std::mutex> lock(OutputMutex());
    std::fputs(text, stdout);
    std::fflush(stdout);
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

/// 清当前行并写文本（受 OutputMutex 保护）。
void ClearAndWrite(const char* text) {
    std::lock_guard<std::mutex> lock(OutputMutex());
    std::fputs("\r\033[K", stdout);  // 回车 + 清行
    std::fputs(text, stdout);
    std::fflush(stdout);
}

/// 重新绘制 prompt + 输入行。
void RedrawLine() {
    const std::string line = GetActiveLine();
    if (!line.empty()) ClearAndWrite(line.c_str());
}

}  // namespace

// ---------------------------------------------------------------------------
// Console 公共 API
// ---------------------------------------------------------------------------

void Console::Print(const std::string& text) {
    std::lock_guard<std::mutex> lock(OutputMutex());
    std::fputs(text.c_str(), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
    // 日志输出后，如果控制台正在等待输入，重新绘制输入行
    if (g_console_active.load()) RedrawLine();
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
    thread_ = std::thread([state, prompt]() {
        std::string line;
        line.reserve(256);
        std::string candidateList;  // Tab 补全的候选列表
        for (;;) {
            if (state->stop.load()) break;

            // 如果有待打印的候选列表，在当前行之后输出
            if (!candidateList.empty()) {
                std::lock_guard<std::mutex> lock(OutputMutex());
                std::fputs("\n", stdout);
                std::fputs(candidateList.c_str(), stdout);
                std::fputs("\n", stdout);
                candidateList.clear();
                RedrawLine();
            }

            g_console_active.store(true);
            SetActiveLine(prompt, line);

            char ch = 0;
            const int r = ReadStdinByte(&ch);
            if (r == 0) {
                g_console_active.store(false);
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
            if (r == -1) continue;
            if (r < 0) { g_console_active.store(false); break; }

            if (ch == '\r') continue;

            if (ch == '\t') {
                // Tab 补全
                const std::string completed = CompleteLine(line);
                if (completed.empty()) {
                    // 无匹配：响铃
                } else if (completed == "BEEP") {
                    // 多项匹配：需要显示候选列表（但不在读线程里直接 Print，而是推迟到下个迭代配合 RedrawLine）
                    // 这里简化：直接在当前行下方打印候选
                    std::vector<std::string> words;
                    {
                        std::istringstream is(line);
                        std::string w;
                        while (is >> w) words.push_back(w);
                    }
                    if (words.size() == 1) {
                        auto matches = FindCompletions(kVerbs, sizeof(kVerbs) / sizeof(kVerbs[0]), words[0]);
                        std::string list;
                        for (std::size_t i = 0; i < matches.size(); ++i) {
                            if (i) list += "  ";
                            list += matches[i];
                        }
                        candidateList = list;
                    }
                } else {
                    // 唯一匹配：替换当前行并回显
                    line = completed;
                    RedrawLine();
                }
                continue;
            }

            if (ch == '\n') {
                g_console_active.store(false);
                SetActiveLine("", "");
                // 清掉当前回显行
                { std::lock_guard<std::mutex> lock(OutputMutex()); std::fputs("\r\033[K\n", stdout); std::fflush(stdout); }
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
            } else if (ch == '\b' || ch == 0x7f) {
                // 退格
                if (!line.empty()) {
                    line.pop_back();
                    RedrawLine();
                }
            } else if (ch >= ' ' || ch == '\t') {
                // 可打印字符：追加并回显
                line.push_back(ch);
                if (line.size() > State::kMaxLineBytes) line.clear();
                RedrawLine();
            }
            // 其它控制字符忽略
        }
        state->running.store(false);
    });

    // 注册 Logger stderr 回调：写日志后重绘 prompt + 正在输入的文字，避免日志打断用户输入。
    ppet::Logger::SetStderrCallback([](const char* /*line*/) {
        if (g_console_active.load()) RedrawLine();
    });

    if (interactive) WriteRaw(prompt_.c_str());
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
        if (echo_) Print(prompt_ + line);
        const console::Command cmd = console::ParseCommand(line);
        if (cmd.empty) {
            if (interactive_) WriteRaw(prompt_.c_str());
            continue;
        }
        if (!cmd.ok) {
            Print("fail: " + cmd.error);
            if (interactive_) WriteRaw(prompt_.c_str());
            continue;
        }
        std::string result;
        try {
            result = handler_(cmd);
        } catch (const std::exception& e) {
            result = std::string("fail: 指令执行异常：") + e.what();
        }
        if (!result.empty()) Print(result);
        if (interactive_) WriteRaw(prompt_.c_str());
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