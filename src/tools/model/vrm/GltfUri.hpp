// PPet - C++ 移植版
// glTF 资源定位：Base64 / data URI / 百分号解码 / 目录解析（US-009 从 GltfParser.cpp 抽出）。
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace ppet::vrm::detail {

int Base64Value(char c);
bool DecodeBase64(const std::string& in, std::vector<unsigned char>& out);
bool ParseDataUri(const std::string& uri, std::vector<unsigned char>& out, std::string& mime, std::string& error);
std::string PercentDecode(const std::string& in);
std::string DirNameOf(const std::string& path);
bool ResolveUriInsideBase(const std::string& baseDir, const std::string& relative, std::string& out);
bool ReadWholeFile(const std::string& path, std::vector<unsigned char>& out, std::string& error);

}  // namespace ppet::vrm::detail
