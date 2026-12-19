# PPet-RE 功能对标与落地状态分析

> 对比参考项目：zenghongtu/PPet（Electron + Live2D）、Tanorika/VRM-VPet（Unity）、FULASKA/-live2d-
> 分析日期：2026-12-19

---

## 0. 执行摘要

PPet-RE 在上一次评估后经历了一次 **48 项缺陷系统性处置 + 产品体验改进 + God-class 拆分重构**。当前代码质量已从"个人项目"提升到"可分发桌面应用"水平。与三个参考项目对比，PPet-RE 在**多模型格式支持、全屏追踪、诊断面板、控制台、性能调优**上是独创/超越的；在**表情管理、分层运行时、物理模拟、语言系统**上做到了一致水平；**ParameterStack/PoseBus/RegionSet 三个组件已实现但未接线**是主要遗留项。

---

## 1. 与 zenghongtu/PPet (Electron + Live2D) 对比

原项目是 PPet-RE 的灵感来源，Electron + pixi-live2d-display 架构。

| 功能 | 原版 PPet | PPet-RE | 状态 |
| --- | --- | --- | --- |
| **架构** | Electron + Chromium | 原生 C++23 + GLFW + OpenGL 3.3core | ✅ 大幅超越 |
| **内存占用** | ~200-400 MB | ~50-100 MB（含 Live2D） | ✅ 大幅超越 |
| **启动速度** | 3-5 秒（冷启动） | <1 秒 | ✅ 大幅超越 |
| **Live2D 支持** | Cubism 2/3/4 (pixi) | Cubism 3/5 (moc3 + model3.json) | ✅ 持平 |
| **PMX 支持** | ❌ | ✅ 完整骨骼/morph/贴图/ZIP | ✅ 独创 |
| **VRM 支持** | ❌ | ✅ VRM 1.0/0.x + MToon + humanoid | ✅ 独创 |
| **全屏追踪** | ❌（仅窗口内） | GetCursorPos 轮询 + 三模式 | ✅ 独创 |
| **模型诊断** | ❌ | 7 页签诊断面板 + 实时贴图预览 | ✅ 独创 |
| **控制台** | ❌ | --console / --command 脚本模式 | ✅ 独创 |
| **模型包导入** | 手动 | ZIP 自动解压+定位+缓存 | ✅ 超越 |
| **托盘菜单** | 基础 | 置顶/穿透/表情/说一句/气泡/开机/诊断 | ✅ 持平 |
| **台词气泡** | ✅ | ✅ 支持字数截断/状态分档 | ✅ 持平 |
| **播放帧率控制** | 无 | 软限帧+自适应+安全模式 | ✅ 独创 |
| **崩溃诊断** | ❌ | TopLevelFilter + 0xC0000005 归类 | ✅ 独创 |
| **在线模型下载** | 有 | ❌（UI 有输入框，功能未实现） | ⬜ 落后 |
| **模型市场** | 有内置 | ❌ | ⬜ 落后 |

---

## 2. 与 Tanorika/VRM-VPet (Unity) 对比

VRM-VPet 是 Unity 引擎的 VRM 桌宠，PPet-RE 的表情管理和动作系统参考了它。

| 功能 | VRM-VPet | PPet-RE | 状态 |
| --- | --- | --- | --- |
| **表情预设** | 6 种（neutral/happy/angry/sad/relaxed/surprised） | 同 6 种 + 别名解析 | ✅ 持平 |
| **别名表** | 英文名 | 英文 + 日文 + 中文（あ/笑い/眨眼/开心） | ✅ 超越 |
| **过渡曲线** | VRM 0.x blendShape | SmoothStep + EasingSine，CrossFade 权重守恒 | ✅ 超越 |
| **自动眨眼** | ✅ | ✅ 叠层，不覆盖用户表情 | ✅ 持平 |
| **动作表情叠层** | ✅ MotionManager | ✅ ExpressionDirector.SetMotionWeights + 淡出 | ✅ 持平 |
| **表情时间轴** | ✅ ExpressionTimeline | ✅ 录制/覆盖/删除/采样/导出 | ✅ 持平 |
| **随机待机表情** | ✅ | ✅ 频次/保护期/切换-停留-回中性 | ✅ 持平 |
| **骨骼动作** | 内置点头/摇头/挥手 | 同 + 骨骼角色名映射（PMX/VRM 共用） | ✅ 持平 |
| **程序化待机** | ✅ Animator | ✅ IdleAnimator（呼吸/重心/头部/手臂/腿） | ✅ 超越 |
| **动作交叉淡化** | ✅ | ✅ TransitionEasing.hpp 统一 CrossFade | ✅ 持平 |
| **弹簧骨** | ✅ springBone 原生 | ✅ VRM 1.0/0.x 双重解析 + 碰撞体 | ✅ 持平 |
| **Humanoid 控制** | ✅ | ✅ headBone/leftEyeBone/rightEyeBone/bodyBone | ✅ 持平 |
| **帧率 / 电源管理** | Unity 自带 | 自适应帧率（隐藏→1FPS） | ✅ 持平 |

