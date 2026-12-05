// VRMA 解析纯逻辑测试：骨骼名规范化 / 别名匹配 / 轨道提取。
// 不依赖真实 VRMA 资产：测试内构造临时 .gltf，验证 ExtractVrmaClip 与 LoadVrma。
#include <src/tools/model/vrm/VrmaClip.hpp>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>

using namespace ppet::vrm;

static int g_failures = 0;
static void Check(bool cond, const char* what, int line) {
    if (!cond) {
        std::printf("  FAIL(line %d): %s\n", line, what);
        ++g_failures;
    }
}
#define CHECK(cond) Check((cond), #cond, __LINE__)

/// 构造一个最小 glTF：一条 rotation 轨道绑到名为 "hips" 的节点。
/// buffer 内嵌 base64：3 个时间 [0,0.5,1] + 3 个四元数。
static std::string MakeVrmaJson(const std::string& nodeName) {
    return R"({
  "asset": {"version": "2.0"},
  "nodes": [{"name": ")" + nodeName + R"("}],
  "buffers": [{"byteLength": 60, "uri": "data:application/octet-stream;base64,AAAAAAAAAD8AAIA/AAAAAAAAAAAAAAAAAACAPwAAAAAH78M+AAAAAGaDbD8AAAAA9wQ1PwAAAAD3BDU/"}],
  "bufferViews": [
    {"buffer": 0, "byteOffset": 0, "byteLength": 12},
    {"buffer": 0, "byteOffset": 12, "byteLength": 48}
  ],
  "accessors": [
    {"bufferView": 0, "componentType": 5126, "count": 3, "type": "SCALAR"},
    {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC4"}
  ],
  "animations": [{
    "name": "idle",
    "channels": [{"sampler": 0, "target": {"node": 0, "path": "rotation"}}],
    "samplers": [{"input": 0, "output": 1, "interpolation": "LINEAR"}]
  }]
})";
}

static std::string TempVrmaPath() {
    const char* tmp = std::getenv("TMPDIR");
    return std::string(tmp ? tmp : "/tmp") + "/ppet_vrma_loader_test.gltf";
}

void TestNormalizeBoneName() {
    std::printf("[测试] VRMA 骨骼名规范化\n");
    CHECK(NormalizeBoneName("hips") == "hips");
    CHECK(NormalizeBoneName(" HIPS ") == "hips");
    CHECK(NormalizeBoneName("J_Bip_C_Hips") == "hips");
    CHECK(NormalizeBoneName("j_bip_l_upperarm") == "leftupperarm");
    CHECK(NormalizeBoneName("J_Bip_C_Head") == "head");
    CHECK(NormalizeBoneName("MyCustomBone") == "mycustombone");
}

void TestResolveVrmaBone() {
    std::printf("[测试] VRMA 骨骼名 → 目标骨骼下标\n");
    VrmaBoneTable table = {
        {"hips", 3}, {"spine", 4}, {"head", 7}, {"leftUpperArm", 11},
    };
    CHECK(ResolveVrmaBone("hips", table) == 3);          // 精确
    CHECK(ResolveVrmaBone("Hips", table) == 3);          // 大小写归一
    CHECK(ResolveVrmaBone("J_Bip_C_Hips", table) == 3);  // 别名 → hips
    CHECK(ResolveVrmaBone("leftupperarm", table) == 11); // 别名归一（去空格/驼峰）
    CHECK(ResolveVrmaBone("J_Bip_L_UpperArm", table) == 11);
    CHECK(ResolveVrmaBone("nonexistent", table) == -1);  // 未找到
    CHECK(ResolveVrmaBone("", table) == -1);

    // 负下标（未绑定骨骼）不可被解析到。
    VrmaBoneTable withInvalid = {{"hips", -1}, {"head", 2}};
    CHECK(ResolveVrmaBone("hips", withInvalid) == -1);
    CHECK(ResolveVrmaBone("head", withInvalid) == 2);
}

void TestLoadAndExtract() {
    std::printf("[测试] LoadVrma 轨道提取\n");
    const std::string path = TempVrmaPath();

    // 正常 VRMA：hips 节点的一条 rotation 轨道。
    {
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        f << MakeVrmaJson("hips");
    }
    VrmaClipData clip;
    std::string error;
    CHECK(LoadVrma(path, clip, error));
    CHECK(clip.valid);
    CHECK(clip.tracks.size() == 1);
    if (clip.tracks.size() == 1) {
        CHECK(clip.tracks[0].nodeName == "hips");
        CHECK(clip.tracks[0].path == 1);       // rotation
        CHECK(clip.tracks[0].components == 4);
        CHECK(clip.tracks[0].times.size() == 3);
        CHECK(clip.tracks[0].values.size() == 12);
        CHECK(std::fabs(clip.duration - 1.0f) < 1e-3f);
    }

    // 别名节点名：J_Bip_C_Head 也应能被提取（绑定交给上层）。
    {
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        f << MakeVrmaJson("J_Bip_C_Head");
    }
    VrmaClipData aliasClip;
    CHECK(LoadVrma(path, aliasClip, error));
    CHECK(aliasClip.valid && aliasClip.tracks.size() == 1);
    if (aliasClip.tracks.size() == 1) {
        CHECK(aliasClip.tracks[0].nodeName == "J_Bip_C_Head");
    }

    // 损坏 JSON：应返回 false 且不崩。
    {
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        f << "{ this is not json";
    }
    VrmaClipData bad;
    CHECK(!LoadVrma(path, bad, error));
    CHECK(!error.empty());

    std::remove(path.c_str());
}

int main() {
    std::printf("=== VRMA 加载测试 ===\n");
    TestNormalizeBoneName();
    TestResolveVrmaBone();
    TestLoadAndExtract();

    if (g_failures == 0) {
        std::printf("全部通过。\n");
        return 0;
    }
    std::printf("失败 %d 项。\n", g_failures);
    return 1;
}
