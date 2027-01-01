// PPet - C++ 移植版
// VRM 资产构建：网格 / 场景图 / 骨骼节点收集 / 材质 / 内嵌动画（US-010 从 VrmModel.cpp 切分）。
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

bool VrmModel::BuildMesh(std::string& error) {
    mesh_ = SkinnedMesh();
    baseVertices_.clear();
    morphWeights_.clear();
    expressionWeights_.clear();
    expressionBinary_.clear();
    uploadedMorphWeights_.clear();
    springStates_.clear();
    animChannels_.clear();
    hasAnimation_ = false;
    animDuration_ = 0.0f;
    // VRMA 是模型级数据，换模型时必须一并清空，避免上演上一个模型的动作。
    vrmaChannels_.clear();
    vrmaTime_ = 0.0f;
    vrmaDuration_ = 0.0f;
    vrmaSourceIndex_ = -1;
    vrmaActive_ = false;
    hasOutline_ = false;
    headBone_ = -1;
    leftEyeBone_ = -1;
    rightEyeBone_ = -1;
    bodyBone_ = -1;
    vrmVersion_ = -1;
    metaName_.clear();

    const nlohmann::json& root = doc_->Json();

    // --- VRM 版本与模型朝向 -------------------------------------------------
    const nlohmann::json* extensions = JsonChild(root, "extensions");
    const bool hasVrm10 = extensions != nullptr && extensions->contains("VRMC_vrm");
    const bool hasVrm0x = extensions != nullptr && extensions->contains("VRM");
    vrmVersion_ = hasVrm10 ? 1 : (hasVrm0x ? 0 : -1);
    // VRM 0.x 的模型正面朝 -Z（Unity 约定），VRM 1.0 正面朝 +Z（glTF 约定）。
    // 这里统一到 +Z，渲染层的相机固定放在 +Z 侧即可。
    modelTransform_ = (vrmVersion_ == 0) ? Mat4::RotationY(kPi) : Mat4::Identity();

    // --- 节点图 -------------------------------------------------------------
    BuildSceneGraph();

    // --- 弹簧骨链条（骨骼集合的收集要用到） ---------------------------------
    CollectSpringChains();

    // --- 骨骼 ---------------------------------------------------------------
    CollectBoneNodes();

    // --- 网格 ---------------------------------------------------------------
    if (!BuildMeshes(error)) return false;

    // --- 包围盒（材质描边宽度依赖模型高度，所以要先算） ---------------------
    ComputeBounds(mesh_);
    center_ = (mesh_.boundsMin + mesh_.boundsMax) * 0.5f;
    if (mesh_.modelHeight <= kEpsilon) mesh_.modelHeight = 1.0f;
    modelHeight_ = mesh_.modelHeight;

    // --- 材质与贴图 ---------------------------------------------------------
    BuildMaterials();

    // --- morph 目标 ---------------------------------------------------------
    BuildMorphs();

    // --- humanoid / 表情 / 弹簧骨 ------------------------------------------
    BuildHumanoid();
    BuildExpressions();
    BindExpressionDirector();
    BuildSpringBones();

    // --- 动画 ---------------------------------------------------------------
    BuildAnimations();

    // 需求 4：回填「内嵌动画条数」与「弹簧骨链数」到能力结构。
    capabilities_.gltfAnimationCount =
        static_cast<int>(doc_->Animations().size());
    capabilities_.springBoneCount = static_cast<int>(springChains_.size());

    mesh_.isSkinned = !mesh_.bones.empty();
    baseVertices_ = mesh_.vertices;
    morphWeights_.assign(mesh_.morphs.size(), 0.0f);
    animMorphWeights_.assign(mesh_.morphs.size(), 0.0f);
    expressionWeights_.assign(mesh_.expressions.size(), 0.0f);
    expressionBinary_.assign(mesh_.expressions.size(), 0);
    uploadedMorphWeights_ = morphWeights_;
    return true;
}

