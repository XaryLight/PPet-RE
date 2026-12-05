// PPet - C++ 移植版
// glTF 资源定位实现（US-009 从 GltfParser.cpp 抽出）。
#include <src/tools/model/vrm/GltfUri.hpp>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <sstream>

#include <src/tools/core/FileIO.hpp>
#include <src/tools/model/vrm/GltfParserDetail.hpp>

namespace ppet::vrm::detail {

int Base64Value(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

/// 严格 base64 解码。
/// - 忽略空白字符（换行等）。
/// - 非法字符、填充位置错误、长度非法一律返回 false。
bool DecodeBase64(const std::string& in, std::vector<unsigned char>& out) {
    out.clear();
    // 先剥离空白，得到有效字符数。
    std::string packed;
    packed.reserve(in.size());
    for (const char c : in) {
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t') continue;
        packed.push_back(c);
    }
    if (packed.empty()) return true;  // 空内容是合法的（0 字节）
    // 长度必须是 4 的倍数；末尾允许 1~2 个 '=' 填充。
    std::size_t pad = 0;
    while (pad < 2 && packed.size() > pad && packed[packed.size() - 1 - pad] == '=') ++pad;
    if (packed.size() % 4 != 0) return false;
    if (pad > 0 && packed.size() < 4) return false;

    out.reserve(packed.size() / 4 * 3);
    for (std::size_t i = 0; i < packed.size(); i += 4) {
        int v[4];
        int valid = 4;
        for (int k = 0; k < 4; ++k) {
            const char c = packed[i + static_cast<std::size_t>(k)];
            if (c == '=') {
                // '=' 只允许出现在最后两组，且其后不能再有非填充字符。
                if (i + 4 != packed.size() || k < 2) return false;
                v[k] = 0;
                --valid;
                continue;
            }
            const int d = Base64Value(c);
            if (d < 0) return false;
            v[k] = d;
        }
        const std::uint32_t triple = (static_cast<std::uint32_t>(v[0]) << 18) |
                                     (static_cast<std::uint32_t>(v[1]) << 12) |
                                     (static_cast<std::uint32_t>(v[2]) << 6) |
                                     static_cast<std::uint32_t>(v[3]);
        out.push_back(static_cast<unsigned char>((triple >> 16) & 0xFFu));
        if (valid >= 3) out.push_back(static_cast<unsigned char>((triple >> 8) & 0xFFu));
        if (valid >= 4) out.push_back(static_cast<unsigned char>(triple & 0xFFu));
    }
    return true;
}

/// 解析 data URI。成功返回 true，data 写入 out，mimeType 写入 mime。
bool ParseDataUri(const std::string& uri, std::vector<unsigned char>& out,
                  std::string& mime, std::string& error) {
    if (uri.size() < 5 || uri.compare(0, 5, "data:") != 0) {
        error = "data URI 格式非法";
        return false;
    }
    const std::size_t comma = uri.find(',');
    if (comma == std::string::npos) {
        error = "data URI 缺少数据部分";
        return false;
    }
    const std::string header = uri.substr(5, comma - 5);
    const std::string payload = uri.substr(comma + 1);

    // header 形如 "text/plain;base64" 或 "image/png"。
    std::string meta = header;
    bool isBase64 = false;
    const std::size_t semi = header.find(';');
    if (semi != std::string::npos) {
        meta = header.substr(0, semi);
        const std::string params = header.substr(semi + 1);
        if (params.find("base64") != std::string::npos) isBase64 = true;
    }
    mime = meta;

    if (!isBase64) {
        // 非 base64 的 data URI 是百分号编码的原始文本，VRM 基本不用，这里按原文处理。
        out.assign(payload.begin(), payload.end());
        return true;
    }
    if (!DecodeBase64(payload, out)) {
        error = "data URI 的 base64 数据非法";
        return false;
    }
    return true;
}

/// 百分号解码（glTF 的外部资源 URI 是百分号编码的）。
std::string PercentDecode(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (std::size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '%' && i + 2 < in.size()) {
            const auto hex = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            const int hi = hex(in[i + 1]);
            const int lo = hex(in[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>(hi * 16 + lo));
                i += 2;
                continue;
            }
        }
        out.push_back(in[i]);
    }
    return out;
}

/// 取路径中的目录部分（不含末尾分隔符）。
std::string DirNameOf(const std::string& path) {
    const std::size_t pos = path.find_last_of("/\\");
    if (pos == std::string::npos) return std::string();
    if (pos == 0) return "/";
    return path.substr(0, pos);
}

/// 把 URI 解出的相对路径安全地拼到模型目录下（缺陷 2.1.6）。
/// 拒绝绝对路径、盘符与任何跳出 baseDir 的 '../' 穿越，避免模型文件
/// 读取到模型目录之外的本地文件（信息泄露）。Unix 与 Windows 都覆盖。
bool ResolveUriInsideBase(const std::string& baseDir, const std::string& relative,
                          std::string& out) {
    namespace fs = std::filesystem;
    if (relative.empty()) return false;

    fs::path rel = ToFsPath(relative);
    // 绝对路径（Unix '/x' 或 Windows 'C:\x' / UNC）一律拒绝。
    if (rel.is_absolute() || rel.has_root_name() || rel.has_root_directory()) return false;
    if (relative.size() >= 2 && relative[1] == ':') return false;

    std::error_code ec;
    const fs::path base = fs::weakly_canonical(ToFsPath(baseDir), ec);
    const fs::path baseForCompare = ec ? ToFsPath(baseDir).lexically_normal() : base;
    const fs::path child = fs::weakly_canonical(baseForCompare / rel, ec);
    const fs::path childForCompare = ec ? (baseForCompare / rel).lexically_normal() : child;

    // 必须仍位于 baseDir 之内。
    auto baseIt = baseForCompare.begin();
    auto childIt = childForCompare.begin();
    for (; baseIt != baseForCompare.end(); ++baseIt, ++childIt) {
        if (childIt == childForCompare.end() || *childIt != *baseIt) return false;
    }
    out = FromFsPath(childForCompare);
    return true;
}

/// 读取整个文件。失败返回 false。
bool ReadWholeFile(const std::string& path, std::vector<unsigned char>& out,
                   std::string& error) {
    // 走跨平台读取接口：Windows 上窄字符路径无法打开含中文的文件名。
    if (!ReadFileBytes(path, out)) {
        error = "无法打开文件：" + path;
        return false;
    }
    if (out.size() > kMaxFileSize) {
        error = "文件过大（超过 512 MB），已拒绝加载";
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// accessor 底层读取
// ---------------------------------------------------------------------------

}  // namespace ppet::vrm::detail
