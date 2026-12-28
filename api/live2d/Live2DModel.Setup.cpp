// PPet - C++ 移植版
// Live2D 模型/贴图/参数初始化（US-011 从 Live2DModel.cpp 切分）。
// stb_image：本文件是 Live2D 后端唯一一处 STB_IMAGE_IMPLEMENTATION。
//
// stb_image 的公开符号是 C 链接的全局符号，其它 TU 也可能包含它：
//   - src/render/Renderer.cpp 已把符号改名为 ppet_stbi_*；
//   - src/model/vrm/VrmImage.cpp 已把符号改名为 vrm_stbi_*。
// 如果这里再用原始名字，链接同一个可执行文件时会出现重复符号错误，
// 因此把公开符号统一改名为 l2d_stbi_*，三份实现互不冲突。
#define stbi_load                         l2d_stbi_load
#define stbi_load_from_memory             l2d_stbi_load_from_memory
#define stbi_load_from_callbacks          l2d_stbi_load_from_callbacks
#define stbi_load_from_file               l2d_stbi_load_from_file
#define stbi_load_from_file_16            l2d_stbi_load_from_file_16
#define stbi_load_16                      l2d_stbi_load_16
#define stbi_load_16_from_memory          l2d_stbi_load_16_from_memory
#define stbi_load_16_from_callbacks       l2d_stbi_load_16_from_callbacks
#define stbi_loadf                        l2d_stbi_loadf
#define stbi_loadf_from_memory            l2d_stbi_loadf_from_memory
#define stbi_loadf_from_callbacks         l2d_stbi_loadf_from_callbacks
#define stbi_loadf_from_file              l2d_stbi_loadf_from_file
#define stbi_load_gif_from_memory         l2d_stbi_load_gif_from_memory
#define stbi_info                         l2d_stbi_info
#define stbi_info_from_memory             l2d_stbi_info_from_memory
#define stbi_info_from_callbacks          l2d_stbi_info_from_callbacks
#define stbi_info_from_file               l2d_stbi_info_from_file
#define stbi_is_16_bit                    l2d_stbi_is_16_bit
#define stbi_is_16_bit_from_memory        l2d_stbi_is_16_bit_from_memory
#define stbi_is_16_bit_from_callbacks     l2d_stbi_is_16_bit_from_callbacks
#define stbi_is_16_bit_from_file          l2d_stbi_is_16_bit_from_file
#define stbi_is_hdr                       l2d_stbi_is_hdr
#define stbi_is_hdr_from_memory           l2d_stbi_is_hdr_from_memory
#define stbi_is_hdr_from_callbacks        l2d_stbi_is_hdr_from_callbacks
#define stbi_is_hdr_from_file             l2d_stbi_is_hdr_from_file
#define stbi_failure_reason               l2d_stbi_failure_reason
#define stbi_image_free                   l2d_stbi_image_free
#define stbi_set_flip_vertically_on_load  l2d_stbi_set_flip_vertically_on_load
#define stbi_set_flip_vertically_on_load_thread \
    l2d_stbi_set_flip_vertically_on_load_thread
#define stbi_set_unpremultiply_on_load l2d_stbi_set_unpremultiply_on_load
#define stbi_set_unpremultiply_on_load_thread \
    l2d_stbi_set_unpremultiply_on_load_thread
#define stbi_convert_iphone_png_to_rgb l2d_stbi_convert_iphone_png_to_rgb
#define stbi_convert_iphone_png_to_rgb_thread \
    l2d_stbi_convert_iphone_png_to_rgb_thread
#define stbi_convert_wchar_to_utf8      l2d_stbi_convert_wchar_to_utf8
#define stbi_hdr_to_ldr_gamma           l2d_stbi_hdr_to_ldr_gamma
#define stbi_hdr_to_ldr_scale           l2d_stbi_hdr_to_ldr_scale
#define stbi_ldr_to_hdr_gamma           l2d_stbi_ldr_to_hdr_gamma
#define stbi_ldr_to_hdr_scale           l2d_stbi_ldr_to_hdr_scale
#define stbi_zlib_decode_buffer         l2d_stbi_zlib_decode_buffer
#define stbi_zlib_decode_malloc         l2d_stbi_zlib_decode_malloc
#define stbi_zlib_decode_malloc_guesssize l2d_stbi_zlib_decode_malloc_guesssize
#define stbi_zlib_decode_malloc_guesssize_headerflag \
    l2d_stbi_zlib_decode_malloc_guesssize_headerflag
#define stbi_zlib_decode_noheader_buffer l2d_stbi_zlib_decode_noheader_buffer
#define stbi_zlib_decode_noheader_malloc l2d_stbi_zlib_decode_noheader_malloc

