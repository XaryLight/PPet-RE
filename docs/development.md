# 开发文档

← [返回 README](../README.md) · [文档索引](README.md)

---

## 项目结构

```
PPet-RE/
├── CMakeLists.txt            # 构建配置（C++23 / Qt6 / Cubism / 测试）
├── README.md                 # 项目主页（概览 + 快速开始 + 文档索引）
├── docs/                     # 分类文档（本目录）
├── src/                      # 产品源码：只有 ui / tools 两个文件夹
│   ├── ui/                   # ★ 全部 Qt GUI 实现
│   │   ├── SettingsPanel.*   #   设置窗口
│   │   ├── DebugPanel.*      #   模型诊断面板（6 页签）
│   │   └── ErrorDialog.*     #   模型加载失败/警告弹窗
│   └── tools/                # ★ 全部非 GUI 实现
│       ├── main.cpp          #   程序入口：QApplication → Logger::Init → App
│       ├── core/             #   Config / I18n / Log / FileIO / ZipArchive / ModelPackage / Math / TrackingPolicy
│       ├── model/            #   IModel + ModelDebugInfo + ModelError、SkinnedMesh、pmx/ vrm/、MotionRecognizer
│       ├── platform/         #   窗口、托盘、光标追踪、开机启动、文件对话框
│       ├── render/           #   Renderer / Camera / RenderUtils / FrameCapture
│       ├── plugin/           #   插件系统：IPlugin / PluginManager / 事件总线 / 内置示例插件
│       └── app/              #   App 主循环、托盘菜单、运行时状态采集
├── api/                      # ★ 外部 SDK / 第三方库引用层
│   ├── live2d/               #   Cubism SDK 集成（model3.json / moc3 / 动作 / Live2DModel）
│   │   └── csdk/             #   自备 Cubism Core（已 gitignore）
│   └── vendor/               #   Json.hpp / ImageIo.hpp / Compression.hpp 统一引用头
├── Compiler/
│   ├── i18n/                 # zh-CN.json / en-US.json（文案唯一来源）
│   └── i18n_gen/             # 文案翻译器源码与单元测试
├── third_party/              # nlohmann/json、stb、zlib（源码随仓库）
└── tools/                    # 测试程序、素材生成、render_verify.cpp、windows_verify.ps1
```

头文件统一用**根索引**（`#include <src/tools/core/Log.hpp>`），
CMake 把项目根目录加进 include 路径。完整约定见 [架构文档](architecture.md)。

## 架构分层

```
        ┌─────────────────────────────────────────────┐
        │  main.cpp（QApplication + Logger 初始化）      │
        └───────────────────┬─────────────────────────┘
                            │
        ┌───────────────────▼─────────────────────────┐
        │  App：主循环 / 配置 / 托盘 / 模型生命周期       │
        │   每帧：PollEvents → Update → Render →         │
        │        采集 RuntimeStats → DebugPanel.Update  │
        └───┬──────────┬──────────┬──────────┬────────┘
            │          │          │          │
       ┌────▼───┐ ┌────▼───┐ ┌────▼───┐ ┌───▼──────┐
       │  ui    │ │ model  │ │platform│ │  core    │
       │ Qt 6   │ │ PMX/VRM│ │ 窗口/  │ │ 日志/配置│
       │ 面板   │ │/Live2D │ │ 托盘   │ │ /ZIP     │
       └────────┘ └───┬────┘ └────────┘ └──────────┘
                      │
                 ┌────▼─────┐
                 │  render  │  统一蒙皮网格 + toon 着色
                 └──────────┘
```

**关键约定**

- 主窗口是 GLFW + OpenGL；Qt 只承载两个独立 `QDialog`，与 GLFW 共用**同一条主线程**，
  由 `App` 每帧调用 `PumpEvents()` 驱动 `QApplication::processEvents()`。
  两个面板都不是 `QObject`、不用 `Q_OBJECT`/moc，信号一律用 lambda 连接。
