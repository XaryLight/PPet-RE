// PPet - C++ 移植版
// Live2D 后端各编译单元共享的 GL 辅助、着色器源码、参数名常量与 Impl 定义
// （US-011 从 Live2DModel.cpp 抽出）。
//
// Live2DModel.cpp 已按职责拆成 Setup / Update / Render 三个 TU。Impl 是 pimpl，
// 跨 TU 的方法都要访问它的完整定义，因此与 GL 辅助一起放在这里。
// 外部代码不应包含本文件。
#pragma once

#include <map>
#include <random>
#include <string>
#include <vector>

#include <GL/glew.h>

#include <api/live2d/CubismCore.hpp>
#include <api/live2d/CubismRenderPlan.hpp>
#include <api/live2d/Live2DFrame.hpp>
#include <api/live2d/Live2DManifest.hpp>
#include <api/live2d/Live2DMotion.hpp>
#include <api/live2d/Live2DPhysics.hpp>
#include <api/live2d/MotionQueue.hpp>
#include <api/live2d/PartOpacityPlan.hpp>
#include <api/live2d/Stage.hpp>
#include <src/tools/core/Math.hpp>
#include <src/tools/model/Model.hpp>

namespace ppet::live2d {


namespace cubism = ppet::live2d::cubism;

/// 把纯逻辑渲染计划里的混合因子翻译成 GL 常量。
/// 这层映射放在 GL 侧，CubismRenderPlan.hpp 才能保持零依赖、可单测。
inline GLenum ToGlBlendFactor(BlendFactor factor) {
    switch (factor) {
        case BlendFactor::Zero: return GL_ZERO;
        case BlendFactor::SrcAlpha: return GL_SRC_ALPHA;
        case BlendFactor::OneMinusSrcAlpha: return GL_ONE_MINUS_SRC_ALPHA;
        case BlendFactor::DstColor: return GL_DST_COLOR;
        case BlendFactor::One:
        default: return GL_ONE;
    }
}

/// 收集一帧的 Drawable 元数据，交给 BuildRenderPlan() 决策。
inline std::vector<DrawableDesc> CollectDrawableDescs(
    cubism::Model* model, int drawableCount, const std::vector<std::vector<cubism::MaskRef>>& masks,
    const std::vector<char>& isMaskDrawable, int textureCount) {
    std::vector<DrawableDesc> descs;
    descs.reserve(static_cast<std::size_t>(std::max(0, drawableCount)));
    for (int i = 0; i < drawableCount; ++i) {
        cubism::Drawable d;
        if (!cubism::GetDrawable(model, i, d)) continue;
        DrawableDesc desc;
        desc.index = i;
        desc.visible = d.visible;
        desc.opacity = d.opacity;
        desc.renderOrder = d.renderOrder;
        desc.blend = d.additiveBlend
                         ? DrawableBlend::Additive
                         : (d.multiplicativeBlend ? DrawableBlend::Multiplicative
                                                  : DrawableBlend::Normal);
        desc.hasOwnTexture = d.textureIndex >= 0 && d.textureIndex < textureCount;
        desc.isMaskDrawable =
            static_cast<std::size_t>(i) < isMaskDrawable.size() && isMaskDrawable[static_cast<std::size_t>(i)] != 0;
        if (static_cast<std::size_t>(i) < masks.size() && !masks[static_cast<std::size_t>(i)].empty()) {
            desc.useMask = true;
            desc.maskCount = static_cast<int>(masks[static_cast<std::size_t>(i)].size());
            // csmIsInvertedMask 属于**被裁剪 drawable 自身**（官方 Framework
            // 的 GetDrawableInvertedMask(drawableIndex)），同一部件的所有遮罩
            // 共享该标志；只要任一 ref 命中就整体按反转（挖洞）处理。
            for (const cubism::MaskRef& ref : masks[static_cast<std::size_t>(i)]) {
                if (ref.inverted) { desc.invertMask = true; break; }
            }
        }
        descs.push_back(desc);
    }
    return descs;
}

/// 视线追踪使用的参数名（Cubism 的标准参数名）。
constexpr const char* kParamAngleX = "ParamAngleX";
constexpr const char* kParamAngleY = "ParamAngleY";
constexpr const char* kParamEyeBallX = "ParamEyeBallX";
constexpr const char* kParamEyeBallY = "ParamEyeBallY";
constexpr const char* kParamBodyAngleX = "ParamBodyAngleX";
constexpr const char* kParamBodyAngleZ = "ParamBodyAngleZ";
constexpr const char* kParamEyeLOpen = "ParamEyeLOpen";
constexpr const char* kParamEyeROpen = "ParamEyeROpen";
constexpr const char* kParamBreath = "ParamBreath";
constexpr const char* kParamMouthOpenY = "ParamMouthOpenY";
constexpr const char* kParamMouthForm = "ParamMouthForm";

/// 顶���着色器（GLSL 330 core）。
///
/// 与官方 Cubism 顶点着色器（#version 120）等价：
///   - 位置直接乘 MVP 矩阵；
///   - 纹理坐标翻转 V（Live2D 的 UV 原点在左上，OpenGL 在左下）。
inline const char* kVertexShader = R"(#version 330 core
layout(location = 0) in vec2 a_position;
layout(location = 1) in vec2 a_texCoord;

uniform mat4 u_matrix;

out vec2 v_texCoord;
out vec2 v_maskUV;

void main() {
    gl_Position = u_matrix * vec4(a_position, 0.0, 1.0);
    // Live2D 的 UV 原点在左上，OpenGL 纹理坐标原点在左下，需要翻转 V。
    v_texCoord = vec2(a_texCoord.x, 1.0 - a_texCoord.y);
    // 遮罩纹理用同一个 u_matrix 绘制，因此裁剪空间坐标就是遮罩纹理 UV。
    v_maskUV = gl_Position.xy * 0.5 + 0.5;
}
)";