#define STB_IMAGE_IMPLEMENTATION
#include "stb/stb_image.h"

#include <GL/glew.h>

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

namespace {

GLuint LoadTexture(const std::string& path) {
    // 先读进内存再解码：stb_image 的文件接口在 Windows 上打不开
    // 含中文的模型目录（Live2D 模型常放在中文路径下），会静默丢贴图。
    std::vector<unsigned char> bytes;
    if (!ReadFileBytes(path, bytes) || bytes.empty()) {
        std::fprintf(stderr, "[Live2D] 纹理文件无法读取：%s\n", path.c_str());
        return 0;
    }

    int width = 0;
    int height = 0;
    int channels = 0;
    unsigned char* pixels =
        l2d_stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()),
                                  &width, &height, &channels, 4);
    if (!pixels) {
        std::fprintf(stderr, "[Live2D] 纹理加载失败：%s（%s）\n", path.c_str(),
                     l2d_stbi_failure_reason());
        return 0;
    }
    if (width <= 0 || height <= 0) {
        l2d_stbi_image_free(pixels);
        return 0;
    }

    GLuint texture = 0;
    glGenTextures(1, &texture);
    if (!texture) {
        l2d_stbi_image_free(pixels);
        return 0;
    }
    // --- 预乘 alpha ---
    //
    // 【为什么必须在这里预乘】
    //   PNG 里存的是 **straight alpha**（RGB 是原始颜色，alpha 单独存放），
    //   而本项目的片元着色器按 **premultiplied alpha** 使用纹理
    //   （官方 Cubism 的 premultiplied 渲染路径：
    //    FragShaderSrcPremultipliedAlpha.frag 里就是 `texColor * u_baseColor`，
    //    不再乘一次 alpha）。
    //   两边约定不一致会出事：
    //     · 着色器按预乘用、纹理是 straight → 半透明区域偏亮，
    //       发光（加法混合）部件尤其明显，整屏被高光刷白；
    //     · 着色器按直通用、纹理是预乘 → 边缘发黑。
    //   在上传前把 RGB 乘上 alpha，两边就一致了。
    for (int i = 0; i < width * height; ++i) {
        const unsigned char a = pixels[i * 4 + 3];
        pixels[i * 4 + 0] = static_cast<unsigned char>(
            (pixels[i * 4 + 0] * a + 127) / 255);
        pixels[i * 4 + 1] = static_cast<unsigned char>(
            (pixels[i * 4 + 1] * a + 127) / 255);
        pixels[i * 4 + 2] = static_cast<unsigned char>(
            (pixels[i * 4 + 2] * a + 127) / 255);
    }

    glBindTexture(GL_TEXTURE_2D, texture);
    // 不翻转行序：Live2D 的 UV 原点在左上，由着色器做 1.0 - v。
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                 pixels);
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);

    l2d_stbi_image_free(pixels);
    return texture;
}


}  // namespace

bool Live2DModel::Load(const std::string& path, std::string& error) {
    loaded_ = false;

    if (!cubism::Available()) {
        error = "Live2D 模型需要编译 Cubism SDK 后端（CMake 选项 PPET_WITH_CUBISM）";
        return false;
    }

    // --- 1) 定位并解析 .model3.json ---
    std::string model3Path;
    if (!LocateModel3Json(path, model3Path, error)) {
        return false;
    }
    Live2DManifest manifest;
    if (!ParseModel3Json(model3Path, manifest, error)) {
        return false;
    }

    // --- 2) 打开 moc ---
    cubism::Model* model = cubism::CreateModel();
    if (!model) {
        error = "内存不足，无法创建 Live2D 模型";
        return false;
    }
    std::string mocError;
    if (!cubism::OpenModel(model, manifest.mocPath, mocError)) {
        cubism::DestroyModel(model);
        error = mocError;
        return false;
    }

    // --- 3) 读取画布信息 ---
    cubism::CanvasInfo canvas;
    if (!cubism::ReadCanvasInfo(model, canvas)) {
        cubism::DestroyModel(model);
        error = "无法读取 Live2D 模型的画布信息";
        return false;
    }
    if (canvas.pixelsPerUnit <= 0.0f) canvas.pixelsPerUnit = 1.0f;

    // 提交到 Impl：先释放旧的，再接管新的。
    ReleaseGraphics();
    if (impl_->model) {
        cubism::DestroyModel(impl_->model);
        impl_->model = nullptr;
    }
    impl_->manifest = manifest;
    impl_->model = model;
    impl_->canvas = canvas;

    displayName_ = manifest.displayName;

    // --- 4) 纹理与动作 ---
    // 纹理需要 GL 上下文，如果当前没有上下文则推迟到首次 Render 时加载。
    LoadTextures();
    LoadMotions();

    // --- 5) 解析视线追踪参数 ---
    ResolveTrackingParameters();

    // --- 6) 载入物理（头发摇曳）---
    LoadPhysics();

    // --- 7) 探测表情参数（待机随机小表情）---
    ResolveFaceParameters();

    // --- 8) 计算真实内容帧 ---
    // 必须在 Load() 内完成：feature_verify --auto-size 会在创建 GL 窗口**之前**
    // 先 Load 一次并调 PreferredFrameAspect() 探测动态像素比，那时还没有
    // 任何一帧 Render()。内容帧只依赖 CPU 侧的 moc3 顶点，不依赖 GL 上下文。
    ComputeContentFrame();

    loaded_ = true;
    return true;
}

