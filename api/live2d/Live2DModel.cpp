// PPet - C++ 移植版
// Live2D 模型后端实现。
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



#include <GL/glew.h>

#include <api/live2d/CubismCore.hpp>
#include <api/live2d/Live2DManifest.hpp>
#include <api/live2d/Live2DPhysics.hpp>
#include <src/tools/render/RenderUtils.hpp>
#include <src/tools/model/MotionRecognizer.hpp>

namespace ppet::live2d {


// ---------------------------------------------------------------------------
// Impl：把「有状态的数据」收拢到一个结构里，避免头文件暴露实现细节。
// ---------------------------------------------------------------------------

;

// ---------------------------------------------------------------------------
// 构造 / 析构
// ---------------------------------------------------------------------------

Live2DModel::Live2DModel() : impl_(std::make_unique<Impl>()) {}

Live2DModel::~Live2DModel() {
    ReleaseGraphics();
    if (impl_ && impl_->model) {
        cubism::DestroyModel(impl_->model);
        impl_->model = nullptr;
    }
}

bool Live2DModel::IsLoaded() const { return loaded_; }

std::string Live2DModel::DisplayName() const { return displayName_; }

// ---------------------------------------------------------------------------
// 加载
// ---------------------------------------------------------------------------



















// ---------------------------------------------------------------------------
// 更新
// ---------------------------------------------------------------------------











bool Live2DModel::OnInteract(float nx, float ny) {
    if (!loaded_) return false;
    return motionDirector_.Interact(nx, ny);
}

std::vector<std::string> Live2DModel::MotionNames() const {
    std::vector<std::string> out;
    if (!impl_) return out;
    out.reserve(impl_->motionNames.size());
    // 同名动作加 #序号 后缀，保证每个名字都能被 action do 精确命中。
    std::map<std::string, int> seen;
    for (std::size_t i = 0; i < impl_->motionNames.size(); ++i) {
        std::string name = impl_->motionNames[i];
        if (name.empty()) name = "motion#" + std::to_string(i);
        const int nth = seen[name]++;
        if (nth > 0) name += "#" + std::to_string(nth);
        out.push_back(std::move(name));
    }
    return out;
}

bool Live2DModel::PlayMotion(const std::string& id) {
    if (!loaded_ || !impl_) return false;
    // 1) 精确匹配动作显示名（action list 里列出的名字）。
    const std::vector<std::string> names = MotionNames();
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (names[i] == id) {
            return motionDirector_.PlayMotionIndex(static_cast<int>(i), MotionPriority::Force,
                                                   names[i]);
        }
    }
    // 2) 按动作组名触发（组里多个动作时随机挑一个）。
    if (motionDirector_.PlayGroup(id, MotionPriority::Force)) return true;
    // 3) 宽松匹配：名字包含输入串即可（方便敲一半）。
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (names[i].find(id) != std::string::npos) {
            return motionDirector_.PlayMotionIndex(static_cast<int>(i), MotionPriority::Force,
                                                   names[i]);
        }
    }
    return false;
}

bool Live2DModel::StopMotion() {
    if (!loaded_) return false;
    motionDirector_.StopAll();
    return true;
}

bool Live2DModel::PlayRandomIdle() {
    // 需求 2：随机起一个待机动作。MotionDirector 内部按 idle 组随机挑、带冷却，
    // 因此「动一下停一下」的节奏由它把关，这里只负责触发。
    if (!loaded_) return false;
    return motionDirector_.PlayRandomIdle();
}

bool Live2DModel::TriggerTouch(const std::string& region) {
    // 需求 2：分区触摸。把区域换算成归一化坐标后交给 MotionDirector::Interact，
    // 由其按「命中区 -> 互动组」匹配（head/body/leg/left/right 与模型 HitArea 双向包含）。
    if (!loaded_) return false;
    const Vec2 p = NormalizedFromRegion(region);
    return motionDirector_.Interact(p.x, p.y);
}