- 模型后端实现 `IModel`。`DebugInfo()` 与 `MissingResources()` 有**头文件内联默认实现**，
  新增后端不实现也不会导致链接错误（很多测试目标不编译 `Model.cpp`）。
- `Logger` 不依赖任何图形库，可被所有层使用；`Log.cpp` 用 `std::mutex` 保证整行原子写出，
  因此 CMake 全局链接了 `Threads::Threads`。
- ZIP 解压用 vendored zlib，不依赖系统 zlib。

---

## C++23 使用点

| 特性 | 位置 | 备注 |
| --- | --- | --- |
| `std::source_location` | `core/Log.*` | 日志宏自动带文件:行号:函数 |
| `std::string::contains` | `core/ModelPackage.cpp`、`model/Model.cpp` | 带 `#if __cpp_lib_string_contains` 回退 |
| `std::to_underlying` | `core/Log.cpp` | 带 `__cpp_lib_to_underlying` 回退 |
| `std::string_view::starts_with` | `src/tools/main.cpp` | 解析 `--log-level=` |
| `std::size` / 结构化绑定 / CTAD | 各处 | — |

CMake 要求 3.20+，配置阶段用
`if(NOT "cxx_std_23" IN_LIST CMAKE_CXX_COMPILE_FEATURES)` 检查编译器能力，
不支持时给出中文 FATAL_ERROR。详见 [构建指南](build.md#环境要求)。

---

## 测试

```bash
cd build
ctest --output-on-failure
```

| 测试名 | 覆盖 |
| --- | --- |
| `platform_smoke` | 窗口 / 托盘 / 光标追踪的平台层冒烟（xvfb 虚拟显示） |
| `pmx_unit` | PMX 字段解析、UTF-8/UTF-16 文本、权重、骨骼层级、健壮性 |
| `vrm_unit` | glTF/VRM 解析与网格转换 |
| `log_unit` | 结构化日志：时间精度、字段完整性、级别阈值、UTF-8、多线程原子写出 |
| `i18n_gen_unit` | 文案翻译器：CSV/JSON 解析、成员解析、一致性校验、字面量转义、`.inl` 生成 |
| `i18n_gen_project` | 用仓库真实文案跑 `--check`，防止改了 JSON 忘重建 |
| `render_smoke` | 真实 GL 上下文下编译着色器、绘制网格、读回非零像素 |
| `render_integration` | 真实模型文件 → 后端 → 渲染层 → 截图 |
| `settings_panel_smoke` | Qt 设置面板创建 / 显示切换 / 事件泵（offscreen） |
| `debug_panel_smoke` | 模型诊断面板生命周期、伪造快照刷新、节流、语言切换、复制摘要、**表情与说话页内容** |
| `bubble_widget_smoke` | 台词气泡窗口：初始化幂等、文本读写、显隐开关、定位、可重复 Shutdown（offscreen） |
| `expression_director_unit` | 表情调度：预设 / 别名解析 / smoothstep 过渡 / 自动眨眼叠层 / 动作叠层淡出 / 二元量化 / 时间轴 |
| `dialogue_system_unit` | 语言系统：台词分档抽取 / 不重复 / 气泡优先级与冷却 / UTF-8 字数截断 / 口型音节包络与情绪嘴形 |
| `live2d_stage_unit` | Live2D 分层：参数栈层序仲裁 / 姿态总线 / 三通道视线 / 待机包络 / 小表情 / **手动触发表情不受随机开关影响 / wink 相位推进** / 热区 z 优先 / 口型导演（51 项检查） |
| `idle_animator_unit` | 程序化待机：各通道幅度 / `masterAmount` 静音 / 频率互质 / 小动作钟形包络与随机触发 / 同种子可复现 / dt 钳制 |
| `bone_motion_unit` | 骨骼动作：内置点头·摇头·挥手结构 / 关键帧插值 / 播放进度 / 淡入淡出 / 播完自动结束 / 随机触发 / 手臂骨骼映射 |
| `live2d_physics_unit` | Live2D 物理：两种 `physics3.json` 格式解析 / 输入归一化 / 摆锤链收敛 / 输出换算与权重混合 |
| `live2d_motion_group_unit` | 动作分组回归：**空名组按文件名推断** / 命中区抽取 / `Meta.Loop` 循环 / 官方 `Segments` 三点贝塞尔语义 / 旧版 `Curve` 数组 |
| `live2d_manifest_unit` | `model3.json` 解析：动作组数组写法 / `HitAreas` / `FadeIn`/`FadeOut` 元数据链 |
| `motion_director_unit` | 动作调度状态机：优先级打断 / 待机冷却 / 命中区路由 / fade 权重；**队列化后回归 72 项检查** |
| `motion_queue_unit` | 官方动作队列：`EasingSine` / 单动作 fade / 无 fade / **交叉淡入淡出** / `Loop` / `FinishPrimary` / `StopAll` / 优先级（32 项检查） |
| `render_plan_unit` | 渲染计划：三套 `glBlendFuncSeparate` / premultiplied 颜色 / renderOrder 稳定排序 / 无效部件与遮罩过滤（20 项检查） |
| `console_command_unit` | 控制台指令：分词与引号转义 / `Command` 解析 / `Idx Name Path` 表格 / 帮助文本（28 项检查） |
| `model_naming_unit` | 模型命名：中文 / Windows 路径 / URL 查询 / 复合后缀 / **非法 UTF-8 字节路径不抛异常** / 重名序号 / 列表补齐 |
| `stability_unit` | 长期稳定性：饱和递增 / 安全无符号差值 / `dt` 钳制 NaN·Inf·负数·超大值 / 30 年运行相位精度 |
| `console_queue_unit` | 控制台队列有界：注入 5000 条命令验证上限 4096、丢弃计数、单帧最多 32 条、剩余命令最终消费完 |
| `crash_classify_unit` | 崩溃模块归类：自身 / 第三方 overlay DLL / 大小写与路径分隔符 / 未知，异常码可读名称 |
| `tracking_policy_unit` | **追踪策略（需求 7）**：全屏开关 × 窗口光标 → Global / Window / None 三态判定；关闭全屏后绝不回退全局光标；最大偏转角钳制 [0,90] |
| `plugin_unit` | **插件系统（需求 6）**：注册即启用 / 事件分发 / 兴趣过滤（只收关心类型）/ 启停切换 / 重名替换 / Status 快照 |
| `motion_recognizer_unit` | **智能动作识别（需求 2）**：文件名归类 idle / touch / expression（含空名组模型场景）、区域 → 触摸映射、按动作组识别、空输入 |
| `vrm_motion_profile_unit` | **VRM 动作能力（需求 4）**：骨骼齐全度 → nod / shake / wave 可用性推导、待机支持、诊断摘要内容 |
| `zip_package_test` | 生成测试用 zip（fixture） |
| `zip_import_test` | 解压中央目录、定位包内模型、幂等重导入、非法输入 |
| `pmx_package_gen` | 生成 4 种 PMX 包（fixture）：完整 / 缺贴图 / 大小写 / 子目录 |
| `pmx_package_test` | PMX 包统计、缺失贴图诊断、贴图大小写与目录容错 |
| `unicode_path_test` | 中文路径读写、目录遍历、ZIP 条目名编码归一化 |
| `model_error_unit` | 结构化错误：分类名/建议、真实错误串分类推断、明细与报告组装 |
| `error_dialog_smoke` | 失败弹窗：分类/摘要/逐条明细/建议/日志、复制按钮、警告型标题（offscreen） |
| `render_verify_pmx` / `render_verify_vrm` | 用渲染验证 CLI 对仓库素材跑「加载 → 渲染 → 读回像素 → 判定」（xvfb） |
| `render_verify_clear_contract` | 主循环每帧清屏契约：连续帧读回像素一致、无上一帧残影（xvfb） |
| `doctor_unit` | `--doctor` 自检：后端标签 / 配置解析·越界 / 模型路径 / 日志目录可写，报告统计与格式化 |
| `language_detect_unit` | 语言检测：`--lang` 值解析 / locale 标签推断 / 系统语言探测合法性 |
| `adaptive_fps_unit` | 分场景帧率：开关关闭时与既有逻辑一致 / 隐藏降心跳 / 安全模式封顶 |
| `math_stability_unit` | **数值稳定性（2.5.5）**：极端坐标钳制不溢出 / 大分量向量不溢出 / 微向量不误归零 / 大平移矩阵可逆性 / 投影除零返回单位阵 |

共 **58 项**测试（含 fixture）。调试面板冒烟测试还会校验 7 个页签、骨架/图片/详细错误区与
表情与说话页；气泡冒烟测试校验无边框气泡的显隐、文本与定位。
本轮实测：Release + 桩 / Release + 真实 SDK / Debug + 无后端 **三配置均 58/58 通过，0 警告**。

### 三配置构建矩阵

项目必须在三种配置下都能干净构建并全绿：

| 配置 | 命令 | 用途 |
| --- | --- | --- |
| **Release + Cubism 桩** | `cmake -S . -B build -DPPET_WITH_CUBISM=OFF -DPPET_WITH_CUBISM_STUB=ON` | 默认配置，无 Cubism SDK 也能开发 |
| **Release + 真实 Cubism SDK** | `cmake -S . -B build_cubism -DPPET_WITH_CUBISM=ON` | 需把 SDK Core 解压到 `api/live2d/csdk/` |
| **Debug + 完全无 Cubism 后端** | `cmake -S . -B build_nocubism -DCMAKE_BUILD_TYPE=Debug -DPPET_WITH_CUBISM=OFF -DPPET_WITH_CUBISM_STUB=OFF` | 验证 Live2D 后端是真正可选的 |

```bash
for d in build build_cubism build_nocubism; do
    cmake --build "$d" -j"$(nproc)" 2>&1 | grep -E '(warning|error):' && echo "$d 有警告"
    (cd "$d" && ctest --output-on-failure)
done
```

> **一条命令复现（CMake Presets）**：根目录的 `CMakePresets.json` 把四个配置封装成
> preset，新人无需记一长串 `-D`：
>
> ```bash
> cmake --list-presets                  # 列出 stub / cubism / nocubism / asan
> cmake --preset stub                   # 配置（等价上面的 Release + 桩）
> cmake --build --preset stub --parallel # 构建
> ctest --preset stub --output-on-failure# 测试
> ```
>
> `asan` preset 额外带 `-fsanitize=address,undefined`。CI 的 Ubuntu 22.04 上 Mesa 23.x
> 与 Qt 在进程退出时会留下第三方静态缓存，触发 LeakSanitizer 把退出码变成 1 —— 渲染
> 本身是 PASS 的（`render_verify_*` / `render_smoke` / `render_integration` /
> `platform_smoke` 皆此）。`CMakeLists.txt` 的 `ppet_no_leak_check()` 只对这类 GL/Qt
> 图形用例设置 `ASAN_OPTIONS=detect_leaks=0`，保留 ASAN 的越界/UBSAN 能力；纯逻辑
> 用例仍完整保留泄漏检测。另有两个 Qt 对话框用例（`error_dialog_smoke` /
> `debug_panel_smoke`）因同类既有泄漏被 CI 用 `ctest -E` 排除。CI 矩阵见
> `.github/workflows/ci.yml`。

> **纯逻辑优先**：待机动画、骨骼动作、Live2D 物理、动作分组这几块的实现
> 都刻意做成「不碰 GL / Qt / 文件 IO」的纯逻辑模块，因此上面三种配置都能编译并运行
> 对应单测，不需要为每种配置单独维护测试分支。

### Windows 分支的交叉编译验证

`#if defined(_WIN32)` 里的代码在 Linux 上根本不会被编译，三配置全绿**不能**证明
Windows 分支语法正确。改动平台层后必须额外用 MinGW 做一次真实编译检查：

```bash
x86_64-w64-mingw32-g++ -std=c++23 -Wall -Wextra -I. \
    -c src/tools/platform/GlobalCursorTracker.cpp -o /tmp/gct.o
x86_64-w64-mingw32-g++ -std=c++23 -Wall -Wextra -I. \
    -c src/tools/platform/CrashHandler.cpp -o /tmp/ch.o
# 连 Win32 分支一起链接成 exe，验证 API 签名与链接符号
x86_64-w64-mingw32-g++ -std=c++23 -Wall -Wextra -I. \
    tools/crash_classify_test.cpp src/tools/platform/CrashHandler.cpp \
    -o /tmp/crash_classify_test.exe
```

本轮移除 `WH_MOUSE_LL` 钩子、新增 `CrashHandler` 后，上述三处均 **0 警告**通过。
这一步曾抓到过「删掉 Windows 分支后 X11 代码泄漏进 Win32 编译单元」的条件编译错误。

US-002（托盘平台 TU 切分）后，Windows 托盘实现独立为 `Tray.Win32.cpp`，必须额外编译：

```bash
x86_64-w64-mingw32-g++ -std=c++23 -Wall -Wextra -I. \
    -c src/tools/platform/Tray.Win32.cpp -o /tmp/tray_win32.o
```

实测 **0 警告 0 错误**通过（生成 /tmp/tray_win32.o）。macOS 的 `Tray.Mac.mm` 需要 AppKit，
**无法在 Linux CI 编译验证**——其语法正确性尚未经真机或 macOS 编译器确认，
仅做了大括号平衡与关键符号（`@interface` / `PPET_RELEASE` / `ToNSString`）静态核对。
后续接入 macOS CI 前，不得声称该 TU 已通过编译验证。

渲染验证 CLI（可单独用于人工核验或 CI）：

```bash
./build/ppet_render_verify --model <.vrm|.pmx|.zip|.model3.json|.moc3> \
    --shot shot.png --report report.json --frames 30
# Windows 11 真机一键验收见 docs/windows-test.md 与 tools/windows_verify.ps1
```

### 表情 / 口型 / 动作四状态截图对比（`ppet_feature_verify`）

```bash
# 真实 Cubism SDK 配置下（Linux 需 xvfb-run）
xvfb-run -a ./build_cubism/ppet_feature_verify \
    --model /path/to/model.model3.json \
    --out docs/verify/feature --prefix live2d \
    --width 400 --height 520 --frames 60 --auto-size
python3 tools/gen_feature_compare.py docs/verify/feature live2d
```

`--auto-size` 会在创建 GL 窗口**之前**先加载一次模型、读取 `PreferredFrameAspect()`
探测实际帧宽高比并换算窗口宽度（报告里的 `auto_size` / `auto_size_aspect` /
`auto_size_width` / `auto_size_width_before` 字段），避免横向构图被 400px 固定宽度截断。
工具与主程序共用同一套 `autoFitWindow` 逻辑。

工具对同一模型分别以 `neutral / expression / lipsync / action` 四态**重新加载模型**，
用相同 `dt` 序列与固定光标推进相同帧数，消除待机动画干扰；输出四张 PNG、JSON 报告、
2x2 对比图、局部放大图、**差异高亮图**（变化像素染红）与全局差异掩膜。
判定条件为「像素差异 ≥ 0.5% **或** 参数快照累计变化 > 0.01」——Live2D 的眉毛 / 嘴部
只占画面极小区域，像素占比常低于 0.5%，必须靠 `ParameterSnapshot()` 的参数级证据判定。

本轮用最终代码重新实跑的结论（[完整报告与证据图](verify/feature/)）：

| 模型 | 窗口（`--auto-size`） | 表情 | 口型 | 动作 |
| --- | --- | --- | --- | --- |
| PMX `test.pmx` | 400×520 → **520×520**（aspect 1.0） | 19.68% PASS | 48.65% PASS | 22.29% PASS |
| Live2D `nengdai_2` | 400×520 → **453×520**（aspect 0.872） | 0.40% / 参数累计 4.163 PASS | 0.38% / 1.426 PASS | 21.97% / 338.076 PASS |

Live2D 表情的 `ParamEyeLSmile / ParamEyeRSmile / ParamBrowLY / ParamBrowRY: 0 → 1.000`
说明参数级表情预设确实写进了模型；差异高亮图里红色像素集中在眼眉区域。

测试素材由脚本生成（CMake 会自动作为 fixture 调用）：

```bash
python3 tools/gen_test_pmx.py         # 最小合法 PMX + 贴图
python3 tools/gen_test_vrm.py         # 最小 VRM
python3 tools/gen_test_zip.py <path>  # 通用模型包
python3 tools/gen_test_pmx_zip.py <目录>  # 4 种 PMX 包
```

---

## 界面文案（Compiler/）

界面文案不在 C++ 代码里，而在 `Compiler/i18n/{zh-CN,en-US}.json`（也可用 CSV）。
构建时由 **文案翻译器**（`Compiler/i18n_gen/`）翻译成 C++ 内嵌表
（`constexpr` 表 + X 宏，生成到构建目录，运行时零成本）。

| 特点 | 说明 |
| --- | --- |
| 单一来源 | 改文案只改 JSON，不用在两个 `if` 分支里手抄两遍 |
| 构建期校验 | 「文案键 ↔ `struct Strings` 成员」必须一一对应，少一条 / 多一条 / 拼错键都会立刻报错 |
| 支持 CSV | 按扩展名自动判断 `.json` / `.csv`；含逗号的字段用双引号包起来即可 |
| 可离线校验 | `ppet_i18n_gen --check` 只比对不写文件，CI 可用来检查生成物是否过期 |

```bash
# 改完文案后直接重新构建，CMake 会自动重跑翻译器
cmake --build build

# 用 CSV 作为文案源
cmake -S . -B build \
  -DPPET_I18N_ZH=Compiler/i18n/zh-CN.csv \
  -DPPET_I18N_EN=Compiler/i18n/en-US.csv
```

> 新增文案需要同时改三处：`Compiler/i18n/zh-CN.json`、`en-US.json`、`src/tools/core/I18n.hpp` 的
> `struct Strings`。`src/tools/core/I18n.cpp` 用 X 宏赋值，**不需要改**。
> CMake 会扫描所有目标，凡是编译了 `I18n.cpp` 的都会自动加上生成依赖与头文件路径。

详见 [Compiler/README.md](../Compiler/README.md)。

---

## 新增模型后端时要做什么

1. 实现 `IModel`（`Load` / `Update` / `Render` / `OnResize` / `DisplayName` / `Type` / `IsLoaded`）；
2. 在 `CreateModel()` 注册；
3. 建议重写 `DebugInfo()`（先调 `FillMeshDebugInfo()` 填规模，再补格式特有的性质）
   与 `MissingResources()`（有外部资源时）；
4. 在 `tools/` 下加对应测试并注册到 `CMakeLists.txt`。

诊断面板与日志对后端是**解耦**的：不重写 `DebugInfo()` 只显示概览，不会崩溃。

---

## 相关文档

- [项目结构与头文件索引](architecture.md) · [构建指南](build.md) · [Windows 真机验收](windows-test.md)
- [模型格式与导入](models.md) · [使用与配置](usage.md) · [调试与日志](debugging.md)
- [api/ 集成层说明](../api/README.md) · [文案翻译器](../Compiler/README.md)
