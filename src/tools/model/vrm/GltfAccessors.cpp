// PPet - C++ 移植版
// glTF accessor 解析实现：组件类型 / 归一化读取 / buffer view 绑定 / sparse 覆盖，
// 以及 GltfDocument 的 accessor 读取成员（US-009 从 GltfParser.cpp 抽出）。
#include <src/tools/model/vrm/GltfAccessors.hpp>

#include <algorithm>
#include <cstring>

#include <src/tools/model/vrm/GltfParserDetail.hpp>

namespace ppet::vrm::detail {

std::size_t ComponentSize(int componentType) {
    switch (componentType) {
        case kGltfByte:
        case kGltfUnsignedByte:
            return 1;
        case kGltfShort:
        case kGltfUnsignedShort:
            return 2;
        case kGltfUnsignedInt:
        case kGltfFloat:
            return 4;
        default:
            return 0;
    }
}

int ComponentCountOf(GltfType type) {
    switch (type) {
        case GltfType::Scalar: return 1;
        case GltfType::Vec2: return 2;
        case GltfType::Vec3: return 3;
        case GltfType::Vec4: return 4;
        case GltfType::Mat2: return 4;
        case GltfType::Mat3: return 9;
        case GltfType::Mat4: return 16;
        default: return 0;
    }
}

GltfType TypeFromString(const std::string& s) {
    if (s == "SCALAR") return GltfType::Scalar;
    if (s == "VEC2") return GltfType::Vec2;
    if (s == "VEC3") return GltfType::Vec3;
    if (s == "VEC4") return GltfType::Vec4;
    if (s == "MAT2") return GltfType::Mat2;
    if (s == "MAT3") return GltfType::Mat3;
    if (s == "MAT4") return GltfType::Mat4;
    return GltfType::Scalar;
}

/// 把一个分量读成浮点（按 glTF 规范处理 normalized 整数）。
float ReadComponentAsFloat(const unsigned char* p, int componentType, bool normalized) {
    switch (componentType) {
        case kGltfFloat: {
            float v = 0.0f;
            std::memcpy(&v, p, sizeof(v));
            return v;
        }
        case kGltfByte: {
            std::int8_t v = 0;
            std::memcpy(&v, p, sizeof(v));
            if (!normalized) return static_cast<float>(v);
            return std::max(static_cast<float>(v) / 127.0f, -1.0f);
        }
        case kGltfUnsignedByte: {
            const std::uint8_t v = *p;
            if (!normalized) return static_cast<float>(v);
            return static_cast<float>(v) / 255.0f;
        }
        case kGltfShort: {
            std::int16_t v = 0;
            std::memcpy(&v, p, sizeof(v));
            if (!normalized) return static_cast<float>(v);
            return std::max(static_cast<float>(v) / 32767.0f, -1.0f);
        }
        case kGltfUnsignedShort: {
            std::uint16_t v = 0;
            std::memcpy(&v, p, sizeof(v));
            if (!normalized) return static_cast<float>(v);
            return static_cast<float>(v) / 65535.0f;
        }
        case kGltfUnsignedInt: {
            std::uint32_t v = 0;
            std::memcpy(&v, p, sizeof(v));
            return static_cast<float>(v);
        }
        default:
            return 0.0f;
    }
}

/// 把一个分量读成无符号整数。
std::uint32_t ReadComponentAsU32(const unsigned char* p, int componentType) {
    switch (componentType) {
        case kGltfByte: {
            std::int8_t v = 0;
            std::memcpy(&v, p, sizeof(v));
            return static_cast<std::uint32_t>(v);
        }
        case kGltfUnsignedByte:
            return *p;
        case kGltfShort: {
            std::int16_t v = 0;
            std::memcpy(&v, p, sizeof(v));
            return static_cast<std::uint32_t>(v);
        }
        case kGltfUnsignedShort: {
            std::uint16_t v = 0;
            std::memcpy(&v, p, sizeof(v));
            return static_cast<uint32_t>(v);
        }
        case kGltfUnsignedInt: {
            std::uint32_t v = 0;
            std::memcpy(&v, p, sizeof(v));
            return v;
        }
        default:
            return 0;
    }
}

/// accessor 的实际数据布局。
/// 解析 accessor 并定位其数据。返回 false 时 error 中写入原因。
bool ResolveAccessor(const std::vector<GltfAccessor>& accessors,
                     const std::vector<GltfBufferView>& views,
                     const std::vector<GltfBuffer>& buffers, int accessorIndex,
                     AccessorView& view, std::string& error) {
    if (accessorIndex < 0 || static_cast<std::size_t>(accessorIndex) >= accessors.size()) {
        error = "accessor 索引越界";
        return false;
    }
    const GltfAccessor& acc = accessors[static_cast<std::size_t>(accessorIndex)];

    if (acc.count > kMaxAccessorCount) {
        error = "accessor 元素数量超出上限（文件可能已损坏）";
        return false;
    }
    const std::size_t compSize = ComponentSize(acc.componentType);
    if (compSize == 0) {
        error = "accessor 的 componentType 非法";
        return false;
    }
    const int comps = ComponentCountOf(acc.type);
    if (comps <= 0) {
        error = "accessor 的 type 非法";
        return false;
    }
    if (acc.count == 0) {
        // 空的 accessor 是合法的（某些导出器会写出 count=0）。
        view.base = nullptr;
        view.stride = 0;
        view.count = 0;
        view.componentType = acc.componentType;
        view.normalized = acc.normalized;
        view.components = comps;
        return true;
    }
    if (acc.bufferView < 0) {
        // glTF 规范：sparse accessor 可以省略 bufferView，此时基数据全为 0，
        // 由 sparse.indices/values 覆盖（缺陷 2.1.3）。非 sparse 则是非法文件。
        if (acc.sparse.present && acc.sparse.count > 0) {
            view.base = nullptr;
            view.stride = compSize * static_cast<std::size_t>(comps);
            view.count = acc.count;
            view.componentType = acc.componentType;
            view.normalized = acc.normalized;
            view.components = comps;
            view.zeroBase = true;
            return true;
        }
        error = "accessor 的 bufferView 索引越界";
        return false;
    }
    if (static_cast<std::size_t>(acc.bufferView) >= views.size()) {
        error = "accessor 的 bufferView 索引越界";
        return false;
    }
    const GltfBufferView& viewDesc = views[static_cast<std::size_t>(acc.bufferView)];
    if (viewDesc.buffer < 0 || static_cast<std::size_t>(viewDesc.buffer) >= buffers.size()) {
        error = "bufferView 的 buffer 索引越界";
        return false;
    }
    const GltfBuffer& buffer = buffers[static_cast<std::size_t>(viewDesc.buffer)];

    const std::size_t elementSize = compSize * static_cast<std::size_t>(comps);
    std::size_t stride = viewDesc.byteStride;
    if (stride == 0) stride = elementSize;
    if (stride < elementSize) {
        error = "bufferView 的 byteStride 小于元素长度";
        return false;
    }
    if (stride > 512) {
        error = "bufferView 的 byteStride 超出规范上限";
        return false;
    }

    // accessor 的数据必须完整落在 bufferView 之内。
    const std::size_t viewStart = viewDesc.byteOffset;
    if (viewStart > buffer.data.size()) {
        error = "bufferView 的起点超出 buffer 范围";
        return false;
    }
    if (viewDesc.byteLength > buffer.data.size() - viewStart) {
        error = "bufferView 的长度超出 buffer 范围";
        return false;
    }
    const std::size_t accStart = viewStart + acc.byteOffset;
    if (accStart > viewStart + viewDesc.byteLength) {
        error = "accessor 的起点超出 bufferView 范围";
        return false;
    }
    // 最后一个元素的起点必须在 bufferView 内。
    const std::size_t lastOffset = (acc.count - 1) * stride;
    if (lastOffset > viewStart + viewDesc.byteLength - accStart ||
        elementSize > viewStart + viewDesc.byteLength - accStart - lastOffset) {
        error = "accessor 的数据范围超出 bufferView";
        return false;
    }

    view.base = buffer.data.data() + accStart;
    view.stride = stride;
    view.count = acc.count;
    view.componentType = acc.componentType;
    view.normalized = acc.normalized;
    view.components = comps;
    return true;
}

/// 把 sparse 覆盖层应用到已经读好的扁平数据 out（缺陷 2.1.3）。
/// out 是按 [count][components] 紧密排列的浮点数组。indices 指定要覆盖的元素序号，
/// values 提供覆盖值（与 accessor 同 componentType / normalized）。
/// 所有 indices/values 的读取都做 bufferView 边界校验，越界即报错拒绝。
bool ApplySparse(const GltfAccessor& acc,
                 const std::vector<GltfBufferView>& views,
                 const std::vector<GltfBuffer>& buffers,
                 std::vector<float>& out, std::size_t components,
                 std::string& error) {
    if (!acc.sparse.present || acc.sparse.count == 0) return true;
    const GltfSparse& sp = acc.sparse;
    if (sp.count > acc.count) {
        error = "sparse.count 超过 accessor.count";
        return false;
    }
    if (sp.count > kMaxAccessorCount) {
        error = "sparse.count 超出上限";
        return false;
    }

    // --- indices ---
    if (sp.indicesBufferView < 0 ||
        static_cast<std::size_t>(sp.indicesBufferView) >= views.size()) {
        error = "sparse indices 的 bufferView 索引越界";
        return false;
    }
    const GltfBufferView& idxView = views[static_cast<std::size_t>(sp.indicesBufferView)];
    if (idxView.buffer < 0 || static_cast<std::size_t>(idxView.buffer) >= buffers.size()) {
        error = "sparse indices 的 buffer 索引越界";
        return false;
    }
    const GltfBuffer& idxBuf = buffers[static_cast<std::size_t>(idxView.buffer)];
    const std::size_t idxCompSize = ComponentSize(sp.indicesComponentType);
    if (idxCompSize == 0) {
        error = "sparse indices 的 componentType 非法";
        return false;
    }
    const std::size_t idxStride = idxView.byteStride ? idxView.byteStride : idxCompSize;
    const std::uint64_t idxStart = static_cast<std::uint64_t>(idxView.byteOffset) + sp.indicesByteOffset;
    const std::uint64_t idxEnd = idxStart + static_cast<std::uint64_t>(sp.count - 1) * idxStride + idxCompSize;
    if (idxStart > idxBuf.data.size() || idxEnd > idxBuf.data.size()) {
        error = "sparse indices 数据超出 buffer 范围";
        return false;
    }

    // --- values ---
    if (sp.valuesBufferView < 0 ||
        static_cast<std::size_t>(sp.valuesBufferView) >= views.size()) {
        error = "sparse values 的 bufferView 索引越界";
        return false;
    }
    const GltfBufferView& valView = views[static_cast<std::size_t>(sp.valuesBufferView)];
    if (valView.buffer < 0 || static_cast<std::size_t>(valView.buffer) >= buffers.size()) {
        error = "sparse values 的 buffer 索引越界";
        return false;
    }
    const GltfBuffer& valBuf = buffers[static_cast<std::size_t>(valView.buffer)];
    const std::size_t valCompSize = ComponentSize(acc.componentType);
    if (valCompSize == 0) {
        error = "sparse values 的 componentType 非法";
        return false;
    }
    const std::size_t valElemSize = valCompSize * components;
    const std::size_t valStride = valView.byteStride ? valView.byteStride : valElemSize;
    if (valStride < valElemSize) {
        error = "sparse values 的 byteStride 小于元素长度";
        return false;
    }
    const std::uint64_t valStart = static_cast<std::uint64_t>(valView.byteOffset) + sp.valuesByteOffset;
    const std::uint64_t valEnd = valStart + static_cast<std::uint64_t>(sp.count - 1) * valStride + valElemSize;
    if (valStart > valBuf.data.size() || valEnd > valBuf.data.size()) {
        error = "sparse values 数据超出 buffer 范围";
        return false;
    }

    // --- 覆盖 ---
    if (out.size() < acc.count * components) {
        error = "sparse 目标数据缓冲区不足";
        return false;
    }
    for (std::size_t s = 0; s < sp.count; ++s) {
        const unsigned char* ip = idxBuf.data.data() + idxStart + s * idxStride;
        const std::uint32_t index = ReadComponentAsU32(ip, sp.indicesComponentType);
        if (index >= acc.count) {
            error = "sparse indices 索引越界";
            return false;
        }
        const unsigned char* vp = valBuf.data.data() + valStart + s * valStride;
        for (std::size_t c = 0; c < components; ++c) {
            out[static_cast<std::size_t>(index) * components + c] =
                ReadComponentAsFloat(vp + c * valCompSize, acc.componentType, acc.normalized);
        }
    }
    return true;
}


}  // namespace ppet::vrm::detail

