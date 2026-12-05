// PPet - C++ 移植版
// Live2D 渲染执行：绘制顺序 / 遮罩 / 混合状态 / GL 资源释放（US-011 从 Live2DModel.cpp 切分）。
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

Mat4 Live2DModel::BuildTransform(const RenderContext& ctx) const {
    const float vw = ctx.viewportWidth > 0 ? static_cast<float>(ctx.viewportWidth) : 1.0f;
    const float vh = ctx.viewportHeight > 0 ? static_cast<float>(ctx.viewportHeight) : 1.0f;

    // 【需求 3】用真实内容帧做 contain fit + 居中。相较旧的「画布 fit」：
    //   - 画布常含大量透明留白，按画布 fit 会把角色缩得很小；
    //   - 旧实现假设顶点以原点为中心（平移=0），偏心导出的模型会偏出画面；
    //   - contain fit 取较小边铺满，任何窗口比例下内容都完整不截断。
    float fitMatrix[16];
    // 【Q2】渲染倍率由 App 等比调整**窗口尺寸**承担，模型取景恒按 1.0 倍。
    // 若这里再乘 ctx.renderScale，窗口放大 r 倍后 viewport 也放大 r 倍，
    // 模型会被双重放大到占窗口 0.95*r 倍（>1 即被客户区截断）。
    if (ppet::live2d::ComputeFitMatrix(impl_->contentFrame, vw, vh,
                                       1.0f, 0.95f, fitMatrix)) {
        Mat4 m;
        for (int i = 0; i < 16; ++i) m.m[i] = fitMatrix[i];
        return m;
    }

    // 回退：内容帧不可用时（异常模型没有可见顶点）用画布 fit。
    // 单位换算必须除以 pixelsPerUnit，否则模型会被缩小上百倍。
    const cubism::CanvasInfo& canvas = impl_->canvas;
    const float ppu = canvas.pixelsPerUnit > 0.0f ? canvas.pixelsPerUnit : 1.0f;
    const float W = canvas.sizeInPixels.x / ppu;
    const float H = canvas.sizeInPixels.y / ppu;
    // 同样不乘 renderScale（见上方 Q2 说明），倍率由窗口尺寸承担。
    const float k = std::min(vw / (W > 0.0f ? W : 1.0f),
                              vh / (H > 0.0f ? H : 1.0f)) * 0.95f;
    Mat4 m = Mat4::Identity();
    m.At(0, 0) = k / (vw * 0.5f);
    m.At(1, 1) = k / (vh * 0.5f);
    return m;
}

