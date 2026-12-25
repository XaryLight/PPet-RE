// PPet - C++ 移植版
// 极简 INI 解析器：启动期读取 ppet.ini，决定「是否开控制台」与「配置位置」。
//
// 【为什么用 INI 而不是 JSON】
//   JSON 需要 nlohmann/json.hpp（约 25k 行头文件），而本模块运行在 Logger 之前、
//   比 ConfigStore 更早。引入 JSON 依赖会把启动顺序搞复杂。INI 用几十行手写解析
//   即可覆盖 [section] + key=value 的简单需求。
//
// 【为什么叫 IniConfig 而不叫 BootConfig】
//   这个文件格式就是 INI（Windows 传统），用户一看到 .ini 就知道是什么。
#pragma once

#include <string>

namespace ppet {

/// 启动期配置（从 ppet.ini 读取）。
struct IniConfig {
    /// 是否自动启动交互式控制台。命令行 --console 优先级更高。
    bool console = false;

    /// 配置文件位置："local" = ./ppet-config.json（默认，工作目录可写），
    ///                 "global" = %APPDATA%/PPet/config.json（系统全局目录）。
    /// 命令行 --config=<path> 优先级更高。
    std::string configLocation = "local";
};

/// 解析 ppet.ini 文本。
/// @param text 文件内容（可为空串，此时返回默认值）。
/// @return 解析结果；解析错误不抛异常，坏行跳过。
IniConfig ParseIniConfig(const std::string& text);

/// 从文件读取 ppet.ini。
/// @param path ini 文件路径（通常是工作目录下的 ppet.ini）
/// @param out  输出结果；文件不存在时返回默认值并返回 true
/// @return 成功返回 true（文件缺失不算失败）
bool LoadIniConfig(const std::string& path, IniConfig& out);

}  // namespace ppet