void Live2DModel::ComputeContentFrame() {
    impl_->contentFrame = ppet::live2d::ContentFrame{};
    if (!impl_ || !impl_->model) return;

    // 【Q3 修复】内容帧必须反映「静止时真正画得出来的部件」。
    //
    // 旧实现只做 ResetParametersToDefault + UpdateModel，此时所有 part opacity
    // 都停在 1.0（Core 不会自动套用 motion3.json 的 PartOpacity 曲线），于是
    // 遍历时把**默认姿势里本应隐藏**的备用身体 / 全屏特效层一并算进包围盒。
    // 含大量部件曲线的模型尤其严重：aierdeliqi_5 有 144 个部件组、默认隐藏
    // 27 个，其中 square_black5/6 是覆盖整张画板的黑幕方块（97x78 模型单位），
    // 而角色本体只有 13x13 —— 包围盒虚大 45.6 倍，contain fit 就把角色缩到
    // 线性 14.8%，正是用户说的「1.0x 渲染非常小」。
    //
    // 与 Update() 完全同序地应用一次「默认姿势」part opacity 计划，再求包围盒，
    // 隐藏部件的 drawable opacity 会变成 0，被下面的 include 条件自然排除。
    cubism::ResetParametersToDefault(impl_->model);
    if (impl_->hasPartOpacityCurves) {
        cubism::ResetPartOpacities(impl_->model);
        const PartOpacityMap plan = BuildPartOpacityPlan(impl_->defaultPartOpacity, {});
        for (const auto& [id, value] : plan) {
            auto it = impl_->partIndexByName.find(id);
            int index = (it != impl_->partIndexByName.end()) ? it->second : -1;
            if (index < 0) {
                index = cubism::FindPart(impl_->model, id);
                if (index < 0) continue;
                impl_->partIndexByName[id] = index;
            }
            cubism::SetPartOpacity(impl_->model, index, value);
        }
    }
    cubism::UpdateModel(impl_->model);

    const int count = cubism::DrawableCount(impl_->model);
    // 用清单里的贴图数量判「有贴图」，不能依赖 impl_->textures：
    // 无 GL 上下文时 LoadTextures() 会推迟上传，textures 为空会误判。
    const int textureCount = std::max(
        1, static_cast<int>(impl_->manifest.texturePaths.size()));
    // 画布矩形（模型单位，以原点为中心）：用于裁剪屏幕特效层。
    //   - nengdai_2 的黑边 ArtMesh91/97/98/99 完全在画布外，被整体排除；
    //   - xixuegui_4 的特效 ArtMesh235/236/237 部分越界（延伸到 x≈20、y≈14，
    //     画布仅 ±8.65 × ±9.61），顶点被 clamp 到画布边界后再计入，避免内容帧
    //     被撑到 27.8×22.3（aspect 1.25）且中心偏移到 (6.7, 2.7)。
    const float ppu = impl_->canvas.pixelsPerUnit > 0.0f ? impl_->canvas.pixelsPerUnit : 1.0f;
    const float canvasHalfW = impl_->canvas.sizeInPixels.x / ppu * 0.5f;
    const float canvasHalfH = impl_->canvas.sizeInPixels.y / ppu * 0.5f;
    ppet::live2d::ContentFrameBuilder builder;
    for (int i = 0; i < count; ++i) {
        cubism::Drawable d;
        if (!cubism::GetDrawable(impl_->model, i, d)) continue;
        const bool hasTexture = d.textureIndex >= 0 && d.textureIndex < textureCount;
        // 只统计「可见 + 有贴图」的部件：纯几何遮罩（无贴图）、默认姿势里隐藏
        // 的备用身体 / 特效层（Core 给出的隐藏 opacity 为 5e-5 而非 0），以及
        // 画布外的屏幕黑边都不该撑大取景框（见 FrameIncludeDrawable /
        // AddDrawableWithinCanvas）。
        const bool include = FrameIncludeDrawable(d.visible, d.opacity, hasTexture);
        builder.AddDrawableWithinCanvas(d.positions, d.vertexCount, include, canvasHalfW,
                                        canvasHalfH);
    }
    impl_->contentFrame = builder.Frame();

    PPET_LOG_TAG_DEBUG(
        "LIVE2D",
        "真实内容帧：%s，宽高比 %.3f（画布 %.0fx%.0f，宽高比 %.3f），内容范围 "
        "x[%.2f,%.2f] y[%.2f,%.2f]",
        impl_->contentFrame.valid ? "有效" : "无效",
        static_cast<double>(impl_->contentFrame.Aspect()),
        static_cast<double>(impl_->canvas.sizeInPixels.x),
        static_cast<double>(impl_->canvas.sizeInPixels.y),
        static_cast<double>(impl_->canvas.sizeInPixels.y > 0.0f
                                ? impl_->canvas.sizeInPixels.x / impl_->canvas.sizeInPixels.y
                                : 0.0f),
        static_cast<double>(impl_->contentFrame.minX),
        static_cast<double>(impl_->contentFrame.maxX),
        static_cast<double>(impl_->contentFrame.minY),
        static_cast<double>(impl_->contentFrame.maxY));
}