void Live2DModel::Render(const RenderContext& ctx) {
    if (!loaded_ || !impl_ || !impl_->model) return;

    // 若 Load() 发生在无 GL 上下文时，LoadTextures() 里的 CreateWhiteTexture()
    // 会失败；首帧 Render 补一次，保证遮罩 pass 与主 pass 的占位纹理就绪。
    if (!impl_->whiteTexture) impl_->whiteTexture = CreateWhiteTexture();

    // --- 准备着色器 ---
    if (!impl_->program) {
        impl_->program = CompileProgram(kVertexShader, kFragmentShader);
        if (!impl_->program) return;
        impl_->uniformMatrix = glGetUniformLocation(impl_->program, "u_matrix");
        impl_->uniformTexture = glGetUniformLocation(impl_->program, "s_texture0");
        impl_->uniformBaseColor = glGetUniformLocation(impl_->program, "u_baseColor");
        impl_->uniformMask = glGetUniformLocation(impl_->program, "s_mask");
        impl_->uniformUseMask = glGetUniformLocation(impl_->program, "u_useMask");
        impl_->uniformInvertMask = glGetUniformLocation(impl_->program, "u_invertMask");
        impl_->uniformMaskPass = glGetUniformLocation(impl_->program, "u_maskPass");
    }

    // --- 准备部件缓冲 ---
    const int drawableCount = cubism::DrawableCount(impl_->model);
    if (drawableCount != impl_->drawableCount ||
        impl_->buffers.size() != static_cast<std::size_t>(drawableCount)) {
        // 部件数量变了：重建缓冲。
        for (auto& buffer : impl_->buffers) {
            if (buffer.vao) glDeleteVertexArrays(1, &buffer.vao);
            if (buffer.vbo) glDeleteBuffers(1, &buffer.vbo);
            if (buffer.ebo) glDeleteBuffers(1, &buffer.ebo);
        }
        impl_->buffers.clear();
        impl_->buffers.resize(static_cast<std::size_t>(std::max(0, drawableCount)));
        impl_->drawableCount = drawableCount;
        impl_->masksResolved = false;
    }

    // --- 解析遮罩关系（模型结构不变时只解析一次）---
    if (!impl_->masksResolved) {
        ResolveMaskRelations(drawableCount);
    }

    const Mat4 transform = BuildTransform(ctx);

    // --- GL 状态 ---
    glUseProgram(impl_->program);
    glUniformMatrix4fv(impl_->uniformMatrix, 1, GL_FALSE, transform.m);
    glUniform1i(impl_->uniformTexture, 0);
    glUniform1i(impl_->uniformMask, 1);
    glUniform1f(impl_->uniformMaskPass, 0.0f);
    glActiveTexture(GL_TEXTURE0);

    // 桌宠窗口是透明叠加窗口：premultiplied alpha 混合。
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);

    // --- 官方 Framework 风格的渲染决策（纯逻辑，可单测）---
    //
    // 决策与执行分离：CubismRenderPlan 只产出「画哪些部件、按什么顺序、
    // 用什么混合/premultiplied 颜色」，本循环只负责把指令翻译成 GL 调用。
    // 这样「渲染顺序错」「RGB 忘了乘 opacity」「加法混合 Alpha 累加」这类
    // 问题都能在纯逻辑单测里被抓住，而不必依赖截图肉眼比对。
    const std::vector<DrawableDesc> descs = CollectDrawableDescs(
        impl_->model, drawableCount, impl_->masks, impl_->isMaskDrawable,
        static_cast<int>(impl_->textures.size()));
    const std::vector<RenderOp> plan = BuildRenderPlan(descs, 1.0f);

    const std::vector<cubism::MaskRef> empty;
    for (const RenderOp& op : plan) {
        const int index = op.drawableIndex;
        const std::vector<cubism::MaskRef>& masks =
            (index >= 0 && static_cast<std::size_t>(index) < impl_->masks.size())
                ? impl_->masks[static_cast<std::size_t>(index)]
                : empty;

        if (op.useMask && !masks.empty() && RenderMaskTexture(masks, transform, ctx)) {
            glUniform1f(impl_->uniformMaskPass, 0.0f);
            glUniform1f(impl_->uniformUseMask, 1.0f);
            glUniform1f(impl_->uniformInvertMask, op.invertMask ? 1.0f : 0.0f);
        } else {
            // 遮罩纹理不可用（GL 资源创建失败）：退化为不裁剪，
            // 至少让模型可见，而不是整块消失。
            glUniform1f(impl_->uniformUseMask, 0.0f);
            glUniform1f(impl_->uniformInvertMask, 0.0f);
        }

        // 混合模式：官方三套 glBlendFuncSeparate（Add/Mult 的 Alpha 用 ZERO/ONE）。
        const BlendFunc& bf = op.blendFunc;
        glBlendFuncSeparate(ToGlBlendFactor(bf.srcRgb), ToGlBlendFactor(bf.dstRgb),
                            ToGlBlendFactor(bf.srcA), ToGlBlendFactor(bf.dstA));
        // 官方 GetModelColorWithOpacity：premultiplied 下 RGB 与 A 一起乘 opacity。
        glUniform4f(impl_->uniformBaseColor, op.baseColor.r, op.baseColor.g,
                    op.baseColor.b, op.baseColor.a);

        DrawDrawable(index, transform, false);
    }

    glUseProgram(0);
}