namespace ppet::vrm {

using namespace ppet::vrm::detail;

bool GltfDocument::ReadAccessorFloats(int accessorIndex, std::vector<float>& out,
                                       std::string& error) const {
    AccessorView view;
    if (!ResolveAccessor(accessors_, bufferViews_, buffers_, accessorIndex, view, error)) {
        return false;
    }
    out.clear();
    if (view.count == 0) return true;
    const std::size_t comps = static_cast<std::size_t>(view.components);
    out.resize(view.count * comps);
    if (view.zeroBase) {
        // sparse accessor 省略 bufferView：基数据全 0，随后由 sparse 覆盖。
        std::fill(out.begin(), out.end(), 0.0f);
    } else {
        const std::size_t compSize = ComponentSize(view.componentType);
        for (std::size_t i = 0; i < view.count; ++i) {
            const unsigned char* p = view.base + i * view.stride;
            for (std::size_t k = 0; k < comps; ++k) {
                out[i * comps + k] = ReadComponentAsFloat(p + k * compSize, view.componentType,
                                                          view.normalized);
            }
        }
    }
    // sparse 覆盖（缺陷 2.1.3）：先读基数据，再按 indices/values 覆盖。
    const GltfAccessor& acc = accessors_[static_cast<std::size_t>(accessorIndex)];
    if (!ApplySparse(acc, bufferViews_, buffers_, out, comps, error)) return false;
    return true;
}

bool GltfDocument::ReadAccessorVec3(int accessorIndex, std::vector<Vec3>& out,
                                     std::string& error) const {
    std::vector<float> raw;
    if (!ReadAccessorFloats(accessorIndex, raw, error)) return false;
    out.clear();
    const std::size_t count = raw.size() / 3;
    out.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        out.push_back(Vec3(raw[i * 3], raw[i * 3 + 1], raw[i * 3 + 2]));
    }
    return true;
}

