// PPet - C++ 移植版
// VRM 运行时更新：动画 / 待机 / 视线 / 眨眼 / 弹簧骨 / 蒙皮矩阵（US-010 从 VrmModel.cpp 切分）。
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

void VrmModel::Update(const RenderContext& ctx) {
    if (!loaded_) return;

    float dt = ctx.deltaTime;
    if (!(dt > 0.0f) || dt > 0.1f) dt = 1.0f / 60.0f;  // 防止切后台回来时动画跳变

    // 行为状态机 / 交互累积器推进：跨帧状态与触摸窗口过期都在这里驱动。
    behavior_.Tick(dt);
    touchAccum_.Tick(dt);

    // 复位骨骼，避免上一帧的变换累积。
    for (Bone& bone : mesh_.bones) bone.currentLocal = bone.localBindPose;

    // 每帧重置动作头部转角：即使有 glTF 动画（UpdateIdle 提前返回）也不会
    // 把上一帧的动作占用量带给凝视预算。
    motionHeadTurn_ = 0.0f;

    UpdateAnimation(dt);
    UpdateIdle(dt);
    UpdateGaze(ctx, dt);

    // 先算一次世界矩阵：弹簧骨需要父骨骼的世界坐标。
    UpdateSkinningMatrices();
    UpdateSpringBones(dt);
    UpdateSkinningMatrices();

    // 触摸表情临时叠层到点回落：0.2s 淡出回用户当前表情（不动预设/保护期）。
    if (touchExpressionTimer_ > 0.0f) {
        touchExpressionTimer_ -= dt;
        if (touchExpressionTimer_ <= 0.0f) {
            touchExpressionTimer_ = 0.0f;
            expressionDirector_.ClearMotionWeights();
        }
    }

    // 表情调度：预设/过渡 + 自动眨眼（独立叠层） + 动作表情临时叠层，
    // 全部由 ExpressionDirector 统一计算，结果同步进 expressionWeights_，
    // 再由 UpdateMorphWeights 写成 morph 顶点变形。
    expressionDirector_.Tick(dt);
    if (expressionWeights_.size() == expressionDirector_.Weights().size()) {
        const std::vector<float>& w = expressionDirector_.Weights();
        for (std::size_t i = 0; i < expressionWeights_.size(); ++i) {
            expressionWeights_[i] = w[i];
        }
    }
    // 待机眯眼叠层：打盹（Gesture::Dozing）时 eyeSquint > 0，叠加到 blink 表情，
    // 与自动眨眼取较大值（不覆盖）。这让 IdlePose 的 eyeSquint 字段真正生效，
    // 而不只是程序化待机里的一个占位值。
    const float squint = idlePose_.eyeSquint;
    if (squint > 0.0f) {
        for (std::size_t i = 0; i < mesh_.expressions.size() && i < expressionWeights_.size(); ++i) {
            const SkinnedMesh::Expression& expr = mesh_.expressions[i];
            if (expr.category != "blink" && expr.name != "blink") continue;
            if (squint > expressionWeights_[i]) expressionWeights_[i] = squint;
        }
    }
    // 口型叠加：元音表情权重加在当前表情之上（取较大值而不是相加，
    // 避免同一通道上两次叠加超过 1 造成形变过度）。
    for (std::size_t i = 0; i < expressionWeights_.size() && i < mouthOverlay_.size(); ++i) {
        const float mouth = mouthOverlay_[i];
        if (mouth <= 0.0f) continue;
        expressionWeights_[i] = std::max(expressionWeights_[i], mouth);
    }
    UpdateMorphWeights();
}