void Live2DModel::ReloadRenderer() {
    if (!loaded_ || !impl_) return;
    // 释放全部 GPU 资源后重建纹理；program / VAO / 遮罩关系由下一帧
    // Render() 里的惰性重建路径自动恢复（官方 Framework 也是这个思路：
    // 渲染器与模型数据分离，重建渲染器不需要重新解析 moc3）。
    ReleaseGraphics();
    LoadTextures();
    impl_->masksResolved = false;
}

float Live2DModel::PreferredFrameAspect() const {
    if (!loaded_ || !impl_) return 0.0f;
    // 【需求 3】优先用「真实内容包围盒」的宽高比，而不是画布尺寸。
    // 画布 sizeInPixels 是导出画板，常留大量透明边；用户说的「真实像素
    // 2000x600 / 框 600x600 / 横向被截断」正是拿画布当取景框造成的。
    // 内容帧由 Load() 遍历可见部件顶点算出，反映实际出图范围。
    const float contentAspect = impl_->contentFrame.Aspect();
    if (contentAspect > 0.05f && contentAspect < 20.0f) return contentAspect;
    // 回退：模型异常（没有可见顶点）时仍用画布比例，保证不返回 0。
    const float w = impl_->canvas.sizeInPixels.x;
    const float h = impl_->canvas.sizeInPixels.y;
    if (w <= 1.0f || h <= 1.0f) return 0.0f;
    const float aspect = w / h;
    return (aspect > 0.05f && aspect < 20.0f) ? aspect : 0.0f;
}

std::vector<std::pair<std::string, std::string>> Live2DModel::RenderResources() const {
    std::vector<std::pair<std::string, std::string>> out;
    if (!impl_) return out;
    if (!impl_->manifest.mocPath.empty()) {
        out.emplace_back("moc3", impl_->manifest.mocPath);
    }
    for (const std::string& path : impl_->manifest.texturePaths) {
        out.emplace_back("texture", path);
    }
    if (!impl_->manifest.physicsPath.empty()) {
        out.emplace_back("physics3", impl_->manifest.physicsPath);
    }
    out.emplace_back("motions", std::to_string(impl_->motions.size()) + " 条动作");
    return out;
}





bool Live2DModel::SetExpressionPreset(const std::string& id) {
    // 通道 1：模型自带的表情类动作组（如 ExpHappy），效果最好，优先播放。
    if (motionDirector_.PlayGroup(id, MotionPriority::Expression)) return true;

    // 通道 2：参数级表情预设回退。
    // 大量模型（含实测的 nengdai_2）只有 ParamBrow* / ParamEye*Smile 等表情参数、
    // 完全没有表情动作组。此时必须走 IdleFaces 的参数预设，否则手动切换表情与
    // 控制台 expression <id> 对这些模型一律返回 false、画面毫无变化。
    // IdleFaces 允许「手动触发」独立于「待机随机表情」开关播放，因此这里
    // 即使随机表情被用户关掉，手动切换依然能生效。
    return idleFaces_.TriggerId(id);
}

void Live2DModel::SetRandomIdleExpression(bool enabled) {
    randomExpression_ = enabled;
    randomExpressionTimer_ = RandomExpressionWait();
    randomExpressionHold_ = -1.0f;
    // 参数级小表情同步开关。
    idleFaces_.SetEnabled(enabled);
}

void Live2DModel::SetTrackingStrength(float strength) {
    trackingStrength_ = Clamp(strength, 0.0f, 3.0f);
}

void Live2DModel::SetMaxTrackingAngle(float degrees) {
    // 与 AppConfig 的合法范围一致（0..90）。越界值钳制，避免异常配置把模型拧到
    // 不自然的姿势。需求 7 修复：此前没有这个方法，配置里的最大偏转角度永远是空谈。
    maxTrackingAngle_ = Clamp(degrees, 0.0f, 90.0f);
}

bool Live2DModel::RandomIdleExpression() const {
    return randomExpression_;
}