void Live2DModel::LoadPhysics() {
    if (!impl_) return;
    impl_->physics.Reset();
    impl_->physicsParamIndex.clear();
    impl_->physicsParams.clear();
    impl_->physicsOutputIndex.clear();

    const std::string& physicsPath = impl_->manifest.physicsPath;
    if (physicsPath.empty()) return;

    PhysicsFile file;
    std::string error;
    if (!LoadPhysicsFile(physicsPath, file, error)) {
        // 物理文件有问题不影响模型本体（只是没有头发摇曳）。
        std::fprintf(stderr, "[Live2D] %s\n", error.c_str());
        return;
    }
    if (!impl_->physics.Load(file)) return;

    // 收集物理用到的参数，建立「参数名 -> 索引」映射并登记参数范围。
    for (const PhysicsSetting& setting : file.settings) {
        for (const PhysicsInput& input : setting.inputs) {
            const int index = cubism::FindParameter(impl_->model, input.parameter);
            if (index < 0) continue;
            impl_->physicsParamIndex[input.parameter] = index;
            impl_->physicsParams[input.parameter] = 0.0f;
            float minValue = -1.0f;
            float maxValue = 1.0f;
            if (cubism::ParameterRange(impl_->model, index, minValue, maxValue)) {
                impl_->physics.SetParameterRange(input.parameter, minValue, maxValue);
            }
        }
        for (const PhysicsOutput& output : setting.outputs) {
            const int index = cubism::FindParameter(impl_->model, output.parameter);
            if (index < 0) continue;
            impl_->physicsParamIndex[output.parameter] = index;
            impl_->physicsOutputIndex[output.parameter] = index;
            impl_->physicsParams[output.parameter] = 0.0f;
            float minValue = -1.0f;
            float maxValue = 1.0f;
            if (cubism::ParameterRange(impl_->model, index, minValue, maxValue)) {
                impl_->physics.SetParameterRange(output.parameter, minValue, maxValue);
            }
        }
    }

    // 安定化：让摆锤从「静止下垂」开始，避免第一帧猛然落下。
    // 缺陷 2.2.4：先用 Cubism 当前值填充缓存（Stabilize 的 ComputeInputs 需要），
    // 再把 Stabilize 算出的输出静止姿势刷回 Cubism —— 否则下一帧 ApplyPhysics
    // 从 Cubism 重读会覆盖掉安定化结果，「从静止下垂开始」语义失效。
    for (auto& kv : impl_->physicsParams) {
        const auto it = impl_->physicsParamIndex.find(kv.first);
        if (it != impl_->physicsParamIndex.end()) {
            kv.second = cubism::ParameterValue(impl_->model, it->second);
        }
    }
    impl_->physics.Stabilize(impl_->physicsParams);
    for (const auto& kv : impl_->physicsParams) {
        const auto outIt = impl_->physicsOutputIndex.find(kv.first);
        if (outIt == impl_->physicsOutputIndex.end()) continue;
        const int index = outIt->second;
        float minValue = -1.0f;
        float maxValue = 1.0f;
        const bool hasRange = cubism::ParameterRange(impl_->model, index, minValue, maxValue);
        float value = hasRange ? Clamp(kv.second, minValue, maxValue) : kv.second;
        cubism::SetParameterValue(impl_->model, index, value);
    }
}