void VrmModel::UpdateAnimation(float dt) {
    // 依据调度决策选源：选中的是 VRMA 源时播 VRMA 通道，否则播内嵌 glTF 通道。
    // 没有 VRMA（vrmaSourceIndex_ < 0）时决策不可能指向它，天然回退到内嵌，
    // 保持原有无 VRMA 模型的行为完全不变。
    const VrmMotionDecision decision = motionDirector_.Select(behavior_.State());
    const bool playVrma = decision.useExternal && decision.sourceIndex == vrmaSourceIndex_ &&
                          vrmaSourceIndex_ >= 0 && !vrmaChannels_.empty();
    vrmaActive_ = playVrma;

    std::vector<AnimChannel>& channels = playVrma ? vrmaChannels_ : animChannels_;
    float& time = playVrma ? vrmaTime_ : animTime_;
    const float duration = playVrma ? vrmaDuration_ : animDuration_;

    if (channels.empty()) return;
    time += dt;
    if (duration > 0.0f) {
        // 待机动画循环播放。
        time = std::fmod(time, duration);
        if (time < 0.0f) time += duration;
    }

    std::vector<float> sampled;
    for (const AnimChannel& channel : channels) {
        if (channel.bone < 0 || static_cast<std::size_t>(channel.bone) >= mesh_.bones.size()) {
            continue;
        }
        if (channel.components <= 0) continue;

        sampled.assign(static_cast<std::size_t>(channel.components), 0.0f);
        SampleChannel(channel, time, sampled.data());

        if (channel.path == 3) {
            // morph 权重通道。
            for (const NodeMorphRange& range : nodeMorphRanges_) {
                if (range.node != channel.node) continue;
                for (int i = 0; i < range.count; ++i) {
                    const int morph = range.base + i;
                    if (morph < 0 || static_cast<std::size_t>(morph) >= animMorphWeights_.size()) {
                        continue;
                    }
                    if (i < static_cast<int>(sampled.size())) {
                        animMorphWeights_[static_cast<std::size_t>(morph)] =
                            Clamp(sampled[static_cast<std::size_t>(i)], 0.0f, 1.0f);
                    }
                }
            }
            continue;
        }

        // TRS 通道：以节点原始的 TRS 为基准，用动画值覆盖对应分量后重新合成。
        Bone& bone = mesh_.bones[static_cast<std::size_t>(channel.bone)];
        const GltfNode& node = doc_->Nodes()[static_cast<std::size_t>(nodeOfBone_[static_cast<std::size_t>(channel.bone)])];
        Vec3 translation = node.translation;
        Vec3 scale = node.scale;
        Vec4 rotation = node.rotation;
        if (channel.path == 0 && sampled.size() >= 3) {
            translation = Vec3(sampled[0], sampled[1], sampled[2]);
        } else if (channel.path == 1 && sampled.size() >= 4) {
            rotation = Vec4(sampled[0], sampled[1], sampled[2], sampled[3]);
        } else if (channel.path == 2 && sampled.size() >= 3) {
            scale = Vec3(sampled[0], sampled[1], sampled[2]);
        } else {
            continue;
        }
        Mat4 local = Mat4::Translation(translation) * QuaternionToMat4(rotation) *
                     Mat4::Scale(scale);
        // 骨骼链根（父骨骼为 -1）的局部变换在契约里被直接当作世界矩阵使用，
        // 所以必须补上「模型朝向变换 * 父节点全局变换」这一段前缀，
        // 否则播放动画时链根会丢掉模型朝向变换，整个模型会转半圈。
        if (bone.parent < 0 &&
            static_cast<std::size_t>(channel.bone) < boneModelPrefix_.size()) {
            local = boneModelPrefix_[static_cast<std::size_t>(channel.bone)] * local;
        }
        bone.currentLocal = local;
    }
}

