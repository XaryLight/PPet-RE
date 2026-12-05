// PPet - C++ 移植版
// 模型加载编排纯逻辑（ModelLoader）单元测试（US-004）。
//
// 覆盖：StripQuery、后端不可用/格式不支持/包错误/解析错误分类、
// 加载警告（缺贴图/无骨架/Live2D 免检）、配置写回去重、非法 UTF-8 路径不抛。
#include <src/tools/app/ModelLoader.hpp>

#include <cstdio>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
int g_checks = 0;

void Check(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        std::printf("[FAIL] %s\n", message);
        ++g_failures;
    }
}

namespace m = ppet::model_loader;
using ppet::AppConfig;
using ppet::ModelErrorCategory;
using ppet::ModelLoadError;
using ppet::ModelType;

void TestStripQuery() {
    Check(m::StripQuery("model.vrm").empty() == false, "普通路径非空");
    Check(m::StripQuery("model.vrm") == "model.vrm", "无查询参数原样返回");
    Check(m::StripQuery("https://x/m.vrm?token=abc") == "https://x/m.vrm",
          "查询参数应被剥离");
    Check(m::StripQuery("a.vrm?x=1&y=2") == "a.vrm", "多参数应剥离");
    Check(m::StripQuery("a.vrm?").empty() == false, "末尾问号处理");
    Check(m::StripQuery("a.vrm?") == "a.vrm", "空查询串应剥离问号");
    Check(m::StripQuery("").empty(), "空路径仍为空");
    // 非法 UTF-8 字节不应抛异常
    Check(m::StripQuery(std::string("\xff\xfe.vrm")) == std::string("\xff\xfe.vrm"),
          "非法 UTF-8 路径：StripQuery 不抛异常且原样保留");
}

void TestErrorClassification() {
    ModelLoadError empty = m::BackendUnavailable(ModelType::Live2D, "p");
    Check(!empty.ok(), "后端不可用应非 ok");
    Check(empty.category == ModelErrorCategory::BackendUnavailable,
          "Live2D 后端不可用分类正确");
    Check(empty.summary.find("Cubism") != std::string::npos, "Live2D 错误含 Cubism 提示");

    ModelLoadError pmxBackend = m::BackendUnavailable(ModelType::Pmx, "p");
    Check(pmxBackend.category == ModelErrorCategory::BackendUnavailable, "PMX 后端分类正确");
    Check(pmxBackend.summary.find("后端不可用") != std::string::npos, "通用后端提示");

    ModelLoadError unsupported = m::UnsupportedFormat("bad.xyz");
    Check(unsupported.category == ModelErrorCategory::UnsupportedFormat, "不支持格式分类正确");
    Check(unsupported.summary.find(".vrm") != std::string::npos, "不支持格式含扩展名列表");

    ModelLoadError pkg = m::PackageFailure("zip 炸弹", "a.zip");
    Check(pkg.category == ModelErrorCategory::PackageError, "包错误分类正确");
    Check(pkg.summary == "zip 炸弹", "包错误 summary 透传原因");
}

void TestParseFailure() {
    ModelLoadError pmx = m::ParseFailure("解析失败：第 3 行字段非法", ModelType::Pmx, "a.pmx");
    Check(pmx.category == ModelErrorCategory::ParseError, "解析错误分类正确");
    Check(pmx.details.size() >= 3, "PMX 解析错误应含类型/入口/打包提示");
    bool hasZipAdvice = false;
    for (const auto& d : pmx.details) {
        if (d.find(".zip") != std::string::npos) hasZipAdvice = true;
    }
    Check(hasZipAdvice, "PMX 解析错误含打 zip 提示");

    ModelLoadError l2d = m::ParseFailure("bad moc", ModelType::Live2D, "a.model3.json");
    bool hasMocAdvice = false;
    for (const auto& d : l2d.details) {
        if (d.find(".moc3") != std::string::npos) hasMocAdvice = true;
    }
    Check(hasMocAdvice, "Live2D 解析错误含 moc3 提示");
}

void TestBuildWarning() {
    // 无隐患 -> ok
    ModelLoadError clean = m::BuildWarning({}, 10, ModelType::Vrm, "a.vrm");
    Check(clean.ok(), "无缺贴图且有骨架应 ok（无需提示）");

    // 缺贴图 -> MissingTexture 警告
    ModelLoadError missing = m::BuildWarning({"t1.png", "t2.png"}, 10, ModelType::Pmx, "a.pmx");
    Check(!missing.ok() && missing.warningOnly, "缺贴图应为 warningOnly 隐患");
    Check(missing.category == ModelErrorCategory::MissingTexture, "缺贴图分类正确");
    Check(missing.summary.find("2") != std::string::npos, "缺贴图数量进 summary");
    Check(missing.details.size() == 2, "缺贴图明细条数正确");

    // 无骨架 -> NoValidSkeleton 警告
    ModelLoadError noRig = m::BuildWarning({}, 0, ModelType::Vrm, "b.vrm");
    Check(!noRig.ok(), "无骨架应为隐患");
    Check(noRig.category == ModelErrorCategory::NoValidSkeleton, "无骨架分类正确");

    // Live2D 免骨架检查
    ModelLoadError l2d = m::BuildWarning({}, 0, ModelType::Live2D, "c.model3.json");
    Check(l2d.ok(), "Live2D 无骨骼不应报隐患");

    // 缺贴图 + 无骨架：优先 MissingTexture，但骨架提示也追加
    ModelLoadError both = m::BuildWarning({"t.png"}, 0, ModelType::Vrm, "d.vrm");
    Check(both.category == ModelErrorCategory::MissingTexture, "双隐患优先缺贴图分类");
    Check(both.details.size() >= 2, "双隐患明细应含两项");
}

void TestAppendToModelList() {
    AppConfig cfg;
    Check(m::AppendToModelList(cfg, "a.vrm"), "首次追加应返回 true");
    Check(cfg.modelList.size() == 1, "列表应有 1 项");
    Check(cfg.modelNames.size() == 1, "名字列表应同步留位");
    Check(!m::AppendToModelList(cfg, "a.vrm"), "重复追加应返回 false");
    Check(cfg.modelList.size() == 1, "重复追加不应增项");
    Check(m::AppendToModelList(cfg, "b.pmx"), "不同路径追加成功");
    Check(cfg.modelList.size() == 2 && cfg.modelNames.size() == 2, "两项应保持同步");
    Check(cfg.modelList[0] == "a.vrm" && cfg.modelList[1] == "b.pmx", "顺序正确");
    // 非法 UTF-8 路径写入不抛
    bool threw = false;
    try {
        m::AppendToModelList(cfg, std::string("\xff\xfe.vrm"));
    } catch (...) {
        threw = true;
    }
    Check(!threw, "非法 UTF-8 路径写配置不抛异常");
}

}  // namespace

int main() {
    std::printf("=== PPet ModelLoader 单元测试 ===\n");
    TestStripQuery();
    TestErrorClassification();
    TestParseFailure();
    TestBuildWarning();
    TestAppendToModelList();
    std::printf("=== 共 %d 项断言，失败 %d 项 ===\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