void Live2DModel::ResolveMaskRelations(int drawableCount) {
    impl_->masks.clear();
    impl_->isMaskDrawable.assign(static_cast<std::size_t>(std::max(0, drawableCount)), 0);
    impl_->masks.resize(static_cast<std::size_t>(std::max(0, drawableCount)));

    int maskCount = 0;
    for (int i = 0; i < drawableCount; ++i) {
        std::vector<cubism::MaskRef> refs;
        if (cubism::GetDrawableMasks(impl_->model, i, refs) && !refs.empty()) {
            impl_->masks[static_cast<std::size_t>(i)] = refs;
            ++maskCount;
            for (const cubism::MaskRef& ref : refs) {
                if (ref.drawableIndex >= 0 &&
                    static_cast<std::size_t>(ref.drawableIndex) < impl_->isMaskDrawable.size()) {
                    impl_->isMaskDrawable[static_cast<std::size_t>(ref.drawableIndex)] = 1;
                }
            }
        }
    }
    impl_->masksResolved = true;

    // --- 遮罩拓扑诊断（DEBUG 级）---
    // 曾经把「兼作遮罩源的可见部件」整块从主画面剔除，导致脸/腿变透明块。
    // 这里统计各类部件数量，便于用真实模型核对渲染计划是否漏画。
    {
        int multiMask = 0, inverted = 0, maskSourceVisible = 0, maskSourceHidden = 0;
        int noTexture = 0, invisible = 0;
        for (int i = 0; i < drawableCount; ++i) {
            const auto& refs = impl_->masks[static_cast<std::size_t>(i)];
            if (refs.size() > 1) ++multiMask;
            for (const auto& r : refs) if (r.inverted) ++inverted;
            cubism::Drawable d;
            if (cubism::GetDrawable(impl_->model, i, d)) {
                if (!d.visible || d.opacity <= 0.0f) ++invisible;
                if (d.textureIndex < 0 ||
                    d.textureIndex >= static_cast<int>(impl_->textures.size())) ++noTexture;
            }
            if (static_cast<std::size_t>(i) < impl_->isMaskDrawable.size() &&
                impl_->isMaskDrawable[static_cast<std::size_t>(i)] != 0) {
                if (cubism::GetDrawable(impl_->model, i, d) && d.visible && d.opacity > 0.0f &&
                    d.textureIndex >= 0 &&
                    d.textureIndex < static_cast<int>(impl_->textures.size())) {
                    ++maskSourceVisible;
                } else {
                    ++maskSourceHidden;
                }
            }
        }
        PPET_LOG_TAG_DEBUG(
            "LIVE2D",
            "遮罩拓扑：部件 %d / 被遮罩 %d / 多遮罩 %d / 反转 %d / 遮罩源可见(有贴图) %d / "
            "遮罩源隐藏 %d / 无贴图 %d / 不可见 %d",
            drawableCount, maskCount, multiMask, inverted, maskSourceVisible,
            maskSourceHidden, noTexture, invisible);
    }

    if (maskCount > 0) {
        PPET_LOG_TAG("LIVE2D", "已解析遮罩关系：%d 个部件带遮罩", maskCount);
    }
}

bool Live2DModel::RenderMaskTexture(const std::vector<cubism::MaskRef>& masks,
                                    const Mat4& transform, const RenderContext& ctx) {
    if (masks.empty()) return false;

    // 遮罩纹理与主画面同尺寸：遮罩用同一个 MVP 绘制，
    // 于是「模型坐标 → 遮罩 UV」与「模型坐标 → 裁剪空间」严格对应。
    int width = ctx.viewportWidth;
    int height = ctx.viewportHeight;
    if (width <= 0 || height <= 0) return false;
    // 上限保护：超大窗口时降采样，避免遮罩纹理吃掉过多显存。
    constexpr int kMaxMaskSize = 2048;
    if (width > kMaxMaskSize || height > kMaxMaskSize) {
        const float scale = static_cast<float>(kMaxMaskSize) /
                            static_cast<float>(std::max(width, height));
        width = std::max(1, static_cast<int>(width * scale));
        height = std::max(1, static_cast<int>(height * scale));
    }

    Impl::MaskTarget& target = impl_->mask;
    if (!target.framebuffer || target.width != width || target.height != height) {
        if (target.framebuffer) glDeleteFramebuffers(1, &target.framebuffer);
        if (target.texture) glDeleteTextures(1, &target.texture);
        target.framebuffer = 0;
        target.texture = 0;
        target.width = 0;
        target.height = 0;

        glGenTextures(1, &target.texture);
        glBindTexture(GL_TEXTURE_2D, target.texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

        glGenFramebuffers(1, &target.framebuffer);
        glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                               target.texture, 0);
        const bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glBindTexture(GL_TEXTURE_2D, 0);
        if (!ok) {
            PPET_LOG_WARN("LIVE2D: 遮罩纹理创建失败（%dx%d），本帧不做裁剪", width, height);
            glDeleteFramebuffers(1, &target.framebuffer);
            glDeleteTextures(1, &target.texture);
            target.framebuffer = 0;
            target.texture = 0;
            return false;
        }
        target.width = width;
        target.height = height;
    }

    // --- 画进遮罩纹理 ---
    glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
    glViewport(0, 0, target.width, target.height);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);

    glUseProgram(impl_->program);
    glUniformMatrix4fv(impl_->uniformMatrix, 1, GL_FALSE, transform.m);
    glUniform1i(impl_->uniformTexture, 0);
    glUniform1i(impl_->uniformMask, 1);
    glUniform1f(impl_->uniformUseMask, 0.0f);
    glUniform1f(impl_->uniformInvertMask, 0.0f);
    // 遮罩通道：片元只输出几何覆盖度，不采样部件贴图。
    glUniform1f(impl_->uniformMaskPass, 1.0f);

    // 【修复 feedback loop】target.texture 此刻是本 FBO 的 COLOR_ATTACHMENT0，
    // 绝不能再把它绑到 s_mask 采样的 TEXTURE1 —— 那是 framebuffer feedback
    // loop（GL 未定义行为）。Windows 驱动上常表现为遮罩纹理静默变全黑，
    // 于是所有被裁剪部件（典型是眼睛）整块消失，而 Linux 下未必能复现。
    // mask pass 的 shader 不采样任何纹理，用 1x1 白纹理占位即可。
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, impl_->whiteTexture);
    glActiveTexture(GL_TEXTURE0);

    // 【修复遮罩源 opacity】遮罩形状只由几何决定，写入裁剪缓冲的颜色恒为
    // 不透明白（MaskPassColor 是纯逻辑契约，可单测）。早期实现把遮罩源
    // drawable 的 opacity 乘进 u_baseColor.a，opacity=0 的遮罩源会让整张
    // 遮罩纹理变空 —— 被裁剪部件消失。Q1 之后隐藏身体下的 drawable
    // opacity 同样为 0，更不能参与遮罩计算。
    //
    // 遍历该部件挂载的**所有**遮罩，覆盖度叠加进同一张纹理
    //（GL_ONE/ONE_MINUS_SRC_ALPHA 使 alpha 累积 => 并集语义）。
    const ModelColor maskColor = MaskPassColor(0.0f);
    glUniform4f(impl_->uniformBaseColor, maskColor.r, maskColor.g,
                maskColor.b, maskColor.a);
    glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    for (const cubism::MaskRef& ref : masks) {
        if (ref.drawableIndex < 0) continue;
        DrawDrawable(ref.drawableIndex, transform, true);
    }

    glUniform1f(impl_->uniformMaskPass, 0.0f);
    // 必须先解绑 FBO，再把遮罩纹理绑到 TEXTURE1 供主 pass 的 s_mask 采样；
    // 顺序反了就又构成 feedback loop。
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, target.texture);
    glActiveTexture(GL_TEXTURE0);
    // 只恢复主画面的 viewport；不要把遮罩纹理绑到 TEXTURE0（会覆盖部件贴图）。
    glViewport(0, 0, ctx.viewportWidth, ctx.viewportHeight);
    return true;
}