void VrmModel::UpdateIdle(float dt) {
    // 内置骨骼动作（触摸反馈：点头 / 摇头 / 挥手）始终 Tick，不因存在外部
    // 待机动画（glTF / VRMA）而短路——有动画的模型触摸时也应能播动作。
    // 随机待机调度在有外部动画源时关闭，避免小动作叠加到外部动画上。
    boneMotion_.SetRandomEnabled(!motionDirector_.UseExternalIdle(behavior_.State()));
    model::BonePose bonePose;
    boneMotion_.Tick(dt, bonePose);
    ApplyBoneMotion(bonePose);

    // 外部待机动画源（glTF / VRMA）优先：程序化待机让位（回退链）。
    if (motionDirector_.UseExternalIdle(behavior_.State())) return;

    idleTime_ += dt;
    idleYaw_ = std::sin(idleTime_ * kIdleSwaySpeed) * kIdleSwayYawAmp;
    idlePitch_ = std::sin(idleTime_ * kIdleBreathSpeed) * kIdleSwayPitchAmp;

    // 程序化待机：呼吸 / 重心 / 头部 / 手臂 / 随机小动作。
    idlePose_ = idleAnimator_.Tick(dt);

    // 行为状态机输出的待机幅度倍率：挂起 / 反应 / 交互中压低基础微摆，
    // 既避免与触摸动作叠加成「抽搐」，也让安静模式真正安静。
    const float idleScale = behavior_.IdleMasterScale();
    if (idleScale < 1.0f) {
        idlePose_.spinePitch *= idleScale;
        idlePose_.spineYaw *= idleScale;
        idlePose_.spineRoll *= idleScale;
        idlePose_.spineLift *= idleScale;
        idlePose_.chestScale *= idleScale;
        idlePose_.headPitch *= idleScale;
        idlePose_.headYaw *= idleScale;
        idlePose_.headRoll *= idleScale;
        idlePose_.leftArmPitch *= idleScale;
        idlePose_.leftArmRoll *= idleScale;
        idlePose_.rightArmPitch *= idleScale;
        idlePose_.rightArmRoll *= idleScale;
        idlePose_.leftForearmPitch *= idleScale;
        idlePose_.rightForearmPitch *= idleScale;
        idlePose_.leftLegLift *= idleScale;
        idlePose_.rightLegLift *= idleScale;
        idlePose_.weightShift *= idleScale;
        idlePose_.eyeSquint *= idleScale;
    }
    idleYaw_ *= idleScale;
    idlePitch_ *= idleScale;

    // 窗口坐姿（缺陷 4）：Sitting 状态下叠加一个恒定的坐姿姿态（屈腿 + 上身
    // 略前倾 + 头略低），与程序化待机微摆相加。放在 idleScale 缩放之后，保证
    // 坐姿偏移不会被「待机幅度倍率」压低——这是有意的姿态，不是待机微摆。
    if (behavior_.State() == model::BehaviorState::Sitting) {
        idlePose_.spinePitch += 0.08f;   // 上身略前倾（约 4.6°）
        idlePose_.headPitch += 0.05f;    // 头略低（约 2.9°）
        idlePose_.leftLegLift += 0.25f;  // 屈腿前伸（约 14°，模拟坐姿）
        idlePose_.rightLegLift += 0.25f;
    }

    const model::IdlePose& pose = idlePose_;

    auto boneAt = [&](int index) -> Bone* {
        if (index < 0 || static_cast<std::size_t>(index) >= mesh_.bones.size()) return nullptr;
        return &mesh_.bones[static_cast<std::size_t>(index)];
    };

    // --- 躯干：重心转移 + 呼吸 ---
    if (Bone* hips = boneAt(bodyBone_)) {
        const Mat4 rot = Mat4::RotationY(pose.spineYaw + idleYaw_) *
                         Mat4::RotationX(pose.spinePitch + idlePitch_) *
                         Mat4::RotationZ(pose.spineRoll);
        hips->currentLocal = hips->currentLocal * rot;
    }
    if (Bone* spine = boneAt(spineBone_)) {
        const Mat4 rot = Mat4::RotationY(pose.spineYaw * 0.4f) *
                         Mat4::RotationX(pose.spinePitch * 0.4f) *
                         Mat4::RotationZ(pose.spineRoll * 0.4f);
        spine->currentLocal = spine->currentLocal * rot;
    }
    // --- 胸腔：呼吸缩放 ---
    if (Bone* chest = boneAt(chestBone_)) {
        const float s = 1.0f + pose.chestScale;
        chest->currentLocal = chest->currentLocal * Mat4::Scale(Vec3(s, s, s));
    }
    // --- 手臂：自然下垂 + 待机小幅摆动 ---
    // VRM 规范要求 T-pose 绑定（手臂水平平举），不修正的话桌宠永远举着双手。
    // 与 PMX 后端同一套几何约定：左臂(+φ)、右臂(-φ) 让手臂向下垂。
    // 骨骼动作播放期间按 Weight() 让位，动作淡出后平滑回归自然姿态。
    constexpr float kDeg2Rad = 3.14159265358979323846f / 180.0f;
    const float restDrop =
        armRestDropDeg_ * kDeg2Rad * (1.0f - std::clamp(boneMotion_.Weight(), 0.0f, 1.0f));
    if (Bone* arm = boneAt(leftUpperArmBone_)) {
        arm->currentLocal = arm->currentLocal * Mat4::RotationX(pose.leftArmPitch) *
                            Mat4::RotationZ(pose.leftArmRoll + restDrop);
    }
    if (Bone* arm = boneAt(rightUpperArmBone_)) {
        arm->currentLocal = arm->currentLocal * Mat4::RotationX(pose.rightArmPitch) *
                            Mat4::RotationZ(pose.rightArmRoll - restDrop);
    }
    if (Bone* fore = boneAt(leftLowerArmBone_)) {
        fore->currentLocal = fore->currentLocal * Mat4::RotationX(pose.leftForearmPitch);
    }
    if (Bone* fore = boneAt(rightLowerArmBone_)) {
        fore->currentLocal = fore->currentLocal * Mat4::RotationX(pose.rightForearmPitch);
    }
    // --- 腿：重心转移时支撑腿略微屈曲 ---
    if (Bone* leg = boneAt(leftUpperLegBone_)) {
        leg->currentLocal = leg->currentLocal * Mat4::RotationX(pose.leftLegLift);
    }
    if (Bone* leg = boneAt(rightUpperLegBone_)) {
        leg->currentLocal = leg->currentLocal * Mat4::RotationX(pose.rightLegLift);
    }
}

