// PPet - C++ 移植版
// VRM 模型后端实现：VRM -> SkinnedMesh 转换、视线追踪、眨眼、弹簧骨、toon 渲染。
//
// 设计要点：
//   1. glTF / VRM 1.0 的模型正面朝 +Z；VRM 0.x 正面朝 -Z，
//      载入 0.x 时整体绕 Y 轴旋转 180°，渲染层因此只需要考虑一种朝向。
//   2. 骨骼数组按「父在前、子在后」排列，这是 ComputeSkinningMatrices 的前提。
//      glTF 的节点树不保证父节点在前，因此这里按节点深度排序。
//   3. 骨骼的 world 是「模型空间」的全局变换，包含场景根节点自身的变换；
//      顶点也转换到同一空间，两者必须一致，否则模型会整体偏移或缩放。
//   4. 视线追踪、眨眼、弹簧骨都必须在找不到对应骨骼时优雅降级，绝不能崩。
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


// ---------------------------------------------------------------------------
// 构造 / 析构
// ---------------------------------------------------------------------------

VrmModel::VrmModel() = default;

VrmModel::~VrmModel() = default;

// ---------------------------------------------------------------------------
// Load
// ---------------------------------------------------------------------------

bool VrmModel::Load(const std::string& path, std::string& error) {
    loaded_ = false;
    gpuReady_ = false;
    gpuInitFailed_ = false;
    error.clear();

    // 切换模型时复位凝视状态：不把上一个模型的朝向 / 休眠计时带过来。
    gazeFollow_.Reset();
    // VRM 后端不做 0.85 折扣：目标角度已在 ResolveGazeLimits 里按
    // 「配置最大偏转角 + 模型 lookAt 上限」钳好，这里要让滑块与最终头部转角一一对应。
    gazeFollow_.SetWeight(1.0f);
    motionHeadTurn_ = 0.0f;

    // 动作源调度：切换模型时清掉上一个模型的 VRMA 源，内嵌 glTF 源稍后重建。
    motionDirector_.ClearSources();

    // 注册 VRM-VPet 风格的内置骨骼动作到随机待机池（点头 / 摇头 / 挥手）。
    boneMotion_.ClearRandomMotions();
    for (const model::BoneMotion& motion : model::bone_motions::Builtin()) {
        boneMotion_.AddRandomMotion(motion);
    }

    doc_ = std::unique_ptr<GltfDocument>(new GltfDocument());
    if (!LoadGltf(path, *doc_, error)) {
        doc_.reset();
        return false;
    }

    path_ = path;
    // 转换阶段会大量访问 JSON，nlohmann 在遇到类型不符或数值溢出时会抛异常。
    // 统一兜底成「加载失败」，保证畸形文件不会让程序崩溃。
    try {
        if (!BuildMesh(error)) {
            doc_.reset();
            return false;
        }
    } catch (const nlohmann::json::exception& e) {
        error = std::string("VRM 扩展数据异常：") + e.what();
        doc_.reset();
        return false;
    } catch (const std::exception& e) {
        error = std::string("VRM 加载异常：") + e.what();
        doc_.reset();
        return false;
    }

    loaded_ = true;

    // 动作源注册：内嵌 glTF 动画作为外部待机源（回退链：glTF 优先，程序化待机兜底）。
    // 外部 VRMA 源由调用方通过 RegisterMotionSource 注册，优先级更高时接管对应状态。
    motionDirector_.ClearSources();
    if (hasAnimation_) {
        motionDirector_.RegisterSource({VrmMotionCategory::Idle, 1, "gltf", true});
    }

    return true;
}

// ---------------------------------------------------------------------------
// BuildMesh
// ---------------------------------------------------------------------------









// ---------------------------------------------------------------------------
// 材质与贴图
// ---------------------------------------------------------------------------



// ---------------------------------------------------------------------------
// morph 目标
// ---------------------------------------------------------------------------



// ---------------------------------------------------------------------------
// humanoid 骨骼
// ---------------------------------------------------------------------------



// ---------------------------------------------------------------------------
// 表情
// ---------------------------------------------------------------------------



// ---------------------------------------------------------------------------
// 弹簧骨
// ---------------------------------------------------------------------------





// ---------------------------------------------------------------------------
// 节点图辅助
// ---------------------------------------------------------------------------





// ---------------------------------------------------------------------------
// Update
// ---------------------------------------------------------------------------























// ---------------------------------------------------------------------------
// Render
// ---------------------------------------------------------------------------

void VrmModel::Render(const RenderContext& ctx) {
    if (!loaded_) return;
    if (mesh_.materials.empty() || mesh_.indices.empty()) return;

    EnsureGpuResources();
    if (!gpuReady_) return;

    const int width = ctx.viewportWidth > 0 ? ctx.viewportWidth : viewportWidth_;
    const int height = ctx.viewportHeight > 0 ? ctx.viewportHeight : viewportHeight_;
    if (width <= 0 || height <= 0) return;

    if (skinningMatrices_.size() != mesh_.bones.size()) {
        UpdateSkinningMatrices();
    }

    // 【Q2】渲染倍率由 App 等比调整窗口尺寸承担，取景恒按 1.0 倍：
    // 窗口放大 r 倍后 viewport 也放大 r 倍，这里再除 renderScale 会双重放大并截断。
    const Mat4 viewProj = ComputeViewProjection(width, height, 1.0f);
    renderer_.Draw(viewProj, skinningMatrices_, kLightDir);
    if (hasOutline_) {
        // widthScale=1：描边宽度已经在材质里换算成世界单位。
        renderer_.DrawOutline(viewProj, skinningMatrices_, kLightDir, 1.0f);
    }
}