void VrmModel::BuildSceneGraph() {
    const std::vector<GltfNode>& nodes = doc_->Nodes();
    const std::size_t nodeCount = nodes.size();
    nodeParent_.assign(nodeCount, -1);
    nodeGlobal_.assign(nodeCount, Mat4::Identity());
    nodeDepth_.assign(nodeCount, 0);

    // 建立父子关系：一个节点只能有一个父节点（恶意文件可能把同一节点列在多个父节点下，
    // 这里只认第一次出现的）。
    std::vector<char> hasParent(nodeCount, 0);
    for (std::size_t i = 0; i < nodeCount; ++i) {
        for (const int child : nodes[i].children) {
            if (child < 0 || static_cast<std::size_t>(child) >= nodeCount) continue;
            if (hasParent[static_cast<std::size_t>(child)]) continue;
            hasParent[static_cast<std::size_t>(child)] = 1;
            nodeParent_[static_cast<std::size_t>(child)] = static_cast<int>(i);
        }
    }

    std::vector<char> visited(nodeCount, 0);
    std::vector<char> onPath(nodeCount, 0);

    // 从场景根节点做迭代式 DFS，计算全局变换。
    // 用显式栈而不是递归，避免恶意文件构造超深节点树导致栈溢出；
    // onPath 用来检测环（glTF 理论上无环，但恶意文件可能有）。
    struct Frame {
        int node = -1;
        std::size_t nextChild = 0;
        Mat4 parentGlobal = Mat4::Identity();
        int depth = 0;
        bool entered = false;
    };
    std::vector<Frame> stack;
    for (const int root : doc_->SceneRoots()) {
        if (root < 0 || static_cast<std::size_t>(root) >= nodeCount) continue;
        stack.clear();
        stack.push_back(Frame{root, 0, Mat4::Identity(), 0, false});
        while (!stack.empty()) {
            const int node = stack.back().node;
            if (!stack.back().entered) {
                stack.back().entered = true;
                onPath[static_cast<std::size_t>(node)] = 1;
                nodeGlobal_[static_cast<std::size_t>(node)] =
                    stack.back().parentGlobal * nodes[static_cast<std::size_t>(node)].local;
                nodeDepth_[static_cast<std::size_t>(node)] = stack.back().depth;
                visited[static_cast<std::size_t>(node)] = 1;
            }
            int child = -1;
            if (stack.back().nextChild < nodes[static_cast<std::size_t>(node)].children.size()) {
                child = nodes[static_cast<std::size_t>(node)].children[stack.back().nextChild++];
            }
            if (child >= 0 && static_cast<std::size_t>(child) < nodeCount &&
                !onPath[static_cast<std::size_t>(child)] && stack.back().depth < kMaxNodeDepth) {
                stack.push_back(Frame{child, 0, nodeGlobal_[static_cast<std::size_t>(node)],
                                      stack.back().depth + 1, false});
                continue;
            }
            onPath[static_cast<std::size_t>(node)] = 0;
            stack.pop_back();
        }
    }

    // 不在场景里的节点（例如被引用但未挂到场景的关节），
    // 沿父链向上找到已解析的祖先再逐级算下来。
    for (std::size_t i = 0; i < nodeCount; ++i) {
        if (visited[i]) continue;
        std::vector<int> chain;
        int current = static_cast<int>(i);
        int guard = 0;
        while (current >= 0 && !visited[static_cast<std::size_t>(current)] &&
               guard++ < kMaxNodeDepth) {
            chain.push_back(current);
            current = nodeParent_[static_cast<std::size_t>(current)];
        }
        Mat4 global = (current >= 0) ? nodeGlobal_[static_cast<std::size_t>(current)]
                                      : Mat4::Identity();
        // 深度必须逐级递增：骨骼数组要按「父在前、子在后」排列，
        // 深度相同会让排序失效，进而把父子骨骼的顺序排错。
        int depth = (current >= 0) ? nodeDepth_[static_cast<std::size_t>(current)] : -1;
        for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
            global = global * nodes[static_cast<std::size_t>(*it)].local;
            nodeGlobal_[static_cast<std::size_t>(*it)] = global;
            ++depth;
            nodeDepth_[static_cast<std::size_t>(*it)] = depth;
            visited[static_cast<std::size_t>(*it)] = 1;
        }
    }
}