/// 片元着色器（GLSL 330 core）。
///
/// 输出 premultiplied alpha：桌宠窗口是透明叠加窗口，
/// 需要用 GL_ONE / GL_ONE_MINUS_SRC_ALPHA 混合，
/// 因此 RGB 必须预先乘以 alpha。
inline const char* kFragmentShader = R"(#version 330 core
in vec2 v_texCoord;
in vec2 v_maskUV;

uniform sampler2D s_texture0;
uniform sampler2D s_mask;
uniform vec4 u_baseColor;
uniform float u_useMask;
uniform float u_invertMask;
/// 遮罩通道标志：>0.5 时只输出几何覆盖度（alpha），完全忽略贴图内容。
/// Cubism 的遮罩是「另一块部件的几何形状」，与它贴图上哪里透明无关；
/// 早期版本用贴图 alpha 当覆盖度，导致遮罩范围收缩 → 被裁剪部件出现透明破洞。
uniform float u_maskPass;
out vec4 fragColor;

void main() {
    // --- 遮罩通道：只输出几何覆盖度 ---
    // 遮罩纹理的 RGB 无关紧要（主 pass 只采样 .a），这里输出纯 alpha。
    // 用 GL_ONE/ONE_MINUS_SRC_ALPHA 叠加多个遮罩 => alpha 累积即「并集」，
    // 与官方 Cubism 把多个 mask 画进同一张裁剪缓冲的语义一致。
    if (u_maskPass > 0.5) {
        fragColor = vec4(u_baseColor.a);
        return;
    }

    vec4 texColor = texture(s_texture0, v_texCoord);

    // Live2D 纹理本身是 **premultiplied alpha**（官方 Cubism 导出规范即如此），
    // 因此 RGB 已经乘过 alpha，这里**不能**再乘一次
    // （二次预乘会让半透明区域变暗、边缘发黑）。
    vec4 color = texColor * u_baseColor;

    if (u_useMask > 0.5) {
        // 遮罩纹理里存的是遮罩部件的覆盖度（在 alpha 通道）。
        float m = texture(s_mask, v_maskUV).a;
        // 反转遮罩是「挖洞」：遮罩范围内不显示，范围外才显示。
        if (u_invertMask > 0.5) m = 1.0 - m;
        // premultiplied 下 RGB 与 A 一起乘才保持预乘关系。
        color *= m;
    }

    // 加法混合由 GL 层的 glBlendFuncSeparate（Add: RGB ONE/ONE, A ZERO/ONE）
    // 完成；片元阶段拿不到目标色，钳制无意义（帧缓冲归一化会处理溢出）。
    // 早期这里有一段 u_additive 分支，但 uniform 从未被设置过，属死代码。
    fragColor = color;
}
)";

