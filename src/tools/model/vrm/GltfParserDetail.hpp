// PPet - C++ 移植版
// glTF 解析器内部共享约定（US-009 从 GltfParser.cpp 抽出）。
//
// GltfParser.cpp 已按职责拆成多个 TU，这些 TU 共享的上限常量与 GLB 魔数集中在这里，
// 避免每个 TU 各定义一份导致漂移。外部代码不应包含本文件。
#pragma once

#include <cstddef>
#include <cstdint>

namespace ppet::vrm::detail {

// ---------------------------------------------------------------------------
// 上限常量：防止恶意 / 损坏文件触发超大分配或超长循环。
// ---------------------------------------------------------------------------
constexpr std::size_t kMaxFileSize = 512ull * 1024 * 1024;   ///< 512 MB
constexpr std::size_t kMaxJsonSize = 256ull * 1024 * 1024;    ///< 256 MB
constexpr std::size_t kMaxAccessorCount = 10000000;
constexpr std::size_t kMaxBufferCount = 1024;
constexpr std::size_t kMaxNodeCount = 1000000;
constexpr std::size_t kMaxMeshCount = 100000;
constexpr std::size_t kMaxMaterialCount = 100000;
constexpr std::size_t kMaxTextureCount = 100000;
constexpr std::size_t kMaxImageCount = 100000;
constexpr std::size_t kMaxSkinCount = 100000;
constexpr std::size_t kMaxAnimationCount = 10000;
constexpr std::size_t kMaxPrimitiveCount = 100000;
constexpr std::size_t kMaxMorphTargetCount = 4096;
constexpr std::size_t kMaxJointCount = 100000;

/// GLB 文件头 magic（"glTF" 的小端表示）。
constexpr std::uint32_t kGlbMagic = 0x46546C67u;
/// GLB chunk 类型。
constexpr std::uint32_t kChunkJson = 0x4E4F534Au;
constexpr std::uint32_t kChunkBin = 0x004E4942u;

}  // namespace ppet::vrm::detail