bool Live2DModel::TriggerRandomExpression() {
    // 优先用「表情类动作组」——模型的原生表情，效果最好。
    std::vector<std::string> ids = ExpressionPresetIds();
    if (!ids.empty()) {
        std::uniform_int_distribution<std::size_t> dist(0, ids.size() - 1);
        const std::string& id = ids[dist(expressionRng_)];
        if (motionDirector_.PlayGroup(id, MotionPriority::Expression)) {
            std::uniform_real_distribution<float> hold(2.0f, 5.0f);
            randomExpressionHold_ = hold(expressionRng_);
            randomExpressionTimer_ = RandomExpressionWait();
            return true;
        }
    }
    // 回退：模型没有表情动作组时，用表情参数做小表情。
    // 很多模型（包括本项目实测的国内模型包）只有表情参数、没有 exp 动作组，
    // 不做这个回退，随机表情对这些模型就是完全无效的。
    if (idleFaces_.Trigger()) {
        randomExpressionHold_ = -1.0f;
        randomExpressionTimer_ = RandomExpressionWait();
        return true;
    }
    return false;
}



std::vector<std::string> Live2DModel::ExpressionPresetIds() const {
    // Live2D 表情有两条通道，都要列出来：
    //   1) 表情类动作组（MotionGroupKind::Expression）；
    //   2) 参数级小表情预设（IdleFaces，按模型实际拥有的表情参数生成）。
    // 只列通道 1 会让「只有表情参数、没有 exp 动作组」的模型在控制台
    // expression list 里显示为空，用户根本无从操作表情。
    std::vector<std::string> ids;
    for (const MotionGroup& group : motionDirector_.Groups()) {
        if (group.kind == MotionGroupKind::Expression && !group.name.empty()) {
            ids.push_back(group.name);
        }
    }
    for (const std::string& id : idleFaces_.PresetIds()) {
        if (std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
    }
    return ids;
}

// ---------------------------------------------------------------------------
// 绘制
// ---------------------------------------------------------------------------

void Live2DModel::OnResize(int width, int height) {
    // Live2D 按画布比例自适应，不需要重建任何资源。
    (void)width;
    (void)height;
}













std::vector<std::pair<std::string, float>> Live2DModel::ParameterSnapshot() const {
    std::vector<std::pair<std::string, float>> out;
    if (!impl_ || !impl_->model) return out;
    const int count = cubism::ParameterCount(impl_->model);
    out.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        const std::string id = cubism::ParameterId(impl_->model, i);
        if (id.empty()) continue;
        out.emplace_back(id, cubism::ParameterValue(impl_->model, i));
    }
    return out;
}