void VrmModel::CollectBoneNodes() {
    const std::vector<GltfNode>& nodes = doc_->Nodes();
    const std::size_t nodeCount = nodes.size();
    boneOfNode_.assign(nodeCount, -1);
    nodeOfBone_.clear();

    std::vector<char> isBone(nodeCount, 0);

    // 1. 蒙皮的关节节点。
    for (const GltfSkin& skin : doc_->Skins()) {
        for (const int joint : skin.joints) {
            if (joint < 0 || static_cast<std::size_t>(joint) >= nodeCount) continue;
            isBone[static_cast<std::size_t>(joint)] = 1;
        }
    }

    // 2. 弹簧骨的关节节点（也要作为骨骼，否则无法施加物理旋转）。
    //    链条上的每一个节点都要进骨骼集合——物理模拟是逐关节进行的，
    //    少一个节点链条就断了。
    for (const SpringChain& chain : springChains_) {
        for (const int node : chain.nodes) {
            if (node < 0 || static_cast<std::size_t>(node) >= nodeCount) continue;
            isBone[static_cast<std::size_t>(node)] = 1;
        }
    }

    // 3. 把关节的所有祖先也纳入骨骼集合。
    //    这样每根骨骼的父骨骼一定也在集合里，局部变换的空间才是连续的
    //    （否则骨骼的 world 会丢掉中间祖先的变换）。
    for (std::size_t i = 0; i < nodeCount; ++i) {
        if (!isBone[i]) continue;
        int current = nodeParent_[i];
        int guard = 0;
        while (current >= 0 && guard++ < kMaxNodeDepth) {
            const std::size_t idx = static_cast<std::size_t>(current);
            if (isBone[idx]) break;
            isBone[idx] = 1;
            current = nodeParent_[idx];
        }
    }

    // 4. 骨骼排序：必须保证「父骨骼在前、子骨骼在后」
    //    （ComputeSkinningMatrices 依赖这个顺序逐级累积世界矩阵）。
    //    缺陷 2.2.8：仅按 nodeDepth 做 stable_sort 时，同深度节点保持文件序，
    //    若真实父骨骼恰好排在子骨骼后面（深度计算边界情况），第 5 步的
    //    `mapped < i` 守卫会把父子关系断成 -1，蒙皮丢失父变换。
    //    这里按「深度优先、父优先」做真正的拓扑序：先按深度排，再做一遍
    //    稳定插入修正，确保任一骨骼的父骨骼节点一定排在它前面。
    std::vector<int> boneNodes;
    boneNodes.reserve(nodeCount);
    for (std::size_t i = 0; i < nodeCount; ++i) {
        if (isBone[i]) boneNodes.push_back(static_cast<int>(i));
    }
    std::stable_sort(boneNodes.begin(), boneNodes.end(), [this](int a, int b) {
        const int da = nodeDepth_[static_cast<std::size_t>(a)];
        const int db = nodeDepth_[static_cast<std::size_t>(b)];
        if (da != db) return da < db;
        // 同深度时按父节点索引排（父节点索引通常更小），进一步降低断链概率。
        const int pa = nodeParent_[static_cast<std::size_t>(a)];
        const int pb = nodeParent_[static_cast<std::size_t>(b)];
        return pa < pb;
    });
    // 稳定修正：把「父骨骼排在后面」的节点前移到父之前，直到不再变化。
    // 此处 boneOfNode_ 尚未填充，直接用 nodeParent_ / isBone 判断父子关系。
    // 最多 boneNodes.size() 轮，正常数据一轮即收敛。
    for (std::size_t pass = 0; pass < boneNodes.size(); ++pass) {
        bool changed = false;
        std::vector<int> pos(nodeCount, -1);
        for (std::size_t i = 0; i < boneNodes.size(); ++i) {
            pos[static_cast<std::size_t>(boneNodes[i])] = static_cast<int>(i);
        }
        for (std::size_t i = 0; i < boneNodes.size(); ++i) {
            const int node = boneNodes[i];
            const int parent = nodeParent_[static_cast<std::size_t>(node)];
            if (parent < 0 || static_cast<std::size_t>(parent) >= isBone.size()) continue;
            if (!isBone[static_cast<std::size_t>(parent)]) continue;  // 父节点本身不是骨骼
            const int parentPos = pos[static_cast<std::size_t>(parent)];
            if (parentPos > static_cast<int>(i)) {
                // 父排在子后面：把父节点从 parentPos 移到 i 之前。
                const int moved = boneNodes[static_cast<std::size_t>(parentPos)];
                boneNodes.erase(boneNodes.begin() + parentPos);
                boneNodes.insert(boneNodes.begin() + static_cast<int>(i), moved);
                changed = true;
                break;
            }
        }
        if (!changed) break;
    }

    // 5. 建立骨骼。
    //
    //    模型朝向变换（VRM 0.x 的 180° 旋转）的逆要先算出来：
    //    逆绑定矩阵要作用在它上面，见第 6 步。
    const Mat4 modelInverse = modelTransform_.Inverse();
    mesh_.bones.clear();
    mesh_.bones.reserve(boneNodes.size());
    boneModelPrefix_.assign(boneNodes.size(), Mat4::Identity());
    boneLocalBind_.clear();
    boneLocalBind_.reserve(boneNodes.size());
    for (std::size_t i = 0; i < boneNodes.size(); ++i) {
        const int nodeIndex = boneNodes[i];
        const std::size_t srcIdx = static_cast<std::size_t>(nodeIndex);
        Bone bone;
        bone.name = nodes[srcIdx].name;
        bone.localBindPose = nodes[srcIdx].local;
        bone.currentLocal = nodes[srcIdx].local;
        bone.world = modelTransform_ * nodeGlobal_[srcIdx];
        // 默认的逆绑定矩阵：绑定姿态下世界矩阵的逆。
        // 只有被 skin 引用的关节会被文件里的 inverseBindMatrices 覆盖；
        // 纯弹簧骨节点（例如头发的末端）没有 skin 数据，
        // 必须用这个默认值，否则蒙皮矩阵在绑定姿态下就不是单位阵。
        bone.inverseBindMatrix = nodeGlobal_[srcIdx].Inverse() * modelInverse;
        bone.parentWorld = Mat4::Identity();
        bone.restPosition = bone.world.TransformPoint(Vec3(0.0f, 0.0f, 0.0f));
        bone.hasTranslation = true;

        const int parent = nodeParent_[srcIdx];
        bone.parent = -1;
        if (parent >= 0) {
            const std::size_t parentIdx = static_cast<std::size_t>(parent);
            if (parentIdx < boneOfNode_.size()) {
                const int mapped = boneOfNode_[parentIdx];
                // 父骨骼必须排在前面，否则世界矩阵累积会算错。
                if (mapped >= 0 && mapped < static_cast<int>(i)) bone.parent = mapped;
            }
        }

        // 骨骼链的根（父骨骼为 -1）需要特殊处理。
        //
        // 契约里的 ComputeSkinningMatrices 会从 currentLocal 重新累积世界矩阵：
        //     world = parentWorld * currentLocal，父为 -1 时 parentWorld 是单位阵。
        // 也就是说，链根骨骼的 currentLocal 直接就是它的世界矩阵。
        // 如果这里只放节点的局部变换，模型朝向变换（VRM 0.x 的 180° 旋转）
        // 就会在累积过程中丢失，绑定姿态下的蒙皮矩阵会变成 M^{-1} 而不是单位阵，
        // 整个模型会莫名其妙地转半圈。
        //
        // 因此链根骨骼的绑定局部变换要改成「模型空间的全局变换」。
        // 注意这里用 nodeGlobal_（glTF 空间）而不是 bone.world，
        // 因为 bone.world 已经乘过 modelTransform_，不能重复乘。
        if (bone.parent < 0) {
            bone.localBindPose = modelTransform_ * nodeGlobal_[srcIdx];
            bone.currentLocal = bone.localBindPose;
            // 链根骨骼的局部变换要表示「模型空间的全局变换」，
            // 动画重建时需要补上节点父级累积的那一段前缀，
            // 前缀 = 模型朝向变换 * 父节点的 glTF 空间全局变换。
            Mat4 prefix = modelTransform_;
            if (parent >= 0 && static_cast<std::size_t>(parent) < nodeGlobal_.size()) {
                prefix = modelTransform_ * nodeGlobal_[static_cast<std::size_t>(parent)];
            }
            boneModelPrefix_[i] = prefix;
        }

        boneOfNode_[srcIdx] = static_cast<int>(i);
        nodeOfBone_.push_back(nodeIndex);
        // 记录节点原始的局部变换：链根骨骼的 localBindPose 已经是
        // 「模型空间的全局变换」，语义与普通骨骼不同，
        // 弹簧骨算偏移方向时必须用这份原始值。
        boneLocalBind_.push_back(nodes[srcIdx].local);
        mesh_.bones.push_back(std::move(bone));
    }

    // 6. 逆绑定矩阵。
    //    glTF 的 inverseBindMatrices 是「关节绑定姿态世界矩阵的逆」，
    //    即 B = inverse(JointWorld_bind)，因此绑定姿态下
    //    bone.world * bone.inverseBindMatrix == 单位阵。
    //    模型朝向变换（VRM 0.x 的 180° 旋转）要作用在等式右边，
    //    所以 inverseBind = B * modelTransform^{-1}。
    for (const GltfSkin& skin : doc_->Skins()) {
        std::vector<Mat4> bindMatrices;
        if (skin.inverseBindMatricesAccessor >= 0) {
            std::string readError;
            if (!doc_->ReadAccessorMat4(skin.inverseBindMatricesAccessor, bindMatrices,
                                        readError)) {
                bindMatrices.clear();
            }
        }
        for (std::size_t p = 0; p < skin.joints.size(); ++p) {
            const int nodeIndex = skin.joints[p];
            if (nodeIndex < 0 || static_cast<std::size_t>(nodeIndex) >= boneOfNode_.size()) continue;
            const int boneIndex = boneOfNode_[static_cast<std::size_t>(nodeIndex)];
            if (boneIndex < 0) continue;
            Mat4 bind = Mat4::Identity();
            if (p < bindMatrices.size()) {
                bind = bindMatrices[p];
            } else {
                // 文件没有提供逆绑定矩阵时，按规范自行计算：
                // 绑定姿态下关节的世界矩阵的逆。
                // 注意这里用 nodeGlobal_ 而不是 bone.world——
                // bone.world 还额外乘了模型朝向变换，
                // 而下面的 modelInverse 会再乘一次，不能重复。
                bind = nodeGlobal_[static_cast<std::size_t>(nodeIndex)].Inverse();
            }
            mesh_.bones[static_cast<std::size_t>(boneIndex)].inverseBindMatrix =
                bind * modelInverse;
        }
    }
}

