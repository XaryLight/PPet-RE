// PPet - C++ 移植版
// VRM 对外能力：动作 / 触摸 / 表情 / VRMA 加载 / 诊断信息（US-010 从 VrmModel.cpp 切分）。
#include <src/tools/model/vrm/VrmModel.hpp>
#include <src/tools/model/vrm/VrmModelDetail.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <random>
#include <sstream>

#include <src/tools/core/TrackingPolicy.hpp>
#include <src/tools/model/SpringIntegrator.hpp>
#include <src/tools/model/vrm/GltfParser.hpp>
#include <src/tools/model/vrm/VrmImage.hpp>

namespace ppet::vrm {

using namespace ppet::vrm::vrm_detail;

std::vector<std::string> VrmModel::MotionNames() const {
    std::vector<std::string> out;
    for (const model::BoneMotion& motion : model::bone_motions::Builtin()) {
        out.push_back(motion.id);
    }
    return out;
}

bool VrmModel::PlayMotion(const std::string& id) {
    model::BoneMotion motion;
    if (!model::bone_motions::Find(id, motion)) {
        for (const model::BoneMotion& candidate : model::bone_motions::Builtin()) {
            if (candidate.id.find(id) != std::string::npos) {
                motion = candidate;
                return boneMotion_.Play(motion);
            }
        }
        return false;
    }
    return boneMotion_.Play(motion);
}

bool VrmModel::StopMotion() {
    boneMotion_.Stop();
    return true;
}

bool VrmModel::PlayRandomIdle() {
    // 需求 2：VRM 没有 Cubism 式的待机动作组，随机播一个内置骨骼动作（点头/摇头/挥手）
    // 作为「随机待机」反馈。骨骼动作自带一次性播完回待机的语义，不会卡住。
    const auto builtins = model::bone_motions::Builtin();
    if (builtins.empty()) return false;
    const std::size_t idx =
        std::uniform_int_distribution<std::size_t>(0, builtins.size() - 1)(rng_);
    return boneMotion_.Play(builtins[idx]);
}

bool VrmModel::TriggerTouch(const std::string& region) {
    if (!loaded_) return false;
    // 行为状态机：挂起时拒绝触摸；其余状态进入 Reacting 并刷新「余韵」。
    if (!behavior_.CanAcceptTouch()) return false;
    behavior_.OnTouch();

    // 交互累积器：窗口内的触摸次数 / 同区连续数决定反应变体与强度。
    const model::TouchModifier mod = touchAccum_.Observe(region);
    lastTouchModifier_ = mod;

    // 反应变体选择器：把「区域 + 累积器输出」映射成具体动作 + 表情叠层。
    // 变体：常规 / 加强 / 疲劳厌烦 / 困惑（交替触摸）。
    const model::TouchReaction reaction =
        touchSelector_.Select(model::TouchRegionFromString(region), mod, touchAccum_);
    lastReactionKind_ = reaction.kind;

    bool played = false;
    if (reaction.motionId && reaction.motionId[0]) {
        model::BoneMotion motion;
        if (model::bone_motions::Find(reaction.motionId, motion)) {
            played = boneMotion_.Play(motion);
        }
    }
    // 没有可用动作时至少给一个表情反馈，保证「点了有反应」。
    if (!played) played = PlayRandomIdle();

    // 临时表情叠层：不动用户当前预设，到期后由 Update 里的计时器淡出回落。
    if (reaction.influence > 0.0f && !reaction.expression.empty()) {
        expressionDirector_.SetMotionWeights(reaction.expression, reaction.influence);
        touchExpressionTimer_ = reaction.holdSeconds;
    }
    return played;
}

bool VrmModel::OnInteract(float nx, float ny) {
    if (!loaded_) return false;
    // 与 App 点击链路、插件 Interaction 事件共用同一分区口径。
    return TriggerTouch(RegionFromPoint(nx, ny));
}

void VrmModel::SetExpressionWeight(const std::string& name, float weight) {
    for (std::size_t i = 0; i < mesh_.expressions.size() && i < expressionWeights_.size(); ++i) {
        if (mesh_.expressions[i].name == name) {
            expressionWeights_[i] = Clamp(weight, 0.0f, 1.0f);
            return;
        }
    }
}

bool VrmModel::SetExpressionWeights(const std::vector<std::pair<std::string, float>>& weights) {
    if (mesh_.expressions.empty()) return false;
    // 口型走「叠加层」而不是 PreviewWeights：后者会清空基础权重，
    // 导致每帧写口型都把用户当前选的表情（开心/生气…）抹掉。
    // 这里只更新口型通道（aa/ih/ou/ee/oh 等元音表情），其余通道不动。
    std::fill(mouthOverlay_.begin(), mouthOverlay_.end(), 0.0f);
    for (const auto& kv : weights) {
        const int index = expressionDirector_.Resolve(kv.first);
        if (index < 0 || static_cast<std::size_t>(index) >= mouthOverlay_.size()) continue;
        mouthOverlay_[static_cast<std::size_t>(index)] = Clamp(kv.second, 0.0f, 1.0f);
    }
    return true;
}

bool VrmModel::SetExpressionPreset(const std::string& id) {
    const bool ok = expressionDirector_.ApplyPreset(id);
    // 用户手动切换表情后进入保护期，避免刚选好就被随机表情改掉。
    if (ok) expressionDirector_.NotifyManualChange();
    // 表情切换纳入行为状态机：作为一次即时反馈（短余韵），供后续组合反应使用。
    if (ok) behavior_.ProcessEvent(model::BehaviorEvent::ExpressionChanged);
    return ok;
}

void VrmModel::SetRandomIdleExpression(bool enabled) {
    expressionDirector_.SetRandomIdle(enabled);
}

bool VrmModel::RandomIdleExpression() const {
    return expressionDirector_.RandomIdle();
}

bool VrmModel::TriggerRandomExpression() {
    return expressionDirector_.TriggerRandomIdle();
}

std::vector<std::string> VrmModel::ExpressionPresetIds() const {
    std::vector<std::string> ids;
    ids.reserve(expressionDirector_.Presets().size());
    for (const ExpressionPreset& p : expressionDirector_.Presets()) ids.push_back(p.id);
    return ids;
}

std::string VrmModel::DisplayName() const {
    if (!metaName_.empty()) return metaName_;
    if (!path_.empty()) return BaseName(path_);
    return "VRM Model";
}

void VrmModel::SampleChannel(const AnimChannel& channel, float time, float* out) const {
    const std::size_t comps = static_cast<std::size_t>(channel.components);
    const std::size_t keyCount = channel.times.size();
    if (keyCount == 0 || comps == 0) {
        for (std::size_t i = 0; i < comps; ++i) out[i] = 0.0f;
        return;
    }
    const std::size_t stride = (channel.interpolation == 2) ? comps * 3 : comps;

    if (keyCount == 1) {
        const std::size_t base = (channel.interpolation == 2) ? comps : 0;
        for (std::size_t i = 0; i < comps; ++i) out[i] = channel.values[base + i];
        return;
    }

    // 找到当前时间所在的关键帧区间。
    std::size_t key = 0;
    while (key + 1 < keyCount && channel.times[key + 1] <= time) ++key;
    const float t0 = channel.times[key];
    const float t1 = (key + 1 < keyCount) ? channel.times[key + 1] : t0;
    const float delta = t1 - t0;
    const float u = (delta > kEpsilon) ? Clamp((time - t0) / delta, 0.0f, 1.0f) : 0.0f;

    const std::size_t base0 = key * stride;
    const std::size_t base1 = (key + 1 < keyCount) ? (key + 1) * stride : base0;

    if (channel.interpolation == 1) {
        // STEP：保持前一个关键帧的值。
        for (std::size_t i = 0; i < comps; ++i) out[i] = channel.values[base0 + i];
        return;
    }
    if (channel.interpolation == 2) {
        // CUBICSPLINE：Hermite 插值，切线已经按规范乘过时间差。
        const float u2 = u * u;
        const float u3 = u2 * u;
        const float h00 = 2.0f * u3 - 3.0f * u2 + 1.0f;
        const float h10 = u3 - 2.0f * u2 + u;
        const float h01 = -2.0f * u3 + 3.0f * u2;
        const float h11 = u3 - u2;
        for (std::size_t i = 0; i < comps; ++i) {
            const float p0 = channel.values[base0 + comps + i];
            const float m0 = channel.values[base0 + 2 * comps + i];  // 当前关键帧的出切线
            const float p1 = channel.values[base1 + comps + i];
            const float m1 = channel.values[base1 + i];                // 下一关键帧的入切线
            out[i] = h00 * p0 + h10 * delta * m0 + h01 * p1 + h11 * delta * m1;
        }
        return;
    }

    // LINEAR：旋转用四元数插值，其余用线性插值。
    if (channel.path == 1 && comps == 4) {
        const Vec4 a(channel.values[base0], channel.values[base0 + 1], channel.values[base0 + 2],
                     channel.values[base0 + 3]);
        const Vec4 b(channel.values[base1], channel.values[base1 + 1], channel.values[base1 + 2],
                     channel.values[base1 + 3]);
        const Vec4 result = NlerpQuat(a, b, u);
        out[0] = result.x;
        out[1] = result.y;
        out[2] = result.z;
        out[3] = result.w;
        return;
    }
    for (std::size_t i = 0; i < comps; ++i) {
        out[i] = channel.values[base0 + i] +
                 (channel.values[base1 + i] - channel.values[base0 + i]) * u;
    }
}

int VrmModel::LoadVrma(const std::string& path, vrm::VrmMotionCategory category,
                       int priority, bool loop, std::string& error) {
    if (!loaded_ || doc_ == nullptr) {
        error = "加载 VRMA 前需先加载 VRM 模型";
        return -1;
    }

    vrm::VrmaClipData clip;
    if (!vrm::LoadVrma(path, clip, error)) return -1;

    // 目标模型的 humanoid 名 → 骨骼下标表：VRMA 轨道按「名字」桥接，
    // 不能直接用 VRMA 文档里的节点索引（那是另一份文档的编号）。
    vrm::VrmaBoneTable boneTable;
    {
        const nlohmann::json& root = doc_->Json();
        const nlohmann::json* extensions = JsonChild(root, "extensions");
        const nlohmann::json* vrm = extensions ? JsonChild(*extensions, "VRMC_vrm") : nullptr;
        if (vrm == nullptr && extensions != nullptr) vrm = JsonChild(*extensions, "VRM");
        const nlohmann::json* humanoid = vrm ? JsonChild(*vrm, "humanoid") : nullptr;
        const nlohmann::json* bones = humanoid ? JsonValue(*humanoid, "humanBones") : nullptr;
        if (bones != nullptr) {
            if (bones->is_object()) {
                for (auto it = bones->begin(); it != bones->end(); ++it) {
                    const int node = JsonInt(it.value(), "node", -1);
                    if (node < 0 || static_cast<std::size_t>(node) >= boneOfNode_.size()) continue;
                    const int bone = boneOfNode_[static_cast<std::size_t>(node)];
                    if (bone >= 0) boneTable.emplace_back(it.key(), bone);
                }
            } else if (bones->is_array()) {
                for (const auto& entry : *bones) {
                    const std::string name = JsonString(entry, "bone");
                    if (name.empty()) continue;
                    const int node = JsonInt(entry, "node", -1);
                    if (node < 0 || static_cast<std::size_t>(node) >= boneOfNode_.size()) continue;
                    const int bone = boneOfNode_[static_cast<std::size_t>(node)];
                    if (bone >= 0) boneTable.emplace_back(name, bone);
                }
            }
        }
    }
    if (boneTable.empty()) {
        error = "目标模型无 humanoid 骨骼映射，无法绑定 VRMA";
        return -1;
    }

    // 把 VRMA 轨道转成内嵌动画同构的 AnimChannel：
    //   node 指向目标模型节点（采样 TRS 基准用）、bone 指向目标骨骼。
    vrmaChannels_.clear();
    for (const vrm::VrmaTrack& track : clip.tracks) {
        if (track.path == 3) continue;  // weights 通道需要 morph 重绑定，暂不支持
        const int bone = vrm::ResolveVrmaBone(track.nodeName, boneTable);
        if (bone < 0 || static_cast<std::size_t>(bone) >= nodeOfBone_.size()) continue;
        const int node = nodeOfBone_[static_cast<std::size_t>(bone)];
        if (node < 0 || static_cast<std::size_t>(node) >= doc_->Nodes().size()) continue;

        AnimChannel channel;
        channel.node = node;
        channel.bone = bone;
        channel.path = track.path;
        channel.components = track.components;
        channel.interpolation = track.interpolation;
        channel.times = track.times;
        channel.values = track.values;
        channel.morphBase = -1;
        vrmaChannels_.push_back(std::move(channel));
    }
    if (vrmaChannels_.empty()) {
        error = "VRMA 轨道无法映射到目标模型 humanoid 骨骼";
        return -1;
    }

    vrmaTime_ = 0.0f;
    vrmaDuration_ = clip.duration;
    vrmaActive_ = false;

    // 注册 / 替换动作源：VRMA 只允许一份，重复加载走原地替换，避免累积。
    vrm::VrmMotionSource source;
    source.category = category;
    source.priority = priority;
    source.id = "vrma";
    source.loop = loop;
    if (vrmaSourceIndex_ >= 0 && motionDirector_.UpdateSource(vrmaSourceIndex_, source)) {
        // 复用原下标。
    } else {
        vrmaSourceIndex_ = motionDirector_.RegisterSource(std::move(source));
    }
    return vrmaSourceIndex_;
}

ModelDebugInfo VrmModel::DebugInfo() const {
    ModelDebugInfo info;
    info.displayName = DisplayName();
    info.path = path_;
    info.type = ModelType::Vrm;
    info.loaded = loaded_;

    FillMeshDebugInfo(info, mesh_);

    info.formatVersion = vrmVersion_ == 1   ? "VRM 1.0"
                         : vrmVersion_ == 0 ? "VRM 0.x"
                                            : "glTF 2.0（未识别 VRM 扩展）";
    info.textEncoding = "内嵌（glTF JSON / UTF-8）";
    info.textureReferenced = textureBytes_.size();
    info.textureLoaded = textures_.size();
    info.gpuReady = gpuReady_;

    // VRM 的图形数据内嵌在 .vrm（glTF GLB）里，没有独立贴图文件。
    // 因此这里只列条目与解码状态，实际外观请看「渲染帧预览」。
    info.textures.reserve(textureBytes_.size());
    for (std::size_t i = 0; i < textureBytes_.size(); ++i) {
        ModelDebugInfo::TextureInfo t;
        t.name = "内嵌贴图 #" + std::to_string(i + 1);
        t.loaded = i < textures_.size();
        t.note = t.loaded ? "内嵌于 .vrm（已解码，见渲染帧预览）"
                          : "内嵌数据解码失败";
        info.textures.push_back(t);
    }
    info.drawCalls = mesh_.subMeshes.size();

    info.properties.push_back("坐标系=glTF 右手系（VRM 0.x 载入时绕 Y 旋转 180°）");
    info.properties.push_back("渲染管线=蒙皮网格 + MToon/toon 着色（与 PMX 共用）");
    info.properties.push_back("图形数据=内嵌于 .vrm（不依赖外部贴图文件）");
    info.properties.push_back("表情组=" + std::to_string(mesh_.expressions.size()));
    info.properties.push_back("弹簧骨=" + std::to_string(mesh_.springBones.size()));
    info.properties.push_back("视线控制骨=头 " +
                              std::string(mesh_.headBoneIndex >= 0 ? "命中" : "未找到") +
                              " / 左眼 " + (mesh_.leftEyeBoneIndex >= 0 ? "命中" : "未找到") +
                              " / 右眼 " + (mesh_.rightEyeBoneIndex >= 0 ? "命中" : "未找到"));

    info.expressionStatus = expressionDirector_.StatusText();
    // 待机随机表情状态（诊断面板用）：开关 + 下次触发倒计时。
    info.expressionStatus += expressionDirector_.RandomIdle() ? " / 随机表情：开" : " / 随机表情：关";
    info.expressionSummary = "预设 " + std::to_string(expressionDirector_.Presets().size()) +
                            " / 通道 " + std::to_string(expressionDirector_.ChannelCount()) +
                            " / 当前 " + (expressionDirector_.ActivePreset().empty()
                                              ? "自定义" : expressionDirector_.ActivePreset());

    // 需求 4：VRM 动作识别画像（待机 / 基础动作 / 骨骼 / 动画 / 弹簧骨）。
    info.motionSummary = AnalyzeVrmCapabilities(capabilities_).Summary();

    const bool meshOk = !mesh_.indices.empty() && !mesh_.materials.empty();
    info.renderingOk = loaded_ && gpuReady_ && meshOk && info.glError == 0;
    if (!loaded_) {
        info.renderStatus = "未加载模型";
    } else if (!gpuReady_) {
        info.renderStatus = "等待首次渲染建立 GPU 资源";
    } else if (!meshOk) {
        info.renderStatus = "网格为空，无法渲染";
    } else if (info.glError != 0) {
        info.renderStatus = "GL 错误码 " + std::to_string(info.glError);
    } else {
        info.renderStatus = "正常渲染";
    }
    return info;
}

}  // namespace ppet::vrm
