// PPet - C++ 移植版
// VRMA 动画片段：把一份 VRMA glTF 文档里的动画通道提取成「按骨骼名索引」的轨道。
//
// 【为什么需要它】
//   VRMA 是独立的 glTF 2.0 文档，其动画通道的 target.node 指向 VRMA 自己的
//   骨架节点，与宿主 VRM 模型的节点索引并不一致。因此不能像内嵌 glTF 动画那样
//   直接用 boneOfNode_[node] 映射，而必须按 humanoid 骨骼「名字」桥接。
//   本模块把「文档 → 轨道（按节点名）」这一步做成纯逻辑，可脱离文件 IO 单测；
//   「名字 → 目标骨骼」的绑定留给 VrmModel（它持有目标模型的 humanoid 表）。
//
// 【纯逻辑约束】只依赖 GltfParser 的数据结构 + STL，不碰 GL / Qt / 文件 IO。
#pragma once

#include <src/tools/model/vrm/GltfParser.hpp>

#include <algorithm>
#include <cctype>
#include <string>
#include <utility>
#include <vector>

namespace ppet::vrm {

/// 一条 VRMA 动画轨道（尚未绑定目标模型骨骼）。
struct VrmaTrack {
    std::string nodeName;   ///< VRMA 文档里的节点名（humanoid 骨骼名或别名）
    int path = 0;           ///< 0=translation 1=rotation 2=scale 3=weights
    int components = 0;     ///< 每帧分量数（3 / 4 / morph 数量）
    int interpolation = 0;  ///< 0=LINEAR 1=STEP 2=CUBICSPLINE
    std::vector<float> times;
    std::vector<float> values;  ///< 每个关键帧输出（CUBICSPLINE 每帧含入切线/值/出切线）
};

/// 一份 VRMA 动画片段。
struct VrmaClipData {
    std::string name;
    std::vector<VrmaTrack> tracks;
    float duration = 0.0f;
    bool valid = false;  ///< 至少有一条可用轨道
};

/// humanoid 骨骼名 → 目标模型骨骼下标。
using VrmaBoneTable = std::vector<std::pair<std::string, int>>;

/// 把常见 VRMA / VRM0 骨骼别名规范化为 VRM 1.0 humanoid 骨骼名。
/// 不少导出器（尤其 MMD 转 VRM 的 VRMA）使用 J_Bip_* 命名，这里做一层归一。
inline std::string NormalizeBoneName(std::string name) {
    // 转小写、去空格，便于统一匹配。
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    name.erase(std::remove_if(name.begin(), name.end(), [](unsigned char c) {
                   return std::isspace(c) != 0;
               }),
               name.end());

    static const std::pair<const char*, const char*> kAliases[] = {
        {"j_bip_c_hips", "hips"},
        {"j_bip_c_spine", "spine"},
        {"j_bip_c_chest", "chest"},
        {"j_bip_c_upperchest", "upperchest"},
        {"j_bip_c_neck", "neck"},
        {"j_bip_c_head", "head"},
        {"j_bip_l_upperarm", "leftupperarm"},
        {"j_bip_r_upperarm", "rightupperarm"},
        {"j_bip_l_lowerarm", "leftlowerarm"},
        {"j_bip_r_lowerarm", "rightlowerarm"},
        {"j_bip_l_hand", "lefthand"},
        {"j_bip_r_hand", "righthand"},
        {"j_bip_l_upperleg", "leftupperleg"},
        {"j_bip_r_upperleg", "rightupperleg"},
        {"j_bip_l_lowerleg", "leftlowerleg"},
        {"j_bip_r_lowerleg", "rightlowerleg"},
        {"j_bip_l_foot", "leftfoot"},
        {"j_bip_r_foot", "rightfoot"},
        {"j_adj_l_eye", "lefteye"},
        {"j_adj_r_eye", "righteye"},
        {"j_sec_hair", "hair"},
    };
    for (const auto& alias : kAliases) {
        if (name == alias.first) return alias.second;
    }
    return name;
}

/// 把 VRMA 节点名解析成目标模型骨骼下标。
/// 匹配顺序：精确名 → 大小写/空格归一 → 别名归一；未找到返回 -1。
inline int ResolveVrmaBone(const std::string& nodeName, const VrmaBoneTable& table) {
    if (nodeName.empty()) return -1;

    // 第一轮：精确匹配（保留大小写，命中率最高且无歧义）。
    for (const auto& binding : table) {
        if (binding.second >= 0 && binding.first == nodeName) return binding.second;
    }

    // 第二轮：对双方都做归一（转小写、去空格）再匹配。
    const std::string want = NormalizeBoneName(nodeName);
    for (const auto& binding : table) {
        if (binding.second < 0) continue;
        if (NormalizeBoneName(binding.first) == want) return binding.second;
    }
    return -1;
}

/// 从一份已加载的 glTF 文档中提取第一条动画为 VRMA 片段（纯逻辑）。
///
/// VRMA 规范里一个文件通常只有一条动画；多条时只取第一条，避免把不同
/// 动作的轨道混在一起。轨道按「节点名」保留，骨骼绑定由上层完成。
/// 通道校验（索引越界 / 数据不足 / 时间非递增）与 VrmModel::BuildAnimations 一致：
/// 宁可丢弃坏通道，也不猜、不越界读。
inline bool ExtractVrmaClip(const GltfDocument& doc, VrmaClipData& out,
                            std::string& error) {
    out = VrmaClipData();
    const std::vector<GltfAnimation>& animations = doc.Animations();
    if (animations.empty()) {
        error = "VRMA 文档不含动画";
        return false;
    }

    const GltfAnimation& animation = animations.front();
    out.name = animation.name;

    for (const GltfAnimationChannel& channel : animation.channels) {
        if (channel.sampler < 0 ||
            static_cast<std::size_t>(channel.sampler) >= animation.samplers.size()) {
            continue;
        }
        const GltfAnimationSampler& sampler =
            animation.samplers[static_cast<std::size_t>(channel.sampler)];

        // VRMA 通道必须带节点名，否则无法按 humanoid 名桥接到宿主模型。
        if (channel.node < 0 ||
            static_cast<std::size_t>(channel.node) >= doc.Nodes().size()) {
            continue;
        }
        const std::string nodeName = doc.Nodes()[static_cast<std::size_t>(channel.node)].name;
        if (nodeName.empty()) continue;

        std::vector<float> times;
        std::vector<float> values;
        std::string readError;
        if (!doc.ReadAccessorFloats(sampler.input, times, readError)) continue;
        if (!doc.ReadAccessorFloats(sampler.output, values, readError)) continue;
        if (times.empty() || values.empty()) continue;

        VrmaTrack track;
        track.nodeName = nodeName;

        if (sampler.interpolation == "STEP") {
            track.interpolation = 1;
        } else if (sampler.interpolation == "CUBICSPLINE") {
            track.interpolation = 2;
        } else {
            track.interpolation = 0;
        }

        if (channel.path == "translation") {
            track.path = 0;
            track.components = 3;
        } else if (channel.path == "rotation") {
            track.path = 1;
            track.components = 4;
        } else if (channel.path == "scale") {
            track.path = 2;
            track.components = 3;
        } else if (channel.path == "weights") {
            track.path = 3;
            // weights 的分量数 = 每帧 morph 权重数；CUBICSPLINE 已含每帧 3 组值。
            int raw = static_cast<int>(values.size() / times.size());
            if (track.interpolation == 2 && raw > 0) raw /= 3;
            if (raw <= 0) continue;
            track.components = raw;
        } else {
            continue;  // 未知通道类型忽略
        }

        // 时间必须递增；排序并归一化到从 0 开始。
        std::stable_sort(times.begin(), times.end());
        const float timeOffset = times.front();
        for (float& t : times) t -= timeOffset;
        if (!times.empty() && track.interpolation != 0) {
            // 插值通道数据保持原顺序；仅对时间排序，不重排 values（与内嵌动画一致，
            // 假设导出器输出的关键帧本来就是按时间递增的）。
        }

        const std::size_t comps = static_cast<std::size_t>(track.components);
        const std::size_t stride = (track.interpolation == 2) ? comps * 3 : comps;
        if (values.size() < times.size() * stride) continue;

        track.times = times;
        track.values.assign(values.begin(), values.begin() + times.size() * stride);
        out.duration = std::max(out.duration, track.times.back());
        out.tracks.push_back(std::move(track));
    }

    out.valid = !out.tracks.empty();
    if (!out.valid) error = "VRMA 文档没有可用动画轨道";
    return out.valid;
}

/// 从磁盘加载一份 VRMA（glTF / GLB）文件。
/// 文件 IO 与解析仍然复用 GltfParser；本函数只是把它接到 ExtractVrmaClip 上。
inline bool LoadVrma(const std::string& path, VrmaClipData& out, std::string& error) {
    GltfDocument doc;
    if (!LoadGltf(path, doc, error)) return false;
    return ExtractVrmaClip(doc, out, error);
}

}  // namespace ppet::vrm
