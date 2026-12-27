# 外部台词包与多语言台词库（US-012 / US-013）

让桌宠说你想让它说的话——不改代码、不重新编译，只改一个 JSON 文件。

## 位置

```
<配置目录>/dialogues/<语言>.json
```

- 中文界面：`zh-CN.json`
- 英文界面：`en-US.json`

配置目录与 `config.json` 同级（Windows 通常是 `%APPDATA%/PPet`，Linux 是 `~/.config/PPet`）。
目录 `dialogues/` 需要自己创建；文件不存在时桌宠沿用**当前语言**的内置台词库，不报错。

## 内置台词库（US-013）

| 语言 | 入口 | 条数 | 约束 |
| --- | --- | --- | --- |
| 中文 | `DefaultPhraseBook()` | 25 条 | 7 档各 ≥ 3 句 |
| 英文 | `DefaultPhraseBookEn()` | 26 条 | 7 档各 ≥ 3 句；每句 ≤ 24 字符（气泡字数上限，超过会被截成「…」） |

按语言取用：`agent::DefaultPhraseBookForLanguage(Language)`。

### 语言切换会重建台词库

`App::RefreshLanguageIfNeeded()` 在界面语言变化时，除了刷新界面文案，还会调用
`App::ReloadDialoguePack()` 重建台词库：

1. 优先读 `<配置目录>/dialogues/<新语言>.json`；
2. 包缺失 / 损坏 → 回落到**新语言对应的内置库**（英文界面回落英文库，不再说中文）。

启动（`reason="startup"`）、语言切换（`"language"`）、控制台 `dialogue reload`（`"console"`）
共用同一条加载路径，避免三处逻辑漂移。

## 控制台指令（US-013）

| 指令 | 作用 |
| --- | --- |
| `dialogue reload` | 重新加载台词包（外部包优先，缺失回落对应语言内置库），并打印结果摘要 |
| `dialogue list [state]` | 列出当前台词库；带 `state` 时只列该档，未知 `state` 报错并给出白名单 |
| `dialogue add <state> <text>` | 运行期追加一句台词（**仅本次运行有效，不写文件**）；文本保留原始空格 |

`dialogue add` 的文本走与台词包同一套容错：非法 UTF-8 净化、超长按码点截断到 60 字；
空文本直接拒绝。要永久生效请写进 `<配置目录>/dialogues/<语言>.json`。

## 格式

```json
{
  "version": 1,
  "phrases": [
    { "text": "你好呀，我是你的桌宠", "state": "greeting" },
    { "text": "在想事情……",           "state": "thinking" },
    { "text": "在干活，别戳我",       "state": "working" },
    { "text": "等你输入",             "state": "waiting" },
    { "text": "搞定！",               "state": "success" },
    { "text": "出错了……",             "state": "error" },
    { "text": "发呆中",               "state": "idle" }
  ]
}
```

### 字段

| 字段 | 必填 | 说明 |
| --- | --- | --- |
| `version` | 否 | 预留的版本号，当前不校验 |
| `phrases` | **是** | 台词数组；缺失或不是数组时整个包不可用 |
| `phrases[].text` | **是** | 台词文本；缺失 / 不是字符串 / 空串会被跳过并计数 |
| `phrases[].state` | **是** | 状态档；不在白名单内会被跳过并计数 |

### `state` 白名单（7 档）

| state | 触发时机 |
| --- | --- |
| `idle` | 待机碎碎念 |
| `thinking` | 思考中 |
| `working` | 执行任务中 |
| `waiting` | 等待输入 / 工具返回 |
| `success` | 成功 |
| `error` | 出错 |
| `greeting` | 打招呼（被摸头 / 点击时） |

不在表内的 `state` 一律跳过并计数，**不做猜测**——猜错会让桌宠在错误时机说错话。

## 上限与容错

设计上遵循「永不因用户数据崩溃」：任何输入异常都只降级，不抛异常、不影响启动。

| 情况 | 行为 |
| --- | --- |
| 单条超过 **60 个字**（按 UTF-8 码点，不是字节） | 截断到 60 字并计数；不会把一个汉字劈成两半 |
| 总条数超过 **2000 条** | 丢弃超出部分，只 WARN 一次（不刷日志） |
| 非法 UTF-8 字节 | JSON 解析阶段即被拒绝 → 整体降级到内置库；`SanitizeUtf8`（`core/Utf8.hpp`）保证落盘路径永不因编码崩溃 |
| 文件缺失 / 无权限 | 降级到内置库 |
| JSON 语法错误 / 根结构不对 | 整体降级到内置库，**不做半加载** |
| 一条可用条目都没有 | 视为包不可用，降级到内置库（避免把台词库清空） |

「先解析到临时库、成功才覆盖」是刻意的：解析到一半失败时，现有的台词库不会被清空。

## 诊断

- **日志**：启动时写一行——加载成功（含条数与被处理的异常条目数）或降级原因。
- **`--doctor`**：新增「台词包」检查项——未配置为 OK；已加载且干净为 OK；有跳过/截断为 WARN；存在但不可用为 WARN（附原因与路径）。

## 实现

| 文件 | 职责 |
| --- | --- |
| `src/tools/agent/DialogueSystem.hpp` | `PhraseBook` + 内置中文库 `DefaultPhraseBook()` / 英文库 `DefaultPhraseBookEn()` |
| `src/tools/agent/DialoguePack.{hpp,cpp}` | 解析、白名单校验（`AgentStateFromName`）、上限截断、按语言降级；不碰 Qt / GL |
| `src/tools/core/Utf8.hpp` | UTF-8 净化 / 码点计数 / 按码点截断（与 Config 落盘共用，缺陷 2.1.5） |
| `src/tools/app/DialogueDirector` | 持有 `PhraseBook`，`SetPhraseBook` 覆盖内置库、`AddPhrase` 运行期追加 |
| `src/tools/app/App.cpp` | `ReloadDialoguePack()`：启动 / 语言切换 / 控制台重载共用 |
| `src/tools/app/AppConsole.cpp` | `dialogue reload` / `list` / `add` 三个指令 |
| `src/tools/core/Doctor.cpp` | `--doctor` 的台词包检查项 |

单测：

- `dialogue_pack_unit`（66 断言）覆盖正常解析、未知 state / 无效条目、全部无效降级、
  坏 JSON / 根结构错误、单条超长截断、总条数上限、非法 UTF-8、文件名安全（含路径穿越）、
  文件加载与降级、中文路径。
- `dialogue_language_unit`（325 断言，US-013）覆盖英文库结构（7 档各 ≥ 3 句、合计 ≥ 25、
  纯 ASCII、不超气泡字数上限）、语言代码映射、状态名白名单往返与拒绝、按语言降级、
  **英文界面下说出的台词不含中文**（切回中文必须恢复中文）、`AddPhrase` 容错、
  `dialogue add` 的分词契约。