void VrmModel::ApplyBoneMotion(const model::BonePose& pose) {
    // 动作占用的头部转角在 Update() 每帧开头已归零，这里只做累加。
    if (pose.entries.empty()) return;

    auto boneAt = [&](int index) -> Bone* {
        if (index < 0 || static_cast<std::size_t>(index) >= mesh_.bones.size()) return nullptr;
        return &mesh_.bones[static_cast<std::size_t>(index)];
    };

    constexpr float kDeg2Rad = 3.14159265358979323846f / 180.0f;
    for (const model::BonePose::Entry& entry : pose.entries) {
        // 内置动作转头时记录幅度（度 -> 弧度），供凝视预算让位。
        // 向量的三个分量是不同轴的转角，取合角度上限的保守估计。
        if (entry.bone == "head") {
            const float magnitude =
                std::sqrt(entry.pitch * entry.pitch + entry.yaw * entry.yaw +
                          entry.roll * entry.roll) * kDeg2Rad;
            motionHeadTurn_ = std::max(motionHeadTurn_, magnitude);
        }
    }

    for (const model::BonePose::Entry& entry : pose.entries) {
        // 动作里的骨骼名是「角色名」（head / leftArm / ...），
        // 这里映射到 VRM 的 humanoid 骨骼。
        int index = -1;
        if (entry.bone == "head") {
            index = headBone_;
        } else if (entry.bone == "spine") {
            index = spineBone_;
        } else if (entry.bone == "chest") {
            index = chestBone_;
        } else if (entry.bone == "leftArm") {
            index = leftUpperArmBone_;
        } else if (entry.bone == "rightArm") {
            index = rightUpperArmBone_;
        } else if (entry.bone == "leftForearm") {
            index = leftLowerArmBone_;
        } else if (entry.bone == "rightForearm") {
            index = rightLowerArmBone_;
        }
        Bone* bone = boneAt(index);
        if (bone == nullptr) continue;

        // 骨骼动作的角度单位是度，这里转成弧度（kDeg2Rad 见函数开头）。
        const Mat4 rot = Mat4::RotationY(entry.yaw * kDeg2Rad) *
                         Mat4::RotationX(entry.pitch * kDeg2Rad) *
                         Mat4::RotationZ(entry.roll * kDeg2Rad);
        bone->currentLocal = bone->currentLocal * rot;
    }
}

void VrmModel::SetMaxTrackingAngle(float degrees) {
    maxTrackingAngleDeg_ = ClampTrackingAngle(degrees);
}

