// PPet - C++ 移植版
// 模型加载编排的纯逻辑部分（US-004）：路径清理、错误分类、警告构造、配置写回。
// 解压 / 后端创建 / model->Load() 等 IO 仍由 App 编排（需要 model_ 与后端可用性），
// 但所有可判定的决策与数据结构集中在此，可脱离 Qt / GL / 文件 IO 单测。
#pragma once

#include <string>
#include <vector>

#include <src/tools/core/Config.hpp>
#include <src/tools/model/Model.hpp>
#include <src/tools/model/ModelError.hpp>

namespace ppet::model_loader {

/// 去掉在线模型地址中的查询参数（在线地址常带 ?token=xxx）。
std::string StripQuery(const std::string& path);

/// 构造「后端不可用」的失败分类（Live2D 未编译 SDK 时）。
ModelLoadError BackendUnavailable(ModelType type, const std::string& where);

/// 构造「格式不支持」的失败分类。
ModelLoadError UnsupportedFormat(const std::string& where);

/// 构造「ZIP 包错误」的失败分类。
ModelLoadError PackageFailure(const std::string& why, const std::string& where);

/// 构造「加载解析失败」的分类：从后端原始错误推断，并补上模型类型专属提示。
ModelLoadError ParseFailure(const std::string& rawError, ModelType type,
                            const std::string& where);

/// 构造「加载成功但有隐患」的警告（缺贴图 / 无骨架），ok() 为 false 但 warningOnly。
/// missing 为空且 boneCount>0（或 Live2D）时返回 ok() 的错误（无需提示）。
ModelLoadError BuildWarning(const std::vector<std::string>& missing, int boneCount,
                            ModelType type, const std::string& cleanPath);

/// 把已加载模型路径写回配置：去重追加到 modelList，并给 modelNames 留空位。
/// 返回是否发生了写回（路径已存在则不改）。
bool AppendToModelList(AppConfig& cfg, const std::string& cleanPath);

}  // namespace ppet::model_loader