bool GltfDocument::ReadAccessorVec4(int accessorIndex, std::vector<Vec4>& out,
                                     std::string& error) const {
    std::vector<float> raw;
    if (!ReadAccessorFloats(accessorIndex, raw, error)) return false;
    out.clear();
    const std::size_t count = raw.size() / 4;
    out.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        out.push_back(Vec4(raw[i * 4], raw[i * 4 + 1], raw[i * 4 + 2], raw[i * 4 + 3]));
    }
    return true;
}

bool GltfDocument::ReadAccessorU32(int accessorIndex, std::vector<std::uint32_t>& out,
                                    std::string& error) const {
    AccessorView view;
    if (!ResolveAccessor(accessors_, bufferViews_, buffers_, accessorIndex, view, error)) {
        return false;
    }
    out.clear();
    if (view.count == 0) return true;
    const std::size_t comps = static_cast<std::size_t>(view.components);
    out.resize(view.count * comps);
    if (view.zeroBase) {
        std::fill(out.begin(), out.end(), 0u);
    } else {
        const std::size_t compSize = ComponentSize(view.componentType);
        for (std::size_t i = 0; i < view.count; ++i) {
            const unsigned char* p = view.base + i * view.stride;
            for (std::size_t k = 0; k < comps; ++k) {
                out[i * comps + k] = ReadComponentAsU32(p + k * compSize, view.componentType);
            }
        }
    }
    // JOINTS 等整数 accessor 也可能被 sparse 覆盖（缺陷 2.1.3）。
    // sparse values 用浮点通道读取再转 u32；对整数字段是精确的值拷贝。
    const GltfAccessor& acc = accessors_[static_cast<std::size_t>(accessorIndex)];
    if (acc.sparse.present && acc.sparse.count > 0) {
        std::vector<float> asFloat(out.size());
        for (std::size_t i = 0; i < out.size(); ++i) asFloat[i] = static_cast<float>(out[i]);
        if (!ApplySparse(acc, bufferViews_, buffers_, asFloat, comps, error)) return false;
        for (std::size_t i = 0; i < out.size(); ++i) {
            out[i] = static_cast<std::uint32_t>(asFloat[i]);
        }
    }
    return true;
}

bool GltfDocument::ReadAccessorMat4(int accessorIndex, std::vector<Mat4>& out,
                                     std::string& error) const {
    AccessorView view;
    if (!ResolveAccessor(accessors_, bufferViews_, buffers_, accessorIndex, view, error)) {
        return false;
    }
    out.clear();
    if (view.count == 0) return true;
    if (view.components != 16) {
        error = "逆绑定矩阵 accessor 的类型不是 MAT4";
        return false;
    }
    out.resize(view.count);
    if (!view.zeroBase) {
        const std::size_t compSize = ComponentSize(view.componentType);
        for (std::size_t i = 0; i < view.count; ++i) {
            const unsigned char* p = view.base + i * view.stride;
            for (std::size_t k = 0; k < 16; ++k) {
                out[i].m[k] = ReadComponentAsFloat(p + k * compSize, view.componentType,
                                                    view.normalized);
            }
        }
    }
    return true;
}

}  // namespace ppet::vrm
