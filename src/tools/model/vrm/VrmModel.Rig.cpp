// PPet - C++ 移植版
// VRM 骨架绑定：morph / humanoid / 表情 / 弹簧骨链（US-010 从 VrmModel.cpp 切分）。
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

void VrmModel::BuildMorphs() {
    mesh_.morphs.clear();
    morphBaseOfNode_.assign(doc_->Nodes().size(), -1);
    // glTF mesh 索引 -> 该 mesh 在各引用节点上建立的 morph 段。
    // VRM 0.x 的 blendShapeGroups 用 (mesh, index) 引用 morph 目标，
    // 这里提前把表建好，供 BuildExpressions 使用。
    morphBasesOfMesh_.assign(doc_->Meshes().size(), std::vector<int>());
    nodeMorphRanges_.clear();
    if (meshRanges_.empty()) return;

    const std::size_t vertexCount = mesh_.vertices.size();

    // 缺陷 2.5.10：累计 morph 分配预算，超出后停止追加，防止恶意模型 OOM。
    std::size_t morphBytesUsed = 0;
    bool morphBudgetExhausted = false;

    // 按网格节点分组（meshRanges_ 已经按场景遍历顺序排列）。
    std::vector<int> nodeOrder;
    for (const MeshPrimitiveRange& range : meshRanges_) {
        if (nodeOrder.empty() || nodeOrder.back() != range.nodeIndex) {
            nodeOrder.push_back(range.nodeIndex);
        }
    }

    for (const int nodeIndex : nodeOrder) {
        const GltfNode& node = doc_->Nodes()[static_cast<std::size_t>(nodeIndex)];
        if (node.mesh < 0 || static_cast<std::size_t>(node.mesh) >= doc_->Meshes().size()) {
            continue;
        }
        const GltfMesh& srcMesh = doc_->Meshes()[static_cast<std::size_t>(node.mesh)];

        // 该网格的 morph 目标数量：各 primitive 取最大值。
        std::size_t targetCount = 0;
        for (const MeshPrimitiveRange& range : meshRanges_) {
            if (range.nodeIndex != nodeIndex) continue;
            if (range.primitiveIndex < 0 ||
                static_cast<std::size_t>(range.primitiveIndex) >= srcMesh.primitives.size()) {
                continue;
            }
            const GltfPrimitive& prim =
                srcMesh.primitives[static_cast<std::size_t>(range.primitiveIndex)];
            targetCount = std::max(targetCount, prim.targets.size());
        }
        if (targetCount == 0) continue;

        const int base = static_cast<int>(mesh_.morphs.size());
        for (std::size_t t = 0; t < targetCount; ++t) {
            // 缺陷 2.5.10：加法/乘法前先做预算检查，溢出安全。
            if (vertexCount > (kMaxMorphBytes - morphBytesUsed) / kBytesPerMorphVertex) {
                morphBudgetExhausted = true;
                break;
            }
            morphBytesUsed += vertexCount * kBytesPerMorphVertex;
            SkinnedMesh::MorphTarget target;
            if (t < srcMesh.targetNames.size()) {
                target.name = srcMesh.targetNames[t];
            } else {
                std::ostringstream oss;
                oss << "morph_" << t;
                target.name = oss.str();
            }
            target.positions.assign(vertexCount, Vec3(0.0f, 0.0f, 0.0f));
            target.normals.assign(vertexCount, Vec3(0.0f, 0.0f, 0.0f));
            mesh_.morphs.push_back(std::move(target));
        }
        if (morphBudgetExhausted) {
            std::fprintf(stderr, "[VRM] morph 目标达到内存预算上限，后续 morph 已跳过\n");
            break;
        }
        morphBaseOfNode_[static_cast<std::size_t>(nodeIndex)] = base;
        // 记录「glTF mesh -> morph 段」的映射，供 VRM 0.x 的 blendShapeGroups 使用。
        // 同一个 mesh 可能被多个节点引用（例如带 BlendShape 与不带的两份网格），
        // 每个节点都会建立独立的 morph 段，这里把段都记下来。
        if (node.mesh >= 0 && static_cast<std::size_t>(node.mesh) < morphBasesOfMesh_.size()) {
            morphBasesOfMesh_[static_cast<std::size_t>(node.mesh)].push_back(base);
        }

        // 填充各 primitive 的目标数据。
        const Mat4 meshGlobal = modelTransform_ * nodeGlobal_[static_cast<std::size_t>(nodeIndex)];
        const Mat4 normalMatrix = meshGlobal.Inverse().Transpose();
        for (const MeshPrimitiveRange& range : meshRanges_) {
            if (range.nodeIndex != nodeIndex) continue;
            if (range.primitiveIndex < 0 ||
                static_cast<std::size_t>(range.primitiveIndex) >= srcMesh.primitives.size()) {
                continue;
            }
            const GltfPrimitive& prim =
                srcMesh.primitives[static_cast<std::size_t>(range.primitiveIndex)];
            for (std::size_t t = 0; t < prim.targets.size(); ++t) {
                const int morphIndex = base + static_cast<int>(t);
                if (morphIndex < 0 || static_cast<std::size_t>(morphIndex) >= mesh_.morphs.size()) {
                    continue;
                }
                SkinnedMesh::MorphTarget& target = mesh_.morphs[static_cast<std::size_t>(morphIndex)];
                std::vector<Vec3> deltas;
                std::string readError;
                if (prim.targets[t].position >= 0 &&
                    doc_->ReadAccessorVec3(prim.targets[t].position, deltas, readError)) {
                    for (std::size_t i = 0; i < deltas.size(); ++i) {
                        const std::size_t vertex = range.vertexBase + i;
                        if (vertex >= target.positions.size()) break;
                        // morph 的位移同样是模型空间坐标，需要乘上网格节点的世界变换。
                        target.positions[vertex] = meshGlobal.TransformDirection(deltas[i]);
                    }
                }
                deltas.clear();
                if (prim.targets[t].normal >= 0 &&
                    doc_->ReadAccessorVec3(prim.targets[t].normal, deltas, readError)) {
                    for (std::size_t i = 0; i < deltas.size(); ++i) {
                        const std::size_t vertex = range.vertexBase + i;
                        if (vertex >= target.normals.size()) break;
                        const Vec3& n = deltas[i];
                        target.normals[vertex] =
                            Vec3(normalMatrix.At(0, 0) * n.x + normalMatrix.At(0, 1) * n.y +
                                     normalMatrix.At(0, 2) * n.z,
                                 normalMatrix.At(1, 0) * n.x + normalMatrix.At(1, 1) * n.y +
                                     normalMatrix.At(1, 2) * n.z,
                                 normalMatrix.At(2, 0) * n.x + normalMatrix.At(2, 1) * n.y +
                                     normalMatrix.At(2, 2) * n.z);
                    }
                }
            }
        }

        NodeMorphRange nodeRange;
        nodeRange.node = nodeIndex;
        nodeRange.base = base;
        // 缺陷 2.5.10：预算耗尽时实际 push 的 target 少于 targetCount，
        // 记录真实数量，避免下游按虚高 count 引用不存在的 morph。
        nodeRange.count = static_cast<int>(mesh_.morphs.size() - static_cast<std::size_t>(base));
        nodeMorphRanges_.push_back(nodeRange);
    }
}