void Live2DModel::DrawDrawable(int index, const Mat4& transform, bool maskPass) {
    cubism::Drawable drawable;
    if (!cubism::GetDrawable(impl_->model, index, drawable)) return;
    // 遮罩通道画的是「形状」：Cubism 里纯裁剪部件常 csmIsVisible=false 或
    // opacity=0，但它的几何仍要进遮罩纹理。早期版本在这里一刀切 return，
    // 会让这类遮罩纹理全空 → 被裁剪部件整块消失 / 出现透明块。
    //
    // 【Q1 修复】maskPass 绝不能再检查「纹理 id 是否有效」：遮罩通道的
    // shader 只输出几何覆盖度，不采样任何纹理，而 whiteTexture 过去只在
    // 贴图加载失败时才创建（贴图全部成功的模型 whiteTexture==0），旧代码
    // 末尾 `if (!texture) return;` 让所有遮罩源一个都没画进 FBO。真实
    // aierdeliqi_5 dump 的 6 张遮罩 FBO alpha 全为 0，瞳孔被整块裁掉。
    const bool geometryValid =
        drawable.positions && drawable.uvs && drawable.indices;
    if (maskPass) {
        if (!MaskPassDrawableValid(geometryValid, impl_->whiteTexture != 0)) return;
    } else {
        if (!drawable.visible || drawable.opacity <= 0.0f || !geometryValid) return;
    }

    // transform（模型视图矩阵）在 BuildTransform 中给出，用于把模型放到屏幕位置；
    // 当前顶点已按画布坐标系上传，绘制暂未显式乘入该矩阵，保留参数以便后续接入。
    (void)transform;

    // --- 纹理选择 ---
    //
    // 遮罩部件在 Cubism 里没有自己的贴图（纹理索引为 -1）：
    //   · 画进遮罩纹理时用白色实心填充——遮罩的「形状」由几何决定；
    //   · 画进主画面时必须跳过，否则会变成一块盖住角色的白色矩形。
    const int textureIndex = drawable.textureIndex;
    const bool hasOwnTexture =
        textureIndex >= 0 && textureIndex < static_cast<int>(impl_->textures.size());
    if (!hasOwnTexture && !maskPass) return;

    Impl::DrawableBuffers& buffer = impl_->buffers[static_cast<std::size_t>(index)];

    // --- 首次使用时创建 VAO / VBO / EBO ---
    if (!buffer.vao) {
        glGenVertexArrays(1, &buffer.vao);
        glGenBuffers(1, &buffer.vbo);
        glGenBuffers(1, &buffer.ebo);
        if (!buffer.vao || !buffer.vbo || !buffer.ebo) return;

        glBindVertexArray(buffer.vao);
        glBindBuffer(GL_ARRAY_BUFFER, buffer.vbo);
        // 位置与 UV 交错存放：x, y, u, v。
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                              reinterpret_cast<const void*>(2 * sizeof(float)));
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffer.ebo);
        glBindVertexArray(0);
    }

    // --- 上传顶点数据 ---
    //
    // 顶点与 UV 是分开的两个数组，需要交错打包。
    // Core 的顶点数据每帧都会变（参数变化导致顶点重算），因此每次都上传。
    const int vertexCount = drawable.vertexCount;
    std::vector<float> interleaved(static_cast<std::size_t>(vertexCount) * 4);
    for (int v = 0; v < vertexCount; ++v) {
        interleaved[static_cast<std::size_t>(v) * 4 + 0] = drawable.positions[v * 2 + 0];
        interleaved[static_cast<std::size_t>(v) * 4 + 1] = drawable.positions[v * 2 + 1];
        interleaved[static_cast<std::size_t>(v) * 4 + 2] = drawable.uvs[v * 2 + 0];
        interleaved[static_cast<std::size_t>(v) * 4 + 3] = drawable.uvs[v * 2 + 1];
    }

    glBindVertexArray(buffer.vao);
    glBindBuffer(GL_ARRAY_BUFFER, buffer.vbo);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(interleaved.size() * sizeof(float)),
                 interleaved.data(), GL_DYNAMIC_DRAW);

    // 索引：每个部件的索引空间独立，因此每个部件用独立的 EBO。
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffer.ebo);
    if (buffer.indexCount != drawable.indexCount) {
        glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                     static_cast<GLsizeiptr>(drawable.indexCount * sizeof(unsigned short)),
                     drawable.indices, GL_STATIC_DRAW);
        buffer.indexCount = drawable.indexCount;
    }

    // --- 混合模式 / baseColor 由渲染计划统一设置 ---
    //
    // 决策层在 CubismRenderPlan.hpp（官方 Framework 的三套 glBlendFuncSeparate
    // 与 premultiplied GetModelColorWithOpacity），执行层在 Live2DModel::Render()。
    // 本函数只负责几何、纹理与 glDrawElements，不再自己决定 GL 状态。
    // 遮罩通道（maskPass）由 RenderMaskTexture() 设置普通混合与白色 baseColor。

    // --- 纹理（仅主 pass 需要）---
    // 【Q1 修复】maskPass 的 shader 不采样任何纹理，不能在这里要求纹理有效，
    // 否则 whiteTexture==0 时会跳过所有遮罩源（详见函数开头注释）。
    if (!maskPass) {
        GLuint texture = impl_->whiteTexture;
        if (hasOwnTexture) {
            texture = impl_->textures[static_cast<std::size_t>(textureIndex)];
        }
        if (!texture) return;
        glBindTexture(GL_TEXTURE_2D, texture);
    }

    glDrawElements(GL_TRIANGLES, drawable.indexCount, GL_UNSIGNED_SHORT, nullptr);
    glBindVertexArray(0);
}