void VrmModel::UpdateGaze(const RenderContext& ctx, float dt) {
    if (ctx.HasCursorTarget()) {
        // localCursor 已归一化到 [-1, 1]，y 向上为正（OpenGL 约定）。
        const float x = Clamp(ctx.localCursor.x, -1.0f, 1.0f);
        const float y = Clamp(ctx.localCursor.y, -1.0f, 1.0f);
        // 【Q5】上限取「配置角度」与「模型 lookAt.rangeMap」的较小值：
        // 既让滑块生效（调小明显变窄），又不会把头扭到模型设计之外。
        // pitch 沿用模型自身的 yaw:pitch 比例。
        const float ratio = lookYawLimit_ > 0.0001f
                                ? lookPitchLimit_ / lookYawLimit_
                                : 0.5f;
        const GazeLimits limits =
            ResolveGazeLimits(maxTrackingAngleDeg_, ratio, lookYawLimit_);
        targetGazeYaw_ = x * limits.yawRad;
        // RotationX(正角) 会让模型朝向从 +Z 偏向 -Y（即低头），
        // 所以「向上看」需要负角度。
        targetGazePitch_ = -y * limits.pitchRad;
        gazeFollow_.SetAim(targetGazeYaw_, targetGazePitch_);
    } else {
        targetGazeYaw_ = 0.0f;
        targetGazePitch_ = 0.0f;
        gazeFollow_.ClearAim();
    }

    // 内置动作占用的头部转角：凝视只用剩余预算，避免与点头/摇头抢同一根骨骼。
    gazeFollow_.SetMotionHeadTurn(motionHeadTurn_);

    // 凝视自然化：目标指数平滑 + 均匀 ramp 起停 + 鼠标静止休眠 + NaN 防御。
    // VRM 后端把 weight 设为 1.0，让「最大偏转角」滑块与最终头部转角一一对应；
    // 模型 lookAt 上限已在 targetGazeYaw_ 里钳过，这里不会再扭过头。
    const model::GazeFollow::Output gaze = gazeFollow_.Tick(dt);
    gazeYaw_ = gaze.yaw;
    gazePitch_ = gaze.pitch;

    // 视线追踪统一用骨骼方式驱动（VRM lookAt.type == "expression" 的模型同样适用），
    // 找不到对应骨骼时直接跳过（优雅降级）。
    //
    // 头部朝向 = 视线追踪 + 程序化待机的头部微摆（两者相加）。
    const model::IdlePose& pose = idlePose_;
    if (headBone_ >= 0 && static_cast<std::size_t>(headBone_) < mesh_.bones.size()) {
        Bone& bone = mesh_.bones[static_cast<std::size_t>(headBone_)];
        bone.currentLocal = bone.currentLocal * Mat4::RotationY(gazeYaw_ + pose.headYaw) *
                            Mat4::RotationX(gazePitch_ + pose.headPitch) *
                            Mat4::RotationZ(pose.headRoll);
    }
    // 眼球：在头部转过的基础上再补一点额外转动（与 PMX 后端一致）。
    const float eyeYaw = gazeYaw_ + pose.headYaw * 0.35f;
    const float eyePitch = gazePitch_ + pose.headPitch * 0.35f;
    if (leftEyeBone_ >= 0 && static_cast<std::size_t>(leftEyeBone_) < mesh_.bones.size()) {
        Bone& bone = mesh_.bones[static_cast<std::size_t>(leftEyeBone_)];
        bone.currentLocal = bone.currentLocal * Mat4::RotationY(eyeYaw) *
                            Mat4::RotationX(eyePitch);
    }
    if (rightEyeBone_ >= 0 && static_cast<std::size_t>(rightEyeBone_) < mesh_.bones.size()) {
        Bone& bone = mesh_.bones[static_cast<std::size_t>(rightEyeBone_)];
        bone.currentLocal = bone.currentLocal * Mat4::RotationY(eyeYaw) *
                            Mat4::RotationX(eyePitch);
    }
}

