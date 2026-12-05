// PPet - C++ 移植版
// 系统托盘层 - macOS 实现（US-002 从 Tray.cpp 切分）。需以 Objective-C++ 编译。
#include <src/tools/platform/Tray.hpp>
#include <src/tools/platform/TrayMenuTree.hpp>
#include <src/tools/platform/TrayShared.hpp>

#import <AppKit/AppKit.h>

#include <algorithm>
#include <functional>
#include <string>
#include <vector>

namespace ppet {
namespace {

/// UTF-8 → NSString。
NSString* ToNSString(const std::string& text) {
    return [NSString stringWithUTF8String:text.c_str()];
}

/// ARC 与手动引用计数下的释放写法兼容层。
#if defined(__has_feature)
#if __has_feature(objc_arc)
#define PPET_RELEASE(object) do { } while (0)
#else
#define PPET_RELEASE(object) [(object) release]
#endif
#else
#define PPET_RELEASE(object) [(object) release]
#endif

/// 托盘菜单动作的接收者。
@interface PPetTrayController : NSObject
@property(nonatomic, assign) void* owner;   ///< 指向 Tray 实例
- (void)menuAction:(id)sender;
@end

@implementation PPetTrayController
- (void)menuAction:(id)sender {
    Tray* tray = static_cast<Tray*>(self.owner);
    if (!tray) return;
    NSMenuItem* menuItem = [sender isKindOfClass:[NSMenuItem class]] ? (NSMenuItem*)sender : nil;
    if (!menuItem) return;
    // tag 即菜单项的扁平索引。
    tray->NotifyItemSelected(static_cast<int>([menuItem tag]));
}
@end

}  // namespace

struct Tray::Impl {
    NSStatusItem* statusItem = nil;
    PPetTrayController* controller = nil;
    std::vector<TrayMenuItem> items;
    std::vector<int> topLevelIndices;
    std::string iconPath;
    std::string tooltip;

    /// 递归构建 NSMenu。indices 给出每一项对应的扁平索引。
    NSMenu* BuildMenu(const std::vector<TrayMenuItem>& list, const std::vector<int>& indices) {
        NSMenu* menu = [[NSMenu alloc] initWithTitle:@"PPet"];
        for (std::size_t i = 0; i < list.size(); ++i) {
            const TrayMenuItem& item = list[i];
            const int flatIndex = i < indices.size() ? indices[i] : static_cast<int>(i);

            if (item.type == TrayMenuItem::Type::Separator) {
                [menu addItem:[NSMenuItem separatorItem]];
                continue;
            }

            NSMenuItem* menuItem = [[NSMenuItem alloc] initWithTitle:ToNSString(item.label)
                                                             action:@selector(menuAction:)
                                                      keyEquivalent:@""];
            [menuItem setTarget:controller];
            [menuItem setTag:flatIndex];
            [menuItem setEnabled:item.enabled ? YES : NO];
            if (item.type == TrayMenuItem::Type::Checkbox ||
                item.type == TrayMenuItem::Type::Toggle ||
                item.type == TrayMenuItem::Type::Radio) {
                [menuItem setState:item.checked ? NSControlStateValueOn : NSControlStateValueOff];
            }
            if (item.type == TrayMenuItem::Type::Submenu) {
                NSMenu* submenu = BuildMenu(item.subItems,
                                            tray_menu::ComputeSubmenuIndices(
                                                flatIndex, item.subItems.size()));
                [menuItem setSubmenu:submenu];
                // setSubmenu: 会持有子菜单，这里交出自己那一份引用。
                PPET_RELEASE(submenu);
            }
            [menu addItem:menuItem];
            // addItem: 会持有菜单项，这里交出自己那一份引用。
            PPET_RELEASE(menuItem);
        }
        return menu;
    }

    void RebuildMenu() {
        topLevelIndices = tray_menu::ComputeTopLevelIndices(items);
        NSMenu* menu = BuildMenu(items, topLevelIndices);
        // setMenu: 会替换并释放旧菜单，同时持有新菜单。
        [statusItem setMenu:menu];
        PPET_RELEASE(menu);
    }

    void ApplyIcon() {
        if (!statusItem) return;
        if (iconPath.empty()) {
            [statusItem.button setImage:nil];
            return;
        }
        NSImage* image = [[NSImage alloc] initWithContentsOfFile:ToNSString(iconPath)];
        if (!image) return;
        [image setSize:NSMakeSize(18.0, 18.0)];
        [statusItem.button setImage:image];
        PPET_RELEASE(image);
    }

    void ApplyTooltip() {
        if (!statusItem) return;
        [statusItem.button setToolTip:ToNSString(tooltip)];
    }

    Tray* owner = nullptr;
};
bool Tray::Create(std::string& error) {
    if (impl_) {
        error = "托盘已经创建";
        return false;
    }
    impl_ = new Impl();
    impl_->owner = this;

    // 确保 NSApplication 已存在，否则状态栏项目不会显示。
    [NSApplication sharedApplication];

    impl_->controller = [[PPetTrayController alloc] init];
    impl_->controller.owner = this;
    impl_->statusItem =
        [[NSStatusBar systemStatusBar] statusItemWithLength:NSVariableStatusItemLength];
    if (!impl_->statusItem) {
        error = "创建状态栏项目失败";
        delete impl_;
        impl_ = nullptr;
        return false;
    }

    impl_->RebuildMenu();
    available_ = true;
    return true;
}

void Tray::Destroy() {
    if (!impl_) return;
    if (impl_->statusItem) {
        [[NSStatusBar systemStatusBar] removeStatusItem:impl_->statusItem];
        impl_->statusItem = nil;
    }
    if (impl_->controller) {
        impl_->controller.owner = nullptr;
        PPET_RELEASE(impl_->controller);
        impl_->controller = nil;
    }
    delete impl_;
    impl_ = nullptr;
    available_ = false;
}

void Tray::SetTooltip(const std::string& text) {
    if (!impl_) return;
    impl_->tooltip = text;
    impl_->ApplyTooltip();
}

void Tray::SetIcon(const std::string& path) {
    if (!impl_) return;
    impl_->iconPath = path;
    impl_->ApplyIcon();
}

void Tray::UpdateMenu(const std::vector<TrayMenuItem>& items) {
    items_ = items;
    RebuildFlatIndex();
    if (!impl_) return;
    impl_->items = items_;
    impl_->RebuildMenu();
}

void Tray::PopupMenu() {
    // macOS 的状态栏菜单由系统弹出，此处无需处理。
}

void Tray::PumpEvents() {
    // macOS 的菜单事件在主线程派发，无需额外处理。
}
}  // namespace ppet
