// PPet - C++ 移植版
// 模型加载编排的纯逻辑实现（US-004）。逐项照搬原 App::LoadModel 的分类与提示。
#include <src/tools/app/ModelLoader.hpp>

#include <algorithm>
#include <filesystem>
#include <system_error>

#include <src/tools/core/ModelNaming.hpp>

namespace ppet::model_loader {

std::string StripQuery(const std::string& path) {
    const std::size_t q = path.find('?');
    return q == std::string::npos ? path : path.substr(0, q);
}

ModelLoadError BackendUnavailable(ModelType type, const std::string& where) {
    ModelLoadError e;
    if (type == ModelType::Live2D) {
        e.Fail(ModelErrorCategory::BackendUnavailable,
               "Live2D 模型需要编译 Cubism SDK 后端（CMake 选项 PPET_WITH_CUBISM)", where);
    } else {
        e.Fail(ModelErrorCategory::BackendUnavailable, "该模型类型的后端不可用", where);
    }
    return e;
}

ModelLoadError UnsupportedFormat(const std::string& where) {
    ModelLoadError e;
    e.Fail(ModelErrorCategory::UnsupportedFormat,
           "无法识别的模型格式（支持 .zip / .pmx / .vrm / .model3.json / .moc3）", where);
    return e;
}

ModelLoadError PackageFailure(const std::string& why, const std::string& where) {
    ModelLoadError e;
    e.Fail(ModelErrorCategory::PackageError, why, where);
    return e;
}

ModelLoadError ParseFailure(const std::string& rawError, ModelType type,
                            const std::string& where) {
    ModelLoadError e = ModelLoadError::FromRaw(rawError, where);
    e.details.push_back("模型类型：" + std::string(ModelTypeName(type)));
    e.details.push_back("解析入口：" + where);
    if (type == ModelType::Pmx) {
        e.details.push_back("PMX 只记录贴图路径、不含图形数据，请把 .pmx 与贴图目录打包成 .zip");
    }
    if (type == ModelType::Live2D) {
        e.details.push_back("Live2D 需要 .model3.json 与同目录的 .moc3 配套");
    }
    return e;
}

ModelLoadError BuildWarning(const std::vector<std::string>& missing, int boneCount,
                            ModelType type, const std::string& cleanPath) {
    ModelLoadError w;
    w.warningOnly = true;
    w.path = cleanPath;
    if (!missing.empty()) {
        w.category = ModelErrorCategory::MissingTexture;
        w.summary = "模型已加载，但缺少 " + std::to_string(missing.size()) +
                    " 张贴图/图片（可能白模或全身纯色）";
        w.details = missing;
        if (type == ModelType::Pmx) w.advice = ModelErrorCategoryAdvice(ModelErrorCategory::MissingTexture);
    }
    // Live2D 是二维部件管线，本来就没有骨骼，不做骨架检查。
    if (type != ModelType::Live2D && boneCount == 0) {
        if (w.category == ModelErrorCategory::None) {
            w.category = ModelErrorCategory::NoValidSkeleton;
            w.summary = "模型已加载，但未找到有效骨架（骨骼数为 0）";
        }
        w.details.push_back(
            "未找到有效骨架：骨骼数 0，无法做蒙皮动画与视线追踪（通常是导出时未包含骨架或文件被截断）");
    }
    return w;
}

bool AppendToModelList(AppConfig& cfg, const std::string& cleanPath) {
    if (std::find(cfg.modelList.begin(), cfg.modelList.end(), cleanPath) != cfg.modelList.end()) {
        return false;
    }
    cfg.modelList.push_back(cleanPath);
    cfg.modelNames.resize(cfg.modelList.size());  // Save() 时由 ModelNaming 补默认名并去重
    return true;
}

std::vector<std::string> DiscoverLive2DModels(const std::string& folder,
                                              std::string& error) {
    namespace fs = std::filesystem;
    error.clear();
    std::vector<std::string> out;

    std::error_code ec;
    const fs::path root = fs::path(folder);
    if (folder.empty()) {
        error = "未选择文件夹";
        return out;
    }
    if (!fs::exists(root, ec) || ec) {
        error = "文件夹不存在：" + folder;
        return out;
    }
    if (!fs::is_directory(root, ec) || ec) {
        error = "不是文件夹：" + folder;
        return out;
    }

    // 收集一个目录里所有 *.model3.json 文件。
    auto collectDir = [&](const fs::path& dir) {
        std::error_code e;
        fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, e);
        if (e) return;  // 权限不足等：跳过该目录，不让整体失败。
        for (const fs::directory_entry& entry : it) {
            std::error_code fe;
            if (!entry.is_regular_file(fe) || fe) continue;
            const std::string name = entry.path().filename().string();
            if (model_naming::EndsWithAsciiCase(name, ".model3.json")) {
                out.push_back(entry.path().string());
            }
        }
    };

    // 1) 选中的文件夹自身。
    collectDir(root);
    // 2) 每个直接子文件夹（下一级）。
    {
        std::error_code e;
        fs::directory_iterator it(root, fs::directory_options::skip_permission_denied, e);
        for (const fs::directory_entry& entry : it) {
            std::error_code de;
            if (entry.is_directory(de) && !de) {
                collectDir(entry.path());
            }
        }
    }

    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

}  // namespace ppet::model_loader