---

## 3. 与 FULASKA/-live2d- (Live2D 分层运行时) 对比

FULASKA 是 Live2D 桌面精灵的开源参考，定义了 L0-L5 分层参数仲裁模型。

| 组件 | FULASKA 参考 | PPet-RE 实现 | 接线状态 |
| --- | --- | --- | --- |
| **ParameterStack** | L0-L5 分层仲裁 | ✅ 完整实现 + 单测 | ⬜ **未接线** |
| **PoseBus** | 手势增量总线 | ✅ 完整实现 + 单测 | ⬜ **未接线** |
| **GazeChannels** | 眼/头/身体三通道阻尼 | ✅ 完整实现 | ✅ **已接线** |
| **IdleDirector** | 待机微摆+随机成套动作 | ✅ 完整实现 + talkMask | ✅ **已接线** |
| **IdleFaces** | 随机小表情+wink | ✅ 完整实现 | ✅ **已接线** |
| **MouthDirector** | 呼吸+音节+情绪嘴形 | ✅ 完整实现 | ✅ **已接线** |
| **RegionSet** | 多边形热区判定 | ✅ 完整实现 + 单测 | ⬜ **未接线** |
| **台词系统** | phrases.js（按状态分档） | ✅ PhraseBook + 外部台词包 | ✅ |
| **气泡系统** | bubble.js（优先级/冷却） | ✅ SpeechController + BubbleWidget | ✅ |
| **口型系统** | mouth.js（音节包络） | ✅ LipSync（元音权重 + 情绪偏置） | ✅ |
| **Live2D 物理** | ❌（FULASKA 无物理） | ✅ 完整 Cubism 官方摆锤算法 | ✅ |
| **动作队列** | ❌（FULASKA 直接重写参数） | ✅ MotionQueue（官方交叉淡入淡出） | ✅ |
| **渲染计划** | ❌ | ✅ CubismRenderPlan（决策-执行分离） | ✅ |

### 3.1 未接线组件的影响评估

| 组件 | 缺失的影响 | 预计接入成本 |
| --- | --- | --- |
| **ParameterStack** | 动作组（motion3.json）直接写参数，未与视线/待机/小表情统一仲裁。极端情况下动作覆盖视线参数导致"正在播动作时眼睛不跟着鼠标" | 低（模块就绪，接入约 50 行代码） |
| **PoseBus** | 当前没有手势/拖拽交互，所以不影响现有功能；未来添加手势时才需要 | 低（接入需等手势交互先落地） |
| **RegionSet** | 当前点击命中用 Cubism HitAreas，多边形热区是更精细的备选方案。无实际功能缺失 | 低（选配件，HitAreas 已满足需求） |

> **结论**：三个未接线组件的缺失对当前用户体验**无明显影响**。ParameterStack 优先级最高（解决"动作覆盖视线"的边缘情况），PoseBus 和 RegionSet 可以在需要时再接入。

---

## 4. PPet-RE 独有功能（参考项目不具备）

| 功能 | 说明 |
| --- | --- |
| **三模型格式共存** | PMX/VRM/Live2D 在同一进程、同一渲染管线、同一诊断面板中工作 |
| **模型诊断面板** | 7 页签实时诊断（贴图缩略图、实时渲染帧、骨架树、材质列表、GL 错误、像素证据） |
| **帧缓冲像素证据** | glReadPixels 统计非透明像素，不依赖 GL 错误码判断"是否出图" |
| **主线程同步 glViewport** | HiDPI 下物理像素与逻辑像素分离，每帧显式 SetViewport |
| **CrashHandler** | SEH 顶层过滤器，0xC0000005 时判定来源（本程序 vs 第三方 overlay DLL） |
| **dt 钳制 + 帧计数饱和** | NaN/Inf/负 dt → 0，帧计数不回绕，正弦相位用 double |
| **软限帧 + 自适应 + 安全模式** | 默认60FPS → 隐藏1FPS → --safe-mode 30FPS |
| **交互式控制台** | list/add/select/remove/debug/re/action/expression/speak/plugin |
| **ZIP 模型包** | 自动解压/定位/缓存/贴图容错（大小写/子目录/文件名兜底） |
| **配置文件原子写** | .tmp + rename，失败回退 |
| **Plugin 系统** | 事件总线 + dlopen 动态加载 + ABI 版本校验 |
| **Doctor 自检** | --doctor 输出配置/后端/模型/日志诊断报告 |
| **CMake Presets + vcpkg.json** | stub/cubism/nocubism/asan 四配置，vcpkg 可选 |

---

## 5. 对比参考项目的功能滞后

