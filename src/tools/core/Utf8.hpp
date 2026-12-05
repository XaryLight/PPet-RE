// PPet - C++ 移植版
// UTF-8 净化（缺陷 2.1.5）。
//
// 原实现只在 Config.cpp 里；US-012 的外部台词包也需要同一套策略，
// 因此提取成 header-only，供 Config / DialoguePack 共用。
//
// 背景：ModelNaming 故意按纯字节处理名字以兼容非法编码路径，
// 但 nlohmann::json::dump 会对非法 UTF-8 抛 type_error.316。
// 落盘前把无法解码的字节替换为 '?'，保证序列化永不因编码问题崩溃；
// 显示名不符时最多是乱码，不影响功能。
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace ppet {

/// 把可能含非法 UTF-8 字节的字符串净化成合法 UTF-8。
/// 无法解码的字节替换为 '?'；合法序列原样保留。
inline std::string SanitizeUtf8(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    const auto* p = reinterpret_cast<const unsigned char*>(s.data());
    const std::size_t n = s.size();
    std::size_t i = 0;
    while (i < n) {
        const unsigned char c = p[i];
        if (c < 0x80) {
            out.push_back(static_cast<char>(c));
            ++i;
            continue;
        }
        std::size_t extra = 0;
        if ((c & 0xE0) == 0xC0) {
            extra = 1;
        } else if ((c & 0xF0) == 0xE0) {
            extra = 2;
        } else if ((c & 0xF8) == 0xF0) {
            extra = 3;
        }
        if (extra == 0 || i + extra >= n) {
            out.push_back('?');
            ++i;
            continue;
        }
        bool ok = true;
        for (std::size_t k = 1; k <= extra; ++k) {
            if ((p[i + k] & 0xC0) != 0x80) {
                ok = false;
                break;
            }
        }
        if (!ok) {
            out.push_back('?');
            ++i;
            continue;
        }
        out.append(reinterpret_cast<const char*>(p + i), extra + 1);
        i += extra + 1;
    }
    return out;
}

/// 对字符串数组整体做 UTF-8 净化。
inline std::vector<std::string> SanitizeStrings(const std::vector<std::string>& in) {
    std::vector<std::string> out;
    out.reserve(in.size());
    for (const auto& s : in) out.push_back(SanitizeUtf8(s));
    return out;
}

/// 统计 UTF-8 码点数（非法字节按 1 个计）。
/// 用于台词长度上限：按「字」而不是按字节截断，避免把一个汉字劈成两半。
inline std::size_t CountUtf8CodePoints(const std::string& s) {
    std::size_t n = 0;
    for (unsigned char c : s) {
        // 续字节（10xxxxxx）不计数，其余每个字节对应一个码点起点或非法字节。
        if ((c & 0xC0) != 0x80) ++n;
    }
    return n;
}

/// 按码点数截断 UTF-8 字符串（不会在多字节序列中间切断）。
inline std::string TruncateUtf8(const std::string& s, std::size_t maxCodePoints) {
    if (CountUtf8CodePoints(s) <= maxCodePoints) return s;
    std::size_t seen = 0;
    std::size_t cut = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if ((c & 0xC0) != 0x80) {
            if (seen == maxCodePoints) {
                cut = i;
                return s.substr(0, cut);
            }
            ++seen;
        }
    }
    return s;
}

}  // namespace ppet
