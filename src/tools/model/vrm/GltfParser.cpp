// PPet - C++ 移植版
// glTF 2.0 / GLB 容器解析器实现。
//
// 关于 GLB 容器：
//   布局为 magic("glTF") + version(2) + length + 若干 chunk，
//   每个 chunk 为 chunkLength + chunkType + chunkData。
//   chunkType 为 0x4E4F534A("JSON") 与 0x004E4942("BIN")。
//   JSON chunk 末尾用空格(0x20)补齐、最后补一个 0x00；
//   BIN chunk 末尾用 0x00 补齐。解析 JSON 前必须先去掉这些填充字节，
//   否则 nlohmann 会因为尾随的 0x00 而报错。
//
// 关于坐标与矩阵：
//   glTF 的 matrix 是列主序 16 个浮点数，平移在 [12..14]，
//   与 core/Math.hpp 中 Mat4（m[col * 4 + row]）的内存布局完全一致，
//   因此矩阵可以直接拷贝，不需要转置。
#include <src/tools/core/FileIO.hpp>
#include <src/tools/model/vrm/GltfParser.hpp>
#include <src/tools/model/vrm/GltfParserDetail.hpp>
#include <src/tools/model/vrm/GltfJsonUtil.hpp>
#include <src/tools/model/vrm/GltfAccessors.hpp>
#include <src/tools/model/vrm/GltfUri.hpp>
#include <src/tools/model/vrm/OutlineWidth.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <sstream>

