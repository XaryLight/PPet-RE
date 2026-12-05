// PPet - C++ 移植版
// 托盘菜单树的平台中立扁平化算法（US-001）。
//
// 三个平台（Win32 系统菜单 / macOS NSMenu / Linux 自绘菜单）都把菜单树按
// 「父项在前、子项紧随其后递归展开」的顺序编码成扁平索引，用户选中后回传
// 该索引。本模块把这套索引算法收敛为一份可单测的纯逻辑，不含任何条件编译、
// 不碰平台 API / 文件 IO。
#pragma once

#include <cstddef>
#include <vector>

#include <src/tools/platform/Tray.hpp>

namespace ppet::tray_menu {

/// 菜单树扁平化结果。
///
/// 契约：items 的排列为「深度优先前序」——父项先入列，随后立即递归展开其
/// 子项。因此一个 Submenu 的直接子项在 items 中占据连续的区间
/// [父索引+1, 父索引+childCounts[父索引]]，这也是 ComputeSubmenuIndices 的依据。
struct FlatMenu {
    /// 扁平后的菜单项（subItems 已清空）。
    std::vector<TrayMenuItem> items;
    /// 顶层菜单项在 items 中的索引。
    std::vector<int> topLevelIndices;
    /// items[i] 的直接子菜单项数量；非 Submenu 项为 0。
    /// 数量与 items 等长。
    std::vector<int> childCounts;
    /// items[i] 的父项在 items 中的索引；顶层项为 -1。
    /// 数量与 items 等长。
    std::vector<int> parentIndices;
};

/// 把菜单树扁平化为「父项在前、子项紧随其后」的索引布局。
/// 空树返回所有数组均为空。
FlatMenu FlattenMenuTree(const std::vector<TrayMenuItem>& tree);

/// 计算顶层菜单项的扁平索引。
/// 由 FlattenMenuTree 派生，避免与扁平化逻辑各写一份 walk。
std::vector<int> ComputeTopLevelIndices(const std::vector<TrayMenuItem>& tree);

/// 子菜单项的扁平索引：父索引 + 1 + 位置。
/// 这是扁平布局的直接推论（子项紧随父项），保持为纯算术函数以便平台层
/// 在递归构建菜单时按层调用。count 为 0 时返回空。
std::vector<int> ComputeSubmenuIndices(int parentFlatIndex, std::size_t count);

}  // namespace ppet::tray_menu