bool VrmModel::BuildMeshes(std::string& error) {
    const std::vector<GltfNode>& nodes = doc_->Nodes();
    const std::vector<GltfMesh>& meshes = doc_->Meshes();

    // 按场景树的先序遍历处理网格节点：
    // 顶点顺序必须与导出器一致（VRM 0.x 的 blendShape 绑定用的是全局顶点下标）。
    std::vector<int> stack;
    std::vector<char> visited(nodes.size(), 0);
    for (auto it = doc_->SceneRoots().rbegin(); it != doc_->SceneRoots().rend(); ++it) {
        stack.push_back(*it);
    }
    while (!stack.empty()) {
        const int nodeIndex = stack.back();
        stack.pop_back();
        if (nodeIndex < 0 || static_cast<std::size_t>(nodeIndex) >= nodes.size()) continue;
        if (visited[static_cast<std::size_t>(nodeIndex)]) continue;
        visited[static_cast<std::size_t>(nodeIndex)] = 1;

        const GltfNode& node = nodes[static_cast<std::size_t>(nodeIndex)];
        // 子节点逆序入栈，保证出栈顺序与文件顺序一致。
        for (auto it = node.children.rbegin(); it != node.children.rend(); ++it) {
            stack.push_back(*it);
        }

        if (node.mesh < 0 || static_cast<std::size_t>(node.mesh) >= meshes.size()) continue;
        const GltfMesh& srcMesh = meshes[static_cast<std::size_t>(node.mesh)];

        // 网格节点的世界变换（含场景根节点）。
        const Mat4 meshGlobal = modelTransform_ * nodeGlobal_[static_cast<std::size_t>(nodeIndex)];
        const Mat4 meshInverse = meshGlobal.Inverse();
        // 法线矩阵 = 逆转置的左上 3x3。
        const Mat4 normalMatrix = meshInverse.Transpose();

        for (const GltfPrimitive& prim : srcMesh.primitives) {
            if (prim.mode != 4) {
                // 只支持三角形；其它模式（点、线、条带）直接跳过。
                continue;
            }
            if (prim.positionAccessor < 0) continue;

            std::vector<Vec3> positions;
            std::string readError;
            if (!doc_->ReadAccessorVec3(prim.positionAccessor, positions, readError)) continue;

            std::vector<Vec3> normals;
            if (prim.normalAccessor >= 0) {
                doc_->ReadAccessorVec3(prim.normalAccessor, normals, readError);
            }
            std::vector<Vec2> uvs;
            if (prim.texcoordAccessor >= 0) {
                std::vector<float> raw;
                if (doc_->ReadAccessorFloats(prim.texcoordAccessor, raw, readError)) {
                    for (std::size_t i = 0; i + 1 < raw.size(); i += 2) {
                        uvs.push_back(Vec2(raw[i], raw[i + 1]));
                    }
                }
            }
            std::vector<Vec4> colors;
            if (prim.colorAccessor >= 0) {
                doc_->ReadAccessorVec4(prim.colorAccessor, colors, readError);
            }
            std::vector<std::uint32_t> joints;
            if (prim.jointsAccessor >= 0) {
                doc_->ReadAccessorU32(prim.jointsAccessor, joints, readError);
            }
            std::vector<float> weights;
            if (prim.weightsAccessor >= 0) {
                doc_->ReadAccessorFloats(prim.weightsAccessor, weights, readError);
            }
            std::vector<std::uint32_t> indices;
            if (prim.indicesAccessor >= 0) {
                doc_->ReadAccessorU32(prim.indicesAccessor, indices, readError);
            }
            if (indices.empty()) {
                // 没有索引时按顺序生成三角形。
                indices.resize(positions.size());
                for (std::size_t i = 0; i < positions.size(); ++i) {
                    indices[i] = static_cast<std::uint32_t>(i);
                }
            }

            // 关节下标是「skin.joints 数组内的位置」，需要映射到骨骼下标。
            std::vector<int> jointToBone;
            if (node.skin >= 0 && static_cast<std::size_t>(node.skin) < doc_->Skins().size()) {
                const GltfSkin& skin = doc_->Skins()[static_cast<std::size_t>(node.skin)];
                jointToBone.resize(skin.joints.size(), -1);
                for (std::size_t j = 0; j < skin.joints.size(); ++j) {
                    const int jointNode = skin.joints[j];
                    if (jointNode < 0 || static_cast<std::size_t>(jointNode) >= boneOfNode_.size()) {
                        continue;
                    }
                    jointToBone[j] = boneOfNode_[static_cast<std::size_t>(jointNode)];
                }
            }

            const std::size_t vertexBase = mesh_.vertices.size();
            mesh_.vertices.resize(vertexBase + positions.size());
            for (std::size_t i = 0; i < positions.size(); ++i) {
                Vertex& vertex = mesh_.vertices[vertexBase + i];
                vertex.position = meshGlobal.TransformPoint(positions[i]);
                if (i < normals.size()) {
                    const Vec3& n = normals[i];
                    vertex.normal = Normalize(Vec3(normalMatrix.At(0, 0) * n.x +
                                                       normalMatrix.At(0, 1) * n.y +
                                                       normalMatrix.At(0, 2) * n.z,
                                                   normalMatrix.At(1, 0) * n.x +
                                                       normalMatrix.At(1, 1) * n.y +
                                                       normalMatrix.At(1, 2) * n.z,
                                                   normalMatrix.At(2, 0) * n.x +
                                                       normalMatrix.At(2, 1) * n.y +
                                                       normalMatrix.At(2, 2) * n.z));
                }
                if (i < uvs.size()) vertex.uv = uvs[i];
                if (i < colors.size()) {
                    vertex.color = colors[i];
                } else {
                    vertex.color = Vec4(1.0f, 1.0f, 1.0f, 1.0f);
                }

                vertex.joints = {0, 0, 0, 0};
                vertex.weights = {1.0f, 0.0f, 0.0f, 0.0f};
                std::array<float, 4> w = {0.0f, 0.0f, 0.0f, 0.0f};
                for (int k = 0; k < 4; ++k) {
                    const std::size_t idx = i * 4 + static_cast<std::size_t>(k);
                    if (idx >= weights.size()) break;
                    w[static_cast<std::size_t>(k)] = weights[idx];
                }
                NormalizeWeights(w);
                for (int k = 0; k < 4; ++k) {
                    const std::size_t idx = i * 4 + static_cast<std::size_t>(k);
                    std::uint32_t joint = 0;
                    if (idx < joints.size()) joint = joints[idx];
                    int bone = -1;
                    if (joint < jointToBone.size()) bone = jointToBone[joint];
                    if (bone < 0 || w[static_cast<std::size_t>(k)] <= 0.0f) continue;
                    vertex.joints[static_cast<std::size_t>(k)] = static_cast<std::uint32_t>(bone);
                    vertex.weights[static_cast<std::size_t>(k)] = w[static_cast<std::size_t>(k)];
                }
            }

            // 材质（每个 primitive 一个子网格）。
            // 这里先记录 glTF 的材质下标，BuildMaterials 建立正式材质列表后再修正。
            SkinnedMesh::SubMesh subMesh;
            subMesh.materialIndex = prim.material >= 0 ? prim.material : 0;
            subMesh.indexOffset = static_cast<std::uint32_t>(mesh_.indices.size());
            for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
                const std::uint32_t i0 = indices[i];
                const std::uint32_t i1 = indices[i + 1];
                const std::uint32_t i2 = indices[i + 2];
                // 顶点下标越界的三角形直接丢弃。
                if (i0 >= positions.size() || i1 >= positions.size() || i2 >= positions.size()) {
                    continue;
                }
                mesh_.indices.push_back(static_cast<std::uint32_t>(vertexBase) + i0);
                mesh_.indices.push_back(static_cast<std::uint32_t>(vertexBase) + i1);
                mesh_.indices.push_back(static_cast<std::uint32_t>(vertexBase) + i2);
            }
            subMesh.indexCount =
                static_cast<std::uint32_t>(mesh_.indices.size()) - subMesh.indexOffset;
            if (subMesh.indexCount > 0) mesh_.subMeshes.push_back(subMesh);

            // 记录顶点区间，供 morph 目标构建使用。
            MeshPrimitiveRange range;
            range.nodeIndex = nodeIndex;
            range.meshIndex = node.mesh;
            range.primitiveIndex = static_cast<int>(&prim - &srcMesh.primitives[0]);
            range.vertexBase = static_cast<std::uint32_t>(vertexBase);
            range.vertexCount = static_cast<std::uint32_t>(positions.size());
            meshRanges_.push_back(range);
        }
    }
    (void)error;
    return true;
}