void Live2DModel::LoadTextures() {
    if (!impl_) return;

    // 只有在有 GL 上下文时才能创建纹理。
    // GLFW 没有「当前上下文」查询的跨平台 API，这里用 try-catch 之外的方式：
    // 加载失败不致命（用白色占位），因此直接尝试即可。
    for (const std::string& texturePath : impl_->manifest.texturePaths) {
        GLuint texture = LoadTexture(texturePath);
        if (!texture) {
            // 加载失败：用白色占位，保证模型仍可见。
            if (!impl_->whiteTexture) impl_->whiteTexture = CreateWhiteTexture();
            texture = impl_->whiteTexture;
        }
        impl_->textures.push_back(texture);
    }

    // 【Q1 修复】白纹理不只是「贴图加载失败时的占位」：遮罩 pass 还要把它
    // 绑到 TEXTURE1 作为合法 sampler（规避 framebuffer feedback loop）。
    // 过去只在 `textures.empty()` 或某张贴图加载失败时才创建，导致「贴图全部
    // 加载成功」的模型 whiteTexture==0，遮罩 FBO 全空、眼睛被裁成纯白。
    // 因此只要还没创建就无条件补上（与 manifest 里贴图数量无关）。
    if (!impl_->whiteTexture) impl_->whiteTexture = CreateWhiteTexture();
}