void VrmModel::BuildHumanoid() {
    const nlohmann::json& root = doc_->Json();
    const nlohmann::json* extensions = JsonChild(root, "extensions");
    if (extensions == nullptr) return;
    const nlohmann::json* vrm = JsonChild(*extensions, "VRMC_vrm");
    if (vrm == nullptr) vrm = JsonChild(*extensions, "VRM");
    if (vrm == nullptr) return;

    const nlohmann::json* meta = JsonChild(*vrm, "meta");
    if (meta != nullptr) metaName_ = JsonString(*meta, "name");

    // lookAt 的角度范围（rangeMap 的 outputScale 单位是度）。
    lookYawLimit_ = kDefaultLookYaw;
    lookPitchLimit_ = kDefaultLookPitch;
    const nlohmann::json* lookAt = JsonChild(*vrm, "lookAt");
    if (lookAt != nullptr) {
        const nlohmann::json* horizontal = JsonChild(*lookAt, "rangeMapHorizontal");
        if (horizontal != nullptr) {
            const float scale = JsonFloat(*horizontal, "outputScale", 15.0f);
            lookYawLimit_ = scale * kPi / 180.0f;
        }
        const nlohmann::json* vertical = JsonChild(*lookAt, "rangeMapVertical");
        if (vertical != nullptr) {
            const float scale = JsonFloat(*vertical, "outputScale", 10.0f);
            lookPitchLimit_ = scale * kPi / 180.0f;
        }
    }

    const nlohmann::json* humanoid = JsonChild(*vrm, "humanoid");
    if (humanoid == nullptr) return;
    const nlohmann::json* bones = JsonValue(*humanoid, "humanBones");
    if (bones == nullptr) return;

    // humanBones 有两种写法：
    //   对象形式：{ "hips": { "node": 0 }, ... }（VRM 1.0 规范与大多数导出器）
    //   数组形式：[{ "bone": "hips", "node": 0 }, ...]（部分 VRM 0.x 导出器）
    std::vector<std::pair<std::string, int>> mapping;
    if (bones->is_object()) {
        for (auto it = bones->begin(); it != bones->end(); ++it) {
            mapping.emplace_back(it.key(), JsonInt(it.value(), "node", -1));
        }
    } else if (bones->is_array()) {
        for (const auto& entry : *bones) {
            const std::string name = JsonString(entry, "bone");
            if (name.empty()) continue;
            mapping.emplace_back(name, JsonInt(entry, "node", -1));
        }
    }

    auto boneOf = [&](const char* name) -> int {
        for (const auto& entry : mapping) {
            if (entry.first != name) continue;
            const int node = entry.second;
            if (node < 0 || static_cast<std::size_t>(node) >= boneOfNode_.size()) return -1;
            return boneOfNode_[static_cast<std::size_t>(node)];
        }
        return -1;
    };

    headBone_ = boneOf("head");
    leftEyeBone_ = boneOf("leftEye");
    rightEyeBone_ = boneOf("rightEye");
    bodyBone_ = boneOf("hips");
    if (bodyBone_ < 0) bodyBone_ = boneOf("spine");

    // --- 待机动画用到的 humanoid 骨骼 ---
    // VRM 1.0 的 humanoid 规范里这些名字是固定的，缺哪个就退化成「没有那个通道」。
    spineBone_ = boneOf("spine");
    chestBone_ = boneOf("chest");
    if (chestBone_ < 0) chestBone_ = boneOf("upperChest");
    leftUpperArmBone_ = boneOf("leftUpperArm");
    rightUpperArmBone_ = boneOf("rightUpperArm");
    leftLowerArmBone_ = boneOf("leftLowerArm");
    rightLowerArmBone_ = boneOf("rightLowerArm");
    leftUpperLegBone_ = boneOf("leftUpperLeg");
    rightUpperLegBone_ = boneOf("rightUpperLeg");
    // 躯干通道：优先 spine，没有就用 hips。
    if (spineBone_ < 0) spineBone_ = bodyBone_;

    // 需求 4：把 humanoid 骨骼识别结果填进能力结构，供 VrmMotionProfile 推导动作。
    capabilities_.hasHead = headBone_ >= 0;
    capabilities_.hasSpine = spineBone_ >= 0 || chestBone_ >= 0;
    capabilities_.hasArms =
        leftUpperArmBone_ >= 0 && rightUpperArmBone_ >= 0;
    capabilities_.hasLegs =
        leftUpperLegBone_ >= 0 && rightUpperLegBone_ >= 0;

    mesh_.headBoneIndex = headBone_;
    mesh_.leftEyeBoneIndex = leftEyeBone_;
    mesh_.rightEyeBoneIndex = rightEyeBone_;
}