void VrmModel::BuildMaterials() {
    const std::vector<GltfMaterial>& source = doc_->Materials();

    // 只保留被使用到的材质，并建立 glTF 下标 -> 内部下标的映射。
    std::vector<int> materialMap(source.size(), -1);
    std::vector<int> usedMaterials;
    for (const SkinnedMesh::SubMesh& sub : mesh_.subMeshes) {
        if (sub.materialIndex < 0 ||
            static_cast<std::size_t>(sub.materialIndex) >= source.size()) {
            continue;
        }
        const std::size_t index = static_cast<std::size_t>(sub.materialIndex);
        if (materialMap[index] >= 0) continue;
        // 内部材质列表里的下标就是它在 usedMaterials 中的位置。
        materialMap[index] = static_cast<int>(usedMaterials.size());
        usedMaterials.push_back(sub.materialIndex);
    }

    // 贴图列表：所有被材质引用到的 glTF 纹理。
    std::vector<int> textureMap(doc_->Textures().size(), -1);
    textureBytes_.clear();
    mesh_.textures.clear();  // 缺陷 2.2.12：Material 的 *Tex 索引指向本数组
    auto textureIndexOf = [&](int gltfTexture) -> int {
        if (gltfTexture < 0 || static_cast<std::size_t>(gltfTexture) >= textureMap.size()) {
            return -1;
        }
        const std::size_t index = static_cast<std::size_t>(gltfTexture);
        int& slot = textureMap[index];
        if (slot >= 0) return slot;
        slot = static_cast<int>(textureBytes_.size());
        std::vector<unsigned char> bytes;
        const GltfTexture& texture = doc_->Textures()[index];
        if (texture.source >= 0) {
            std::string mime;
            std::string error;
            if (!doc_->GetImageBytes(texture.source, bytes, mime, error)) bytes.clear();
        }
        TextureRef ref;
        ref.name = "texture_" + std::to_string(index);
        ref.embedded = true;  // VRM 贴图来自内嵌 bufferView / data URI
        mesh_.textures.push_back(std::move(ref));
        textureBytes_.push_back(std::move(bytes));
        return slot;
    };

    mesh_.materials.clear();
    mesh_.materials.reserve(usedMaterials.size());
    for (const int gltfIndex : usedMaterials) {
        const GltfMaterial& src = source[static_cast<std::size_t>(gltfIndex)];
        Material mat;
        mat.name = src.name;

        // 基础色：MToon 的漫反射同样来自 pbrMetallicRoughness。
        mat.diffuse = src.baseColorFactor;
        mat.emissive = src.emissiveFactor;
        mat.ambient = Vec3(0.0f, 0.0f, 0.0f);
        mat.specular = Vec3(0.0f, 0.0f, 0.0f);
        mat.shininess = 5.0f;
        mat.useToon = true;
        mat.unlit = src.unlit;
        // VRM 模型大量使用双面材质（尤其是头发与衣物），
        // 未显式声明时按双面渲染，避免出现「模型破洞」。
        mat.doubleSided = src.doubleSided;

        // alpha 模式：MASK 需要 alphaTest discard（头发/睫毛/裙边的镂空），
        // BLEND 需要关闭深度写入（半透明眼睛/高光），OPAQUE 写深度。
        // 旧实现把这两个字段解析后丢弃，导致 MASK 材质渲染成实心块。
        if (src.alphaMode == "MASK") {
            mat.alphaMode = Material::AlphaMode::Mask;
        } else if (src.alphaMode == "BLEND") {
            mat.alphaMode = Material::AlphaMode::Blend;
        } else {
            mat.alphaMode = Material::AlphaMode::Opaque;
        }
        mat.alphaCutoff = src.alphaCutoff;

        if (src.hasMtoon) {
            // 走 MToon 官方着色路径（区别于 PMX 的一维 toon ramp 语义）。
            mat.mtoon = true;
            mat.shadeColor = src.shadeColorFactor;
            mat.rimColor = src.rimColorFactor;
            mat.rimLightingMix = src.rimLightingMixFactor;
            mat.rimFresnelPower = src.parametricRimFresnelPowerFactor;
            mat.rimLift = src.parametricRimLiftFactor;
            mat.lightColorAttenuation = src.lightColorAttenuation;
            mat.giEqualization = src.giEqualizationFactor;
            mat.shadeShift = src.shadingShiftFactor;
            mat.shadeToony = src.shadingToonyFactor;
            mat.outlineColor = src.outlineColorFactor;
            // 描边宽度：worldCoordinates 已经是米；screenCoordinates 是屏幕比例，
            // 这里按模型高度折算成世界单位（渲染时模型基本占满屏幕）。
            if (src.outlineWidthMode == "worldCoordinates") {
                mat.outlineWidth = src.outlineWidthFactor;
            } else if (src.outlineWidthMode == "screenCoordinates") {
                mat.outlineWidth = src.outlineWidthFactor * modelHeight_;
            }
        }

        // 贴图：
        //   baseColorTex <- 基础色贴图
        //   toonRampTex  <- MToon 的阴影色贴图（shadeMultiply / shadeColor）
        //   normalTex    <- 法线贴图
        //   rimTex       <- MToon 的边缘光贴图（rimMultiply / rimColor，一维渐变）
        //   matcapTex    <- MToon 的 MatCap 球面高光贴图（VRM 1.0 matcapTexture /
        //                   VRM 0.x _SphereAdd）
        mat.baseColorTex = textureIndexOf(src.baseColorTexture);
        mat.normalTex = textureIndexOf(src.normalTexture);
        if (src.hasMtoon) {
            const int shade = src.shadeMultiplyTexture >= 0 ? src.shadeMultiplyTexture
                                                            : src.shadeColorTexture;
            mat.toonRampTex = textureIndexOf(shade);
            const int rim = src.rimMultiplyTexture >= 0 ? src.rimMultiplyTexture
                                                        : src.rimColorTexture;
            mat.rimTex = textureIndexOf(rim);
            mat.matcapTex = textureIndexOf(src.matcapTexture);
            mat.matcapColor = src.matcapFactor;
        }

        if (mat.outlineWidth > 0.0f) hasOutline_ = true;
        mesh_.materials.push_back(std::move(mat));
    }

    // 修正子网格的材质下标（现在是内部材质列表的下标）。
    for (SkinnedMesh::SubMesh& sub : mesh_.subMeshes) {
        int mapped = -1;
        if (sub.materialIndex >= 0 &&
            static_cast<std::size_t>(sub.materialIndex) < materialMap.size()) {
            mapped = materialMap[static_cast<std::size_t>(sub.materialIndex)];
        }
        sub.materialIndex = mapped >= 0 ? mapped : 0;
    }
    // 极端情况下（例如材质的下标越界）仍然要保证至少有一个材质，
    // 否则渲染层拿不到材质，模型会整个不可见。
    if (mesh_.materials.empty() && !mesh_.subMeshes.empty()) {
        mesh_.materials.push_back(Material{});
    }
}