void VrmModel::UpdateBlink(float dt) {
    blinkTimer_ -= dt;
    if (blinkTimer_ <= 0.0f) {
        // 开始一次眨眼，并重新排定下一次的时间。
        blinking_ = true;
        blinkValue_ = 0.0f;
        // 伪随机：使用一个简单的线性同余序列，避免引入随机数引擎的状态。
        static unsigned int seed = 12345u;
        seed = seed * 1103515245u + 12345u;
        const float r = static_cast<float>((seed >> 16) & 0x7FFF) / 32767.0f;
        blinkTimer_ = kBlinkMinInterval + r * (kBlinkMaxInterval - kBlinkMinInterval) +
                      blinkDuration_;
    }
    float weight = 0.0f;
    if (blinking_) {
        blinkValue_ += dt / blinkDuration_;
        if (blinkValue_ >= 1.0f) {
            blinkValue_ = 0.0f;
            blinking_ = false;
        }
        // 闭眼再睁眼：用正弦曲线模拟眼皮的开合。
        weight = std::sin(blinkValue_ * kPi);
    }

    // 驱动 blink 表情。
    for (std::size_t i = 0; i < mesh_.expressions.size() && i < expressionWeights_.size(); ++i) {
        const SkinnedMesh::Expression& expr = mesh_.expressions[i];
        if (expr.category != "blink" && expr.name != "blink") continue;
        if (weight > expressionWeights_[i]) expressionWeights_[i] = weight;
    }
}

void VrmModel::UpdateSpringBones(float dt) {
    if (mesh_.springBones.empty() || springStates_.size() != mesh_.springBones.size()) return;

    // 按骨骼下标排序，保证父骨骼先于子骨骼更新
    // （子骨骼的锚点依赖父骨骼当帧的世界位置）。
    std::vector<std::size_t> order(springStates_.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [this](std::size_t a, std::size_t b) {
        return mesh_.springBones[a].boneIndex < mesh_.springBones[b].boneIndex;
    });

    for (const std::size_t index : order) {
        const SkinnedMesh::SpringBone& def = mesh_.springBones[index];
        SpringState& state = springStates_[index];
        const int boneIndex = def.boneIndex;
        if (boneIndex < 0 || static_cast<std::size_t>(boneIndex) >= mesh_.bones.size()) continue;
        Bone& bone = mesh_.bones[static_cast<std::size_t>(boneIndex)];

        // 锚点：父骨骼的原点。
        Vec3 anchor(0.0f, 0.0f, 0.0f);
        Mat4 anchorWorld = Mat4::Identity();
        if (def.parentBoneIndex >= 0 &&
            static_cast<std::size_t>(def.parentBoneIndex) < mesh_.bones.size()) {
            anchorWorld = mesh_.bones[static_cast<std::size_t>(def.parentBoneIndex)].world;
            anchor = anchorWorld.TransformPoint(Vec3(0.0f, 0.0f, 0.0f));
        }

        // VRM 规范的 verlet 积分（抽成纯函数以便单测，见 SpringIntegrator.hpp）。
        // 旧实现有三处错误导致「没有自然物理效果」：惯性乘反了 dragForce、
        // 完全没有 stiffness 回正力、重力误乘 dt²。此处一次性修正。
        SpringIntegratorParams params;
        params.stiffness = def.stiffness;
        params.dragForce = def.dragForce;
        params.gravityPower = def.gravityPower;
        params.hitRadius = def.hitRadius;
        params.gravityDir = state.gravityDir;
        params.restDirection = state.restDirection;
        params.anchor = anchor;
        params.restLength = state.restLength;

        const Vec3 current = state.position;
        const Vec3 previous = state.previous;
        state.position = SpringIntegrate(current, previous, params, dt);
        state.previous = current;

        // 碰撞球约束：对每个关联球做推出，避免头发/裙摆穿过身体。
        for (const SpringColliderSphere& sphere : state.colliders) {
            if (sphere.radius <= 0.0f) continue;
            const Vec3 fromCollider = state.position - sphere.center;
            const float distance = Length(fromCollider);
            const float minDistance = sphere.radius + def.hitRadius;
            if (distance < minDistance && distance > kEpsilon) {
                state.position = sphere.center + fromCollider * (minDistance / distance);
            }
        }
        // 兼容：没有关联球但保留旧单球字段时（例如测试手工构造），仍处理一次。
        if (state.colliders.empty() && def.colliderRadius > 0.0f) {
            const Vec3 fromCollider = state.position - def.colliderCenter;
            const float distance = Length(fromCollider);
            const float minDistance = def.colliderRadius + def.hitRadius;
            if (distance < minDistance && distance > kEpsilon) {
                state.position = def.colliderCenter + fromCollider * (minDistance / distance);
            }
        }

        // 把模拟结果写回骨骼：绕父骨骼旋转，使骨骼指向模拟位置。
        //
        // 基准必须用节点原始的局部变换（boneLocalBind_），
        // 不能用 bone.localBindPose——骨骼链根的 localBindPose 是
        // 「模型空间的全局变换」，语义完全不同，会把偏移方向算错。
        if (bone.parent < 0 ||
            static_cast<std::size_t>(boneIndex) >= boneLocalBind_.size()) {
            // 骨骼链根没有父骨骼，锚点与旋转基准都不成立，跳过模拟。
            continue;
        }
        const Mat4& baseLocal = boneLocalBind_[static_cast<std::size_t>(boneIndex)];
        const Vec3 bindDirection = Vec3(baseLocal.At(0, 3), baseLocal.At(1, 3),
                                         baseLocal.At(2, 3));
        const Vec3 targetDirection = state.position - anchor;
        if (Length(bindDirection) > kEpsilon && Length(targetDirection) > kEpsilon) {
            // 目标方向转换到父骨骼的局部空间。
            const Mat4 anchorInverse = anchorWorld.Inverse();
            const Vec3 localDirection =
                Normalize(anchorInverse.TransformDirection(targetDirection));
            const Mat4 rotation = RotationBetween(Normalize(bindDirection), localDirection);
            bone.currentLocal = rotation * baseLocal;
            // 更新世界矩阵，后面的子骨骼才能拿到正确的父骨骼位置。
            bone.parentWorld = anchorWorld;
            bone.world = anchorWorld * bone.currentLocal;
        }
    }
}

