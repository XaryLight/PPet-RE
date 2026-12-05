// PPet - C++ 移植版
// VrmModel 各编译单元共享的常量与辅助函数（US-010 从 VrmModel.cpp 匿名命名空间抽出）。
//
// VrmModel.cpp 已按职责拆成 Build / Rig / Update / Capabilities 四个 TU，
// 这些 TU 共享的取景常量、JSON 取值辅助、表情分类映射集中在这里。
// 外部代码不应包含本文件。
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

#include <nlohmann/json.hpp>

#include <src/tools/core/Math.hpp>

namespace ppet::vrm::vrm_detail {


// ---------------------------------------------------------------------------
// 常量
// ---------------------------------------------------------------------------

/// 头部绕 Y 轴的最大转角（弧度）。VRM lookAt 的默认 rangeMap 是 15 度。
constexpr float kDefaultLookYaw = 0.2618f;    // 15 度
/// 头部绕 X 轴的最大转角（弧度）。VRM lookAt 的默认 rangeMap 是 15 度，
/// 这里取 10 度以避免低头时穿模。
constexpr float kDefaultLookPitch = 0.1745f;  // 10 度

/// 待机摆动的幅度（弧度）与频率。
constexpr float kIdleSwayYawAmp = 0.0262f;    // 约 1.5 度
constexpr float kIdleSwayPitchAmp = 0.0131f;  // 约 0.75 度
constexpr float kIdleSwaySpeed = 0.7f;
constexpr float kIdleBreathSpeed = 1.6f;

/// 自动眨眼的间隔范围（秒）与时长（秒）。
constexpr float kBlinkMinInterval = 2.0f;
constexpr float kBlinkMaxInterval = 5.0f;

/// 取景时模型四周留出的空白比例。
constexpr float kFramingMargin = 1.12f;

/// 灯光方向（世界空间，指向光源）：来自模型前上方偏左。
const Vec3 kLightDir = Normalize(Vec3(-0.45f, 0.75f, 0.55f));

/// 节点遍历的最大深度，防止恶意文件构造超深嵌套导致栈溢出。
constexpr int kMaxNodeDepth = 256;
/// 单条弹簧骨链的最大关节数。
constexpr std::size_t kMaxSpringChain = 64;
/// 单个弹簧骨链的最大深度。
constexpr int kMaxSpringDepth = 32;
/// 缺陷 2.5.10：morph 目标按 vertexCount×(position+normal) 分配，
/// targetCount 与 vertexCount 都可被恶意文件放大到极大值，这里设总预算上限，
/// 超出后停止追加 morph，避免 OOM。
/// 注意：高精度 VRM（27 万顶点 × 数十 morph）会超过 256 MiB；若预算过早耗尽，
/// morph 映射表建不全，VRM 0.x 的表情/口型全部失效（千璃模型即如此）。
/// 提到 1 GiB：既容纳真实高精度模型，仍是硬上限，防恶意文件 OOM。
constexpr std::size_t kMaxMorphBytes = 1024ull * 1024ull * 1024ull;
/// 单个 morph 目标的字节数（Vec3 position + Vec3 normal = 24 字节/顶点）。
constexpr std::size_t kBytesPerMorphVertex = 2 * 3 * sizeof(float);

// ---------------------------------------------------------------------------
// 小工具
// ---------------------------------------------------------------------------

/// 归一化权重：把 weights 缩放到总和为 1（全 0 时退化为第一个骨骼权重 1）。
inline void NormalizeWeights(std::array<float, 4>& weights) {
    const float sum = weights[0] + weights[1] + weights[2] + weights[3];
    if (sum <= kEpsilon) {
        weights = {1.0f, 0.0f, 0.0f, 0.0f};
        return;
    }
    const float inv = 1.0f / sum;
    for (float& w : weights) w *= inv;
}

/// 绕任意轴的旋转矩阵（罗德里格公式）。
inline Mat4 RotationAxis(const Vec3& axis, float angle) {
    const Vec3 n = Normalize(axis);
    if (Length(n) < kEpsilon) return Mat4::Identity();
    const float c = std::cos(angle);
    const float s = std::sin(angle);
    const float t = 1.0f - c;
    Mat4 r;
    r.At(0, 0) = t * n.x * n.x + c;
    r.At(0, 1) = t * n.x * n.y - s * n.z;
    r.At(0, 2) = t * n.x * n.z + s * n.y;
    r.At(1, 0) = t * n.x * n.y + s * n.z;
    r.At(1, 1) = t * n.y * n.y + c;
    r.At(1, 2) = t * n.y * n.z - s * n.x;
    r.At(2, 0) = t * n.x * n.z - s * n.y;
    r.At(2, 1) = t * n.y * n.z + s * n.x;
    r.At(2, 2) = t * n.z * n.z + c;
    return r;
}

/// 构造「把方向 a 转到方向 b」的最小旋转矩阵。
inline Mat4 RotationBetween(const Vec3& a, const Vec3& b) {
    const Vec3 from = Normalize(a);
    const Vec3 to = Normalize(b);
    if (Length(from) < kEpsilon || Length(to) < kEpsilon) return Mat4::Identity();
    const float dot = Clamp(Dot(from, to), -1.0f, 1.0f);
    if (dot > 1.0f - 1e-6f) return Mat4::Identity();
    Vec3 axis = Cross(from, to);
    const float len = Length(axis);
    if (len < 1e-6f) {
        // 方向相反：绕任意垂直轴旋转 180 度。
        const Vec3 helper = (std::fabs(from.x) < 0.9f) ? Vec3(1.0f, 0.0f, 0.0f)
                                                        : Vec3(0.0f, 1.0f, 0.0f);
        axis = Normalize(Cross(from, helper));
        return RotationAxis(axis, kPi);
    }
    return RotationAxis(axis, std::atan2(len, dot));
}

/// 四元数线性插值 + 归一化（nlerp，足够用于表情 / 骨骼动画）。
inline Vec4 NlerpQuat(const Vec4& a, const Vec4& b, float t) {
    float sign = 1.0f;
    if (Dot(a, b) < 0.0f) sign = -1.0f;
    const Vec4 r(a.x + (b.x * sign - a.x) * t, a.y + (b.y * sign - a.y) * t,
                 a.z + (b.z * sign - a.z) * t, a.w + (b.w * sign - a.w) * t);
    const float len = std::sqrt(Dot(r, r));
    if (len < kEpsilon) return Vec4(0.0f, 0.0f, 0.0f, 1.0f);
    return Vec4(r.x / len, r.y / len, r.z / len, r.w / len);
}

/// 构造右手系下的 look-at 视图矩阵（相机看向 -Z，up 为 +Y）。
inline Mat4 LookAt(const Vec3& eye, const Vec3& target, const Vec3& up) {
    const Vec3 backward = Normalize(eye - target);
    Vec3 right = Cross(up, backward);
    if (Length(right) < kEpsilon) {
        right = Vec3(1.0f, 0.0f, 0.0f);
    } else {
        right = Normalize(right);
    }
    const Vec3 trueUp = Cross(backward, right);

    Mat4 view;
    view.At(0, 0) = right.x;    view.At(0, 1) = right.y;    view.At(0, 2) = right.z;
    view.At(1, 0) = trueUp.x;   view.At(1, 1) = trueUp.y;   view.At(1, 2) = trueUp.z;
    view.At(2, 0) = backward.x; view.At(2, 1) = backward.y; view.At(2, 2) = backward.z;
    view.At(0, 3) = -Dot(right, eye);
    view.At(1, 3) = -Dot(trueUp, eye);
    view.At(2, 3) = -Dot(backward, eye);
    view.At(3, 3) = 1.0f;
    return view;
}

/// 从 JSON 对象里取整数（类型不符或缺失时返回默认值）。
inline int JsonInt(const nlohmann::json& obj, const char* key, int def) {
    if (!obj.is_object()) return def;
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_number()) return def;
    const double d = it->get<double>();
    if (!std::isfinite(d)) return def;
    if (d > 2147483647.0) return 2147483647;
    if (d < -2147483648.0) return -2147483648;
    return static_cast<int>(d);
}