void Live2DModel::LoadMotions() {
    if (!impl_) return;

    impl_->motions.clear();
    impl_->motionNames.clear();
    impl_->motionGroups.clear();

    std::vector<MotionGroup> directorGroups;

    // 动作组：manifest.motionGroups 里已经解析出了绝对路径与组名。
    // 旧实现把组名丢掉、把所有动作混进一个扁平数组随机播放，导致
    // 「互动动作在待机时自己冒出来、点击也没有反应」。现在按组名分类，
    // 交给 MotionDirector 做 Idle 待机循环 + 互动优先级调度。
    //
    // 【空名组的处理】很多模型把全部动作放在 model3.json 的空名组 "" 下，
    // 组名不含任何语义。此时**必须按文件名**区分待机/互动：
    //   "motions/idle.motion3.json"      -> Idle（待机随机播）
    //   "motions/touch_head.motion3.json"-> Tap + 命中区 head
    // 若不处理，这类模型既没有 Idle 组（待机时一个动作都不播，表现为「完全不动」）
    // 也没有互动组（点击无反应）。
    for (const Live2DMotionGroup& group : impl_->manifest.motionGroups) {
        // 1) 解析本组所有动作文件，收集「动作 -> (用途, 命中区)」。
        struct Entry {
            int motionIndex = -1;
            MotionGroupKind kind = MotionGroupKind::Other;
            std::string hitArea;
            std::string fileName;
        };
        std::vector<Entry> entries;
        entries.reserve(group.files.size());

        const bool groupHasSemantics =
            !group.name.empty() && ClassifyMotionGroup(group.name) != MotionGroupKind::Other;

        for (std::size_t fi = 0; fi < group.files.size(); ++fi) {
            Motion motion;
            std::string error;
            if (!ParseMotionFile(group.files[fi], motion, error)) {
                // 单个动作文件损坏不应导致整个模型加载失败。
                std::fprintf(stderr, "[Live2D] %s\n", error.c_str());
                continue;
            }
            // fade 优先用 motion3.json 自带值；缺失时回退到 model3.json
            // 组条目上的 FadeInTime / FadeOutTime（Cubism 标准写法）。
            if (motion.fadeInTime <= 0.0f && fi < group.fadeInTimes.size() &&
                group.fadeInTimes[fi] >= 0.0f) {
                motion.fadeInTime = group.fadeInTimes[fi];
            }
            if (motion.fadeOutTime <= 0.0f && fi < group.fadeOutTimes.size() &&
                group.fadeOutTimes[fi] >= 0.0f) {
                motion.fadeOutTime = group.fadeOutTimes[fi];
            }

            Entry entry;
            entry.motionIndex = static_cast<int>(impl_->motions.size());
            entry.fileName = fi < group.fileNames.size() ? group.fileNames[fi]
                                                          : std::string();
            if (groupHasSemantics) {
                entry.kind = ClassifyMotionGroup(group.name);
                entry.hitArea = HitAreaFromGroupName(group.name, entry.kind);
            } else {
                entry.kind = ClassifyMotionFile(entry.fileName);
                entry.hitArea = HitAreaFromMotionFile(entry.fileName);
            }
            entries.push_back(entry);
            impl_->motions.push_back(std::move(motion));
            impl_->motionNames.push_back(
                entry.fileName.empty() ? ("motion#" + std::to_string(entry.motionIndex))
                                       : entry.fileName);
        }
        if (entries.empty()) continue;

        // 2) 有语义的组名：整组作为同一个 MotionGroup（保持原行为）。
        if (groupHasSemantics) {
            MotionGroup dg;
            dg.name = group.name;
            dg.kind = ClassifyMotionGroup(group.name);
            dg.hitArea = HitAreaFromGroupName(group.name, dg.kind);
            for (const Entry& entry : entries) {
                dg.motionIndices.push_back(entry.motionIndex);
            }
            impl_->motionGroups.push_back(dg.motionIndices);
            directorGroups.push_back(std::move(dg));
            continue;
        }

        // 3) 空名组 / 无语义组名：按**推断出的用途**再分成若干子组。
        //    同一用途的动作合并成一个组（例如所有 touch_* 归为互动组），
        //    这样 MotionDirector 才能分别对待「待机循环」与「点击互动」。
        //    分组顺序按首次出现顺序，保证行为可复现。
        std::vector<std::string> bucketKeys;
        std::vector<MotionGroup> buckets;
        for (const Entry& entry : entries) {
            // 子组键：用途 + 命中区。命中区不同则分成不同组，
            // 这样点击头部能命中 touch_head，点击身体能命中 touch_body。
            std::string key = std::to_string(static_cast<int>(entry.kind));
            if (!entry.hitArea.empty()) key += "|" + entry.hitArea;

            std::size_t bucketIndex = bucketKeys.size();
            for (std::size_t i = 0; i < bucketKeys.size(); ++i) {
                if (bucketKeys[i] == key) { bucketIndex = i; break; }
            }
            if (bucketIndex == bucketKeys.size()) {
                bucketKeys.push_back(key);
                MotionGroup bucket;
                bucket.name = entry.fileName;
                bucket.kind = entry.kind;
                bucket.hitArea = entry.hitArea;
                buckets.push_back(std::move(bucket));
            }
            buckets[bucketIndex].motionIndices.push_back(entry.motionIndex);
        }
        for (MotionGroup& bucket : buckets) {
            if (bucket.motionIndices.empty()) continue;
            impl_->motionGroups.push_back(bucket.motionIndices);
            directorGroups.push_back(std::move(bucket));
        }
    }

    // 顶层 Animations 也作为独立动作组加入（名字含 exp 的表情组会被识别为点缀）。
    for (const Live2DAnimation& animation : impl_->manifest.animations) {
        Motion motion;
        std::string error;
        if (!ParseMotionFile(animation.file, motion, error)) {
            std::fprintf(stderr, "[Live2D] %s\n", error.c_str());
            continue;
        }
        MotionGroup dg;
        dg.name = animation.name;
        dg.kind = ClassifyMotionGroup(animation.name);
        dg.hitArea = HitAreaFromGroupName(animation.name, dg.kind);
        dg.motionIndices.push_back(static_cast<int>(impl_->motions.size()));
        impl_->motions.push_back(std::move(motion));
        impl_->motionNames.push_back(animation.name.empty()
                                         ? ("motion#" + std::to_string(impl_->motions.size() - 1))
                                         : animation.name);
        impl_->motionGroups.push_back(dg.motionIndices);
        directorGroups.push_back(std::move(dg));
    }

    // 命中区名字（model3.json 的 HitAreas[].Name），用于把点击分区映射到互动组。
    std::vector<std::string> hitAreaNames;
    for (const Live2DHitArea& area : impl_->manifest.hitAreas) {
        if (!area.name.empty()) hitAreaNames.push_back(area.name);
    }

    // 动作元数据（时长 / 淡入淡出）与全局 motions 下标一一对应。
    std::vector<float> durations, fadeIns, fadeOuts;
    std::vector<bool> loops;
    durations.reserve(impl_->motions.size());
    fadeIns.reserve(impl_->motions.size());
    fadeOuts.reserve(impl_->motions.size());
    loops.reserve(impl_->motions.size());
    for (const Motion& m : impl_->motions) {
        durations.push_back(m.duration);
        fadeIns.push_back(m.fadeInTime);
        fadeOuts.push_back(m.fadeOutTime);
        loops.push_back(m.loop);
    }

    // 【部件不透明度 / 互斥身体】从所有动作的 PartOpacity 首帧采样推导静止姿势，
    // 并把部件名解析成 Core 的部件组下标缓存起来。
    //
    // 背景：aimierbeierding_3 这类模型把两套完整身体（PartPoseStand /
    // PartPoseDefault）做进同一个 moc3，靠 motion 的 PartOpacity 曲线把其中
    // 一套置 0 来切换。渲染层早期把部件曲线整段丢弃，两套身体会同时显示
    // （且都响应 Parameter 动作、只有部分随鼠标偏转）。这里补齐：
    //   1) 收集每条部件曲线的首帧值 -> DeriveDefaultPartOpacity 选默认姿势；
    //   2) 逐动作层混合 -> BuildPartOpacityPlan（在 Update 里做）；
    //   3) 写入 part opacity 缓冲，Core 会自动传播到 drawable opacity。
    impl_->defaultPartOpacity.clear();
    impl_->partIndexByName.clear();
    impl_->hasPartOpacityCurves = false;
    {
        std::vector<std::vector<PartOpacitySample>> firstFrames;
        std::size_t partCurveCount = 0;
        for (const Motion& motion : impl_->motions) {
            std::vector<float> sampled;
            motion.Sample(0.0f, sampled);  // 首帧值（Sample 对每条曲线都出值）
            std::vector<PartOpacitySample> frame;
            for (std::size_t i = 0; i < motion.curves.size(); ++i) {
                const MotionCurve& curve = motion.curves[i];
                if (!IsPartOpacityTarget(curve.target) || curve.id.empty()) continue;
                const float value = i < sampled.size() ? sampled[i] : 1.0f;
                frame.push_back({curve.id, value});
                impl_->hasPartOpacityCurves = true;
                ++partCurveCount;
            }
            if (!frame.empty()) firstFrames.push_back(std::move(frame));
        }
        impl_->defaultPartOpacity = DeriveDefaultPartOpacity(firstFrames);
        for (const auto& entry : impl_->defaultPartOpacity) {
            const int index = cubism::FindPart(impl_->model, entry.first);
            if (index >= 0) impl_->partIndexByName[entry.first] = index;
        }
        if (impl_->hasPartOpacityCurves) {
            PPET_LOG_TAG("LIVE2D",
                         "识别到 %zu 条部件不透明度曲线、%zu 个部件组；默认姿势部件 %zu 个",
                         partCurveCount, static_cast<std::size_t>(cubism::PartCount(impl_->model)),
                         impl_->defaultPartOpacity.size());
        }
    }

    motionDirector_.Configure(std::move(directorGroups), std::move(hitAreaNames),
                              impl_->motions.size());
    motionDirector_.SetMotionMeta(durations, fadeIns, fadeOuts, loops);

    // 分组摘要：便于在日志里确认「待机组是否识别成功」。
    {
        std::string summary;
        int idleGroups = 0;
        int interactionGroups = 0;
        int expressionGroups = 0;
        for (const MotionGroup& g : motionDirector_.Groups()) {
            if (!summary.empty()) summary += ", ";
            summary += g.name + "[" + MotionGroupKindName(g.kind) + "]×" +
                       std::to_string(g.motionIndices.size());
            if (g.kind == MotionGroupKind::Idle) ++idleGroups;
            if (g.IsInteraction()) ++interactionGroups;
            if (g.kind == MotionGroupKind::Expression) ++expressionGroups;
        }
        PPET_LOG_TAG("LIVE2D", "动作分组：%s（待机组 %d / 互动组 %d / 表情组 %d）",
                     summary.c_str(), idleGroups, interactionGroups, expressionGroups);
    }
}

