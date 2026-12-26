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

/// 扫描一个目录下的 Live2D 模型清单（仅 .model3.json）。
///
/// 扫描范围：
///   - 选中的文件夹自身；
///   - 选中文件夹下的每一个**直接子文件夹**（下一级）。
/// 只收集文件名以 ".model3.json" 结尾（不区分大小写）的文件，结果按路径排序。
/// 这正是「批量导入」的发现逻辑：用户选一个模型库根目录，程序把里面每个
/// 模型子目录里的 {name}.model3.json 都找出来。
///
/// @param folder 要扫描的目录（Qt 文件对话框给出的 UTF-8 路径）
/// @param error  失败时写入中文原因（目录不存在 / 不是目录 / 无法枚举）
/// @return 发现的 .model3.json 绝对/相对路径列表（按字符串升序，稳定可复现）
std::vector<std::string> DiscoverLive2DModels(const std::string& folder,
                                              std::string& error);

}  // namespace ppet::model_loader