void VrmModel::BuildExpressions() {
    mesh_.expressions.clear();

    const nlohmann::json& root = doc_->Json();
    const nlohmann::json* extensions = JsonChild(root, "extensions");
    if (extensions == nullptr) return;

    const nlohmann::json* vrm = JsonChild(*extensions, "VRMC_vrm");
    if (vrm != nullptr) {
        const nlohmann::json* expressions = JsonChild(*vrm, "expressions");
        if (expressions == nullptr) return;

        // preset 表情：名字固定，分类直接对应。
        const nlohmann::json* preset = JsonChild(*expressions, "preset");
        if (preset != nullptr && preset->is_object()) {
            for (auto it = preset->begin(); it != preset->end(); ++it) {
                SkinnedMesh::Expression expr;
                expr.name = it.key();
                expr.category = ExpressionCategory(it.key(), true);
                expr.isBlendShape = true;
                const bool binary = JsonBool(it.value(), "isBinary", false);
                const auto binds = it.value().find("morphTargetBinds");
                if (binds != it.value().end() && binds->is_array()) {
                    for (const auto& bind : *binds) {
                        const int node = JsonInt(bind, "node", -1);
                        const int index = JsonInt(bind, "index", -1);
                        const float weight = JsonFloat(bind, "weight", 1.0f);
                        if (node < 0 || static_cast<std::size_t>(node) >= morphBaseOfNode_.size()) {
                            continue;
                        }
                        const int base = morphBaseOfNode_[static_cast<std::size_t>(node)];
                        if (base < 0 || index < 0) continue;
                        // 提升到 int64 再相加：index 经 JsonInt 可为 INT_MAX，
                        // 与 base 相加会在 int 上溢出为负值并绕过后面的 <0 检查（缺陷 2.1.7）。
                        const std::int64_t morph64 =
                            static_cast<std::int64_t>(base) + static_cast<std::int64_t>(index);
                        if (morph64 < 0 ||
                            static_cast<std::uint64_t>(morph64) >= mesh_.morphs.size()) {
                            continue;
                        }
                        const int morph = static_cast<int>(morph64);
                        expr.bindings.emplace_back(morph, weight);
                    }
                }
                if (expr.bindings.empty()) continue;
                mesh_.expressions.push_back(std::move(expr));
                expressionBinary_.push_back(binary ? 1 : 0);
            }
        }

        // custom 表情：分类按名字推断。
        const nlohmann::json* custom = JsonChild(*expressions, "custom");
        if (custom != nullptr && custom->is_object()) {
            for (auto it = custom->begin(); it != custom->end(); ++it) {
                SkinnedMesh::Expression expr;
                expr.name = it.key();
                expr.category = ExpressionCategory(it.key(), false);
                expr.isBlendShape = true;
                const bool binary = JsonBool(it.value(), "isBinary", false);
                const auto binds = it.value().find("morphTargetBinds");
                if (binds != it.value().end() && binds->is_array()) {
                    for (const auto& bind : *binds) {
                        const int node = JsonInt(bind, "node", -1);
                        const int index = JsonInt(bind, "index", -1);
                        const float weight = JsonFloat(bind, "weight", 1.0f);
                        if (node < 0 || static_cast<std::size_t>(node) >= morphBaseOfNode_.size()) {
                            continue;
                        }
                        const int base = morphBaseOfNode_[static_cast<std::size_t>(node)];
                        if (base < 0 || index < 0) continue;
                        // 提升到 int64 再相加：index 经 JsonInt 可为 INT_MAX，
                        // 与 base 相加会在 int 上溢出为负值并绕过后面的 <0 检查（缺陷 2.1.7）。
                        const std::int64_t morph64 =
                            static_cast<std::int64_t>(base) + static_cast<std::int64_t>(index);
                        if (morph64 < 0 ||
                            static_cast<std::uint64_t>(morph64) >= mesh_.morphs.size()) {
                            continue;
                        }
                        const int morph = static_cast<int>(morph64);
                        expr.bindings.emplace_back(morph, weight);
                    }
                }
                if (expr.bindings.empty()) continue;
                mesh_.expressions.push_back(std::move(expr));
                expressionBinary_.push_back(binary ? 1 : 0);
            }
        }
        return;
    }

    // --- VRM 0.x：blendShapeMaster -----------------------------------------
    const nlohmann::json* vrm0 = JsonChild(*extensions, "VRM");
    if (vrm0 == nullptr) return;
    const nlohmann::json* master = JsonChild(*vrm0, "blendShapeMaster");
    if (master == nullptr) return;

    // VRM 0.x 有两种写法，真实导出器（UniVRM 等）用的是第一种：
    //
    //   1. blendShapeGroups[]：
    //      binds[] 用 (mesh, index) 引用 morph 目标——
    //      mesh 是 glTF 的 mesh 下标，index 是该 mesh 内的 morph 目标下标，
    //      weight 是 0~100 的百分比。
    //
    //   2. blendShapes[]（VRM 0.0 的老写法）：
    //      用 targetNames 引用 morph 目标名，binds 是逐顶点的权重。
    const nlohmann::json* groups = JsonArray(*master, "blendShapeGroups");
    if (groups != nullptr) {
        for (const auto& group : *groups) {
            if (!group.is_object()) continue;
            const std::string name = JsonString(group, "name");
            if (name.empty()) continue;

            SkinnedMesh::Expression expr;
            expr.name = name;
            // presetName 是 VRM 0.x 的分类名（joy / sorrow / a ...），
            // 映射成 VRM 1.0 的分类名；映射不到时按表情名推断。
            expr.category = ExpressionCategoryVrm0(JsonString(group, "presetName"));
            if (expr.category.empty()) expr.category = ExpressionCategory(name, false);
            expr.isBlendShape = true;
            const bool binary = JsonBool(group, "isBinary", false);

            const auto binds = group.find("binds");
            if (binds != group.end() && binds->is_array()) {
                for (const auto& bind : *binds) {
                    const int meshIndex = JsonInt(bind, "mesh", -1);
                    const int index = JsonInt(bind, "index", -1);
                    // weight 是 0~100 的百分比，归一化到 0~1。
                    float weight = JsonFloat(bind, "weight", 0.0f);
                    if (weight > 1.0f) weight /= 100.0f;
                    if (meshIndex < 0 ||
                        static_cast<std::size_t>(meshIndex) >= morphBasesOfMesh_.size()) {
                        continue;
                    }
                    if (index < 0) continue;
                    // 同一个 mesh 可能被多个节点引用，每个节点都有独立的 morph 段，
                    // 表情要同时驱动这些段，否则会出现「只有一份网格变形」的问题。
                    for (const int base : morphBasesOfMesh_[static_cast<std::size_t>(meshIndex)]) {
                        // int64 中间量避免有符号溢出（缺陷 2.1.7）。
                        const std::int64_t morph64 =
                            static_cast<std::int64_t>(base) + static_cast<std::int64_t>(index);
                        if (morph64 < 0 ||
                            static_cast<std::uint64_t>(morph64) >= mesh_.morphs.size()) {
                            continue;
                        }
                        const int morph = static_cast<int>(morph64);
                        expr.bindings.emplace_back(morph, Clamp(weight, 0.0f, 1.0f));
                    }
                }
            }
            if (expr.bindings.empty()) continue;
            mesh_.expressions.push_back(std::move(expr));
            expressionBinary_.push_back(binary ? 1 : 0);
        }
        return;
    }

    const nlohmann::json* blendShapes = JsonArray(*master, "blendShapes");
    if (blendShapes == nullptr) return;

    const std::size_t vertexCount = mesh_.vertices.size();
    // 缺陷 2.5.10：VRM 0.x blendShapes 同样按 vertexCount 分配 morph，设总预算。
    std::size_t blendMorphBytes = 0;
    for (const auto& shape : *blendShapes) {
        const std::string name = JsonString(shape, "name");
        if (name.empty()) continue;
        if (vertexCount > (kMaxMorphBytes - blendMorphBytes) / kBytesPerMorphVertex) {
            std::fprintf(stderr, "[VRM] blendShapes morph 达到内存预算上限，后续表情已跳过\n");
            break;
        }
        blendMorphBytes += vertexCount * kBytesPerMorphVertex;

        // 找到该表情对应的 morph 目标（VRM 0.x 用 targetNames 引用）。
        int targetMorph = -1;
        const auto targetNames = shape.find("targetNames");
        if (targetNames != shape.end() && targetNames->is_array() && !targetNames->empty()) {
            const std::string targetName =
                (*targetNames)[0].is_string() ? (*targetNames)[0].get<std::string>() : "";
            for (std::size_t i = 0; i < mesh_.morphs.size(); ++i) {
                if (mesh_.morphs[i].name == targetName) {
                    targetMorph = static_cast<int>(i);
                    break;
                }
            }
        }

        SkinnedMesh::MorphTarget morph;
        morph.name = name;
        morph.positions.assign(vertexCount, Vec3(0.0f, 0.0f, 0.0f));
        morph.normals.assign(vertexCount, Vec3(0.0f, 0.0f, 0.0f));

        // binds 里的 vertexIndex 是模型的全局顶点下标，weight 是位移的缩放系数。
        const auto binds = shape.find("binds");
        if (binds != shape.end() && binds->is_array() && targetMorph >= 0) {
            const SkinnedMesh::MorphTarget& target =
                mesh_.morphs[static_cast<std::size_t>(targetMorph)];
            for (const auto& bind : *binds) {
                const int vertexIndex = JsonInt(bind, "vertexIndex", -1);
                const float weight = JsonFloat(bind, "weight", 0.0f);
                if (vertexIndex < 0 || static_cast<std::size_t>(vertexIndex) >= vertexCount) {
                    continue;
                }
                const std::size_t v = static_cast<std::size_t>(vertexIndex);
                morph.positions[v] = target.positions[v] * weight;
                morph.normals[v] = target.normals[v] * weight;
            }
        }
        const int morphIndex = static_cast<int>(mesh_.morphs.size());
        mesh_.morphs.push_back(std::move(morph));

        SkinnedMesh::Expression expr;
        expr.name = name;
        expr.category = ExpressionCategory(name, false);
        expr.isBlendShape = true;
        expr.bindings.emplace_back(morphIndex, 1.0f);
        mesh_.expressions.push_back(std::move(expr));
        expressionBinary_.push_back(0);
    }
}

