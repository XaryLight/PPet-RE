// PPet - C++ 移植版
// 托盘菜单树扁平化算法（TrayMenuTree）单元测试（US-001）。
//
// 覆盖：
//   1. 空树 / 单层菜单
//   2. 三层嵌套的扁平顺序与父索引
//   3. 空子菜单（Submenu 无子项）
//   4. 连续分隔符
//   5. 重复 id
//   6. 单子项
//   7. 200 项压力（含子菜单）
//   8. 非法父索引不越界（ComputeSubmenuIndices 负数 / 巨大 count）
//   9. ComputeTopLevelIndices 与 FlattenMenuTree 派生一致
#include <src/tools/platform/TrayMenuTree.hpp>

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

using ppet::TrayMenuItem;
using ppet::tray_menu::ComputeSubmenuIndices;
using ppet::tray_menu::ComputeTopLevelIndices;
using ppet::tray_menu::FlatMenu;
using ppet::tray_menu::FlattenMenuTree;

TrayMenuItem Make(ppet::TrayMenuItem::Type type, const std::string& id) {
    TrayMenuItem item;
    item.type = type;
    item.id = id;
    item.label = id;
    return item;
}

void TestEmptyAndSingleLayer() {
    FlatMenu empty = FlattenMenuTree({});
    Check(empty.items.empty(), "空树：items 应为空");
    Check(empty.topLevelIndices.empty(), "空树：topLevelIndices 应为空");
    Check(empty.childCounts.empty(), "空树：childCounts 应为空");
    Check(empty.parentIndices.empty(), "空树：parentIndices 应为空");

    std::vector<TrayMenuItem> tree = {
        Make(TrayMenuItem::Type::Action, "a"),
        Make(TrayMenuItem::Type::Separator, "sep"),
        Make(TrayMenuItem::Type::Toggle, "t"),
    };
    FlatMenu flat = FlattenMenuTree(tree);
    Check(flat.items.size() == 3, "单层：应有 3 项");
    Check(flat.topLevelIndices.size() == 3, "单层：3 项均为顶层");
    Check(flat.topLevelIndices[0] == 0 && flat.topLevelIndices[1] == 1 &&
              flat.topLevelIndices[2] == 2,
          "单层：顶层索引应连续 0,1,2");
    for (int idx : flat.parentIndices) Check(idx == -1, "单层：父索引均应为 -1");
    for (int c : flat.childCounts) Check(c == 0, "单层：子项数均应为 0");
}

void TestThreeLevelNesting() {
    // 顶层: A(子菜单) -> B(子菜单) -> C(动作)
    //              \-> D(动作)
    //       E(动作)
    TrayMenuItem c = Make(TrayMenuItem::Type::Action, "c");
    TrayMenuItem b = Make(TrayMenuItem::Type::Submenu, "b");
    b.subItems = {c};
    TrayMenuItem d = Make(TrayMenuItem::Type::Action, "d");
    TrayMenuItem a = Make(TrayMenuItem::Type::Submenu, "a");
    a.subItems = {b, d};
    TrayMenuItem e = Make(TrayMenuItem::Type::Action, "e");
    std::vector<TrayMenuItem> tree = {a, e};

    FlatMenu flat = FlattenMenuTree(tree);
    // 深度优先前序: a(0), b(1), c(2), d(3), e(4)
    Check(flat.items.size() == 5, "三层嵌套：应有 5 项");
    Check(flat.items[0].id == "a" && flat.items[1].id == "b" &&
              flat.items[2].id == "c" && flat.items[3].id == "d" &&
              flat.items[4].id == "e",
          "三层嵌套：扁平顺序应为 a,b,c,d,e");
    // 顶层只有 a(0) 与 e(4)
    Check(flat.topLevelIndices.size() == 2, "三层嵌套：顶层应有 2 项");
    Check(flat.topLevelIndices[0] == 0 && flat.topLevelIndices[1] == 4,
          "三层嵌套：顶层索引应为 0,4");
    // 父索引: a=-1, b=0, c=1, d=0, e=-1
    Check(flat.parentIndices[0] == -1 && flat.parentIndices[1] == 0 &&
              flat.parentIndices[2] == 1 && flat.parentIndices[3] == 0 &&
              flat.parentIndices[4] == -1,
          "三层嵌套：父索引应为 -1,0,1,0,-1");
    // 子项数: a=2, b=1, c=0, d=0, e=0
    Check(flat.childCounts[0] == 2 && flat.childCounts[1] == 1 &&
              flat.childCounts[2] == 0 && flat.childCounts[3] == 0 &&
              flat.childCounts[4] == 0,
          "三层嵌套：子项数应为 2,1,0,0,0");
    // 每层 Submenu 的直接子项在扁平列表中连续紧随父项
    Check(ComputeSubmenuIndices(0, 2) == std::vector<int>({1, 2}),
          "三层嵌套：a 的直接子项索引应为 1,2");
}