void Live2DModel::ResolveFaceParameters() {
    faceParamIndex_.clear();
    // 每次（重新）加载模型都把表情状态机拉回中性。否则上一次加载里手动
    // 触发、还停在 Hold 的表情会渗进新状态，导致「口型/动作」对比图里
    // 混着上一个表情，验证结论失真（实测由 ppet_feature_verify 捕获）。
    idleFaces_.Reset();

    // Live2D 表情参数的事实标准命名（Cubism 官方模板 / 绝大多数模型都遵循）。
    // 这里列出「参数名 -> 表情预设里的目标值」，只保留模型真实拥有的那些。
    struct FaceParamDef {
        const char* name;
        float value;
    };
    // 眉毛：上挑 = 开心/惊讶；Form = 皱眉（生气/困惑）。
    static const FaceParamDef kBrowDefs[] = {
        {"ParamBrowLY", 1.0f}, {"ParamBrowRY", 1.0f},
        {"ParamBrowLForm", -1.0f}, {"ParamBrowRForm", -1.0f},
        {"ParamBrowLAngle", 0.6f}, {"ParamBrowRAngle", 0.6f},
    };
    // 脸颊：泛红（害羞/开心）。
    static const FaceParamDef kCheekDefs[] = {
        {"ParamCheek", 1.0f}, {"ParamCheekL", 1.0f}, {"ParamCheekR", 1.0f},
    };
    // 笑眼：眯眼笑。
    static const FaceParamDef kSmileEyeDefs[] = {
        {"ParamEyeLSmile", 1.0f}, {"ParamEyeRSmile", 1.0f},
    };
    // 嘴形：嘴角上扬。
    static const FaceParamDef kMouthDefs[] = {
        {"ParamMouthForm", 1.0f}, {"ParamMouthFormEnd", 0.5f},
    };

    auto registerParam = [&](const FaceParamDef& def) {
        const int index = cubism::FindParameter(impl_->model, def.name);
        if (index < 0) return false;
        faceParamIndex_[def.name] = index;
        return true;
    };

    // 记录每个参数的目标值，供预设生成使用。
    std::map<std::string, float> paramTargets;
    for (const FaceParamDef& def : kBrowDefs) {
        if (registerParam(def)) paramTargets[def.name] = def.value;
    }
    for (const FaceParamDef& def : kCheekDefs) {
        if (registerParam(def)) paramTargets[def.name] = def.value;
    }
    for (const FaceParamDef& def : kSmileEyeDefs) {
        if (registerParam(def)) paramTargets[def.name] = def.value;
    }
    for (const FaceParamDef& def : kMouthDefs) {
        if (registerParam(def)) paramTargets[def.name] = def.value;
    }

    if (paramTargets.empty()) {
        PPET_LOG_TAG("LIVE2D", "模型没有表情参数，待机小表情不可用");
        idleFaces_.SetPresets({});
        return;
    }

    // --- 按「模型实际拥有的参数」组装表情预设 ---
    //
    // 预设是「参数子集」的组合：模型缺哪个参数，那个预设就少一项，
    // 不会出现「设了一个不存在的参数所以整张脸没变化」的情况。
    auto pick = [&](std::initializer_list<const char*> names) {
        std::vector<std::pair<std::string, float>> out;
        for (const char* n : names) {
            const auto it = paramTargets.find(n);
            if (it != paramTargets.end()) out.emplace_back(it->first, it->second);
        }
        return out;
    };

    std::vector<FacePreset> presets;
    {
        FacePreset p;
        p.id = "happy";
        p.name = "开心";
        p.params = pick({"ParamBrowLY", "ParamBrowRY", "ParamEyeLSmile", "ParamEyeRSmile",
                          "ParamMouthForm"});
        if (!p.params.empty()) presets.push_back(std::move(p));
    }
    {
        FacePreset p;
        p.id = "shy";
        p.name = "害羞";
        p.params = pick({"ParamCheek", "ParamCheekL", "ParamCheekR", "ParamBrowLY",
                          "ParamBrowRY"});
        if (!p.params.empty()) presets.push_back(std::move(p));
    }
    {
        FacePreset p;
        p.id = "angry";
        p.name = "生气";
        p.params = pick({"ParamBrowLForm", "ParamBrowRForm", "ParamBrowLAngle",
                          "ParamBrowRAngle"});
        if (!p.params.empty()) presets.push_back(std::move(p));
    }
    {
        FacePreset p;
        p.id = "surprised";
        p.name = "惊讶";
        p.params = pick({"ParamBrowLY", "ParamBrowRY"});
        if (!p.params.empty()) presets.push_back(std::move(p));
    }

    idleFaces_.SetPresets(std::move(presets));
    idleFaces_.SetEnabled(randomExpression_);
    PPET_LOG_TAG("LIVE2D", "已探测到 %zu 个表情参数，生成 %zu 个待机小表情预设",
                 paramTargets.size(), idleFaces_.Presets().size());
}

void Live2DModel::ResolveTrackingParameters() {
    paramAngleX_ = cubism::FindParameter(impl_->model, kParamAngleX);
    paramAngleY_ = cubism::FindParameter(impl_->model, kParamAngleY);
    paramEyeBallX_ = cubism::FindParameter(impl_->model, kParamEyeBallX);
    paramEyeBallY_ = cubism::FindParameter(impl_->model, kParamEyeBallY);
    paramBodyAngleX_ = cubism::FindParameter(impl_->model, kParamBodyAngleX);
    paramBodyAngleZ_ = cubism::FindParameter(impl_->model, kParamBodyAngleZ);
    paramEyeLOpen_ = cubism::FindParameter(impl_->model, kParamEyeLOpen);
    paramEyeROpen_ = cubism::FindParameter(impl_->model, kParamEyeROpen);
    paramBreath_ = cubism::FindParameter(impl_->model, kParamBreath);
    paramMouthOpenY_ = cubism::FindParameter(impl_->model, kParamMouthOpenY);
    paramMouthForm_ = cubism::FindParameter(impl_->model, kParamMouthForm);
}

}  // namespace ppet::live2d