void Live2DModel::ReleaseGraphics() {
    if (!impl_) return;

    if (impl_->mask.framebuffer) {
        glDeleteFramebuffers(1, &impl_->mask.framebuffer);
        impl_->mask.framebuffer = 0;
    }
    if (impl_->mask.texture) {
        glDeleteTextures(1, &impl_->mask.texture);
        impl_->mask.texture = 0;
    }
    impl_->mask.width = 0;
    impl_->mask.height = 0;

    for (auto& buffer : impl_->buffers) {
        if (buffer.vao) glDeleteVertexArrays(1, &buffer.vao);
        if (buffer.vbo) glDeleteBuffers(1, &buffer.vbo);
        if (buffer.ebo) glDeleteBuffers(1, &buffer.ebo);
    }
    impl_->buffers.clear();
    impl_->drawableCount = 0;

    for (GLuint texture : impl_->textures) {
        if (texture && texture != impl_->whiteTexture) glDeleteTextures(1, &texture);
    }
    impl_->textures.clear();

    if (impl_->whiteTexture) {
        glDeleteTextures(1, &impl_->whiteTexture);
        impl_->whiteTexture = 0;
    }

    if (impl_->program) {
        glDeleteProgram(impl_->program);
        impl_->program = 0;
    }
}

}  // namespace ppet::live2d
