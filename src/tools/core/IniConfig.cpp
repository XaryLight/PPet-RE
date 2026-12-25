// PPet - C++ 移植版
// 极简 INI 解析器实现。
#include <src/tools/core/IniConfig.hpp>

#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>

#include <src/tools/core/FileIO.hpp>

namespace ppet {
namespace {

/// 去首尾空白；空串原样返回。
std::string Trim(std::string s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(0, 1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    return s;
}

/// 全转小写（ASCII 部分）；UTF-8 多字节序列不受影响。
std::string LowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

/// 解析 "true" / "1" / "yes" → true；其它 → false。
bool ParseBool(const std::string& value) {
    const std::string v = LowerAscii(Trim(value));
    return v == "true" || v == "1" || v == "yes" || v == "on";
}

}  // namespace

IniConfig ParseIniConfig(const std::string& text) {
    IniConfig cfg;
    std::string section;
    for (const char* p = text.c_str(); p != nullptr && *p != '\0';) {
        // 跳过空白行
        while (*p == '\r' || *p == '\n' || *p == ' ' || *p == '\t') ++p;
        if (*p == '\0') break;

        // 注释
        if (*p == ';' || *p == '#') {
            while (*p != '\0' && *p != '\r' && *p != '\n') ++p;
            continue;
        }

        // 段标题 [section]
        if (*p == '[') {
            ++p;
            const char* start = p;
            while (*p != '\0' && *p != ']' && *p != '\r' && *p != '\n') ++p;
            section = LowerAscii(Trim(std::string(start, static_cast<std::size_t>(p - start))));
            if (*p == ']') ++p;
            continue;
        }

        // key=value
        const char* keyStart = p;
        while (*p != '\0' && *p != '=' && *p != '\r' && *p != '\n') ++p;
        std::string key = LowerAscii(Trim(std::string(keyStart, static_cast<std::size_t>(p - keyStart))));
        if (*p != '=') {
            // 坏行：跳过
            while (*p != '\0' && *p != '\r' && *p != '\n') ++p;
            continue;
        }
        ++p;  // 跳过 '='
        const char* valStart = p;
        while (*p != '\0' && *p != '\r' && *p != '\n') ++p;
        std::string value = Trim(std::string(valStart, static_cast<std::size_t>(p - valStart)));

        if (section == "ppet" || section.empty()) {
            if (key == "console") {
                cfg.console = ParseBool(value);
            } else if (key == "config_location") {
                const std::string v = LowerAscii(value);
                if (v == "local" || v == "working" || v == "workdir" || v == ".") {
                    cfg.configLocation = "local";
                } else if (v == "global" || v == "appdata" || v == "user") {
                    cfg.configLocation = "global";
                }
                // 无法识别的值保持默认（local）
            }
        }
    }
    return cfg;
}

bool LoadIniConfig(const std::string& path, IniConfig& out) {
    out = IniConfig{};
    std::string text;
    if (!ReadFileText(path, text)) {
        // 文件不存在是正常情况——没有 ini 就全用默认值。
        return true;
    }
    out = ParseIniConfig(text);
    return true;
}

}  // namespace ppet