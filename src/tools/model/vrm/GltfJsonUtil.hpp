// PPet - C++ 移植版
// glTF JSON 取值辅助（US-009 从 GltfParser.cpp 抽出，header-only）。
//
// 全部做类型检查，缺省或类型不符时返回默认值，避免直接 .get<T>() 抛异常。
#pragma once

#include <string>

#include <nlohmann/json.hpp>

#include <src/tools/core/Math.hpp>

namespace ppet::vrm::detail {

// ---------------------------------------------------------------------------
// JSON 取值辅助：全部做类型检查，缺省或类型不符时返回默认值。
// ---------------------------------------------------------------------------

bool JsonToFloat(const nlohmann::json& v, float& out) {
    if (!v.is_number()) return false;
    const double d = v.get<double>();
    // NaN / Inf 会污染后续所有矩阵运算，直接丢弃。
    if (!std::isfinite(d)) return false;
    out = static_cast<float>(d);
    return true;
}

bool JsonToInt(const nlohmann::json& v, int& out) {
    if (!v.is_number()) return false;
    const double d = v.get<double>();
    if (!std::isfinite(d)) return false;
    if (d > 2147483647.0) {
        out = 2147483647;
    } else if (d < -2147483648.0) {
        out = -2147483648;
    } else {
        out = static_cast<int>(d);
    }
    return true;
}

int GetIntOr(const nlohmann::json& obj, const char* key, int def) {
    if (!obj.is_object()) return def;
    const auto it = obj.find(key);
    if (it == obj.end()) return def;
    int v = def;
    if (!JsonToInt(*it, v)) return def;
    return v;
}

float GetFloatOr(const nlohmann::json& obj, const char* key, float def) {
    if (!obj.is_object()) return def;
    const auto it = obj.find(key);
    if (it == obj.end()) return def;
    float v = def;
    if (!JsonToFloat(*it, v)) return def;
    return v;
}

double GetDoubleOr(const nlohmann::json& obj, const char* key, double def) {
    if (!obj.is_object()) return def;
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_number()) return def;
    try {
        return it->get<double>();
    } catch (const nlohmann::json::exception&) {
        return def;
    }
}

bool GetBoolOr(const nlohmann::json& obj, const char* key, bool def) {
    if (!obj.is_object()) return def;
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_boolean()) return def;
    return it->get<bool>();
}

std::string GetStringOr(const nlohmann::json& obj, const char* key, const std::string& def) {
    if (!obj.is_object()) return def;
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_string()) return def;
    return it->get<std::string>();
}

/// 读取数组形式的 vec3。
bool GetVec3(const nlohmann::json& obj, const char* key, Vec3& out) {
    if (!obj.is_object()) return false;
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_array() || it->size() < 3) return false;
    return JsonToFloat((*it)[0], out.x) && JsonToFloat((*it)[1], out.y) &&
           JsonToFloat((*it)[2], out.z);
}

/// 读取数组形式的 vec4。
bool GetVec4(const nlohmann::json& obj, const char* key, Vec4& out) {
    if (!obj.is_object()) return false;
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_array() || it->size() < 4) return false;
    return JsonToFloat((*it)[0], out.x) && JsonToFloat((*it)[1], out.y) &&
           JsonToFloat((*it)[2], out.z) && JsonToFloat((*it)[3], out.w);
}

/// 读取数组形式的四元数（glTF 顺序 x,y,z,w）。
bool GetQuat(const nlohmann::json& obj, const char* key, Vec4& out) {
    return GetVec4(obj, key, out);
}

/// 读取 16 个浮点数组成的列主序矩阵。
bool GetMat4(const nlohmann::json& obj, const char* key, Mat4& out) {
    if (!obj.is_object()) return false;
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_array() || it->size() < 16) return false;
    for (int i = 0; i < 16; ++i) {
        float v = 0.0f;
        if (!JsonToFloat((*it)[static_cast<std::size_t>(i)], v)) return false;
        out.m[i] = v;
    }
    return true;
}

// ---------------------------------------------------------------------------
// base64 解码（data URI 用）
// ---------------------------------------------------------------------------

}  // namespace ppet::vrm::detail