void VrmModel::CollectSpringChains() {
    springChains_.clear();
    springColliders_.clear();

    const nlohmann::json& root = doc_->Json();
    const nlohmann::json* extensions = JsonChild(root, "extensions");
    if (extensions == nullptr) return;

    const nlohmann::json* springBone = nullptr;
    if (vrmVersion_ == 0) {
        const nlohmann::json* vrm0 = JsonChild(*extensions, "VRM");
        if (vrm0 != nullptr) springBone = JsonChild(*vrm0, "secondaryAnimation");
    } else {
        springBone = JsonChild(*extensions, "VRMC_springBone");
    }
    if (springBone == nullptr) return;

    const std::size_t nodeCount = doc_->Nodes().size();

    // --- 碰撞体 ------------------------------------------------------------
    //
    // VRM 1.0：顶层 colliders[]，每项含 node 与 shape.sphere / shape.capsule。
    // VRM 0.x：碰撞体内联在 colliderGroups[].colliders 里，没有顶层数组。
    const nlohmann::json* collidersJson = JsonArray(*springBone, "colliders");
    if (collidersJson != nullptr) {
        for (const auto& item : *collidersJson) {
            SpringCollider collider;
            collider.node = JsonInt(item, "node", -1);
            collider.offset = JsonVec3(item, "offset", Vec3(0.0f, 0.0f, 0.0f));
            collider.radius = JsonFloat(item, "radius", 0.0f);
            // VRM 1.0 的最终形态：形状放在 shape 下面。
            const nlohmann::json* shape = JsonChild(item, "shape");
            if (shape != nullptr) {
                const nlohmann::json* sphere = JsonChild(*shape, "sphere");
                if (sphere != nullptr) {
                    collider.offset = JsonVec3(*sphere, "offset", collider.offset);
                    collider.radius = JsonFloat(*sphere, "radius", collider.radius);
                }
                const nlohmann::json* capsule = JsonChild(*shape, "capsule");
                if (capsule != nullptr) {
                    // 胶囊体：契约里每根弹簧骨只保存一个碰撞球，
                    // 这里取胶囊的起点球（offset + radius），忽略尾端。
                    collider.offset = JsonVec3(*capsule, "offset", collider.offset);
                    collider.radius = JsonFloat(*capsule, "radius", collider.radius);
                }
            }
            springColliders_.push_back(collider);
        }
    }

    // --- 碰撞组 ------------------------------------------------------------
    //
    // VRM 1.0：colliderGroups[].colliders 是 colliders 数组的下标。
    // VRM 0.x：colliderGroups[].colliders 是内联对象（offset + radius），
    //   此时碰撞组自带节点，碰撞体坐标是相对该节点的局部偏移。
    struct ColliderGroup {
        int node = -1;
        std::vector<int> colliders;  ///< 指向 springColliders_ 的下标
    };
    std::vector<ColliderGroup> groups;
    const nlohmann::json* groupsJson = JsonArray(*springBone, "colliderGroups");
    if (groupsJson != nullptr) {
        for (const auto& item : *groupsJson) {
            ColliderGroup group;
            group.node = JsonInt(item, "node", -1);
            const auto list = item.find("colliders");
            if (list != item.end() && list->is_array()) {
                for (const auto& entry : *list) {
                    if (entry.is_object()) {
                        // VRM 0.x 的内联碰撞球。
                        SpringCollider collider;
                        collider.node = group.node;
                        // VRM 0.x 的 offset 是 {x,y,z} 对象。
                        const nlohmann::json* offset = JsonChild(entry, "offset");
                        if (offset != nullptr) {
                            collider.offset = Vec3(JsonFloat(*offset, "x", 0.0f),
                                                   JsonFloat(*offset, "y", 0.0f),
                                                   JsonFloat(*offset, "z", 0.0f));
                        }
                        collider.radius = JsonFloat(entry, "radius", 0.0f);
                        group.colliders.push_back(static_cast<int>(springColliders_.size()));
                        springColliders_.push_back(collider);
                        continue;
                    }
                    if (!entry.is_number()) continue;
                    const int index = JsonIntValue(entry, -1);
                    // VRM 1.0：colliders 数组下标。
                    if (index < 0 || static_cast<std::size_t>(index) >= springColliders_.size()) {
                        continue;
                    }
                    group.colliders.push_back(index);
                }
            }
            groups.push_back(std::move(group));
        }
    }

    // --- 腿部碰撞组自动补全 ------------------------------------------------
    //
    // 常见作者失误：尾巴/裙摆链条只绑定了大腿（upperLeg）碰撞组，漏掉小腿
    // （lowerLeg）。模型物理上就会「尾巴嵌进小腿」。这里找出 humanoid 的
    // 左右 upperLeg/lowerLeg 碰撞组对应的 collider 下标；若某条链已经绑定了
    // 其中任意一个（说明作者意图是让它避开腿部），就把其余腿部碰撞组补上。
    // 没有绑定任何腿部碰撞组的链（例如头发）不受影响，保留作者的原始语义。
    std::vector<int> legColliders;
    {
        std::vector<int> legNodes;
        const nlohmann::json* exts = JsonChild(root, "extensions");
        const nlohmann::json* vrmExt =
            exts != nullptr ? JsonChild(*exts, vrmVersion_ == 0 ? "VRM" : "VRMC_vrm") : nullptr;
        const nlohmann::json* humanoid =
            vrmExt != nullptr ? JsonChild(*vrmExt, "humanoid") : nullptr;
        const nlohmann::json* humanBones =
            humanoid != nullptr ? JsonValue(*humanoid, "humanBones") : nullptr;
        auto isLegName = [](const std::string& name) {
            return name == "leftUpperLeg" || name == "rightUpperLeg" ||
                   name == "leftLowerLeg" || name == "rightLowerLeg";
        };
        if (humanBones != nullptr) {
            if (humanBones->is_object()) {
                for (auto it = humanBones->begin(); it != humanBones->end(); ++it) {
                    if (isLegName(it.key())) legNodes.push_back(JsonInt(it.value(), "node", -1));
                }
            } else if (humanBones->is_array()) {
                for (const auto& entry : *humanBones) {
                    if (isLegName(JsonString(entry, "bone"))) {
                        legNodes.push_back(JsonInt(entry, "node", -1));
                    }
                }
            }
        }
        for (const ColliderGroup& group : groups) {
            if (std::find(legNodes.begin(), legNodes.end(), group.node) == legNodes.end()) continue;
            for (const int collider : group.colliders) {
                if (std::find(legColliders.begin(), legColliders.end(), collider) ==
                    legColliders.end()) {
                    legColliders.push_back(collider);
                }
            }
        }
    }
    auto completeLegColliders = [&](SpringChain& chain) {
        if (legColliders.empty()) return;
        bool hasLeg = false;
        for (const int collider : chain.colliders) {
            if (std::find(legColliders.begin(), legColliders.end(), collider) !=
                legColliders.end()) {
                hasLeg = true;
                break;
            }
        }
        if (!hasLeg) return;
        for (const int collider : legColliders) {
            if (std::find(chain.colliders.begin(), chain.colliders.end(), collider) ==
                chain.colliders.end()) {
                chain.colliders.push_back(collider);
            }
        }
    };

    // --- 链条 --------------------------------------------------------------
    //
    // VRM 1.0：springs[].joints[] 逐关节描述，参数在关节级。
    // VRM 0.x：secondaryAnimation.boneGroups[]，参数在组级，链条是 bones[]。
    if (vrmVersion_ == 0) {
        const nlohmann::json* groups0 = JsonArray(*springBone, "boneGroups");
        if (groups0 == nullptr) return;
        for (const auto& item : *groups0) {
            SpringChain chain;
            chain.name = JsonString(item, "name");
            // VRM 0.x 的字段名有两个变体：规范文档写的是 "stiffiness"（拼写错误），
            // 实际导出器多用 "stiffness"，两个都读。
            float stiffness = JsonFloat(item, "stiffness", -1.0f);
            if (stiffness < 0.0f) stiffness = JsonFloat(item, "stiffiness", 1.0f);
            const float dragForce = JsonFloat(item, "dragForce", 0.5f);
            const float gravityPower = JsonFloat(item, "gravityPower", 0.0f);
            const float hitRadius = JsonFloat(item, "hitRadius", 0.0f);
            // VRM 0.x 的 gravityDir 是 {x,y,z} 对象。
            Vec3 gravityDir(0.0f, -1.0f, 0.0f);
            const nlohmann::json* dir = JsonChild(item, "gravityDir");
            if (dir != nullptr) {
                gravityDir = Vec3(JsonFloat(*dir, "x", 0.0f), JsonFloat(*dir, "y", -1.0f),
                                  JsonFloat(*dir, "z", 0.0f));
            }

            const auto bones = item.find("bones");
            if (bones != item.end() && bones->is_array()) {
                // VRM 0.x（UniVRM VRMSpringBone）的 bones[] 是**链的根骨骼**列表：
                // 每条链沿子节点递归展开。旧实现把 bones[] 当成全部弹簧节点，
                // 于是只模拟根骨、其余段不摆动（尾巴/长发僵直，容易贴进腿部）。
                // 这里对每条根骨骼递归收集后代（去重），并给每段填同一组参数。
                std::vector<int> chainNodes;
                auto appendNode = [&](int node) {
                    if (node < 0 || static_cast<std::size_t>(node) >= nodeCount) return;
                    if (std::find(chainNodes.begin(), chainNodes.end(), node) != chainNodes.end()) {
                        return;
                    }
                    chainNodes.push_back(node);
                };
                for (const auto& b : *bones) {
                    const int root = JsonIntValue(b, -1);
                    if (root < 0 || static_cast<std::size_t>(root) >= nodeCount) continue;
                    if (std::find(chainNodes.begin(), chainNodes.end(), root) != chainNodes.end()) {
                        continue;
                    }
                    appendNode(root);
                    std::vector<int> descendants;
                    CollectDescendants(root, descendants);
                    for (const int child : descendants) appendNode(child);
                }
                for (const int node : chainNodes) {
                    chain.nodes.push_back(node);
                    chain.stiffness.push_back(stiffness);
                    chain.dragForce.push_back(dragForce);
                    chain.gravityPower.push_back(gravityPower);
                    chain.hitRadius.push_back(hitRadius);
                    chain.gravityDir.push_back(gravityDir);
                }
            }
            if (chain.nodes.empty()) continue;

            // 碰撞组：boneGroups[].colliderGroups 是碰撞组数组的下标。
            const auto groupList = item.find("colliderGroups");
            if (groupList != item.end() && groupList->is_array()) {
                for (const auto& g : *groupList) {
                    const int index = JsonIntValue(g, -1);
                    if (index < 0 || static_cast<std::size_t>(index) >= groups.size()) continue;
                    for (const int collider : groups[static_cast<std::size_t>(index)].colliders) {
                        chain.colliders.push_back(collider);
                    }
                }
            }
            completeLegColliders(chain);
            springChains_.push_back(std::move(chain));
        }
        return;
    }

    // VRM 1.0
    const nlohmann::json* springs = JsonArray(*springBone, "springs");
    if (springs == nullptr) return;
    for (const auto& item : *springs) {
        SpringChain chain;
        chain.name = JsonString(item, "name");

        // 链级默认值（关节级参数缺失时使用）。
        const float defaultStiffness = JsonFloat(item, "stiffness", 1.0f);
        const float defaultDrag = JsonFloat(item, "dragForce", 0.5f);
        const float defaultGravityPower = JsonFloat(item, "gravityPower", 0.0f);
        const float defaultHitRadius = JsonFloat(item, "hitRadius", 0.0f);
        const Vec3 defaultGravityDir =
            JsonVec3(item, "gravityDir", Vec3(0.0f, -1.0f, 0.0f));

        const auto joints = JsonArray(item, "joints");
        if (joints != nullptr) {
            for (const auto& joint : *joints) {
                const int node = JsonInt(joint, "node", -1);
                if (node < 0 || static_cast<std::size_t>(node) >= nodeCount) continue;
                chain.nodes.push_back(node);
                chain.stiffness.push_back(JsonFloat(joint, "stiffness", defaultStiffness));
                chain.dragForce.push_back(JsonFloat(joint, "dragForce", defaultDrag));
                chain.gravityPower.push_back(JsonFloat(joint, "gravityPower", defaultGravityPower));
                chain.hitRadius.push_back(JsonFloat(joint, "hitRadius", defaultHitRadius));
                chain.gravityDir.push_back(JsonVec3(joint, "gravityDir", defaultGravityDir));
            }
        }
        if (chain.nodes.empty()) {
            // 早期写法：jointNode 指定链条根节点，整棵子树都是链条。
            const int jointNode = JsonInt(item, "jointNode", -1);
            if (jointNode < 0 || static_cast<std::size_t>(jointNode) >= nodeCount) continue;
            std::vector<int> descendants;
            CollectDescendants(jointNode, descendants);
            chain.nodes.push_back(jointNode);
            for (const int node : descendants) chain.nodes.push_back(node);
            for (std::size_t i = 0; i < chain.nodes.size(); ++i) {
                chain.stiffness.push_back(defaultStiffness);
                chain.dragForce.push_back(defaultDrag);
                chain.gravityPower.push_back(defaultGravityPower);
                chain.hitRadius.push_back(defaultHitRadius);
                chain.gravityDir.push_back(defaultGravityDir);
            }
        }

        // 碰撞组：springs[].colliderGroups 是碰撞组数组的下标。
        const auto groupList = item.find("colliderGroups");
        if (groupList != item.end() && groupList->is_array()) {
            for (const auto& g : *groupList) {
                const int index = JsonIntValue(g, -1);
                if (index < 0 || static_cast<std::size_t>(index) >= groups.size()) continue;
                for (const int collider : groups[static_cast<std::size_t>(index)].colliders) {
                    chain.colliders.push_back(collider);
                }
            }
        }
        completeLegColliders(chain);
        springChains_.push_back(std::move(chain));
    }
}

