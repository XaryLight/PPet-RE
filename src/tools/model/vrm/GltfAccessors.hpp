// PPet - C++ 移植版
// glTF accessor 解析：组件类型 / 归一化读取 / buffer view 绑定 / sparse 覆盖
// （US-009 从 GltfParser.cpp 抽出）。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <src/tools/model/vrm/GltfParser.hpp>

namespace ppet::vrm::detail {

struct AccessorView {
    const unsigned char* base = nullptr;  ///< 第一个元素的起始地址
    std::size_t stride = 0;                ///< 元素步长（字节）
    std::size_t count = 0;
    int componentType = 0;
    bool normalized = false;
    int components = 0;
    bool zeroBase = false;  ///< sparse accessor 可省略 bufferView，基数据全为 0
};

std::size_t ComponentSize(int componentType);
int ComponentCountOf(GltfType type);
GltfType TypeFromString(const std::string& s);
float ReadComponentAsFloat(const unsigned char* p, int componentType, bool normalized);
std::uint32_t ReadComponentAsU32(const unsigned char* p, int componentType);
bool ResolveAccessor(const std::vector<GltfAccessor>& accessors, const std::vector<GltfBufferView>& views, const std::vector<GltfBuffer>& buffers, int accessorIndex, AccessorView& view, std::string& error);
bool ApplySparse(const GltfAccessor& acc, const std::vector<GltfBufferView>& views, const std::vector<GltfBuffer>& buffers, std::vector<float>& out, std::size_t components, std::string& error);

}  // namespace ppet::vrm::detail