void VrmModel::ReloadRenderer() {
    gpuReady_ = false;
    gpuInitFailed_ = false;  // 允许重建 GPU 资源时重新尝试
}

float VrmModel::PreferredFrameAspect() const {
    const float w = mesh_.boundsMax.x - mesh_.boundsMin.x;
    const float h = mesh_.boundsMax.y - mesh_.boundsMin.y;
    if (w <= 1e-4f || h <= 1e-4f) return 0.0f;
    const float aspect = w / h;
    return (aspect > 0.05f && aspect < 20.0f) ? aspect : 0.0f;
}

void VrmModel::SetArmRestDrop(float degrees) {
    if (degrees < 0.0f) {
        armRestDropDeg_ = 0.0f;  // 显式关闭
    } else if (degrees > 0.0f) {
        armRestDropDeg_ = std::min(degrees, 80.0f);
    }
    // degrees == 0：保留 VRM 后端默认值（55°，对应 T-pose）。
}

void VrmModel::EnsureGpuResources() {
    if (gpuReady_ || gpuInitFailed_) return;

    // 缺陷 2.3.5：上传/解码/纹理创建可能抛 bad_alloc，早期异常直接穿透到渲染线程
    // （Load 的 try/catch 不覆盖 Render 路径）。这里统一捕获并只尝试一次，
    // 失败时降级为「无 GPU 资源」，由 DebugInfo 显示原因，不再每帧重抛。
    try {
        renderer_.Upload(mesh_);

        textures_.clear();
        textures_.reserve(textureBytes_.size());
        for (const std::vector<unsigned char>& bytes : textureBytes_) {
            Texture texture;
            if (!bytes.empty()) {
                DecodedImage image;
                if (DecodeImage(bytes.data(), bytes.size(), image)) {
                    texture.Create(image.pixels.data(), image.width, image.height,
                                   image.channels, true, true);
                }
            }
            // 解码失败时保留无效纹理，渲染层会回退到纯色。
            textures_.push_back(std::move(texture));
        }
        renderer_.SetTextures(std::move(textures_));
        gpuReady_ = true;
    } catch (const std::exception& e) {
        gpuInitFailed_ = true;
        gpuReady_ = false;
        // 用 stderr 而非 Log：本 TU 被多个测试目标单独链接，引入 Log 依赖会破坏其链接。
        std::fprintf(stderr, "[VRM] GPU 资源建立失败，已降级无贴图渲染：%s\n", e.what());
    } catch (...) {
        gpuInitFailed_ = true;
        gpuReady_ = false;
    }
}

Mat4 VrmModel::ComputeViewProjection(int viewportWidth, int viewportHeight,
                                      float renderScale) const {
    const float aspect = static_cast<float>(viewportWidth) / static_cast<float>(viewportHeight);

    // 包围盒决定取景范围：模型高度决定纵向范围，宽度按宽高比换算。
    const float modelWidth = std::max(mesh_.boundsMax.x - mesh_.boundsMin.x, kEpsilon);
    const float height = std::max(modelHeight_, kEpsilon);
    float halfHeight = std::max(height * 0.5f, (modelWidth * 0.5f) / std::max(aspect, kEpsilon));
    halfHeight *= kFramingMargin;
    // 渲染缩放：视体越小，模型在窗口里显示得越大。
    halfHeight /= std::max(renderScale, 0.01f);

    // 相机放在模型正前方（+Z）。glTF / VRM 1.0 的模型正面朝 +Z，
    // VRM 0.x 在载入时已经整体旋转 180°，因此这里对两种版本都成立。
    const float distance = std::max(height, modelWidth) * 4.0f;
    const Vec3 eye(center_.x, center_.y, center_.z + distance);
    const Mat4 view = LookAt(eye, center_, Vec3(0.0f, 1.0f, 0.0f));

    const float nearZ = std::max(distance - halfHeight * 2.0f - height, 0.01f);
    const float farZ = distance + halfHeight * 2.0f + height;
    const Mat4 proj = Ortho(-halfHeight * aspect, halfHeight * aspect, -halfHeight, halfHeight,
                            nearZ, farZ);
    return proj * view;
}

// ---------------------------------------------------------------------------
// 其它接口
// ---------------------------------------------------------------------------

void VrmModel::OnResize(int width, int height) {
    viewportWidth_ = width;
    viewportHeight_ = height;
}

















// ---------------------------------------------------------------------------
// 动画
// ---------------------------------------------------------------------------









}  // namespace ppet::vrm