void VrmModel::BindExpressionDirector() {
    if (mesh_.expressions.empty()) return;
    std::vector<std::string> channels;
    channels.reserve(mesh_.expressions.size());
    for (const SkinnedMesh::Expression& expr : mesh_.expressions) {
        channels.push_back(expr.name);
    }
    expressionDirector_.Bind(channels, &expressionBinary_);
    // 口型叠加层与表情通道一一对应（初始全 0，即不张嘴）。
    mouthOverlay_.assign(mesh_.expressions.size(), 0.0f);
}

void VrmModel::UpdateMorphWeights() {
    if (mesh_.morphs.empty()) return;
    std::vector<float> weights(mesh_.morphs.size(), 0.0f);

    // 表情驱动的权重。
    for (std::size_t i = 0; i < mesh_.expressions.size() && i < expressionWeights_.size(); ++i) {
        float value = expressionWeights_[i];
        if (value <= 0.0f) continue;
        // 二元表情（VRM 1.0 的 isBinary，例如 blink）只有开 / 关两种状态，
        // 直接线性插值会让眼皮半睁半闭，看起来很假，所以量化成 0 / 1。
        if (i < expressionBinary_.size() && expressionBinary_[i] != 0) {
            value = value >= 0.5f ? 1.0f : 0.0f;
        }
        for (const auto& binding : mesh_.expressions[i].bindings) {
            if (binding.first < 0 || static_cast<std::size_t>(binding.first) >= weights.size()) {
                continue;
            }
            const float weight = Clamp(value * binding.second, 0.0f, 1.0f);
            weights[static_cast<std::size_t>(binding.first)] =
                std::max(weights[static_cast<std::size_t>(binding.first)], weight);
        }
    }
    // 动画通道的权重优先。
    for (std::size_t i = 0; i < animMorphWeights_.size() && i < weights.size(); ++i) {
        if (animMorphWeights_[i] > 0.0f) weights[i] = animMorphWeights_[i];
    }

    if (weights != morphWeights_) {
        morphWeights_ = weights;
        morphDirty_ = true;
    }
    if (!morphDirty_) return;

    // 顶点数据需要重新上传（渲染层的 SkinnedMeshRenderer 只接受静态顶点缓冲）。
    mesh_.vertices = baseVertices_;
    ApplyMorphs(mesh_, morphWeights_, mesh_.vertices);
    if (gpuReady_) {
        renderer_.Upload(mesh_);
        uploadedMorphWeights_ = morphWeights_;
        morphDirty_ = false;
    }
}

void VrmModel::UpdateSkinningMatrices() {
    skinningMatrices_.clear();
    ComputeSkinningMatrices(mesh_, skinningMatrices_);
}

}  // namespace ppet::vrm