namespace ppet::vrm {
namespace {
using namespace ppet::vrm::detail;








}  // namespace

// ---------------------------------------------------------------------------
// 四元数 -> 矩阵（glTF 的 rotation 是 xyzw 顺序的四元数）
// ---------------------------------------------------------------------------

Mat4 QuaternionToMat4(const Vec4& q) {
    const float x = q.x, y = q.y, z = q.z, w = q.w;
    const float len2 = x * x + y * y + z * z + w * w;
    if (len2 < kEpsilon) return Mat4::Identity();
    // 归一化：导出器给出的四元数理论上已归一，但恶意 / 损坏文件未必。
    const float inv = 1.0f / std::sqrt(len2);
    const float nx = x * inv, ny = y * inv, nz = z * inv, nw = w * inv;

    Mat4 r;
    r.At(0, 0) = 1.0f - 2.0f * (ny * ny + nz * nz);
    r.At(0, 1) = 2.0f * (nx * ny - nz * nw);
    r.At(0, 2) = 2.0f * (nx * nz + ny * nw);
    r.At(1, 0) = 2.0f * (nx * ny + nz * nw);
    r.At(1, 1) = 1.0f - 2.0f * (nx * nx + nz * nz);
    r.At(1, 2) = 2.0f * (ny * nz - nx * nw);
    r.At(2, 0) = 2.0f * (nx * nz - ny * nw);
    r.At(2, 1) = 2.0f * (ny * nz + nx * nw);
    r.At(2, 2) = 1.0f - 2.0f * (nx * nx + ny * ny);
    return r;
}

/// 把列主序矩阵近似分解成 TRS（忽略错切与非均匀缩放带来的旋转耦合）。
/// 只在节点使用 matrix 字段时使用，目的是让动画能按分量覆盖。
static void DecomposeMat4(const Mat4& m, Vec3& translation, Vec4& rotation, Vec3& scale) {
    translation = Vec3(m.At(0, 3), m.At(1, 3), m.At(2, 3));

    Vec3 axisX(m.At(0, 0), m.At(1, 0), m.At(2, 0));
    Vec3 axisY(m.At(0, 1), m.At(1, 1), m.At(2, 1));
    Vec3 axisZ(m.At(0, 2), m.At(1, 2), m.At(2, 2));
    scale = Vec3(Length(axisX), Length(axisY), Length(axisZ));
    if (scale.x < kEpsilon || scale.y < kEpsilon || scale.z < kEpsilon) {
        rotation = Vec4(0.0f, 0.0f, 0.0f, 1.0f);
        scale = Vec3(1.0f, 1.0f, 1.0f);
        return;
    }
    axisX = axisX / scale.x;
    axisY = axisY / scale.y;
    axisZ = axisZ / scale.z;

    // 用三个基向量构造旋转矩阵，再转成四元数。
    const float m00 = axisX.x, m01 = axisY.x, m02 = axisZ.x;
    const float m10 = axisX.y, m11 = axisY.y, m12 = axisZ.y;
    const float m20 = axisX.z, m21 = axisY.z, m22 = axisZ.z;
    const float trace = m00 + m11 + m22;
    float x = 0.0f, y = 0.0f, z = 0.0f, w = 1.0f;
    if (trace > 0.0f) {
        const float s = std::sqrt(trace + 1.0f) * 2.0f;
        w = 0.25f * s;
        x = (m21 - m12) / s;
        y = (m02 - m20) / s;
        z = (m10 - m01) / s;
    } else if (m00 > m11 && m00 > m22) {
        const float s = std::sqrt(1.0f + m00 - m11 - m22) * 2.0f;
        w = (m21 - m12) / s;
        x = 0.25f * s;
        y = (m01 + m10) / s;
        z = (m02 + m20) / s;
    } else if (m11 > m22) {
        const float s = std::sqrt(1.0f + m11 - m00 - m22) * 2.0f;
        w = (m02 - m20) / s;
        x = (m01 + m10) / s;
        y = 0.25f * s;
        z = (m12 + m21) / s;
    } else {
        const float s = std::sqrt(1.0f + m22 - m00 - m11) * 2.0f;
        w = (m10 - m01) / s;
        x = (m02 + m20) / s;
        y = (m12 + m21) / s;
        z = 0.25f * s;
    }
    rotation = Vec4(x, y, z, w);
}

// ---------------------------------------------------------------------------
// GltfDocument：accessor 读取
// ---------------------------------------------------------------------------



bool GltfDocument::GetImageBytes(int imageIndex, std::vector<unsigned char>& out,
                                 std::string& mimeType, std::string& error) const {
    out.clear();
    mimeType.clear();
    if (imageIndex < 0 || static_cast<std::size_t>(imageIndex) >= images_.size()) {
        error = "图片索引越界";
        return false;
    }
    const GltfImage& image = images_[static_cast<std::size_t>(imageIndex)];
    mimeType = image.mimeType;

    if (image.bufferView >= 0) {
        if (static_cast<std::size_t>(image.bufferView) >= bufferViews_.size()) {
            error = "图片的 bufferView 索引越界";
            return false;
        }
        const GltfBufferView& view = bufferViews_[static_cast<std::size_t>(image.bufferView)];
        if (view.buffer < 0 || static_cast<std::size_t>(view.buffer) >= buffers_.size()) {
            error = "图片的 buffer 索引越界";
            return false;
        }
        const GltfBuffer& buffer = buffers_[static_cast<std::size_t>(view.buffer)];
        if (view.byteOffset > buffer.data.size() ||
            view.byteLength > buffer.data.size() - view.byteOffset) {
            error = "图片数据超出 buffer 范围";
            return false;
        }
        out.assign(buffer.data.begin() + static_cast<std::ptrdiff_t>(view.byteOffset),
                   buffer.data.begin() + static_cast<std::ptrdiff_t>(view.byteOffset +
                                                                    view.byteLength));
        return true;
    }

    if (image.uri.empty()) {
        error = "图片既没有 uri 也没有 bufferView";
        return false;
    }
    if (image.uri.compare(0, 5, "data:") == 0) {
        std::string mime;
        if (!ParseDataUri(image.uri, out, mime, error)) return false;
        if (mimeType.empty()) mimeType = mime;
        return true;
    }
    // 外部文件：相对模型文件所在目录，且必须仍在该目录内（防目录穿越）。
    const std::string rel = PercentDecode(image.uri);
    std::string full;
    if (!ResolveUriInsideBase(baseDir_, rel, full)) {
        error = "图片 URI 指向模型目录之外，已拒绝：" + rel;
        return false;
    }
    if (!ReadWholeFile(full, out, error)) return false;
    if (mimeType.empty()) {
        if (full.size() >= 4 && full.compare(full.size() - 4, 4, ".png") == 0) {
            mimeType = "image/png";
        } else if (full.size() >= 4 && full.compare(full.size() - 4, 4, ".jpg") == 0) {
            mimeType = "image/jpeg";
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// 解析
// ---------------------------------------------------------------------------

/// 内部构建器：GltfDocument 的私有数据只有它可以写入。
struct GltfParserAccess {

/// 解析 buffers（含 GLB 的 BIN chunk 与外部 / data URI 资源）。
static bool ParseBuffers(const nlohmann::json& root, const std::string& baseDir,
                  const std::vector<unsigned char>& glbBin, bool hasGlbBin,
                  GltfDocument& doc, std::string& error) {
    const auto it = root.find("buffers");
    if (it == root.end() || !it->is_array()) {
        // 没有 buffers 段：GLB 里仍然可能有一个 BIN chunk（规范上 buffer 0 即为它）。
        if (hasGlbBin) {
            GltfBuffer buffer;
            buffer.data = glbBin;
            doc.buffers_.push_back(std::move(buffer));
        }
        return true;
    }
    if (it->size() > kMaxBufferCount) {
        error = "buffer 数量超出上限";
        return false;
    }
    for (std::size_t i = 0; i < it->size(); ++i) {
        const nlohmann::json& item = (*it)[i];
        GltfBuffer buffer;
        buffer.uri = GetStringOr(item, "uri", std::string());

        if (buffer.uri.empty()) {
            // 没有 uri 的 buffer 只能是 GLB 的第 0 号 buffer（BIN chunk）。
            // 少数导出器会写出更多没有 uri 的 buffer，这里按「空 buffer」处理，
            // 后续访问它的 accessor 会因为越界而读不出数据，不会崩溃。
            if (i == 0 && hasGlbBin) {
                buffer.data = glbBin;
            } else {
                std::ostringstream oss;
                oss << "buffer " << i << " 缺少 uri 且不是 GLB 的 BIN 块，按空 buffer 处理";
                doc.warnings_.push_back(oss.str());
            }
        } else if (buffer.uri.compare(0, 5, "data:") == 0) {
            std::string mime;
            if (!ParseDataUri(buffer.uri, buffer.data, mime, error)) {
                std::ostringstream oss;
                oss << "buffer " << i << "：" << error;
                error = oss.str();
                return false;
            }
        } else {
            const std::string rel = PercentDecode(buffer.uri);
            std::string full;
            if (!ResolveUriInsideBase(baseDir, rel, full)) {
                error = "buffer " + std::to_string(i) + " 的 URI 指向模型目录之外，已拒绝：" + rel;
                return false;
            }
            if (!ReadWholeFile(full, buffer.data, error)) {
                std::ostringstream oss;
                oss << "buffer " << i << "：" << error;
                error = oss.str();
                return false;
            }
        }
        doc.buffers_.push_back(std::move(buffer));
    }
    return true;
}

/// 解析 bufferViews。
static bool ParseBufferViews(const nlohmann::json& root, GltfDocument& doc, std::string& error) {
    const auto it = root.find("bufferViews");
    if (it == root.end() || !it->is_array()) return true;
    if (it->size() > kMaxBufferCount * 16) {
        error = "bufferView 数量超出上限";
        return false;
    }
    doc.bufferViews_.reserve(it->size());
    for (std::size_t i = 0; i < it->size(); ++i) {
        const nlohmann::json& item = (*it)[i];
        GltfBufferView view;
        view.buffer = GetIntOr(item, "buffer", -1);
        const auto off = item.find("byteOffset");
        if (off != item.end() && off->is_number()) {
            const double d = off->get<double>();
            if (d < 0 || d > 4294967295.0) {
                error = "bufferView 的 byteOffset 非法";
                return false;
            }
            view.byteOffset = static_cast<std::size_t>(d);
        }
        const auto len = item.find("byteLength");
        if (len != item.end() && len->is_number()) {
            const double d = len->get<double>();
            if (d < 0 || d > 4294967295.0) {
                error = "bufferView 的 byteLength 非法";
                return false;
            }
            view.byteLength = static_cast<std::size_t>(d);
        }
        const auto stride = item.find("byteStride");
        if (stride != item.end() && stride->is_number()) {
            const double d = stride->get<double>();
            if (d < 0 || d > 512) {
                error = "bufferView 的 byteStride 非法";
                return false;
            }
            view.byteStride = static_cast<std::size_t>(d);
        }
        doc.bufferViews_.push_back(view);
    }
    return true;
}

/// 解析 accessors。
static bool ParseAccessors(const nlohmann::json& root, GltfDocument& doc, std::string& error) {
    const auto it = root.find("accessors");
    if (it == root.end() || !it->is_array()) return true;
    if (it->size() > kMaxAccessorCount) {
        error = "accessor 数量超出上限";
        return false;
    }
    doc.accessors_.reserve(it->size());
    for (std::size_t i = 0; i < it->size(); ++i) {
        const nlohmann::json& item = (*it)[i];
        GltfAccessor acc;
        acc.bufferView = GetIntOr(item, "bufferView", -1);
        const auto off = item.find("byteOffset");
        if (off != item.end() && off->is_number()) {
            const double d = off->get<double>();
            if (d < 0 || d > 4294967295.0) {
                error = "accessor 的 byteOffset 非法";
                return false;
            }
            acc.byteOffset = static_cast<std::size_t>(d);
        }
        acc.componentType = GetIntOr(item, "componentType", kGltfFloat);
        acc.normalized = GetBoolOr(item, "normalized", false);
        const auto count = item.find("count");
        if (count != item.end() && count->is_number()) {
            const double d = count->get<double>();
            if (d < 0 || d > static_cast<double>(kMaxAccessorCount)) {
                error = "accessor 的 count 非法或超出上限";
                return false;
            }
            acc.count = static_cast<std::size_t>(d);
        }
        acc.type = TypeFromString(GetStringOr(item, "type", "SCALAR"));

        // sparse accessor：解析 count/indices/values（缺陷 2.1.3）。
        // 只读入结构，真正的边界校验与覆盖发生在读取数据时（ApplySparse）。
        const auto sparseIt = item.find("sparse");
        if (sparseIt != item.end() && sparseIt->is_object()) {
            const nlohmann::json& sp = *sparseIt;
            GltfSparse& sparse = acc.sparse;
            sparse.present = true;
            sparse.count = static_cast<std::size_t>(
                std::max(0.0, std::min(static_cast<double>(kMaxAccessorCount),
                                       GetDoubleOr(sp, "count", 0.0))));
            const auto indicesIt = sp.find("indices");
            if (indicesIt == sp.end() || !indicesIt->is_object() ||
                indicesIt->find("bufferView") == indicesIt->end()) {
                error = "accessor 的 sparse 缺少 indices.bufferView";
                return false;
            }
            sparse.indicesBufferView = GetIntOr(*indicesIt, "bufferView", -1);
            if (const auto bo = indicesIt->find("byteOffset");
                bo != indicesIt->end() && bo->is_number()) {
                const double d = bo->get<double>();
                if (d < 0 || d > 4294967295.0) {
                    error = "sparse indices 的 byteOffset 非法";
                    return false;
                }
                sparse.indicesByteOffset = static_cast<std::size_t>(d);
            }
            sparse.indicesComponentType =
                GetIntOr(*indicesIt, "componentType", kGltfUnsignedShort);
            // 规范只允许 indices 是无符号整数类型。
            if (sparse.indicesComponentType != kGltfUnsignedByte &&
                sparse.indicesComponentType != kGltfUnsignedShort &&
                sparse.indicesComponentType != kGltfUnsignedInt) {
                error = "sparse indices 的 componentType 非法";
                return false;
            }
            const auto valuesIt = sp.find("values");
            if (valuesIt == sp.end() || !valuesIt->is_object() ||
                valuesIt->find("bufferView") == valuesIt->end()) {
                error = "accessor 的 sparse 缺少 values.bufferView";
                return false;
            }
            sparse.valuesBufferView = GetIntOr(*valuesIt, "bufferView", -1);
            if (const auto bo = valuesIt->find("byteOffset");
                bo != valuesIt->end() && bo->is_number()) {
                const double d = bo->get<double>();
                if (d < 0 || d > 4294967295.0) {
                    error = "sparse values 的 byteOffset 非法";
                    return false;
                }
                sparse.valuesByteOffset = static_cast<std::size_t>(d);
            }
        }

        doc.accessors_.push_back(acc);
    }
    return true;
}

/// 读取图元属性里的 accessor 索引（缺失时返回 -1）。
static int GetAttributeAccessor(const nlohmann::json& primitive, const char* name) {
    const auto attrs = primitive.find("attributes");
    if (attrs == primitive.end() || !attrs->is_object()) return -1;
    const auto it = attrs->find(name);
    if (it == attrs->end() || !it->is_number()) return -1;
    int v = -1;
    if (!JsonToInt(*it, v)) return -1;
    return v;
}

/// 读取 morph target 上的 accessor 索引（缺失时返回 -1）。
///
/// 注意：morph target 的结构与图元属性不同——accessor 索引直接挂在 target 对象上，
/// 不在 "attributes" 子对象里（glTF 2.0 规范 3.7.2.1）。
/// 例如 "targets": [ { "POSITION": 13, "NORMAL": 14 } ]。
static int GetTargetAccessor(const nlohmann::json& target, const char* name) {
    if (!target.is_object()) return -1;
    const auto it = target.find(name);
    if (it == target.end() || !it->is_number()) return -1;
    int v = -1;
    if (!JsonToInt(*it, v)) return -1;
    return v;
}

/// 解析 meshes（含 morph targets）。
static bool ParseMeshes(const nlohmann::json& root, GltfDocument& doc, std::string& error) {
    const auto it = root.find("meshes");
    if (it == root.end() || !it->is_array()) return true;
    if (it->size() > kMaxMeshCount) {
        error = "mesh 数量超出上限";
        return false;
    }
    doc.meshes_.reserve(it->size());
    for (std::size_t i = 0; i < it->size(); ++i) {
        const nlohmann::json& item = (*it)[i];
        GltfMesh mesh;
        mesh.name = GetStringOr(item, "name", std::string());

        const auto weights = item.find("weights");
        if (weights != item.end() && weights->is_array()) {
            mesh.weights.reserve(weights->size());
            for (const auto& w : *weights) {
                float v = 0.0f;
                if (JsonToFloat(w, v)) mesh.weights.push_back(v);
            }
        }
        // VRM 约定：morph 名字放在 mesh.extras.targetNames 里。
        const auto extras = item.find("extras");
        if (extras != item.end() && extras->is_object()) {
            const auto names = extras->find("targetNames");
            if (names != extras->end() && names->is_array()) {
                for (const auto& n : *names) {
                    if (n.is_string()) mesh.targetNames.push_back(n.get<std::string>());
                }
            }
        }

        const auto prims = item.find("primitives");
        if (prims != item.end() && prims->is_array()) {
            if (prims->size() > kMaxPrimitiveCount) {
                error = "primitive 数量超出上限";
                return false;
            }
            for (std::size_t p = 0; p < prims->size(); ++p) {
                const nlohmann::json& prim = (*prims)[p];
                GltfPrimitive primitive;
                primitive.mode = GetIntOr(prim, "mode", 4);
                primitive.material = GetIntOr(prim, "material", -1);
                primitive.indicesAccessor = GetIntOr(prim, "indices", -1);
                primitive.positionAccessor = GetAttributeAccessor(prim, "POSITION");
                primitive.normalAccessor = GetAttributeAccessor(prim, "NORMAL");
                primitive.texcoordAccessor = GetAttributeAccessor(prim, "TEXCOORD_0");
                primitive.tangentAccessor = GetAttributeAccessor(prim, "TANGENT");
                primitive.colorAccessor = GetAttributeAccessor(prim, "COLOR_0");
                primitive.jointsAccessor = GetAttributeAccessor(prim, "JOINTS_0");
                primitive.weightsAccessor = GetAttributeAccessor(prim, "WEIGHTS_0");

                const auto targets = prim.find("targets");
                if (targets != prim.end() && targets->is_array()) {
                    if (targets->size() > kMaxMorphTargetCount) {
                        error = "morph target 数量超出上限";
                        return false;
                    }
                    for (std::size_t t = 0; t < targets->size(); ++t) {
                        const nlohmann::json& tgt = (*targets)[t];
                        GltfPrimitive::MorphTarget target;
                        target.position = GetTargetAccessor(tgt, "POSITION");
                        target.normal = GetTargetAccessor(tgt, "NORMAL");
                        target.tangent = GetTargetAccessor(tgt, "TANGENT");
                        primitive.targets.push_back(target);
                    }
                }
                mesh.primitives.push_back(std::move(primitive));
            }
        }
        doc.meshes_.push_back(std::move(mesh));
    }
    return true;
}

/// 解析 nodes。
static bool ParseNodes(const nlohmann::json& root, GltfDocument& doc, std::string& error) {
    const auto it = root.find("nodes");
    if (it == root.end() || !it->is_array()) return true;
    if (it->size() > kMaxNodeCount) {
        error = "node 数量超出上限";
        return false;
    }
    doc.nodes_.reserve(it->size());
    for (std::size_t i = 0; i < it->size(); ++i) {
        const nlohmann::json& item = (*it)[i];
        GltfNode node;
        node.name = GetStringOr(item, "name", std::string());
        node.mesh = GetIntOr(item, "mesh", -1);
        node.skin = GetIntOr(item, "skin", -1);

        const auto children = item.find("children");
        if (children != item.end() && children->is_array()) {
            node.children.reserve(children->size());
            for (const auto& c : *children) {
                int v = -1;
                if (JsonToInt(c, v)) node.children.push_back(v);
            }
        }
        const auto weights = item.find("weights");
        if (weights != item.end() && weights->is_array()) {
            for (const auto& w : *weights) {
                float v = 0.0f;
                if (JsonToFloat(w, v)) node.weights.push_back(v);
            }
        }

        Mat4 matrix;
        if (GetMat4(item, "matrix", matrix)) {
            node.local = matrix;
            node.hasMatrix = true;
            // matrix 形式没有直接的 TRS，这里做一次近似分解（忽略错切），
            // 目的只是让动画采样能按分量覆盖。
            DecomposeMat4(matrix, node.translation, node.rotation, node.scale);
        } else {
            GetVec3(item, "translation", node.translation);
            GetVec3(item, "scale", node.scale);
            GetQuat(item, "rotation", node.rotation);
            node.local = Mat4::Translation(node.translation) *
                         QuaternionToMat4(node.rotation) * Mat4::Scale(node.scale);
        }
        doc.nodes_.push_back(std::move(node));
    }
    return true;
}

/// 解析 skins。
static bool ParseSkins(const nlohmann::json& root, GltfDocument& doc, std::string& error) {
    const auto it = root.find("skins");
    if (it == root.end() || !it->is_array()) return true;
    if (it->size() > kMaxSkinCount) {
        error = "skin 数量超出上限";
        return false;
    }
    doc.skins_.reserve(it->size());
    for (std::size_t i = 0; i < it->size(); ++i) {
        const nlohmann::json& item = (*it)[i];
        GltfSkin skin;
        skin.name = GetStringOr(item, "name", std::string());
        skin.inverseBindMatricesAccessor = GetIntOr(item, "inverseBindMatrices", -1);
        skin.skeleton = GetIntOr(item, "skeleton", -1);
        const auto joints = item.find("joints");
        if (joints != item.end() && joints->is_array()) {
            if (joints->size() > kMaxJointCount) {
                error = "skin 的关节数量超出上限";
                return false;
            }
            for (const auto& j : *joints) {
                int v = -1;
                if (JsonToInt(j, v)) skin.joints.push_back(v);
            }
        }
        doc.skins_.push_back(std::move(skin));
    }
    return true;
}

/// 读取纹理引用（{"index": 3, "texCoord": 0} 形式）。
static int GetTextureRef(const nlohmann::json& obj, const char* key) {
    if (!obj.is_object()) return -1;
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_object()) return -1;
    return GetIntOr(*it, "index", -1);
}

/// VRM 0.x：把 extensions.VRM.materialProperties 里同名材质的 MToon 属性
/// 叠加到已解析的 GltfMaterial 上。VRM 0.x 的 MToon 参数不在 VRMC_materials_mtoon
/// （那是 1.0 的写法），而在 root 的 VRM.materialProperties[].{float,vector,texture}Properties。
/// 缺失这一步会导致 VRM 0.x 模型的描边、阴影色、边缘光全部丢失（渲染异常）。
static void ApplyVrm0MaterialProperties(const nlohmann::json& root,
                                        const std::string& materialName, GltfMaterial& mat) {
    const auto extIt = root.find("extensions");
    if (extIt == root.end() || !extIt->is_object()) return;
    const auto vrmIt = extIt->find("VRM");
    if (vrmIt == extIt->end() || !vrmIt->is_object()) return;
    const auto propsIt = vrmIt->find("materialProperties");
    if (propsIt == vrmIt->end() || !propsIt->is_array()) return;

    const nlohmann::json* found = nullptr;
    for (const auto& entry : *propsIt) {
        if (GetStringOr(entry, "name", std::string()) == materialName) {
            found = &entry;
            break;
        }
    }
    if (found == nullptr || !found->is_object()) return;

    // 只有 MToon 着色器才带这些属性。
    const std::string shader = GetStringOr(*found, "shader", std::string());
    if (shader.find("MToon") == std::string::npos) return;

    const auto floatsIt = found->find("floatProperties");
    const auto vectorsIt = found->find("vectorProperties");
    const auto texturesIt = found->find("textureProperties");
    const nlohmann::json empty = nlohmann::json::object();
    const nlohmann::json& floats = (floatsIt != found->end() && floatsIt->is_object()) ? *floatsIt : empty;
    const nlohmann::json& vectors = (vectorsIt != found->end() && vectorsIt->is_object()) ? *vectorsIt : empty;
    const nlohmann::json& textures = (texturesIt != found->end() && texturesIt->is_object()) ? *texturesIt : empty;

    mat.hasMtoon = true;
    mat.shadingShiftFactor = GetFloatOr(floats, "_ShadeShift", mat.shadingShiftFactor);
    mat.shadingToonyFactor = GetFloatOr(floats, "_ShadeToony", mat.shadingToonyFactor);
    mat.rimLightingMixFactor = GetFloatOr(floats, "_RimLightingMix", mat.rimLightingMixFactor);
    mat.parametricRimFresnelPowerFactor =
        GetFloatOr(floats, "_RimFresnelPower", mat.parametricRimFresnelPowerFactor);
    mat.parametricRimLiftFactor = GetFloatOr(floats, "_RimLift", mat.parametricRimLiftFactor);
    mat.lightColorAttenuation =
        GetFloatOr(floats, "_LightColorAttenuation", mat.lightColorAttenuation);
    // VRM 0.x 的 giEqualization（对齐 TouhouVRM_C：未指定时默认 0，无暗部均衡）。
    mat.giEqualizationFactor = GetFloatOr(floats, "_GiEqualization", 0.0f);
    mat.indirectLightIntensity =
        GetFloatOr(floats, "_IndirectLightIntensity", mat.indirectLightIntensity);

    // 描边：VRM 0.x 用 _OutlineWidthMode 数值（1=world, 2=screen），
    // keywordMap.MTOON_OUTLINE_WIDTH_WORLD 也是标志；这里按数值映射。
    const int outlineMode = GetIntOr(floats, "_OutlineWidthMode", 0);
    if (outlineMode == 1) {
        mat.outlineWidthMode = "worldCoordinates";
    } else if (outlineMode == 2) {
        mat.outlineWidthMode = "screenCoordinates";
    }
    const float rawOutlineWidth = GetFloatOr(floats, "_OutlineWidth", mat.outlineWidthFactor);
    // 关键单位换算：VRM 0.x 的 world 模式 _OutlineWidth 需 *0.1 才是米（VRM 1.0
    // 直接就是米）。混用会把 0.08 当 0.08 米，1.67m 模型描边粗到 4.8% 遮住本体。
    // 规则集中在纯函数 ResolveOutlineWidthMeters，供单测覆盖。
    mat.outlineWidthFactor =
        ResolveOutlineWidthMeters(rawOutlineWidth, mat.outlineWidthMode, /*isVrm0=*/true);

    Vec3 color;
    if (GetVec3(vectors, "_ShadeColor", color)) mat.shadeColorFactor = color;
    if (GetVec3(vectors, "_RimColor", color)) mat.rimColorFactor = color;
    if (GetVec3(vectors, "_OutlineColor", color)) mat.outlineColorFactor = color;

    // VRM 0.x 的 textureProperties 值是 glTF texture 的整数下标。
    const auto shadeIt = textures.find("_ShadeTexture");
    if (shadeIt != textures.end()) {
        int idx = -1;
        if (JsonToInt(*shadeIt, idx)) mat.shadeMultiplyTexture = idx;
    }
    const auto rimIt = textures.find("_RimTexture");
    if (rimIt != textures.end()) {
        int idx = -1;
        if (JsonToInt(*rimIt, idx)) mat.rimMultiplyTexture = idx;
    }
    // VRM 0.x 的 MatCap（球面高光）贴图：MToon 的 _SphereAdd。
    // 与 VRM 1.0 的 matcapTexture 同义，统一存到 matcapTexture。
    const auto sphereIt = textures.find("_SphereAdd");
    if (sphereIt != textures.end()) {
        int idx = -1;
        if (JsonToInt(*sphereIt, idx)) mat.matcapTexture = idx;
    }
}

/// 解析 materials（含 VRMC_materials_mtoon / VRM 0.x materialProperties）。
static bool ParseMaterials(const nlohmann::json& root, GltfDocument& doc, std::string& error) {
    const auto it = root.find("materials");
    if (it == root.end() || !it->is_array()) return true;
    if (it->size() > kMaxMaterialCount) {
        error = "material 数量超出上限";
        return false;
    }
    doc.materials_.reserve(it->size());
    for (std::size_t i = 0; i < it->size(); ++i) {
        const nlohmann::json& item = (*it)[i];
        GltfMaterial mat;
        mat.name = GetStringOr(item, "name", std::string());
        mat.alphaMode = GetStringOr(item, "alphaMode", "OPAQUE");
        mat.alphaCutoff = GetFloatOr(item, "alphaCutoff", 0.5f);
        mat.doubleSided = GetBoolOr(item, "doubleSided", false);

        const auto pbr = item.find("pbrMetallicRoughness");
        if (pbr != item.end() && pbr->is_object()) {
            Vec4 base(1.0f, 1.0f, 1.0f, 1.0f);
            GetVec4(*pbr, "baseColorFactor", base);
            mat.baseColorFactor = base;
            mat.baseColorTexture = GetTextureRef(*pbr, "baseColorTexture");
            mat.metallicFactor = GetFloatOr(*pbr, "metallicFactor", 1.0f);
            mat.roughnessFactor = GetFloatOr(*pbr, "roughnessFactor", 1.0f);
        }
        GetVec3(item, "emissiveFactor", mat.emissiveFactor);
        mat.emissiveTexture = GetTextureRef(item, "emissiveTexture");
        mat.normalTexture = GetTextureRef(item, "normalTexture");
        mat.occlusionTexture = GetTextureRef(item, "occlusionTexture");

        const auto ext = item.find("extensions");
        if (ext != item.end() && ext->is_object()) {
            if (ext->contains("KHR_materials_unlit")) {
                mat.unlit = true;
            }
            const auto mtoon = ext->find("VRMC_materials_mtoon");
            if (mtoon != ext->end() && mtoon->is_object()) {
                mat.hasMtoon = true;
                GetVec3(*mtoon, "shadeColorFactor", mat.shadeColorFactor);
                mat.shadeMultiplyTexture = GetTextureRef(*mtoon, "shadeMultiplyTexture");
                mat.shadeColorTexture = GetTextureRef(*mtoon, "shadeColorTexture");
                GetVec3(*mtoon, "rimColorFactor", mat.rimColorFactor);
                mat.rimMultiplyTexture = GetTextureRef(*mtoon, "rimMultiplyTexture");
mat.rimColorTexture = GetTextureRef(*mtoon, "rimColorTexture");
    mat.rimLightingMixFactor = GetFloatOr(*mtoon, "rimLightingMixFactor", 0.0f);
    mat.outlineWidthMode = GetStringOr(*mtoon, "outlineWidthMode", "none");
                mat.outlineWidthFactor = GetFloatOr(*mtoon, "outlineWidthFactor", 0.0f);
                GetVec3(*mtoon, "outlineColorFactor", mat.outlineColorFactor);
                mat.outlineLightingMixFactor = GetFloatOr(*mtoon, "outlineLightingMixFactor", 1.0f);
                mat.lightColorAttenuation = GetFloatOr(*mtoon, "lightColorAttenuation", 0.5f);
                mat.indirectLightIntensity = GetFloatOr(*mtoon, "indirectLightIntensity", 0.1f);
                mat.reflectanceFactor = GetFloatOr(*mtoon, "reflectanceFactor", 0.5f);
                mat.reflectanceTexture = GetTextureRef(*mtoon, "reflectanceTexture");
                mat.clearCoatFactor = GetFloatOr(*mtoon, "clearCoatFactor", 0.0f);
                mat.clearCoatRoughnessFactor =
                    GetFloatOr(*mtoon, "clearCoatRoughnessFactor", 0.0f);
                GetVec3(*mtoon, "sheenColorFactor", mat.sheenColorFactor);
                mat.sheenRoughnessFactor = GetFloatOr(*mtoon, "sheenRoughnessFactor", 0.5f);
                mat.shadingShiftFactor = GetFloatOr(*mtoon, "shadingShiftFactor", 0.0f);
                mat.shadingToonyFactor = GetFloatOr(*mtoon, "shadingToonyFactor", 0.9f);
                mat.parametricRimFresnelPowerFactor =
                    GetFloatOr(*mtoon, "parametricRimFresnelPowerFactor", 5.0f);
                mat.parametricRimLiftFactor =
                    GetFloatOr(*mtoon, "parametricRimLiftFactor", 0.0f);
                // 间接光均衡（VRM 1.0 giEqualizationFactor）：提升暗部。
                mat.giEqualizationFactor =
                    GetFloatOr(*mtoon, "giEqualizationFactor", 0.9f);
                // MatCap（球面高光贴图）：VRM 1.0 MToon 的 matcapTexture 与颜色因子。
                mat.matcapTexture = GetTextureRef(*mtoon, "matcapTexture");
                GetVec3(*mtoon, "matcapFactor", mat.matcapFactor);
            }
        }
        // VRM 0.x 兜底：VRM 1.0 的 VRMC_materials_mtoon 没命中时，
        // 尝试从 root 的 VRM.materialProperties 按材质名读取 MToon 属性。
        if (!mat.hasMtoon) {
            ApplyVrm0MaterialProperties(root, mat.name, mat);
        }
        doc.materials_.push_back(std::move(mat));
    }
    return true;
}

/// 解析 images / samplers / textures。
static bool ParseTextures(const nlohmann::json& root, GltfDocument& doc, std::string& error) {
    const auto images = root.find("images");
    if (images != root.end() && images->is_array()) {
        if (images->size() > kMaxImageCount) {
            error = "image 数量超出上限";
            return false;
        }
        for (std::size_t i = 0; i < images->size(); ++i) {
            const nlohmann::json& item = (*images)[i];
            GltfImage image;
            image.name = GetStringOr(item, "name", std::string());
            image.mimeType = GetStringOr(item, "mimeType", std::string());
            image.uri = GetStringOr(item, "uri", std::string());
            image.bufferView = GetIntOr(item, "bufferView", -1);
            doc.images_.push_back(std::move(image));
        }
    }

    const auto samplers = root.find("samplers");
    if (samplers != root.end() && samplers->is_array()) {
        for (std::size_t i = 0; i < samplers->size(); ++i) {
            const nlohmann::json& item = (*samplers)[i];
            GltfSampler sampler;
            sampler.magFilter = GetIntOr(item, "magFilter", sampler.magFilter);
            sampler.minFilter = GetIntOr(item, "minFilter", sampler.minFilter);
            sampler.wrapS = GetIntOr(item, "wrapS", sampler.wrapS);
            sampler.wrapT = GetIntOr(item, "wrapT", sampler.wrapT);
            doc.samplers_.push_back(sampler);
        }
    }

    const auto textures = root.find("textures");
    if (textures != root.end() && textures->is_array()) {
        if (textures->size() > kMaxTextureCount) {
            error = "texture 数量超出上限";
            return false;
        }
        for (std::size_t i = 0; i < textures->size(); ++i) {
            const nlohmann::json& item = (*textures)[i];
            GltfTexture texture;
            texture.source = GetIntOr(item, "source", -1);
            texture.sampler = GetIntOr(item, "sampler", -1);
            const auto ext = item.find("extensions");
            if (ext != item.end() && ext->is_object()) {
                const auto transform = ext->find("KHR_texture_transform");
                if (transform != ext->end() && transform->is_object()) {
                    texture.hasTransform = true;
                    const auto off = transform->find("offset");
                    if (off != transform->end() && off->is_array() && off->size() >= 2) {
                        float x = 0.0f, y = 0.0f;
                        if (JsonToFloat((*off)[0], x) && JsonToFloat((*off)[1], y)) {
                            texture.uvOffset = Vec2(x, y);
                        }
                    }
                    const auto scale = transform->find("scale");
                    if (scale != transform->end() && scale->is_array() && scale->size() >= 2) {
                        float x = 1.0f, y = 1.0f;
                        if (JsonToFloat((*scale)[0], x) && JsonToFloat((*scale)[1], y)) {
                            texture.uvScale = Vec2(x, y);
                        }
                    }
                    texture.uvRotation = GetFloatOr(*transform, "rotation", 0.0f);
                }
            }
            doc.textures_.push_back(std::move(texture));
        }
    }
    return true;
}

/// 解析 animations。
static bool ParseAnimations(const nlohmann::json& root, GltfDocument& doc, std::string& error) {
    const auto it = root.find("animations");
    if (it == root.end() || !it->is_array()) return true;
    if (it->size() > kMaxAnimationCount) {
        error = "animation 数量超出上限";
        return false;
    }
    doc.animations_.reserve(it->size());
    for (std::size_t i = 0; i < it->size(); ++i) {
        const nlohmann::json& item = (*it)[i];
        GltfAnimation anim;
        anim.name = GetStringOr(item, "name", std::string());

        const auto samplers = item.find("samplers");
        if (samplers != item.end() && samplers->is_array()) {
            for (std::size_t s = 0; s < samplers->size(); ++s) {
                const nlohmann::json& sitem = (*samplers)[s];
                GltfAnimationSampler sampler;
                sampler.input = GetIntOr(sitem, "input", -1);
                sampler.output = GetIntOr(sitem, "output", -1);
                sampler.interpolation = GetStringOr(sitem, "interpolation", "LINEAR");
                anim.samplers.push_back(std::move(sampler));
            }
        }
        const auto channels = item.find("channels");
        if (channels != item.end() && channels->is_array()) {
            for (std::size_t c = 0; c < channels->size(); ++c) {
                const nlohmann::json& citem = (*channels)[c];
                GltfAnimationChannel channel;
                channel.sampler = GetIntOr(citem, "sampler", -1);
                const auto target = citem.find("target");
                if (target != citem.end() && target->is_object()) {
                    channel.node = GetIntOr(*target, "node", -1);
                    channel.path = GetStringOr(*target, "path", std::string());
                }
                anim.channels.push_back(std::move(channel));
            }
        }
        doc.animations_.push_back(std::move(anim));
    }
    return true;
}

/// 解析场景：确定当前场景的根节点。
///
/// 规范要求 scene 指向 scenes 里的一个条目；如果 scenes 缺失，
/// 则把所有「没有被任何节点当作子节点」的节点当作根节点（等价于规范里的隐式场景）。
/// 解析 scenes。
///
/// 场景里的节点索引必须落在 nodes 数组范围内，校验放在 Validate 里统一做，
/// 这里先原样保留。
static void ParseScenes(const nlohmann::json& root, GltfDocument& doc) {
    const auto scenes = root.find("scenes");
    int sceneIndex = GetIntOr(root, "scene", 0);
    if (scenes != root.end() && scenes->is_array() && !scenes->empty()) {
        if (sceneIndex < 0 || static_cast<std::size_t>(sceneIndex) >= scenes->size()) {
            sceneIndex = 0;
        }
        const nlohmann::json& scene = (*scenes)[static_cast<std::size_t>(sceneIndex)];
        const auto nodes = scene.find("nodes");
        if (nodes != scene.end() && nodes->is_array()) {
            for (const auto& n : *nodes) {
                int v = -1;
                if (JsonToInt(n, v) && v >= 0 &&
                    static_cast<std::size_t>(v) < doc.nodes_.size()) {
                    doc.sceneRoots_.push_back(v);
                }
            }
        }
        return;
    }
    // 没有 scenes：把所有父节点不存在的节点当作根节点。
    std::vector<bool> hasParent(doc.nodes_.size(), false);
    for (const GltfNode& node : doc.nodes_) {
        for (const int child : node.children) {
            if (child >= 0 && static_cast<std::size_t>(child) < hasParent.size()) {
                hasParent[static_cast<std::size_t>(child)] = true;
            }
        }
    }
    for (std::size_t i = 0; i < doc.nodes_.size(); ++i) {
        if (!hasParent[i]) doc.sceneRoots_.push_back(static_cast<int>(i));
    }
}

/// 构造「xxx 的索引 N 越界（共 M 项）」形式的中文错误信息。
static std::string IndexOutOfRange(const char* what, int index, std::size_t count) {
    std::ostringstream oss;
    oss << what << " 的索引 " << index << " 越界（共 " << count << " 项）";
    return oss.str();
}

/// 校验整个文档的索引引用是否合法，并检测节点树里的环。
///
/// glTF 规范要求所有索引（accessor / material / texture / node / skin joint）
/// 必须指向确实存在的元素。越界引用说明文件已损坏或被恶意篡改，
/// 继续解析只会得到毫无意义的几何数据，因此直接判定为解析失败。
///
/// 注意：这里只校验 glTF 核心结构。VRM 扩展里的软引用
/// （humanoid 骨骼节点、springBone 碰撞体、表情绑定的 morph 下标等）
/// 在 VrmModel 层按「丢弃」处理——那些字段即使缺失也只影响部分功能，
/// 不该让整个模型加载失败。
static bool Validate(const GltfDocument& doc, std::string& error) {
    const std::size_t accessorCount = doc.accessors_.size();
    const std::size_t bufferViewCount = doc.bufferViews_.size();
    const std::size_t bufferCount = doc.buffers_.size();
    const std::size_t nodeCount = doc.nodes_.size();
    const std::size_t meshCount = doc.meshes_.size();
    const std::size_t materialCount = doc.materials_.size();
    const std::size_t textureCount = doc.textures_.size();
    const std::size_t imageCount = doc.images_.size();
    const std::size_t samplerCount = doc.samplers_.size();
    const std::size_t skinCount = doc.skins_.size();

    // --- accessor -> bufferView ---
    for (std::size_t i = 0; i < accessorCount; ++i) {
        const int view = doc.accessors_[i].bufferView;
        if (view >= 0 && static_cast<std::size_t>(view) >= bufferViewCount) {
            error = IndexOutOfRange("accessor 的 bufferView", view, bufferViewCount);
            return false;
        }
    }

    // --- bufferView -> buffer ---
    for (std::size_t i = 0; i < bufferViewCount; ++i) {
        const int buffer = doc.bufferViews_[i].buffer;
        if (buffer < 0 || static_cast<std::size_t>(buffer) >= bufferCount) {
            error = IndexOutOfRange("bufferView 的 buffer", buffer, bufferCount);
            return false;
        }
    }

    // --- mesh / primitive ---
    for (std::size_t i = 0; i < meshCount; ++i) {
        const GltfMesh& mesh = doc.meshes_[i];
        for (const GltfPrimitive& primitive : mesh.primitives) {
            const int accessors[] = {
                primitive.positionAccessor, primitive.normalAccessor,
                primitive.texcoordAccessor, primitive.tangentAccessor,
                primitive.colorAccessor, primitive.jointsAccessor,
                primitive.weightsAccessor, primitive.indicesAccessor,
            };
            for (const int accessor : accessors) {
                if (accessor >= 0 && static_cast<std::size_t>(accessor) >= accessorCount) {
                    error = IndexOutOfRange("primitive 的 accessor", accessor, accessorCount);
                    return false;
                }
            }
            for (const GltfPrimitive::MorphTarget& target : primitive.targets) {
                const int targetAccessors[] = {target.position, target.normal, target.tangent};
                for (const int accessor : targetAccessors) {
                    if (accessor >= 0 && static_cast<std::size_t>(accessor) >= accessorCount) {
                        error = IndexOutOfRange("morph target 的 accessor", accessor,
                                                accessorCount);
                        return false;
                    }
                }
            }
            if (primitive.material >= 0 &&
                static_cast<std::size_t>(primitive.material) >= materialCount) {
                error = IndexOutOfRange("primitive 的 material", primitive.material,
                                        materialCount);
                return false;
            }
        }
    }

    // --- node -> mesh / skin / children ---
    for (std::size_t i = 0; i < nodeCount; ++i) {
        const GltfNode& node = doc.nodes_[i];
        if (node.mesh >= 0 && static_cast<std::size_t>(node.mesh) >= meshCount) {
            error = IndexOutOfRange("node 的 mesh", node.mesh, meshCount);
            return false;
        }
        if (node.skin >= 0 && static_cast<std::size_t>(node.skin) >= skinCount) {
            error = IndexOutOfRange("node 的 skin", node.skin, skinCount);
            return false;
        }
        for (const int child : node.children) {
            if (child < 0 || static_cast<std::size_t>(child) >= nodeCount) {
                error = IndexOutOfRange("node 的 children", child, nodeCount);
                return false;
            }
        }
    }

    // --- skin -> joints / accessor / skeleton ---
    for (std::size_t i = 0; i < skinCount; ++i) {
        const GltfSkin& skin = doc.skins_[i];
        for (const int joint : skin.joints) {
            if (joint < 0 || static_cast<std::size_t>(joint) >= nodeCount) {
                error = IndexOutOfRange("skin 的 joints", joint, nodeCount);
                return false;
            }
        }
        if (skin.inverseBindMatricesAccessor >= 0 &&
            static_cast<std::size_t>(skin.inverseBindMatricesAccessor) >= accessorCount) {
            error = IndexOutOfRange("skin 的 inverseBindMatrices",
                                    skin.inverseBindMatricesAccessor, accessorCount);
            return false;
        }
        if (skin.skeleton >= 0 && static_cast<std::size_t>(skin.skeleton) >= nodeCount) {
            error = IndexOutOfRange("skin 的 skeleton", skin.skeleton, nodeCount);
            return false;
        }
    }

    // --- material -> texture ---
    for (const GltfMaterial& material : doc.materials_) {
        const int textures[] = {
            material.baseColorTexture, material.emissiveTexture, material.normalTexture,
            material.occlusionTexture, material.shadeMultiplyTexture,
            material.shadeColorTexture, material.rimMultiplyTexture,
            material.rimColorTexture, material.reflectanceTexture,
        };
        for (const int texture : textures) {
            if (texture >= 0 && static_cast<std::size_t>(texture) >= textureCount) {
                error = IndexOutOfRange("material 的 texture", texture, textureCount);
                return false;
            }
        }
    }

    // --- texture -> image / sampler ---
    for (const GltfTexture& texture : doc.textures_) {
        if (texture.source >= 0 && static_cast<std::size_t>(texture.source) >= imageCount) {
            error = IndexOutOfRange("texture 的 source", texture.source, imageCount);
            return false;
        }
        if (texture.sampler >= 0 && static_cast<std::size_t>(texture.sampler) >= samplerCount) {
            error = IndexOutOfRange("texture 的 sampler", texture.sampler, samplerCount);
            return false;
        }
    }

    // --- image -> bufferView ---
    for (const GltfImage& image : doc.images_) {
        if (image.bufferView >= 0 &&
            static_cast<std::size_t>(image.bufferView) >= bufferViewCount) {
            error = IndexOutOfRange("image 的 bufferView", image.bufferView, bufferViewCount);
            return false;
        }
    }

    // --- animation ---
    for (const GltfAnimation& animation : doc.animations_) {
        for (const GltfAnimationSampler& sampler : animation.samplers) {
            if (sampler.input >= 0 &&
                static_cast<std::size_t>(sampler.input) >= accessorCount) {
                error = IndexOutOfRange("animation sampler 的 input", sampler.input,
                                        accessorCount);
                return false;
            }
            if (sampler.output >= 0 &&
                static_cast<std::size_t>(sampler.output) >= accessorCount) {
                error = IndexOutOfRange("animation sampler 的 output", sampler.output,
                                        accessorCount);
                return false;
            }
        }
        for (const GltfAnimationChannel& channel : animation.channels) {
            if (channel.sampler >= 0 &&
                static_cast<std::size_t>(channel.sampler) >= animation.samplers.size()) {
                error = IndexOutOfRange("animation channel 的 sampler", channel.sampler,
                                        animation.samplers.size());
                return false;
            }
            if (channel.node >= 0 && static_cast<std::size_t>(channel.node) >= nodeCount) {
                error = IndexOutOfRange("animation channel 的 node", channel.node, nodeCount);
                return false;
            }
        }
    }

    // --- scene -> node ---
    //
    // 这里直接读原始 JSON，而不是用 ParseScenes 过滤后的结果：
    // ParseScenes 会把越界的场景节点悄悄丢掉，那样就永远查不出问题文件了。
    {
        const auto scenes = doc.json_.find("scenes");
        const auto sceneIt = doc.json_.find("scene");
        if (sceneIt != doc.json_.end() && sceneIt->is_number()) {
            int sceneIndex = 0;
            if (JsonToInt(*sceneIt, sceneIndex)) {
                std::size_t sceneCount = 0;
                if (scenes != doc.json_.end() && scenes->is_array()) {
                    sceneCount = scenes->size();
                }
                if (sceneIndex < 0 || static_cast<std::size_t>(sceneIndex) >= sceneCount) {
                    error = IndexOutOfRange("glTF 的 scene", sceneIndex, sceneCount);
                    return false;
                }
            }
        }
        if (scenes != doc.json_.end() && scenes->is_array()) {
            for (const auto& scene : *scenes) {
                if (!scene.is_object()) continue;
                const auto nodes = scene.find("nodes");
                if (nodes == scene.end() || !nodes->is_array()) continue;
                for (const auto& n : *nodes) {
                    int v = -1;
                    if (!JsonToInt(n, v)) continue;
                    if (v < 0 || static_cast<std::size_t>(v) >= nodeCount) {
                        error = IndexOutOfRange("scene 的节点", v, nodeCount);
                        return false;
                    }
                }
            }
        }
    }
    for (const int root : doc.sceneRoots_) {
        if (root < 0 || static_cast<std::size_t>(root) >= nodeCount) {
            error = IndexOutOfRange("scene 的节点", root, nodeCount);
            return false;
        }
    }

    // --- 节点树成环检测 ---
    //
    // glTF 的节点层级必须是一棵树。恶意文件可能让 A 的孩子是 B、B 的孩子是 A，
    // 遍历时就会无限循环。用「三色标记」做迭代式 DFS 检测回边：
    // 0 = 未访问，1 = 在当前路径上，2 = 已完成。
    // 命中「在当前路径上」的节点说明存在回边（环）。
    std::vector<char> color(nodeCount, 0);
    std::vector<std::pair<int, std::size_t>> stack;  // (节点, 下一个要访问的孩子序号)
    for (std::size_t start = 0; start < nodeCount; ++start) {
        if (color[start] != 0) continue;
        stack.clear();
        stack.emplace_back(static_cast<int>(start), 0);
        color[start] = 1;
        while (!stack.empty()) {
            const int node = stack.back().first;
            std::size_t& nextChild = stack.back().second;
            const std::vector<int>& children = doc.nodes_[static_cast<std::size_t>(node)].children;
            if (nextChild < children.size()) {
                const int child = children[nextChild++];
                const std::size_t idx = static_cast<std::size_t>(child);
                if (color[idx] == 1) {
                    error = "节点树存在循环引用";
                    return false;
                }
                if (color[idx] == 0) {
                    color[idx] = 1;
                    stack.emplace_back(child, 0);
                }
                continue;
            }
            color[static_cast<std::size_t>(node)] = 2;
            stack.pop_back();
        }
    }

    return true;
}

/// 解析 GLB 容器，返回 JSON 文本与 BIN 数据。
static bool ParseGlb(const std::vector<unsigned char>& file, std::string& jsonText,
              std::vector<unsigned char>& bin, bool& hasBin, std::string& error) {
    if (file.size() < 12) {
        error = "GLB 文件太短（头部至少 12 字节）";
        return false;
    }
    std::uint32_t magic = 0, version = 0, length = 0;
    std::memcpy(&magic, file.data(), 4);
    std::memcpy(&version, file.data() + 4, 4);
    std::memcpy(&length, file.data() + 8, 4);
    if (magic != kGlbMagic) {
        error = "不是有效的 GLB 文件（文件头标识应为 \"glTF\"）";
        return false;
    }
    if (version != 2) {
        std::ostringstream oss;
        oss << "GLB 版本号不支持（" << version << "，仅支持 2）";
        error = oss.str();
        return false;
    }
    if (length < 12 || static_cast<std::size_t>(length) > file.size()) {
        error = "GLB 的 length 字段与实际文件大小不符（文件可能被截断）";
        return false;
    }

    std::size_t pos = 12;
    bool gotJson = false;
    while (pos + 8 <= length) {
        std::uint32_t chunkLength = 0, chunkType = 0;
        std::memcpy(&chunkLength, file.data() + pos, 4);
        std::memcpy(&chunkType, file.data() + pos + 4, 4);
        pos += 8;
        if (chunkLength > length - pos) {
            error = "GLB 的 chunk 长度超出文件范围（文件可能被截断）";
            return false;
        }
        if (chunkType == kChunkJson) {
            if (gotJson) {
                error = "GLB 包含多个 JSON chunk";
                return false;
            }
            jsonText.assign(reinterpret_cast<const char*>(file.data() + pos), chunkLength);
            gotJson = true;
        } else if (chunkType == kChunkBin) {
            bin.assign(file.begin() + static_cast<std::ptrdiff_t>(pos),
                       file.begin() + static_cast<std::ptrdiff_t>(pos + chunkLength));
            hasBin = true;
        }
        // chunk 需要 4 字节对齐（chunkLength 本身已含填充字节）。
        pos += chunkLength;
    }
    if (!gotJson) {
        error = "GLB 缺少 JSON chunk";
        return false;
    }
    return true;
}

/// 去掉 JSON chunk 末尾的填充字节（空格 0x20 与结尾的 0x00）。
static std::string TrimJsonPadding(const std::string& text) {
    std::size_t end = text.size();
    while (end > 0) {
        const char c = text[end - 1];
        if (c == ' ' || c == '\0' || c == '\n' || c == '\r' || c == '\t') {
            --end;
        } else {
            break;
        }
    }
    return text.substr(0, end);
}

// ---------------------------------------------------------------------------
// Load
// ---------------------------------------------------------------------------

static bool Load(const std::string& path, GltfDocument& out, std::string& error) {
    out = GltfDocument();
    error.clear();

    std::vector<unsigned char> file;
    if (!ReadWholeFile(path, file, error)) return false;
    if (file.empty()) {
        error = "文件为空：" + path;
        return false;
    }

    out.baseDir_ = DirNameOf(path);

    std::string jsonText;
    std::vector<unsigned char> glbBin;
    bool hasGlbBin = false;
    const bool isGlb = file.size() >= 4 && file[0] == 'g' && file[1] == 'l' && file[2] == 'T' &&
                       file[3] == 'F';
    if (isGlb) {
        if (!ParseGlb(file, jsonText, glbBin, hasGlbBin, error)) return false;
        jsonText = TrimJsonPadding(jsonText);
    } else {
        jsonText.assign(reinterpret_cast<const char*>(file.data()), file.size());
    }
    if (jsonText.size() > kMaxJsonSize) {
        error = "JSON 数据过大，已拒绝加载";
        return false;
    }

    nlohmann::json root;
    try {
        root = nlohmann::json::parse(jsonText);
    } catch (const nlohmann::json::exception& e) {
        // 这里必须捕获 json::exception 的基类而不是只捕获 parse_error：
        // nlohmann 在遇到「数值溢出」（例如 -4E371138828673793 这种
        // 超出 double 表示范围的字面量）时抛的是 out_of_range，
        // 它不是 parse_error 的子类。只捕获 parse_error 会让畸形文件
        // 直接触发 std::terminate 终止进程。
        error = std::string("JSON 解析失败：") + e.what();
        return false;
    }
    if (!root.is_object()) {
        error = "glTF 的根节点不是 JSON 对象";
        return false;
    }
    out.json_ = std::move(root);

    // 解析过程中 nlohmann 在遇到类型不符时可能抛异常。
    // 这里统一兜底成「解析失败」，保证来自互联网的畸形文件不会让程序崩溃。
    try {
        if (!ParseBuffers(out.json_, out.baseDir_, glbBin, hasGlbBin, out, error)) {
            return false;
        }
        if (!ParseBufferViews(out.json_, out, error)) return false;
        if (!ParseAccessors(out.json_, out, error)) return false;
        if (!ParseMeshes(out.json_, out, error)) return false;
        if (!ParseNodes(out.json_, out, error)) return false;
        if (!ParseSkins(out.json_, out, error)) return false;
        if (!ParseMaterials(out.json_, out, error)) return false;
        if (!ParseTextures(out.json_, out, error)) return false;
        if (!ParseAnimations(out.json_, out, error)) return false;
        ParseScenes(out.json_, out);
        // 全部结构解析完后统一做索引范围校验与成环检测。
        // 这一步放在最后是因为各数组的长度此时才全部确定。
        if (!Validate(out, error)) return false;
    } catch (const nlohmann::json::exception& e) {
        error = std::string("glTF 数据结构异常：") + e.what();
        return false;
    }
    return true;
}

};  // struct GltfParserAccess

bool LoadGltf(const std::string& path, GltfDocument& out, std::string& error) {
    return GltfParserAccess::Load(path, out, error);
}

}  // namespace ppet::vrm