void VrmModel::BuildAnimations() {
    animChannels_.clear();
    animDuration_ = 0.0f;
    hasAnimation_ = false;

    const std::vector<GltfAnimation>& animations = doc_->Animations();
    for (const GltfAnimation& animation : animations) {
        for (const GltfAnimationChannel& channel : animation.channels) {
            if (channel.sampler < 0 ||
                static_cast<std::size_t>(channel.sampler) >= animation.samplers.size()) {
                continue;
            }
            const GltfAnimationSampler& sampler =
                animation.samplers[static_cast<std::size_t>(channel.sampler)];

            std::vector<float> times;
            std::vector<float> values;
            std::string readError;
            if (!doc_->ReadAccessorFloats(sampler.input, times, readError)) continue;
            if (!doc_->ReadAccessorFloats(sampler.output, values, readError)) continue;
            if (times.empty() || values.empty()) continue;

            AnimChannel anim;
            anim.node = channel.node;
            anim.bone = (anim.node >= 0 &&
                         static_cast<std::size_t>(anim.node) < boneOfNode_.size())
                            ? boneOfNode_[static_cast<std::size_t>(anim.node)]
                            : -1;
            if (sampler.interpolation == "STEP") {
                anim.interpolation = 1;
            } else if (sampler.interpolation == "CUBICSPLINE") {
                anim.interpolation = 2;
            } else {
                anim.interpolation = 0;
            }

            // 通道类型决定分量数。
            if (channel.path == "translation") {
                anim.path = 0;
                anim.components = 3;
            } else if (channel.path == "rotation") {
                anim.path = 1;
                anim.components = 4;
            } else if (channel.path == "scale") {
                anim.path = 2;
                anim.components = 3;
            } else if (channel.path == "weights") {
                anim.path = 3;
                // 缺陷 2.2.9：components 必须是真实 morph 目标数。
                // values.size()/times.size() 在 CUBICSPLINE 下已含每帧 3 组值
                // （入切线/值/出切线），若不再除以 3，后面的 stride=comps*3
                // 会得到 9 倍步长，values.size() < times*stride 恒成立 → 整条
                // morph 动画被误丢弃，表情/形变静默失效。
                int rawComponents = static_cast<int>(values.size() / times.size());
                if (anim.interpolation == 2 && rawComponents > 0) rawComponents /= 3;
                anim.components = rawComponents;
                if (anim.components <= 0) continue;
            } else {
                continue;  // 未知的通道类型直接忽略
            }

            // 时间戳必须是递增的；这里排序并归一化到从 0 开始。
            std::vector<std::pair<float, float>> sorted;
            sorted.reserve(times.size());
            for (std::size_t i = 0; i < times.size(); ++i) sorted.emplace_back(times[i], 0.0f);
            std::stable_sort(sorted.begin(), sorted.end(),
                             [](const std::pair<float, float>& a,
                                const std::pair<float, float>& b) { return a.first < b.first; });
            const float timeOffset = sorted.front().first;
            anim.times.clear();
            anim.times.reserve(sorted.size());
            for (const auto& entry : sorted) anim.times.push_back(entry.first - timeOffset);

            // 输出数据按关键帧顺序排列，CUBICSPLINE 每个关键帧有 3 组值。
            const std::size_t comps = static_cast<std::size_t>(anim.components);
            const std::size_t stride = (anim.interpolation == 2) ? comps * 3 : comps;
            if (values.size() < anim.times.size() * stride) {
                // 数据量不足，丢弃这条通道（不猜、不越界读）。
                continue;
            }
            anim.values.assign(values.begin(), values.begin() + anim.times.size() * stride);

            animDuration_ = std::max(animDuration_, anim.times.back());
            animChannels_.push_back(std::move(anim));
        }
    }
    hasAnimation_ = !animChannels_.empty();
}

}  // namespace ppet::vrm