ModelDebugInfo Live2DModel::DebugInfo() const {
    ModelDebugInfo info;
    info.displayName = DisplayName();
    info.type = ModelType::Live2D;
    info.loaded = loaded_;
    info.formatVersion = "Cubism 5（.moc3 + .model3.json）";
    info.textEncoding = "内嵌（model3.json / UTF-8）";
    info.isSkinned = false;
    info.doubleSided = true;

    if (impl_) {
        const Live2DManifest& m = impl_->manifest;
        info.path = m.model3Path;

        info.textureReferenced = m.texturePaths.size();
        info.textures.reserve(m.texturePaths.size());
        std::size_t loadedTextures = 0;
        for (std::size_t i = 0; i < m.texturePaths.size(); ++i) {
            ModelDebugInfo::TextureInfo t;
            t.name = i < m.textureRelative.size() ? m.textureRelative[i]
                                                  : ("纹理 #" + std::to_string(i + 1));
            t.path = m.texturePaths[i];
            t.loaded = FileExists(t.path);
            if (t.loaded) ++loadedTextures;
            t.note = t.loaded ? "磁盘纹理（可预览）" : "纹理文件不存在";
            if (!t.loaded) info.missingResources.push_back(t.path);
            info.textures.push_back(t);
        }
        info.textureLoaded = loadedTextures;

        info.subMeshCount = impl_->buffers.size();
        info.drawCalls = impl_->buffers.size();
        info.gpuReady = impl_->program != 0 && !impl_->buffers.empty();

        info.properties.push_back("moc3=" + m.mocPath);
        info.properties.push_back("部件(Drawable)数=" +
                                  std::to_string(impl_->buffers.size()));
        info.properties.push_back("画布像素/单位=" +
                                  std::to_string(impl_->canvas.pixelsPerUnit));
        std::size_t motionFiles = 0;
        for (const Live2DMotionGroup& g : m.motionGroups) motionFiles += g.files.size();
        info.properties.push_back("动作组=" + std::to_string(m.motionGroups.size()) +
                                  " / 动作文件=" + std::to_string(motionFiles));
        // --- 动作系统（待机/互动）诊断 ---
        std::string groupSummary;
        for (const MotionGroup& g : motionDirector_.Groups()) {
            if (!groupSummary.empty()) groupSummary += " / ";
            groupSummary += g.name + "×" + std::to_string(g.motionIndices.size());
        }
        info.motionSummary = "动作组 " + std::to_string(motionDirector_.GroupCount()) +
                             "（" + (groupSummary.empty() ? "无" : groupSummary) + "）" +
                             " / 命中区 " + std::to_string(motionDirector_.HitAreaCount()) +
                             " / 互动组 " +
                             (motionDirector_.HasInteractionGroups() ? "有" : "无");
        info.motionStatus = motionDirector_.StatusText();

        // 需求 2：智能识别动作组语义（idle/touch/expression + 区域映射），
        // 把识别结论也写进诊断面板，便于确认「随机待机 / 分区触摸」的素材是否齐全。
        const MotionSetAnalysis recognize =
            AnalyzeMotionGroups(motionDirector_.Groups());
        info.motionSummary += " | 识别：" + recognize.Summary();

        // --- 表情系统状态 ---
        // Live2D 的表情有两条通道：表情动作组（Exp*）与表情参数（ParamBrowLY 等）。
        // 两者都要报出来，否则「随机表情为什么没反应」无从排查。
        {
            const std::vector<std::string> expIds = ExpressionPresetIds();
            std::string status = "待机随机表情：";
            status += randomExpression_ ? "开" : "关";
            if (randomExpression_) {
                // 距离下一次随机还有多久。
                status += "（下次 " +
                          std::to_string(static_cast<int>(randomExpressionTimer_ + 0.5f)) + "s）";
            }
            const std::string current = idleFaces_.CurrentId();
            if (!current.empty()) {
                status += " / 当前小表情：" + current;
            }
            info.expressionStatus = status;

            // expIds 是「表情动作组 + 参数预设」的合并列表，可切换表情总数用它；
            // 动作组数量单独统计，否则会把参数预设误报成「表情动作组」。
            int motionExpGroups = 0;
            for (const MotionGroup& group : motionDirector_.Groups()) {
                if (group.kind == MotionGroupKind::Expression && !group.name.empty()) {
                    ++motionExpGroups;
                }
            }
            std::string summary = "表情动作组 " + std::to_string(motionExpGroups) +
                                  " / 表情参数预设 " +
                                  std::to_string(idleFaces_.Presets().size()) +
                                  " / 可切换表情 " + std::to_string(expIds.size());
            info.expressionSummary = summary;
        }
        info.properties.push_back("动作系统=Idle 随机待机 + HitArea 互动（优先级打断 / 淡入淡出）");
        info.properties.push_back("命中区(HitAreas)=" +
                                  std::to_string(motionDirector_.HitAreaCount()));
        info.properties.push_back("当前动作=" + info.motionStatus);
        info.properties.push_back("渲染管线=Live2D 二维部件叠加（与 PMX/VRM 的蒙皮网格不同）");
        info.properties.push_back("坐标系=Cubism 单位坐标 → 裁剪空间（Y 向上）");
    }

    info.renderingOk = loaded_ && info.gpuReady && info.glError == 0;
    if (!loaded_) {
        info.renderStatus = "未加载模型";
    } else if (!info.gpuReady) {
        info.renderStatus = "等待首次渲染建立 GPU 资源";
    } else if (!info.missingResources.empty()) {
        info.renderStatus = "可出图，但缺 " +
                            std::to_string(info.missingResources.size()) +
                            " 张纹理（部件会显示为白色）";
    } else {
        info.renderStatus = "正常渲染";
    }
    return info;
}

}  // namespace ppet::live2d