/// 编译着色器程序。
inline GLuint CompileProgram(const char* vertexSrc, const char* fragmentSrc) {
    auto compile = [](GLenum type, const char* src) -> GLuint {
        const GLuint shader = glCreateShader(type);
        if (!shader) return 0;
        glShaderSource(shader, 1, &src, nullptr);
        glCompileShader(shader);
        GLint ok = GL_FALSE;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[1024] = {0};
            glGetShaderInfoLog(shader, sizeof(log) - 1, nullptr, log);
            std::fprintf(stderr, "[Live2D] 着色器编译失败：%s\n", log);
            glDeleteShader(shader);
            return 0;
        }
        return shader;
    };

    const GLuint vs = compile(GL_VERTEX_SHADER, vertexSrc);
    if (!vs) return 0;
    const GLuint fs = compile(GL_FRAGMENT_SHADER, fragmentSrc);
    if (!fs) {
        glDeleteShader(vs);
        return 0;
    }

    const GLuint program = glCreateProgram();
    if (!program) {
        glDeleteShader(vs);
        glDeleteShader(fs);
        return 0;
    }
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glLinkProgram(program);

    GLint ok = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    // 链接后即可删除着色器对象，程序会持有它们的引用。
    glDetachShader(program, vs);
    glDetachShader(program, fs);
    glDeleteShader(vs);
    glDeleteShader(fs);

    if (!ok) {
        char log[1024] = {0};
        glGetProgramInfoLog(program, sizeof(log) - 1, nullptr, log);
        std::fprintf(stderr, "[Live2D] 着色器链接失败：%s\n", log);
        glDeleteProgram(program);
        return 0;
    }
    return program;
}

/// 创建 1x1 的白色占位纹理。
///
/// 纹理加载失败时用它顶上，保证模型仍能以「纯白块」的形式显示，
/// 而不是因为一张纹理缺失就整个模型不可见。
inline GLuint CreateWhiteTexture() {
    GLuint texture = 0;
    glGenTextures(1, &texture);
    if (!texture) return 0;
    glBindTexture(GL_TEXTURE_2D, texture);
    const unsigned char pixels[4] = {255, 255, 255, 255};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    return texture;
}

/// 用 stb_image 读取纹理文件并上传到 GL。
///
/// Live2D 的纹理 UV 原点在左上，而 OpenGL 纹理坐标原点在左下。
/// 这里采用与官方 Cubism 相同的做法：**上传时不翻转行序**，
/// 由顶点着色器做 `1.0 - v` 还原。
///
/// @return 成功返回纹理 id；失败返回 0。

// ---------------------------------------------------------------------------
// Impl：把「有状态的数据」收拢到一个结构里，避免头文件暴露实现细节。
// ---------------------------------------------------------------------------

struct Live2DModel::Impl {
    /// .model3.json 的解析结果。
    Live2DManifest manifest;

    /// Cubism 模型句柄。
    cubism::Model* model = nullptr;

    /// 画布信息（决定模型单位到像素的换算）。
    cubism::CanvasInfo canvas;

    /// 纹理 id 列表（顺序与 manifest.texturePaths 一致）。
    std::vector<GLuint> textures;

    /// 已解析的动作文件。
    std::vector<Motion> motions;
    /// 与 motions 一一对应的显示名（控制台 action list / action <name> do）。
    std::vector<std::string> motionNames;

    /// 静止姿势：从所有动作的 PartOpacity 首帧采样里推导出的默认部件不透明度。
    /// 动作队列为空时也把这几套互斥身体收敛到唯一一套，避免「同时多个身体」。
    PartOpacityMap defaultPartOpacity;
    /// partId -> Core 部件组下标（加载后解析一次，避免每帧字符串查找）。
    std::map<std::string, int> partIndexByName;
    /// 是否至少存在一条部件不透明度曲线（无则完全跳过 part 写入，零开销）。
    bool hasPartOpacityCurves = false;

