// PPet - C++ 移植版
// 托盘菜单树扁平化算法实现（US-001）。纯逻辑，无平台依赖。
#include <src/tools/platform/TrayMenuTree.hpp>

#include <functional>
#include <utility>

namespace ppet::tray_menu {

FlatMenu FlattenMenuTree(const std::vector<TrayMenuItem>& tree) {
    FlatMenu out;
    std::function<void(const std::vector<TrayMenuItem>&, bool, int)> walk =
        [&](const std::vector<TrayMenuItem>& list, bool isTopLevel, int parentIndex) {
            for (const TrayMenuItem& item : list) {
                const int index = static_cast<int>(out.items.size());
                TrayMenuItem copy = item;
                copy.subItems.clear();
                out.items.push_back(std::move(copy));
                out.childCounts.push_back(item.type == TrayMenuItem::Type::Submenu
                                              ? static_cast<int>(item.subItems.size())
                                              : 0);
                out.parentIndices.push_back(isTopLevel ? -1 : parentIndex);
                if (isTopLevel) out.topLevelIndices.push_back(index);
                if (item.type == TrayMenuItem::Type::Submenu) {
                    walk(item.subItems, false, index);
                }
            }
        };
    walk(tree, true, -1);
    return out;
}

std::vector<int> ComputeTopLevelIndices(const std::vector<TrayMenuItem>& tree) {
    return FlattenMenuTree(tree).topLevelIndices;
}

std::vector<int> ComputeSubmenuIndices(int parentFlatIndex, std::size_t count) {
    std::vector<int> indices;
    indices.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        indices.push_back(parentFlatIndex + 1 + static_cast<int>(i));
    }
    return indices;
}

}  // namespace ppet::tray_menu