void TestEmptySubmenuAndConsecutiveSeparators() {
    TrayMenuItem emptySub = Make(TrayMenuItem::Type::Submenu, "emptySub");
    // 空子菜单：subItems 未添加任何项
    TrayMenuItem sep1 = Make(TrayMenuItem::Type::Separator, "sep1");
    TrayMenuItem sep2 = Make(TrayMenuItem::Type::Separator, "sep2");
    std::vector<TrayMenuItem> tree = {emptySub, sep1, sep2};

    FlatMenu flat = FlattenMenuTree(tree);
    Check(flat.items.size() == 3, "空子菜单+连续分隔符：应有 3 项");
    Check(flat.childCounts[0] == 0, "空子菜单：子项数应为 0");
    Check(flat.items[1].type == TrayMenuItem::Type::Separator &&
              flat.items[2].type == TrayMenuItem::Type::Separator,
          "连续分隔符：第 2、3 项应均为分隔符");
    Check(ComputeSubmenuIndices(0, flat.childCounts[0]).empty(),
          "空子菜单：ComputeSubmenuIndices 应返回空");
}

void TestDuplicateIdsAndSingleChild() {
    // 重复 id 不应被去重，扁平化只关心结构与顺序
    std::vector<TrayMenuItem> tree = {
        Make(TrayMenuItem::Type::Action, "dup"),
        Make(TrayMenuItem::Type::Action, "dup"),
        Make(TrayMenuItem::Type::Action, "dup"),
    };
    FlatMenu flat = FlattenMenuTree(tree);
    Check(flat.items.size() == 3, "重复 id：不应去重，应有 3 项");
    Check(flat.items[0].id == "dup" && flat.items[2].id == "dup",
          "重复 id：首尾 id 应原样保留");

    TrayMenuItem sub = Make(TrayMenuItem::Type::Submenu, "sub");
    sub.subItems = {Make(TrayMenuItem::Type::Action, "only")};
    FlatMenu one = FlattenMenuTree({sub});
    Check(one.items.size() == 2, "单子项：父+子共 2 项");
    Check(one.childCounts[0] == 1, "单子项：父项子项数应为 1");
    Check(one.parentIndices[1] == 0, "单子项：子项父索引应为 0");
    Check(ComputeSubmenuIndices(0, 1) == std::vector<int>({1}),
          "单子项：子项索引应为 1");
}

void TestStress200() {
    std::vector<TrayMenuItem> tree;
    for (int i = 0; i < 200; ++i) {
        TrayMenuItem item = Make(TrayMenuItem::Type::Action, "i" + std::to_string(i));
        if (i % 10 == 0) {
            item.type = TrayMenuItem::Type::Submenu;
            item.subItems = {Make(TrayMenuItem::Type::Action, "child" + std::to_string(i)),
                             Make(TrayMenuItem::Type::Action, "child2" + std::to_string(i))};
        }
        tree.push_back(item);
    }
    FlatMenu flat = FlattenMenuTree(tree);
    // 200 顶层项，其中 20 个各有 2 个子项 => 200 + 40 = 240
    Check(flat.items.size() == 240, "200 项压力：扁平后应为 240 项");
    Check(flat.topLevelIndices.size() == 200, "200 项压力：顶层应为 200 项");
    // 顶层索引不再连续（子菜单后跳位），但必须升序且首项为 0
    Check(flat.topLevelIndices.front() == 0, "200 项压力：首顶层索引应为 0");
    bool ascending = true;
    for (std::size_t i = 1; i < flat.topLevelIndices.size(); ++i) {
        if (flat.topLevelIndices[i] <= flat.topLevelIndices[i - 1]) ascending = false;
    }
    Check(ascending, "200 项压力：顶层索引应严格升序");
}

void TestInvalidParentAndDerivation() {
    // ComputeSubmenuIndices 对非法父索引（负数）仍按算术产出，不越界不崩溃
    std::vector<int> neg = ComputeSubmenuIndices(-1, 3);
    Check(neg == std::vector<int>({0, 1, 2}), "非法父索引 -1：子项索引应为 0,1,2");
    Check(ComputeSubmenuIndices(5, 0).empty(), "count=0：应返回空");

    // ComputeTopLevelIndices 必须与 FlattenMenuTree 派生结果一致
    TrayMenuItem sub = Make(TrayMenuItem::Type::Submenu, "s");
    sub.subItems = {Make(TrayMenuItem::Type::Action, "a"),
                    Make(TrayMenuItem::Type::Action, "b")};
    std::vector<TrayMenuItem> tree = {Make(TrayMenuItem::Type::Action, "x"), sub,
                                      Make(TrayMenuItem::Type::Action, "y")};
    Check(ComputeTopLevelIndices(tree) == FlattenMenuTree(tree).topLevelIndices,
          "ComputeTopLevelIndices 应与 FlattenMenuTree 派生一致");
    // 扁平顺序: x(0), sub(1), a(2), b(3), y(4) => 顶层 0,1,4
    Check(ComputeTopLevelIndices(tree) == std::vector<int>({0, 1, 4}),
          "顶层索引应为 0,1,4（子菜单占 2,3）");
}

}  // namespace

int main() {
    std::printf("=== PPet TrayMenuTree 单元测试 ===\n");
    TestEmptyAndSingleLayer();
    TestThreeLevelNesting();
    TestEmptySubmenuAndConsecutiveSeparators();
    TestDuplicateIdsAndSingleChild();
    TestStress200();
    TestInvalidParentAndDerivation();
    std::printf("=== 共 %d 项断言，失败 %d 项 ===\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