/// 取 JSON 数组元素里的整数（不是对象字段）。
///
/// 弹簧骨扩展里有大量「纯数值数组」的下标字段
/// （joints[].node、colliderGroups[].colliders 等），
/// 需要一个直接从 JSON 值读整数的入口。
inline int JsonIntValue(const nlohmann::json& value, int def) {
    if (!value.is_number()) return def;
    const double d = value.get<double>();
    if (!std::isfinite(d)) return def;
    if (d > 2147483647.0) return 2147483647;
    if (d < -2147483648.0) return -2147483648;
    return static_cast<int>(d);
}

/// 从 JSON 对象里取浮点数。
inline float JsonFloat(const nlohmann::json& obj, const char* key, float def) {
    if (!obj.is_object()) return def;
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_number()) return def;
    const double d = it->get<double>();
    if (!std::isfinite(d)) return def;
    return static_cast<float>(d);
}

/// 从 JSON 对象里取布尔值。
inline bool JsonBool(const nlohmann::json& obj, const char* key, bool def) {
    if (!obj.is_object()) return def;
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_boolean()) return def;
    return it->get<bool>();
}

/// 从 JSON 对象里取字符串。
inline std::string JsonString(const nlohmann::json& obj, const char* key) {
    if (!obj.is_object()) return std::string();
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_string()) return std::string();
    return it->get<std::string>();
}

