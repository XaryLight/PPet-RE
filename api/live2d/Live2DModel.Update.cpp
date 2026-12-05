// PPet - C++ 移植版
// Live2D 参数栈提交：物理 / 视线 / 眨眼 / 呼吸 / 动作 / 口型（US-011 从 Live2DModel.cpp 切分）。
#include <api/live2d/Live2DModel.hpp>
#include <api/live2d/Live2DModelDetail.hpp>

#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <vector>

#include <src/tools/core/FileIO.hpp>
#include <src/tools/core/Log.hpp>
#include <api/live2d/CubismRenderPlan.hpp>
#include <api/live2d/Live2DFrame.hpp>
#include <api/live2d/MotionQueue.hpp>
#include <api/live2d/PartOpacityPlan.hpp>
#include <src/tools/render/RenderUtils.hpp>
#include <src/tools/model/MotionRecognizer.hpp>

namespace ppet::live2d {

using namespace ppet::live2d::detail;

void Live2DModel::ApplyPhysics(float deltaTime) {
    if (!impl_ || !impl_->model) return;
    if (impl_->physics.Empty()) return;
    if (impl_->physicsParams.empty()) return;

    // 1) 从 Cubism 读入当前参数值（动作 / 视线 / 呼吸已写入的值）。
    for (auto& kv : impl_->physicsParams) {
        const auto it = impl_->physicsParamIndex.find(kv.first);
        if (it == impl_->physicsParamIndex.end()) continue;
        kv.second = cubism::ParameterValue(impl_->model, it->second);
    }

    // 2) 推进物理（摆锤解算），结果写回 params。
    impl_->physics.Evaluate(deltaTime, impl_->physicsParams);

    // 3) 写回 Cubism。
    //
    // 缺陷 2.2.4：Evaluate 已按 weight 把物理结果混入 params 的当前值
    // （它->second = cur*(1-w) + scaled*w，见 Live2DPhysics.cpp），即 kv.second
    // 已经是「物理混合后的最终值」。早期这里又把它加到 Cubism 当前值上，
    // 得到 cur*(2-w)+scaled*w，头部/头发姿态被物理二次污染。
    // 正确做法：直接把混合后的值写回一次（覆盖），不再叠加。
    // 因为第 1 步读进来的 cur 就含动作/视线写好的值，weight<1 时它仍按
    // (1-w) 比例保留，「动作姿势」与「物理惯性」依旧共存。
    for (const auto& kv : impl_->physicsParams) {
        const auto it = impl_->physicsParamIndex.find(kv.first);
        if (it == impl_->physicsParamIndex.end()) continue;
        const int index = it->second;
        float minValue = -1.0f;
        float maxValue = 1.0f;
        const bool hasRange = cubism::ParameterRange(impl_->model, index, minValue, maxValue);
        float value = kv.second;  // Evaluate 产出的最终混合值，直接覆盖，不再叠加
        if (hasRange) {
            value = Clamp(value, minValue, maxValue);
        }
        cubism::SetParameterValue(impl_->model, index, value);
    }
}

void Live2DModel::ApplyIdleFaces(float deltaTime) {
    if (!impl_ || !impl_->model) return;
    if (faceParamIndex_.empty()) return;

    const std::vector<IdleFaces::Face> faces = idleFaces_.Tick(deltaTime);
    for (const IdleFaces::Face& face : faces) {
        const auto it = faceParamIndex_.find(face.name);
        if (it == faceParamIndex_.end() || it->second < 0) continue;
        const int index = it->second;
        // 叠加而不是覆盖：模型自己的待机动作（如眉毛动画）必须保留。
        float value = cubism::ParameterValue(impl_->model, index) + face.weight;
        float minValue = -1.0f;
        float maxValue = 1.0f;
        if (cubism::ParameterRange(impl_->model, index, minValue, maxValue)) {
            value = Clamp(value, minValue, maxValue);
        } else {
            value = Clamp(value, -100.0f, 100.0f);
        }
        cubism::SetParameterValue(impl_->model, index, value);
    }
}

void Live2DModel::Update(const RenderContext& ctx) {
    if (!loaded_ || !impl_ || !impl_->model) return;

    const float dt = std::max(0.0f, ctx.deltaTime);

    // 每帧先复位到默认姿态，再依次叠加各层。否则动作结束后它写过的参数
    // 会一直停留在最后一帧（表情/手臂「卡住」），也不会随淡出平滑回落。
    cubism::ResetParametersToDefault(impl_->model);

    // 【部件不透明度】Core 不会自动还原上一帧写过的 part opacity，因此每帧
    // 先整体复位到 1.0，再由 UpdateMotion 按本帧动作的 PartOpacity 曲线把
    // 互斥姿势里不用的那套置 0。仅当模型确实含部件曲线时才做（零开销）。
    if (impl_->hasPartOpacityCurves) {
        cubism::ResetPartOpacities(impl_->model);
    }

    // 【顺序很重要】
    //   1) 眨眼 / 呼吸：模型自带的基础动作
    //   2) 动作（motion3.json）：模型的待机/互动动画
    //   3) 视线追踪：**必须放在动作之后**
    //   4) 物理（physics3.json）：头发/裙摆的惯性摆动
    //   5) 口型
    //
    // 视线追踪放在动作之前会被动作覆盖：几乎所有 Live2D 模型的待机动作
    // 都会动画 ParamAngleX / ParamAngleY（模型自己在摇头晃脑），
    // 于是「模型一直看鼠标」完全看不到。放在动作之后并采用**叠加**方式，
    // 就能做到「模型照常做自己的动作，同时眼睛跟着鼠标看」。
    //
    // 物理放在视线之后：物理的输入通常是头部/身体角度参数
    // （ParamAngleX / ParamBodyAngleX），必须等视线追踪把角度写进去，
    // 物理才能算出「头转到哪，头发就甩到哪」。
    ApplyEyeBlink(dt);
    ApplyBreathing(dt);
    UpdateMotion(dt);
    ApplyTracking(ctx, dt);
    ApplyIdleFaces(dt);
    ApplyPhysics(dt);
    ApplyMouth(dt);

    // 依据参数重算顶点。
    cubism::UpdateModel(impl_->model);
}

void Live2DModel::ApplyTracking(const RenderContext& ctx, float deltaTime) {
    if (!impl_ || !impl_->model) return;

    // 三通道视线：眼/头/身体各自以不同速度指数阻尼追向鼠标方向，
    // 且「回中」比「偏离」更快（参考 FULASKA 的 GazeChannels）。
    float targetX = 0.0f;
    float targetY = 0.0f;
    // 全局光标优先；不可用时回退到窗口内光标。
    // 没有这一步，在「未开启全屏追踪」或「平台不支持全局钩子」的环境里
    // 目标恒为 0，模型就完全不会看向鼠标——用户反馈的「眼睛追踪没有」。
    if (ctx.HasCursorTarget()) {
        targetX = Clamp(ctx.localCursor.x, -1.0f, 1.0f);
        targetY = Clamp(ctx.localCursor.y, -1.0f, 1.0f);
    }
    const GazeChannels::Channels g = gaze_.Tick(deltaTime, targetX, targetY);

    // 待机微摆：常驻小幅晃动，叠加在视线基线之上（边说话边晃会被压低）。
    const IdleDirector::Sway sway = idleStage_.Tick(deltaTime, talkOpen_);

    // 追踪强度倍率（设置项）。0 = 完全不跟，1 = 默认，2 = 双倍。
    const float angle = maxTrackingAngle_ * trackingStrength_;

    // 【2.2.6】用 Stage 的分层参数栈统一累积「视线(L1) + 待机微摆(L3)」的加性
    // 贡献，Commit 后一次写回。原先是每处各自「读当前值 + offset + 钳制 + 写回」，
    // 现在层序与 Add 模式由 ParameterStack 管理。两次 Add 的累加结果与原来的
    // 「g.headX * angle + sway.headYaw」严格相等，钳制仍在同一最终值上做，
    // 因此视觉行为完全等价（本环境无真实 moc3 素材可做像素回归，故采用等价
    // 语义改写而非改变叠加顺序）。
    // key 用 Cubism 参数索引（稳定且唯一），避免每帧查参数名字符串。
    auto keyOf = [](int index) { return "p" + std::to_string(index); };
    paramStack_.Reset({});  // 空基线：只累积本层的加性增量
    auto writeAdd = [&](ParamLayer layer, int index, float delta) {
        if (index < 0) return;
        paramStack_.Write(layer, keyOf(index), delta, WriteMode::Add);
    };

    // 头部：追踪量(L1) + 待机微摆(L3) 叠加（模型自己的摇头动作保留）。
    writeAdd(ParamLayer::Gaze, paramAngleX_, g.headX * angle);
    writeAdd(ParamLayer::Idle, paramAngleX_, sway.headYaw);
    writeAdd(ParamLayer::Gaze, paramAngleY_, g.headY * angle);
    writeAdd(ParamLayer::Idle, paramAngleY_, sway.headPitch);
    // 身体(L1)：幅度最小，只做轻微跟随。
    writeAdd(ParamLayer::Gaze, paramBodyAngleX_, g.bodyX * angle);
    writeAdd(ParamLayer::Gaze, paramBodyAngleZ_, g.bodyX * angle);

    // 提交：按 L1..L3 层序合成（本帧仅 Gaze/Idle 两层有加性贡献）。
    paramStack_.Commit();

    // 通用的「当前值 + 偏移 + 钳制 + 写回」，供栈写回与无 range 回退共用。
    auto applyOffset = [&](int index, float offset) {
        if (index < 0) return;
        float minValue = -1.0f;
        float maxValue = 1.0f;
        const bool hasRange = cubism::ParameterRange(impl_->model, index, minValue, maxValue);
        float value = cubism::ParameterValue(impl_->model, index) + offset;
        if (hasRange) {
            value = Clamp(value, minValue, maxValue);
        } else {
            value = Clamp(value, -100.0f, 100.0f);
        }
        cubism::SetParameterValue(impl_->model, index, value);
    };
    // 从参数栈取该参数的本帧总增量并写回。
    auto add = [&](int index) {
        if (index < 0) return;
        const auto& deltas = paramStack_.Values();
        const auto it = deltas.find(keyOf(index));
        if (it != deltas.end()) applyOffset(index, it->second);
    };

    // 头部：从栈写回（L1 视线 + L3 待机微摆已累积）。
    add(paramAngleX_);
    add(paramAngleY_);
    // 身体：同样从栈写回。
    add(paramBodyAngleX_);
    add(paramBodyAngleZ_);
    // 眼球：始终跟随鼠标，这是「眼睛追踪」最直观的体现。
    //
    // 眼球参数与头部角度参数的**量纲不同**：
    //   · ParamAngleX 是「度」（典型范围 -30..30）；
    //   · ParamEyeBallX 是「归一化方向」（典型范围 -1..1）。
    // 早期实现对两者用同一个 angle，导致眼球被写到 ±30 再被钳到 ±1，
    // 眼睛看起来是「一直斜着看一个角落」而不是跟着鼠标转。
    // 这里按参数自身的范围换算，保证眼球扫过完整的可视角度。
    auto addNormalized = [&](int index, float normalized) {
        if (index < 0) return;
        float minValue = -1.0f;
        float maxValue = 1.0f;
        const bool hasRange = cubism::ParameterRange(impl_->model, index, minValue, maxValue);
        if (!hasRange) {
            applyOffset(index, normalized);
            return;
        }
        // 把 [-1,1] 的方向映射到参数自身的 [min,max]。
        const float span = (maxValue - minValue) * 0.5f;
        const float center = (maxValue + minValue) * 0.5f;
        float value = cubism::ParameterValue(impl_->model, index) + center + normalized * span;
        value = Clamp(value, minValue, maxValue);
        cubism::SetParameterValue(impl_->model, index, value);
    };
    addNormalized(paramEyeBallX_, g.eyeX);
    addNormalized(paramEyeBallY_, g.eyeY);
}

void Live2DModel::ApplyEyeBlink(float deltaTime) {
    if (!impl_ || !impl_->model) return;
    if (paramEyeLOpen_ < 0 && paramEyeROpen_ < 0) return;

    blinkTimer_ -= deltaTime;
    if (blinkTimer_ <= 0.0f) {
        // 开始一次眨眼。
        blinking_ = true;
        blinkPhase_ = 0.0f;
        // 下次眨眼的等待时间：2.5 ~ 6.5 秒随机。
        std::uniform_real_distribution<float> dist(2.5f, 6.5f);
        blinkTimer_ = dist(rng_);
    }

    float openValue = 1.0f;
    if (blinking_) {
        // 一次眨眼约 0.2 秒：0.08 秒闭合，0.06 秒保持，0.06 秒睁开。
        blinkPhase_ += deltaTime;
        if (blinkPhase_ < 0.08f) {
            openValue = 1.0f - blinkPhase_ / 0.08f;
        } else if (blinkPhase_ < 0.14f) {
            openValue = 0.0f;
        } else if (blinkPhase_ < 0.20f) {
            openValue = (blinkPhase_ - 0.14f) / 0.06f;
        } else {
            openValue = 1.0f;
            blinking_ = false;
        }
        openValue = Clamp(openValue, 0.0f, 1.0f);
    }

    if (paramEyeLOpen_ >= 0) {
        cubism::SetParameterValue(impl_->model, paramEyeLOpen_, openValue);
    }
    if (paramEyeROpen_ >= 0) {
        cubism::SetParameterValue(impl_->model, paramEyeROpen_, openValue);
    }
}

void Live2DModel::ApplyBreathing(float deltaTime) {
    if (!impl_ || !impl_->model) return;

    // 呼吸：用一个缓慢的正弦驱动模型起伏。
    // 优先使用模型自带的 ParamBreath 参数；没有的话就给 ParamAngleY 加一个基线偏移。
    breathPhase_ += deltaTime * 1.6f;
    if (breathPhase_ > 2.0f * kPi) breathPhase_ -= 2.0f * kPi;

    const float breath = std::sin(breathPhase_);

    if (paramBreath_ >= 0) {
        float minValue = -1.0f;
        float maxValue = 1.0f;
        float value = breath;
        if (cubism::ParameterRange(impl_->model, paramBreath_, minValue, maxValue)) {
            value = Clamp(value, minValue, maxValue);
        }
        cubism::SetParameterValue(impl_->model, paramBreath_, value);
        return;
    }

    // 没有 ParamBreath 时，把呼吸叠到 ParamAngleY 上。
    // 注意：这里叠加的是「基线」，视线追踪每帧会重写 ParamAngleY，
    // 因此需要在视线追踪之后、呼吸之前写入，
    // 并且写入的是「视线角度 + 呼吸偏移」。
    if (paramAngleY_ >= 0) {
        const float current = cubism::ParameterValue(impl_->model, paramAngleY_);
        float minValue = -1.0f;
        float maxValue = 1.0f;
        float value = current + breath * 1.5f;
        if (cubism::ParameterRange(impl_->model, paramAngleY_, minValue, maxValue)) {
            value = Clamp(value, minValue, maxValue);
        }
        cubism::SetParameterValue(impl_->model, paramAngleY_, value);
    }
}

void Live2DModel::UpdateMotion(float deltaTime) {
    if (!impl_ || !impl_->model) return;

    // MotionDirector 负责「播放哪个动作、优先级、淡入淡出权重」：
    //   - 空闲时按冷却随机播放 Idle 组动作（待机循环）；
    //   - 用户点击时按命中区插入互动动作（可打断待机）；
    //   - 动作结束回落到待机。
    motionDirector_.Tick(deltaTime);

    // --- 待机随机表情 ---
    //
    // Live2D 的「表情」是表情类动作组，所以随机表情 = 随机播一个表情动作。
    // 播完停留几秒后由 MotionDirector 自己淡回待机循环。
    if (randomExpression_) {
        if (randomExpressionHold_ >= 0.0f) {
            randomExpressionHold_ -= deltaTime;
            if (randomExpressionHold_ <= 0.0f) randomExpressionHold_ = -1.0f;
        } else {
            randomExpressionTimer_ -= deltaTime;
            if (randomExpressionTimer_ <= 0.0f) {
                TriggerRandomExpression();
            }
        }
    }

    // 【官方 Framework 风格】队列返回本帧所有生效动作（含正在淡出的旧动作），
    // 按入队顺序依次采样曲线并叠加；后来的动作按 easing 权重覆盖前面的参数，
    // 因此动作切换是交叉淡入淡出，不会瞬间跳变。
    //
    // 权威依据：Framework/src/Motion/CubismMotionQueueManager.cpp::DoUpdateMotion
    //           与 CubismMotion.cpp::DoUpdateParameters 的
    //               v = sourceValue + (value - sourceValue) * paramWeight
    const std::vector<QueueBlend> blends = motionDirector_.Blends();

    // 【部件不透明度】本帧每个生效动作层对部件组的采样，稍后与默认姿势
    // 混合成最终不透明度。仅当模型含部件曲线时才收集（零开销）。
    std::vector<PartOpacityLayer> partLayers;
    if (impl_->hasPartOpacityCurves) partLayers.reserve(blends.size());

    for (const QueueBlend& blend : blends) {
        if (blend.motionIndex < 0 || blend.weight <= 0.0f) continue;
        if (blend.motionIndex >= static_cast<int>(impl_->motions.size())) continue;

        const Motion& motion = impl_->motions[static_cast<std::size_t>(blend.motionIndex)];
        std::vector<float> values;
        motion.Sample(blend.time, values);

        PartOpacityLayer partLayer;
        partLayer.weight = blend.weight;

        for (std::size_t i = 0; i < motion.curves.size() && i < values.size(); ++i) {
            const MotionCurve& curve = motion.curves[i];

            // motion3.json 的曲线还可作用于部件不透明度（Target="PartOpacity"
            // / 旧版 "Part"）：收集进本层，稍后混合成 part opacity 写回 Core，
            // 由 Core 传播到 drawable opacity 以隐藏互斥身体。
            if (IsPartOpacityTarget(curve.target)) {
                if (impl_->hasPartOpacityCurves && !curve.id.empty()) {
                    partLayer.samples.push_back({curve.id, values[i]});
                }
                continue;
            }
            if (curve.target != "Parameter") continue;
            const int index = cubism::FindParameter(impl_->model, curve.id);
            if (index < 0) continue;

            // 基线是**上一个动作写完之后**的当前值，因此多个动作在队列里自然叠加。
            const float base = cubism::ParameterValue(impl_->model, index);
            float value = base + (values[i] - base) * blend.weight;
            float minValue = -1.0f;
            float maxValue = 1.0f;
            if (cubism::ParameterRange(impl_->model, index, minValue, maxValue)) {
                value = Clamp(value, minValue, maxValue);
            }
            cubism::SetParameterValue(impl_->model, index, value);
        }

        if (impl_->hasPartOpacityCurves && !partLayer.samples.empty()) {
            partLayers.push_back(std::move(partLayer));
        }
    }

    // 把本帧的部件不透明度计划写进 Core。即使动作队列为空，也要以默认
    // 姿势（baseline）写入，保证静止时互斥身体只显示唯一一套。
    if (impl_->hasPartOpacityCurves) {
        const PartOpacityMap plan =
            BuildPartOpacityPlan(impl_->defaultPartOpacity, partLayers);
        for (const auto& [id, value] : plan) {
            auto it = impl_->partIndexByName.find(id);
            int index = (it != impl_->partIndexByName.end()) ? it->second : -1;
            if (index < 0) {
                // 少数部件只出现在个别动作曲线里、不在默认姿势中：按需解析并缓存。
                index = cubism::FindPart(impl_->model, id);
                if (index < 0) continue;
                impl_->partIndexByName[id] = index;
            }
            cubism::SetPartOpacity(impl_->model, index, value);
        }
    }
}

void Live2DModel::ApplyMouth(float deltaTime) {
    if (!impl_ || !impl_->model) return;
    if (paramMouthOpenY_ < 0 && paramMouthForm_ < 0) return;

    // 平滑追向「说话开口度」，并叠加呼吸微动（参考 FULASKA 的 MouthDirector）。
    const std::pair<float, float> out = mouthStage_.Tick(deltaTime, talkOpen_);
    auto set = [&](int index, float value) {
        if (index < 0) return;
        float minValue = -1.0f;
        float maxValue = 1.0f;
        if (cubism::ParameterRange(impl_->model, index, minValue, maxValue)) {
            value = Clamp(value, minValue, maxValue);
        }
        cubism::SetParameterValue(impl_->model, index, value);
    };
    set(paramMouthOpenY_, out.first);
    set(paramMouthForm_, out.second);
}

bool Live2DModel::SetLipSync(float open, float form) {
    talkOpen_ = std::clamp(open, 0.0f, 1.0f);
    mouthStage_.SetForm(form);
    return true;
}

float Live2DModel::RandomExpressionWait() {
    std::uniform_real_distribution<float> dist(8.0f, 20.0f);
    return dist(expressionRng_);
}

}  // namespace ppet::live2d