    /// 动作组 -> 动作下标，用于随机播放。
    std::vector<std::vector<int>> motionGroups;

    /// 每个部件对应的 VAO / VBO / EBO。
    struct DrawableBuffers {
        GLuint vao = 0;
        GLuint vbo = 0;
        GLuint ebo = 0;
        int indexCount = 0;
    };
    std::vector<DrawableBuffers> buffers;

    /// 着色器程序与 uniform 位置。
    GLuint program = 0;
    GLint uniformMatrix = -1;
    GLint uniformTexture = -1;
    GLint uniformBaseColor = -1;
    GLint uniformMask = -1;
    GLint uniformUseMask = -1;
    GLint uniformInvertMask = -1;
    GLint uniformMaskPass = -1;

    /// 白色占位纹理。
    GLuint whiteTexture = 0;

    /// 遮罩纹理（离屏 FBO）。
    ///
    /// Cubism 的遮罩是「另一块部件的几何」：被它遮住的部件只显示落在
    /// 遮罩范围内的部分。官方渲染器把遮罩单独画进一张纹理，再用它裁剪。
    /// 这里照此实现：遮罩用与主画面**同一个 MVP 矩阵**画进 FBO，
    /// 于是「模型坐标 → 遮罩纹理 UV」与「模型坐标 → 裁剪空间」一一对应，
    /// 片元着色器按裁剪空间坐标采样即可。
    struct MaskTarget {
        GLuint framebuffer = 0;
        GLuint texture = 0;
        int width = 0;
        int height = 0;
    };
    MaskTarget mask;

    /// 加法混合（发光部件）的离屏目标。
    ///
    /// 【为什么需要单独一张离屏纹理】
    ///   官方 Cubism 5.3+ 的渲染器把发光部件画进一张离屏纹理，
    ///   再用 ColorBlend 着色器做 min(src + dst, 1.0) 的**钳制**相加。
    ///   直接在主帧缓冲上用 GL_ONE/GL_ONE 相加，RGB 会无界累加：
    ///   多个高光部件叠在一起就把整块画面推到纯白——
    ///   这正是「Live2D 渲染异常偏白」的成因
    ///   （实测：白像素占比从 0.61% 暴涨到 15.00%）。
    ///
    ///   这里用等效但更轻量的做法：加法部件画进离屏纹理后，
    ///   以「钳制相加」的方式合成回主画面，
    ///   数学上与官方的 min(src + dst, 1.0) 一致。
    struct BlendTarget {
        GLuint framebuffer = 0;
        GLuint texture = 0;
        int width = 0;
        int height = 0;
    };
    BlendTarget blend;

    /// 每个部件的遮罩列表（模型加载后是静态的，只解析一次）。
    std::vector<std::vector<cubism::MaskRef>> masks;

    /// 被别的部件当作遮罩使用的部件下标。
    /// 这些部件**不直接画进主画面**，只用于生成遮罩纹理。
    std::vector<char> isMaskDrawable;

    /// 上一帧的部件数量，用于检测模型结构变化。
    int drawableCount = 0;

    /// 遮罩关系是否已解析。
    bool masksResolved = false;

    /// 真实内容包围盒（模型单位）：由 Load() 遍历可见部件顶点算出。
    /// 画布 canvas.sizeInPixels 往往远大于角色本身（大量透明留白），
    /// 用画布做窗口宽高比会把模型缩得很小甚至横向截断；内容帧才是
    /// 「模型渲染的真实像素」对应的取景框。见 Live2DFrame.hpp。
    ppet::live2d::ContentFrame contentFrame;

    /// Live2D 物理（头发/裙摆摇曳）。
    Live2DPhysics physics;

    /// 物理涉及到的参数名 -> Cubism 参数索引（加载时解析一次）。
    std::map<std::string, int> physicsParamIndex;

    /// 物理输入/输出用到的参数缓存（每帧从 Cubism 读入、算完写回）。
    std::map<std::string, float> physicsParams;

    /// 仅「输出」参数名 -> Cubism 索引（Stabilize 后需要把静止姿势刷进 Cubism）。
    std::map<std::string, int> physicsOutputIndex;
};

}  // namespace ppet::live2d