/// 从 JSON 对象里取数组形式的 vec3。
inline Vec3 JsonVec3(const nlohmann::json& obj, const char* key, const Vec3& def) {
    if (!obj.is_object()) return def;
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_array() || it->size() < 3) return def;
    Vec3 out = def;
    for (int i = 0; i < 3; ++i) {
        if (!(*it)[static_cast<std::size_t>(i)].is_number()) return def;
        const double d = (*it)[static_cast<std::size_t>(i)].get<double>();
        if (!std::isfinite(d)) return def;
        (&out.x)[i] = static_cast<float>(d);
    }
    return out;
}

/// 取 JSON 对象里的某个子对象（不存在或类型不符时返回 nullptr）。
inline const nlohmann::json* JsonChild(const nlohmann::json& obj, const char* key) {
    if (!obj.is_object()) return nullptr;
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_object()) return nullptr;
    return &(*it);
}

/// 取 JSON 对象里的某个子数组（不存在或类型不符时返回 nullptr）。
///
/// VRM 的很多字段是数组（springBone 的 springs / colliders / colliderGroups、
/// VRM 0.x 的 blendShapes），必须与对象字段区分开取。
inline const nlohmann::json* JsonArray(const nlohmann::json& obj, const char* key) {
    if (!obj.is_object()) return nullptr;
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_array()) return nullptr;
    return &(*it);
}

/// 取 JSON 对象里的某个子值（不限制类型；不存在时返回 nullptr）。
///
/// 用于「同一字段可能有两种写法」的场景，例如 humanBones 既可以是对象
/// 也可以是数组。
inline const nlohmann::json* JsonValue(const nlohmann::json& obj, const char* key) {
    if (!obj.is_object()) return nullptr;
    const auto it = obj.find(key);
    if (it == obj.end()) return nullptr;
    return &(*it);
}

/// VRM 表情名 -> 表情分类。
///
/// VRM 1.0 的 preset 表情名是固定的；custom 表情需要按名字推断。
/// 分类的取值与 SkinnedMesh::Expression::category 的约定一致：
/// happy / angry / sad / relaxed / surprised / blink / look / aa / ih / ou / ee / oh。
inline std::string ExpressionCategory(const std::string& name, bool preset) {
    static const char* kPresetCategories[][2] = {
        {"happy", "happy"},       {"angry", "angry"},   {"sad", "sad"},
        {"relaxed", "relaxed"},   {"surprised", "surprised"},
        {"blink", "blink"},       {"blinkLeft", "blinkLeft"},
        {"blinkRight", "blinkRight"},
        {"aa", "aa"},             {"ih", "ih"},         {"ou", "ou"},
        {"ee", "ee"},             {"oh", "oh"},
        {"lookUp", "look"},       {"lookDown", "look"},
        {"lookLeft", "look"},     {"lookRight", "look"},
    };
    if (preset) {
        for (const auto& entry : kPresetCategories) {
            if (name == entry[0]) return entry[1];
        }
        return std::string();
    }
    // custom：按名字包含关系推断（大小写不敏感）。
    std::string lower = name;
    for (char& c : lower) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    auto contains = [&lower](const char* needle) {
        return lower.find(needle) != std::string::npos;
    };
    if (contains("blink")) return "blink";
    if (contains("look") || contains("eye") || contains("gaze")) return "look";
    if (contains("happy") || contains("joy")) return "happy";
    if (contains("angry")) return "angry";
    if (contains("sad") || contains("sorrow")) return "sad";
    if (contains("relax")) return "relaxed";
    if (contains("surprise")) return "surprised";
    if (contains("aa")) return "aa";
    if (contains("ih")) return "ih";
    if (contains("ou")) return "ou";
    if (contains("ee")) return "ee";
    if (contains("oh")) return "oh";
    return std::string();
}

/// VRM 0.x 的 presetName -> 表情分类。
///
/// VRM 0.x 用的是一套更早的 preset 命名（joy / sorrow / fun / a / i / u / e / o），
/// 与 VRM 1.0 的 preset 名并不相同，这里统一映射到 VRM 1.0 的分类名，
/// 上层（眨眼驱动、UI 分组）因此可以用同一套规则处理两种版本。
/// presetName 的写法不统一（大小写都有），所以比较前先转小写。
inline std::string ExpressionCategoryVrm0(const std::string& presetName) {
    static const char* kCategories[][2] = {
        {"joy", "happy"},   {"angry", "angry"},  {"sorrow", "sad"},
        {"fun", "relaxed"}, {"surprised", "surprised"},
        {"blink", "blink"}, {"blink_l", "blinkLeft"}, {"blink_r", "blinkRight"},
        {"lookup", "look"}, {"lookdown", "look"}, {"lookleft", "look"},
        {"lookright", "look"},
        {"a", "aa"}, {"i", "ih"}, {"u", "ou"}, {"e", "ee"}, {"o", "oh"},
    };
    std::string lower = presetName;
    for (char& c : lower) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    for (const auto& entry : kCategories) {
        if (lower == entry[0]) return entry[1];
    }
    return std::string();
}


}  // namespace ppet::vrm::vrm_detail