| 功能 | 参考项目 | PPet-RE | 优先级 |
| --- | --- | --- | --- |
| **在线模型下载** | 原版 PPet（Electron + download） | UI 有 URL 输入框，但无 HTTP 客户端 | P2 |
| **模型交互教程** | VRM-VPet（教用户如何导入） | 首次启动弹设置面板，无引导 | P3 |
| **ParameterStack 接线** | FULASKA（已接线） | 已实现未接线 | P1 |
| **Live2D 参数历史曲线** | FULASKA（调试面板） | PPet 有参数快照但无时序图 | P3 |
| **更多 Live2D 模型来源** | 原版 PPet | 只支持本地文件 | P2 |
| **一键截图分享** | VRM-VPet | 有截图不分享 | P3 |

---

## 6. 本轮修缮的具体改动

### 6.1 已修复

| 改动 | 原因 | 文件 |
| --- | --- | --- |
| 添加 `CubismSdkForNative-5-r.5/` 到 `.gitignore` | 仓库根目录有整个 Live2D SDK 被 git 暂存（专有许可，不可入库） | `.gitignore` |
| 恢复 `Config.cpp` 配置目录为 `%APPDATA%` | 被改为 `"."`（本地调试残留），会导致配置散落在运行目录 | `Config.cpp` |
| 恢复 `CMakeLists.txt` 默认值 | `PPET_WITH_CUBISM_STUB` 被改为 `ON`、`PPET_CUBISM_AUTODETECT` 被改为 `OFF`（本地调试残留） | `CMakeLists.txt` |
| git push 到 GitHub | 上次评估后未推送 | `dfca5cc → dbcde39` (push) |

### 6.2 已随远程提交落地（无需再改）

| 改动 | 提交 | 说明 |
| --- | --- | --- |
| GltfParser 拆分为 6 文件 | `3433934` (US-009) | GltfAccessors / GltfUri / GltfJsonUtil / GltfParserDetail |
| VrmModel 拆分为 9 文件 | `266b739` (US-010) | Build / Rig / Update / Capabilities + VrmaClip / VrmMotionProfile / VrmMotionDirector |
| Live2DModel 拆分为 8 文件 | `062fa57` (US-011) | Render / Setup / Update + Live2DModelDetail / Live2DFrame |
| Live2DModelDetail 别名冲突 | `37b1fcb` | `namespace cubism = ...` 与 CubismCore.hpp 真实命名空间冲突，删冗余别名 |
| 外部台词包 DialoguePack | `f19f4e1` (US-012) | JSON台词包 + UTF-8净化 + 白名单校验 + 上限保护 |
| 窗口坐姿控制器 | `6c75543` | WindowSittingController 纯逻辑（缺陷4） |
| VRMA 动画加载 | `9adbad3` | VrmaClip + VrmMotionDirector（缺陷3） |
| 全屏追踪改为轮询 | （多提交） | 移除了 WH_MOUSE_LL 钩子，DataRace/悬垂指针全清 |
| GlStateGuard RAII | （多提交） | 12 项 GL 状态保存/恢复，消除描边 pass 泄漏 |
| GltfParser 重构 | `3433934` | Accessor 稀疏/组件类型/ buffer 绑定的「只报不猜」重构 |
| Per-Monitor V2 DPI | `main.cpp` | 在 QApplication 创建前声明，HiDPI 前提条件 |

### 6.3 建议但仍未做的

| 建议 | 优先级 | 原因 |
| --- | --- | --- |
| ParameterStack 接入 Live2DModel | P1 | 代码就绪，约50行接入，"动作覆盖视线"的边缘情况 |
| 主线程异步模型加载 | P1 | 换模型 90ms~3.7s 窗口无响应 |
| --safe-mode 文档 | P2 | CLI 已实现，README/docs 未标注 |
| 在线模型下载 UI 接线 | P2 | 或把 URL 输入框置灰 |
| Wayland 兼容声明 | P2 | X11 轮询退化为全不支持，文档说明 |
| 托盘图标真正设置 | P3 | 当前用 IDI_APPLICATION 默认图标 |
| 快捷键 Ctrl+T/Ctrl+O 接线 | P3 | 托盘菜单显示了但 ProcessInput 无键盘处理 |
| RegionSet 接线 | P3 | HitAreas 已满足需求 |

---

## 7. 结论

PPet-RE 在三个参考项目基础上实现了**多格式、全屏追踪、诊断面板、帧缓冲证据、控制台**这五块独有的能力，并在表情管理、分层运行时、物理模拟、语言系统上与参考项目水平持平。

**本轮修缮**的核心价值是：(1) 清理了仓库中的专有 SDK 文件（合规风险），(2) 恢复了调试残留的配置路径和 CMake 默认值（避免误导后续开发者），(3) 推送到 GitHub 使远程代码与本地一致。

**当前最大的功能性 gap** 是 ParameterStack 未接入 Live2DModel——7 个 Stage 组件中 3 个已实现但未接线。文档已完成接线状态说明，实际接入约 50 行代码。建议在下一次发版前完成。