void VrmModel::BuildSpringBones() {
    mesh_.springBones.clear();
    springStates_.clear();

    for (const SpringChain& chain : springChains_) {
        if (chain.nodes.empty()) continue;

        // 碰撞球的世界坐标与半径：收集链条关联的全部碰撞体。
        // 旧实现只取第一个球，头发/裙摆会穿过身体的其余部位；
        // 现在逐个转成世界空间，UpdateSpringBones 对每个球做推出约束。
        // 兼容字段 def.colliderCenter/colliderRadius 仍填第一个有效球，供既有单测读取。
        std::vector<SpringColliderSphere> chainColliders;
        chainColliders.reserve(chain.colliders.size());
        for (const int colliderIndex : chain.colliders) {
            if (colliderIndex < 0 ||
                static_cast<std::size_t>(colliderIndex) >= springColliders_.size()) {
                continue;
            }
            const SpringCollider& collider =
                springColliders_[static_cast<std::size_t>(colliderIndex)];
            if (collider.radius <= 0.0f) continue;
            Vec3 center;
            if (collider.node >= 0 &&
                static_cast<std::size_t>(collider.node) < nodeGlobal_.size()) {
                const Mat4 world =
                    modelTransform_ * nodeGlobal_[static_cast<std::size_t>(collider.node)];
                center = world.TransformPoint(collider.offset);
            }
            chainColliders.push_back(SpringColliderSphere{center, collider.radius});
        }
        const Vec3 colliderCenter =
            chainColliders.empty() ? Vec3(0.0f, 0.0f, 0.0f) : chainColliders.front().center;
        const float colliderRadius =
            chainColliders.empty() ? 0.0f : chainColliders.front().radius;

        for (std::size_t i = 0; i < chain.nodes.size(); ++i) {
            const int node = chain.nodes[i];
            if (node < 0 || static_cast<std::size_t>(node) >= boneOfNode_.size()) continue;
            const int boneIndex = boneOfNode_[static_cast<std::size_t>(node)];
            if (boneIndex < 0) continue;

            SkinnedMesh::SpringBone def;
            def.name = chain.name.empty() ? mesh_.bones[static_cast<std::size_t>(boneIndex)].name
                                          : chain.name;
            def.boneIndex = boneIndex;
            // 父骨骼用节点树的父节点，保证与骨骼层级一致。
            def.parentBoneIndex = mesh_.bones[static_cast<std::size_t>(boneIndex)].parent;
            def.colliderCenter = colliderCenter;
            def.colliderRadius = colliderRadius;
            def.stiffness = chain.stiffness[i];
            def.dragForce = chain.dragForce[i];
            def.gravityPower = chain.gravityPower[i];
            def.hitRadius = chain.hitRadius[i];

            // 重力方向从模型空间转到世界空间。
            const Vec3 gravityWorld =
                Normalize(modelTransform_.TransformDirection(chain.gravityDir[i]));

            SpringState state;
            state.position = mesh_.bones[static_cast<std::size_t>(boneIndex)].world.TransformPoint(
                Vec3(0.0f, 0.0f, 0.0f));
            state.previous = state.position;
            state.gravityDir = gravityWorld;
            if (def.parentBoneIndex >= 0) {
                const Vec3 parentPosition =
                    mesh_.bones[static_cast<std::size_t>(def.parentBoneIndex)].world.TransformPoint(
                        Vec3(0.0f, 0.0f, 0.0f));
                const Vec3 offset = state.position - parentPosition;
                state.restLength = Length(offset);
                // 静止朝向：绑定姿态下从父关节指向自身骨骼的方向。
                // 用世界坐标计算，保证回正力与模型缩放/旋转无关。
                if (state.restLength > kEpsilon) {
                    state.restDirection = Normalize(offset);
                }
            }
            state.colliders = chainColliders;
            springStates_.push_back(state);
            mesh_.springBones.push_back(def);
        }
    }
}

