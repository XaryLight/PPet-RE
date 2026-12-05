# VRM 动作交互：凝视自然化与参考项目借鉴

← [返回 README](../README.md) · [文档索引](README.md)

---

## 背景：三个桌宠参考项目

本轮以三个开源桌宠为参照，学习它们的 **VRM 模型渲染 / 动作交互** 设计：

| 项目 | 技术栈 | 最值得借鉴的点 |
| --- | --- | --- |
| [xiaomate-desktop](https://github.com/oddmeta/xiaomate-desktop) | Electron + PIXI.js(Live2D) + Three.js(VRM) | 站立桌宠的点击分区命中（`hit` -> `TapBody`）、9 组 Idle 轮播、走动动画名探测（`Walk`/`walk`/`WALK`…）、透明区域点击穿透。VRM 在发行包里，主分支为 Live2D。 |
| [dsh-plugin-vrmpet3d](https://github.com/drliuhuan/dsh-plugin-vrmpet3d) | Three.js + `@pixiv/three-vrm` | **工程化最成熟的凝视系统**：均匀 ramp 起停、鼠标静止休眠、最后方向记忆、头部预算让位、全程 NaN 防御；`authored` clip 播放时程序化姿态让位；弹簧骨固定步长。 |
| [STVrmPet](https://github.com/kencuo/STVrmPet) | Three.js（SillyTavern 扩展） | 程序化走路步态（手臂摆动 + 膝盖弯曲 + **膝轴自动推断**）、头/颈/胸/躯干**分层视线权重**（0.52/0.38/0.12/0.10）、摸头反应 + 爱心粒子、动作互斥与冷却。 |

PPet 已有的能力（分区触摸反馈 `TouchResponse`、内置骨骼动作 nod/shake/wave、动作交叉淡化 `BoneMotionPlayer`、自动眨眼、弹簧骨、程序化待机）覆盖了大部分交互面。**本轮落地的是 PPet 尚缺的「凝视自然化」**——它直接决定「鼠标看过来」这一最高频交互的观感。

---

## 凝视自然化（`src/tools/model/GazeFollow.hpp`）

一个纯逻辑模块（零 GL / Qt / 文件 IO，`GazeFollow` 可在无图形环境下单测），把「光标目标角度」变成「可直接写进骨骼的有效角度」。综合 dsh 与 STVrmPet 的成熟做法：

### 1. 目标指数平滑（STVrmPet）

```
aim += (target - aim) * (1 - exp(-k·dt))     // k 默认 9，与旧实现一致
```

避免快速甩鼠标时头部瞬移。慢速移动照样跟（平滑只作用于角度，不冻结目标）。

### 2. 均匀 ramp 起停（dsh）

```
gazeBlend += clamp(target - gazeBlend, -dt/T, +dt/T)   // T = blendSeconds
```

凝视不是开关：光标出现 / 离开时，跟随强度在 T 秒内**匀速**升降（默认 1 秒），不再瞬间盯上或瞬间回正。这是「自然过渡」的核心。

### 3. 鼠标静止休眠（dsh）

帧间目标变化小于 `epsilon`（默认 0.002 ≈ 0.11°）时不刷新计时；连续 `idleSeconds`（默认 6 秒）无实质移动就停止凝视，下次移动立即恢复。避免盯着一个不动的光标发呆。

### 4. 最后方向记忆（dsh）

休眠 / 清目标后，凝视沿「最后一次有效方向」淡出，而不是无方向地跳回 0。

### 5. 头部预算让位（dsh `HEAD_LAYER_LIMIT`）

内置动作（点头 / 摇头 / 挥手）也在转头时，把动作已占用的头部转角喂进来：

```
yaw = clamp(yaw, ±max(0, headBudget - motionHeadTurn))
```

凝视只用剩余预算，避免两套系统抢同一根骨骼导致抽搐 / 过冲。VRM 后端在 `ApplyBoneMotion` 里统计 head 通道的合角度并注入。

### 6. 有限值防御（dsh）

NaN / Inf 一旦写进骨骼四元数，模型会在两帧后整个消失。每个输入与输出都做 `std::isfinite` 检查，坏值一律回退到安全值；`dt > 0.1` 钳到 0.1（后台标签页恢复保护）。

---

## 后端接线

- `VrmModel::Load()`：`gazeFollow_.Reset()` 并设 `weight = 1.0`（Q5「最大偏转角」滑块与最终头部转角一一对应；lookAt 上限已在 `ResolveGazeLimits` 钳过）。
- `VrmModel::UpdateGaze()`：喂入 `SetAim` / `ClearAim` 与动作头部转角，用 `Tick(dt)` 的输出驱动头部与眼球骨骼，取代旧的手写指数平滑。
- 暴露 `SetGazeBlendSeconds` / `SetGazeIdleSeconds` / `GazeBlend()` 供设置面板与测试调节。

PMX 后端（`PmxModel`）仍用原指数平滑，未改动——本轮聚焦 VRM 交互。

---

## 测试

- `tools/gaze_follow_test.cpp`：25 项断言，覆盖平滑、ramp、休眠、epsilon、头部预算、NaN 防御、复位。
- `tools/vrm_test.cpp::TestGazeNaturalization`：5 项集成断言，验证接线（渐入、休眠回落、恢复、重新加载复位）。VRM 测试总数 232 -> 237。

```bash
./build-stub/ppet_gaze_follow_test   # 25/25
./build-stub/ppet_vrm_test           # 237/237
```

---

## 待机动画增强（Idle Animator）

网上范例（dev.to《9 Animation States of a Pixel Pet》、super-mind、Godot 随机 Idle 案例）
的共识：**idle 是桌宠 90% 时间所在的状态，动画预算应优先投在 idle 上**——呼吸、
轻微转头、随机眨眼/甩尾，动作小到你几乎注意不到循环，这才是「活物感」的来源。
PPet 已有程序化待机（呼吸/重心/头/臂/四肢 + 4 种小动作）、自动眨眼（2–6s）、
表情随机待机；本轮按范例补齐两处缺口：

- **两种新小动作**（`IdleAnimator::Gesture`）：
  - `Dozing` 打盹：头缓缓低垂 + 眯眼 + 重心下沉，对应范例里的「困倦」状态；
  - `Shake` 抖擞：高频小幅抖头 + 身体轻颤，打破长待机的机械循环感。
  两者纳入随机池（4→6 种），沿用钟形包络淡入淡出。
- **`eyeSquint` 死字段激活**：`IdlePose::eyeSquint` 此前定义了却恒为 0、后端也不用。
  现在打盹时驱动它，并在 `VrmModel::Update` 里以 max 方式叠加到 blink 表情
  （与自动眨眼取较大值，不覆盖），眯眼真正可见。
- 新增 `VrmModel::TriggerIdleGesture()` / `SetAutoBlink()` 能力接口（调试/互动/测试用）。

测试：`idle_animator_test` 新增打盹/抖擞用例；`vrm_test` 新增联动断言（VRM 237→241）。

## 描边观感微调

用户反馈 VRM 0.x 描边在 0.1 规范换算后（占模型高 0.48%）仍偏粗。
`OutlineWidth.hpp::kVrm0OutlineScale` 从 0.1 调到 0.05（占 0.24%），更精致；
抽成常量便于日后调整（0.1 = 规范值）。VRM 1.0 路径不受影响。

## 行为状态机与交互累积器（P0 行为丰富度）

参考 Desktop Homunculus 的 Behavior Service、dsh-plugin-vrmpet3d 的状态联动、
claw-sama 的 Mood 系统，本轮补上 PPet 在「行为组织方式」上的两块短板。

### 行为状态机（`src/tools/model/BehaviorStateMachine.hpp`）

把散落的「触摸 / 拖拽 / 表情 / 说话 / 挂起 / 窗口空间」触发统一收敛成跨帧状态，
作为所有行为的唯一仲裁点：

| 状态 | 含义 | 待机幅度倍率 |
| --- | --- | --- |
| `Idle` | 程序化待机（+ 可选 VRMA 循环） | 1.00 |
| `Sitting` | 窗口坐姿（光标靠近前台窗口上边缘触发） | 0.85 |
| `Talking` | 气泡说话（口型驱动中） | 0.80 |
| `Reacting` | 触摸 / 情绪反应 | 0.45 |
| `Interacting` | 用户拖拽 | 0.70 |
| `Suspended` | 挂起（全屏游戏 / 后台 / 插件请求） | 0.25 |

- 所有触发源统一收敛到 `BehaviorEvent` 枚举（TouchStart/TouchEnd/InteractionBegin/
  InteractionEnd/ExpressionChanged/PluginStateChanged/WindowDetached/SpeechStarted/
  SpeechEnded/Sit/Stand/Suspend/Resume），经 `ProcessEvent()` 走「当前状态 × 事件 →
  下一状态」的转换表，不再是散落回调；
- `Suspended` 为最高优先级，可从任何状态进入，期间拒绝触摸且不被余韵超时打断；
- 触摸进入 `Reacting` 并刷新 1.6 秒余韵，连续触摸刷新计时（「被摸头后的余韵」）；
  表情切换作为 0.8 秒短余韵的即时反馈，说话进入 `Talking`（不打断更优先的交互 / 反应）；
- `externalStateOverride` 字段允许插件请求带优先级的临时状态，每帧与内置状态按
  `BehaviorStatePriority()` 仲裁（缺陷 5 的接入点）；
- 幅度倍率在 `VrmModel::UpdateIdle` 里整体缩放程序化姿态，避免与骨骼动作叠加抽搐；
- `App` 在鼠标按下 / 松开、说话起止时分别调用 `SetInteracting()` / `SetSpeaking()`。

### 交互累积器（`src/tools/model/TouchAccumulator.hpp`）

在「区域 → 动作」的单层映射之上加一层滑动窗口统计（默认 3 秒、防抖 0.15 秒）：

- `TouchRegion` 枚举（Head/Body/Left/Right/Leg/Other）与字符串口径互转，`Observe`
  同时支持枚举与字符串重载；
- `TouchRecord` 带按压强度字段，提供 `CountInRegion` / `LastRegion` /
  `CumulativeIntensity` / `RecentRegions` / `IsAlternating` 查询接口；
- `intensity`：随窗口内触摸次数从 1.0 增长到 2.0 封顶；
- `variant`：0=常规、1=加强（≥3 次）、2=疲劳厌烦（同区域连续 ≥4 次）。

### 反应变体选择器（`src/tools/model/TouchReactionSelector.hpp`）

把累积器输出映射成四类反应变体，取代 `VrmModel` 里硬编码的分支：

| 变体 | 触发条件 | 动作 / 表情 |
| --- | --- | --- |
| `Normal` | 单次触摸 | 保持区域默认映射 |
| `Intensified` | 窗口内多次触摸 | 放大开心强度 |
| `Fatigued` | 同区域连续 ≥4 次 | 摇头 + 生气 |
| `Confused` | 交替触摸不同区域 | 摇头 + 惊讶 |

优先级：疲劳 > 困惑 > 加强 > 常规。无需新增任何动画资产。

测试：新增 `touch_reaction_selector_test`（5 组），`touch_accumulator_test` 扩至 11 组，
`vrm_test` 接入断言 283→286。三配置全绿：stub 72/72、nocubism 71/71、asan 70/70。

### 动作源调度（`src/tools/model/vrm/VrmMotionDirector.hpp`）

对标 Live2D 的 `MotionDirector`，把「程序化待机 vs glTF 内嵌动画」的硬编码二选一
（`if (hasAnimation_) return;`）升级为可仲裁的动作源回退链：

- `VrmMotionCategory`：Idle / Touch / Emote；`RegisterSource` 注册动作源
  （类别 + 优先级 + 循环标记）；
- 回退链：触摸/交互走 Touch 源（缺失回退内置骨骼动作 nod/shake/wave），
  其余状态走 Idle 源（缺失回退程序化待机）；同类取优先级最高；
- VrmModel 加载后把内嵌 glTF 动画注册为 Idle 源（id="gltf"），外部 VRMA 源通过
  `RegisterMotionSource` 注册、优先级更高时接管对应状态；
- 修复 glTF 动画模型触摸无骨骼反馈：内置骨骼动作始终 Tick，随机待机调度在外部
  动画源存在时关闭（`BoneMotionPlayer::SetRandomEnabled`），避免小动作叠加到动画上。

测试：新增 `vrm_motion_director_test`（6 组），`vrm_test` 接入断言 286→289。
三配置全绿：stub 73/73、nocubism 72/72、asan 71/71。

### VRMA 文件加载与播放（缺陷 3 收尾）

补齐「外部动作源只参与决策、从未真正播放」的缺口，让 VRMA 成为可落地的动作源：

- `VrmaClip.hpp`（纯逻辑）：从 `GltfDocument` 提取第一条动画为「按骨骼名索引」的
  `VrmaClipData`（轨道保留节点名）；`NormalizeBoneName` + `ResolveVrmaBone` 做
  humanoid 名匹配，兼容 `J_Bip_C_Hips` 等 MMD/VRM0 别名（大小写/空格不敏感）；
  `LoadVrma(path)` 复用 `GltfParser` 读盘，支持 `.gltf` / `.glb`。
- `VrmModel::LoadVrma(path, category, priority, loop)`：VRMA 是**独立 glTF 文档**，
  节点索引与宿主模型不同，必须按 humanoid 骨骼名桥接——从宿主 `humanBones` 建
  「名 → 骨骼下标」表，把轨道映射成与内嵌动画同构的 `AnimChannel`（TRS；weights
  因需 morph 重绑定暂不支持）；以指定类别/优先级注册动作源，重复加载走
  `UpdateSource` 原地替换，避免累积多个源。
- `UpdateAnimation` 按调度决策选源：选中 VRMA 源时播 VRMA 通道，否则播内嵌 glTF；
  无 VRMA 时行为与改动前完全一致。换模型时 VRMA 通道一并清空，避免串场。

用法：`model.Load("xxx.vrm"); model.LoadVrma("idle.vrma", Idle, 5, true, error);`
优先级高于内嵌 glTF（1）即接管待机；触摸 VRMA 用 `Touch` 类别同理。

测试：新增 `vrma_loader_test`（别名/名映射/轨道提取），`vrm_test` 接入断言增至 299
（映射 + 注册 + 调度选中 + 骨骼驱动 + 重复加载不累积）。
三配置全绿：stub 76/76、nocubism 75/75、asan 74/74。

### 插件行为契约（缺陷 5）

让插件从「被动通知」升级为「可参与行为决策」，同时保持向后兼容：

- `IPlugin` 末尾追加四个可选虚方法（默认空实现，不强制每个插件都关心）：
  `WantOverrideState()`（请求临时状态覆盖）/ `StatePriority()`（覆盖强度）/
  `ProvideMotions()`（动作池）/ `InterceptEvent()`（语义事件拦截）；
- `PluginManager` 新增行为仲裁接口，只统计已启用插件：
  `CollectBehaviorOverride()`（多插件冲突取 `StatePriority` 最高者）/
  `CollectMotions()`（按类别分组、同类优先级降序稳定排序）/
  `AnyPluginIntercepts()`（拦截查询）；
- 仲裁分两层：插件间冲突由 `PluginManager` 收敛为单一覆盖，插件覆盖与内置状态的
  最终仲裁仍由状态机 `EffectiveState()` 按 `BehaviorStatePriority()` 完成——
  插件想压过内置 `Interacting`(4) 需给更高 `StatePriority`，想覆盖 `Suspended`(100)
  则需 ≥100；
- `App` 每帧把 `CollectBehaviorOverride()` 结果经 `IModel::SetBehaviorOverride()` 下发
  （Live2D 未接入状态机，走默认空实现），触摸前先 `AnyPluginIntercepts()` 询问是否被
  插件接管；
- ABI 稳定：四个新虚方法放在接口末尾，`kPluginAbiVersion` 1→2，旧动态插件在加载时
  被明确拒绝而非越界调用；不实现行为扩展的插件（如计数器 / 日志）无需任何改动。

测试：新增 `plugin_behavior_test`（状态覆盖仲裁 / 动作池排序 / 事件拦截 / ABI 版本）。
三配置全绿：stub 74/74、nocubism 73/73、asan 72/72。

### 窗口坐姿（缺陷 4）

把「空间感知」的决策与平台几何获取分离，坐姿行为可脱离后端单测：

- `WindowGeometry`（`src/tools/platform/WindowGeometry.hpp/.cpp`）：`ForegroundWindow()`
  与 `WindowUnderCursor()` 返回虚拟桌面坐标系下的窗口边框；Windows 用
  `GetForegroundWindow + DwmGetWindowAttribute`，macOS 用 `CGWindowListCopyWindowInfo`，
  Linux 用 X11 `_NET_ACTIVE_WINDOW + XTranslateCoordinates`；Wayland / 无显示返回
  `valid=false`，坐姿自动禁用（与仓库现有的 Wayland 降级策略一致）；
- `WindowSittingController`（`src/tools/model/WindowSittingController.hpp`，纯逻辑）：
  光标靠近窗口上边缘（默认 48px）并停留 0.45s → 坐下；光标离开 0.7s → 站起；
  **窗口丢失（关闭 / 最小化）立即站起**；坐姿锚点（窗口上边缘中点）跟随窗口移动；
- 状态机集成：`App` 每帧查前台窗口 + 光标，喂给控制器，`JustSat` / `JustStood`
  上升下降沿驱动 `IModel::SetSitting()`（`Sit` / `Stand` 事件）；
- 坐姿姿态：`VrmModel::UpdateIdle` 在 `Sitting` 状态下叠加恒定坐姿偏移（上身略前倾
  约 4.6°、头略低、双腿屈曲约 14°），且放在待机幅度缩放**之后**，不被压低。

已知限制：桌宠窗口自身的排除依赖平台窗口句柄桥接，本轮未做——当用户直接点击桌宠
窗口（非穿透模式）且光标恰好停在其上边缘时，可能误判为坐姿目标；实际触发概率低。

测试：新增 `window_sitting_controller_test`（防抖坐下 / 离开站起 / 窗口丢失立即站起 /
锚点跟随 / 边沿标志复位）。三配置全绿：stub 75/75、nocubism 74/74、asan 73/73。

## 暂未纳入参考项目的其它能力

- **走路步态 / 膝轴推断（STVrmPet）**：PPet 桌宠是站姿、窗口由用户拖动，没有「桌面走动」语义，程序化走路暂不适用。
- **分层视线权重（STVrmPet）**：PPet 只驱动 head + 眼球（无 neck / chest 独立骨骼绑定时优雅降级），分层收益有限，留待后续。
- **FBX 动画 / VRMA 表情与 weights 通道**：VRMA 的 glTF 动画解析与骨骼名桥接已实现
  （见上节 `VrmaClip.hpp` + `LoadVrma`）；剩余工作是 morph/weights 通道到宿主表情的
  重绑定，以及 FBX 格式解析——两者都涉及额外素材/格式，暂未纳入。版权 VRMA 素材仍需用户自备。
- **夜间时段感知的困倦（super-mind / Godot）**：需要本地时区时间源，未来可结合 `Dozing` 小动作在夜间提权触发。