void VrmModel::CollectDescendants(int node, std::vector<int>& out) const {
    if (node < 0 || static_cast<std::size_t>(node) >= nodeParent_.size()) return;
    const std::vector<GltfNode>& nodes = doc_->Nodes();
    // 迭代式遍历，避免深递归；限制深度与数量，防止恶意文件构造超大子树。
    std::vector<std::pair<int, int>> stack;  // (节点, 深度)
    stack.emplace_back(node, 0);
    while (!stack.empty() && out.size() < kMaxSpringChain) {
        const int current = stack.back().first;
        const int depth = stack.back().second;
        stack.pop_back();
        if (depth >= kMaxSpringDepth) continue;
        for (auto it = nodes[static_cast<std::size_t>(current)].children.rbegin();
             it != nodes[static_cast<std::size_t>(current)].children.rend(); ++it) {
            const int child = *it;
            if (child < 0 || static_cast<std::size_t>(child) >= nodes.size()) continue;
            out.push_back(child);
            stack.emplace_back(child, depth + 1);
        }
    }
}

bool VrmModel::IsAncestorNode(int ancestor, int node) const {
    if (ancestor < 0 || node < 0) return false;
    if (ancestor == node) return true;
    int current = node;
    int guard = 0;
    while (current >= 0 && guard++ < kMaxNodeDepth) {
        if (current == ancestor) return true;
        if (static_cast<std::size_t>(current) >= nodeParent_.size()) break;
        current = nodeParent_[static_cast<std::size_t>(current)];
    }
    return false;
}

}  // namespace ppet::vrm
