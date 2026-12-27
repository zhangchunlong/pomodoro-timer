# Windows 番茄钟设计文档

日期：2026-12-27
状态：待确认

## 意图与原因

做一个常驻 Windows 系统托盘的番茄钟。它应当像系统自带的小工具一样安静：不占任务栏、不刷存在感，启动瞬间完成，常驻几乎不占内存。每段结束时把提醒推到用户面前（醒目置顶窗口，或系统通知文字提醒），由用户决定何时开始下一段。

「启动快、内存小」是硬指标，不是锦上添花，因此技术选型以这两点为第一优先级。

## 目标

- 单个原生 exe（约 150–300 KB），只依赖 Windows 系统 DLL，无运行时依赖
- 启动到托盘就绪：目标 200 ms 以内（期望几十毫秒），热启动更快
- 常驻工作集内存：目标 8 MB 以内（期望 3–4 MB）
- 常驻托盘：空闲时不出现在任务栏和 Alt+Tab；托盘图标静态，不显示剩余时间
- 经典番茄工作法：工作 / 短休息 / 长休息，时长和长休息间隔可配置
- 每段结束后**停下来等用户点击**再开始下一段，不自动续段
- 到点提醒方式可设置：醒目置顶窗口（默认），或系统通知文字提醒
- 今日完成番茄数可查看（跨重启保留，跨天归零）
- 设置持久化在 `%APPDATA%\PomodoroTimer\settings.ini`

## 非目标

- 不使用 Electron / Tauri / WebView / 任何脚本运行时
- 不做开机自启（注册表 Run 项）
- 不做历史统计、图表、成就，只保留「今日完成数」
- 不做多语言、主题、皮肤、ARM64、Windows 10 以下系统
- 不做多个计时器并行

## 反目标（即使功能能跑也算失败）

- 启动超过 200 ms，或常驻内存超过 10 MB
- 空闲时任务栏出现按钮，或托盘平时显示剩余时间
- 一段结束后不点也开始下一段
- 置顶窗口被别的窗口挡住、不抢焦点；通知模式下用户收不到提醒
- 计时漂移（例如每秒累加导致长时间运行后误差累积）
- 需要安装额外的运行库或框架

## 约束

- 目标平台：Windows 10 / 11 x64
- 实现语言：C（C11），直接调用 Win32 API，无第三方库
- 构建：在 WSL 里用 `mingw-w64` 交叉编译，产物在 Windows 侧通过 WSL 互操作直接运行验证
- 当前环境 WSL 和 Windows 两侧都还没有编译器，需先安装 `mingw-w64` 与 `make`
- 单实例运行：重复启动时激活已有实例的面板并退出
- 计时基于 `GetTickCount64()` 记录的截止时间，而非每秒递减：系统睡眠期间时间照常流逝，唤醒后如已到点立即提醒
- 运行中每秒至多一个 `WM_TIMER` 用于刷新界面，无其他轮询

## 方案选择

### 方案 A：原生 C + Win32 API（采用）

- 单个 exe 约 150–300 KB，无运行时依赖；启动几十毫秒，常驻约 3–4 MB
- 托盘 `Shell_NotifyIcon`、计时 `SetTimer` + `GetTickCount64`、置顶弹窗 `CreateWindowEx` + `SetWindowPos(HWND_TOPMOST)`、提示音 `PlaySound` 系统别名、设置存 ini——全部直接调系统 API
- 代价：窗口布局和抢焦点逻辑手写（抢焦点本身在 Windows 上有已知限制，见「风险」）
- 采用原因：最贴合「启动快、内存小」两个硬指标，且工具链最轻，交叉编译后可直接验证

### 方案 B：Rust + windows-sys（未采用）

- 资源占用与 A 基本同级（略大），有内存安全优势
- 但 Win32 调用同样需要裸写 `unsafe`，代码量不比 C 少；还需额外安装 Rust 工具链并拉取 crate
- 对本项目规模没有足够的收益，放弃

### 方案 C：C# WinForms（NativeAOT / 自包含）（未采用）

- 开发最省事，但 exe 几 MB 起、启动 100–300 ms、内存 15–30 MB，两个硬指标都差一截
- 放弃

Electron / Tauri / Python / AutoHotkey 这类带运行时、WebView 或解释器的方案与硬指标直接冲突，排除。

## 行为设计

### 状态与阶段

阶段（phase）：`WORK`（工作）、`SHORT_BREAK`（短休息）、`LONG_BREAK`（长休息）。
状态（state）：`IDLE`（待命，等用户开始）、`RUNNING`（计时中）、`PAUSED`（暂停）、`ALERTING`（到点，等用户决定；可处于「推迟提醒 5 分钟」子状态，此时 `snooze_deadline` 非空）。

内部数据：当前/待开始的阶段 `phase`、剩余时间或截止 tick、本轮周期进度 `cycle_progress`（0..长休息间隔，等于间隔表示下一个休息是长休息）、今日完成数与日期。`cycle_progress`、今日完成数及其日期写入 ini 的 `[state]`，重启后恢复；日期变化（跨天）时两者一起归零并写盘。

### 转换规则

| 当前 | 动作 | 结果 |
|---|---|---|
| IDLE | 开始 | 进入 RUNNING(phase)，截止 = now + phase 时长 |
| RUNNING | 暂停 | PAUSED，冻结剩余时间 |
| PAUSED | 继续 | RUNNING，截止 = now + 剩余时间 |
| RUNNING / PAUSED | 重置 | IDLE，同一 phase，剩余恢复为完整时长 |
| RUNNING 倒计时到 0（WORK） | 自动 | 若跨天先按跨天规则归零；今日完成数 +1，`cycle_progress+1`；若 `cycle_progress >= 长休息间隔` 则下一段为 LONG_BREAK，否则 SHORT_BREAK；进入 ALERTING，发出提醒 |
| RUNNING 倒计时到 0（SHORT_BREAK） | 自动 | 下一段为 WORK；进入 ALERTING，发出提醒 |
| RUNNING 倒计时到 0（LONG_BREAK） | 自动 | `cycle_progress` 归零；下一段为 WORK；进入 ALERTING，发出提醒 |
| ALERTING | 主按钮「开始休息 / 开始工作」 | 进入 RUNNING(下一段) |
| ALERTING（下一段是短休息） | 「跳过休息」 | IDLE，phase = WORK，`cycle_progress` 不变（已完成的番茄照常计数） |
| ALERTING（下一段是长休息） | 「跳过休息」 | IDLE，phase = WORK，`cycle_progress` 归零（等同已休过长休息，避免之后每段工作都触发长休息） |
| ALERTING | 「+5 分钟」 | 关闭提醒（窗口方式收起弹窗），置 `snooze_deadline = now + 5 分钟`，仍为 ALERTING；到点再次提醒；期间面板仍可执行主按钮、跳过或再次推迟 |
| ALERTING（仅置顶窗口方式） | 关闭弹窗（X） | IDLE，phase 保持为下一段（面板主按钮仍可开始）；通知方式没有隐式关闭，见「到点提醒」 |
| IDLE | 面板主按钮 | 按 phase 显示「开始工作」或「开始休息」 |

说明：
- 「+5 分钟」是**推迟提醒**，不改变已经结束的段的计数和下一段归属。
- 设置修改只影响之后开始的段；正在计时的段剩余时间不变。
- 今日完成数和 `cycle_progress` 按本地日期记；启动时、面板每次显示或刷新时、计数时都先比对本地日期，发现跨天就同时归零并写盘（不只依赖工作段结束）
- `cycle_progress` 重启后从 ini 恢复；若 `long_break_every` 改小使它大于等于新间隔，直接按 `>= 长休息间隔` 判定下一次长休息，长休息完成或跳过后归零

### 托盘

- 图标：静态番茄图标，不随状态变化；悬停提示固定为「番茄钟」，**不显示剩余时间**
- 左键单击：在托盘附近弹出控制面板；点击别处或按 Esc 自动收起
- 右键菜单：打开面板 / 开始·暂停 / 重置 / 设置 / 退出
- 面板与菜单窗口均为 `WS_EX_TOOLWINDOW`，空闲时不出现在任务栏和 Alt+Tab
- 退出：从托盘移除图标并结束进程

### 控制面板（左键弹出，约 260×200，紧贴托盘）

```
┌──────────────────────────────┐
│ 番茄钟                   ⚙ ✕ │
│                              │
│         工作中               │
│         24:59                │
│                              │
│   [ 暂停 ]   [ 重置 ]        │
│                              │
│   今日完成 ●●○  2 个番茄     │
└──────────────────────────────┘
```

- 大字显示当前阶段名与剩余时间（等宽数字避免抖动）；IDLE 时显示「准备开始：工作 25:00」；PAUSED 显示「已暂停」；ALERTING 显示「时间到 — 准备休息」并给出主按钮
- 主按钮随状态切换：开始工作 / 开始休息 / 暂停 / 继续
- ALERTING 时面板另提供「+5 分钟」，下一段是休息时还提供「跳过休息」——通知方式下也能完成状态表里的全部操作
- ⚙ 打开设置窗口；✕ 收起面板
- 今日完成数用圆点表示本轮周期进度加文字数字；圆点按 `min(cycle_progress, 长休息间隔)` 画

### 到点提醒

提醒方式在设置中二选一，默认「醒目置顶窗口」；提示音开关独立（默认开）。两种方式都按设置响提示音（`PlaySound` 播放系统通知音别名，异步播放，不阻塞）。声音关闭时不播放任何声音。

**方式一：醒目置顶窗口**

- 独立的小弹窗（约 360×200），屏幕居中（当前鼠标所在显示器）
- 大字号消息 + 下一段时长，置顶（`HWND_TOPMOST`）并主动抢到前台焦点
- 工作结束时：

```
┌──────────────────────────────────┐
│ 番茄钟                        ✕  │
│                                  │
│          工作结束                │
│       休息 5 分钟                │
│          05:00                   │
│                                  │
│ [ 开始休息 ] [+5 分钟] [跳过休息] │
└──────────────────────────────────┘
```

- 休息结束时标题改为「休息结束 / 开始工作」，下一段时长显示工作时长，按钮为 `[ 开始工作 ] [+5 分钟]`（无「跳过休息」）
- 关闭窗口等同于「忽略提醒」→ IDLE，下一段保持待开始

**方式二：系统通知**

- 通过托盘气泡 `Shell_NotifyIcon(NIM_MODIFY, NIF_INFO | NIIF_NOSOUND)` 弹出文字提醒（Windows 10/11 上呈现为系统 toast 通知），不抢焦点
- 必须带 `NIIF_NOSOUND`：抑制系统通知自带的提示音，提示音只由程序按「提示音」开关用 `PlaySound` 控制，否则关闭声音时仍会响、开启时会响两遍
- 标题「番茄钟」，正文「工作结束，休息 5 分钟」或「休息结束，开始工作」
- 点击通知（`NIN_BALLOONUSERCLICK`）→ 打开控制面板，由用户点击开始下一段
- 通知超时消失或从通知中心划掉（`NIN_BALLOONTIMEOUT`）不改变状态：保持 ALERTING，直到用户在面板里点主按钮、跳过或推迟；迟到的通知点击仍打开面板
- 通知不自动展开面板；为避免被系统通知中心排队丢失，每次提醒只发一条

### 设置窗口

模态小窗口（约 320×280），字段：

| 项 | 类型 | 默认 | 范围 |
|---|---|---|---|
| 工作时长（分钟） | 数字输入 | 25 | 1–180 |
| 短休息时长（分钟） | 数字输入 | 5 | 1–60 |
| 长休息时长（分钟） | 数字输入 | 15 | 1–180 |
| 长休息间隔（每几个番茄） | 数字输入 | 4 | 1–12 |
| 提醒方式 | 单选：醒目置顶窗口 / 系统通知 | 醒目置顶窗口 | — |
| 提示音 | 复选框 | 开 | — |

- 「保存」校验并钳制到范围内，写入 ini；取消不保存
- 「+5 分钟」推迟时长固定 5 分钟，不做设置项
- 非法/缺失的 ini 条目按默认值处理，不弹错误

### 持久化

单个文件 `%APPDATA%\PomodoroTimer\settings.ini`：

```ini
[settings]
work_minutes=25
short_break_minutes=5
long_break_minutes=15
long_break_every=4
alert_mode=window
sound=1

[state]
today_date=2026-12-27
today_count=2
cycle_progress=1
```

- 保存设置时、今日完成数变化时写盘；写盘用临时文件替换或直接覆盖均可，失败静默忽略（不因写盘失败打扰用户）

## 技术设计

### 文件结构

```
Makefile                       构建、测试、运行验证目标
src/main.c                     WinMain、托盘、消息循环、各窗口过程、定时器、提醒
src/logic.c / src/logic.h      纯逻辑：状态机、计时推算、下一段判定、时长格式化、ini 解析与序列化（不依赖 Win32，可单测）
src/settings.c / src/settings.h  ini 读写与 %APPDATA% 路径拼接
src/resource.h                 资源 ID
src/app.rc                     图标、清单、版本信息
assets/app.ico                 番茄图标（16/32/48 多尺寸，脚本生成后入库）
tests/test_logic.c             逻辑与控制台测试程序
docs/superpowers/specs/...     本设计文档
README.md                      使用与构建说明
```

### 关键实现点

- 窗口类：`PomodoroPanelWnd`（面板）、`PomodoroAlertWnd`（提醒窗）、`PomodoroSettingsWnd`（设置）；全部注册一次，隐藏时保留句柄以省去重建
- 字体：`SystemParametersInfo(SPI_GETNONCLIENTMETRICS)` 取系统消息字体；数字显示使用 Segoe UI 的等宽数字样式（或用 `SetTextAlign` 固定宽度区域），避免每秒跳动
- DPI：清单声明 PerMonitorV2，布局按 `GetDpiForWindow` 缩放
- 计时：`SetTimer` 1 秒周期只在 RUNNING 或 ALERTING(snoozed) 时启用，到点后按 `GetTickCount64()` 与截止时间比较；IDLE/PAUSED 不设定时器
- 抢焦点：`SetWindowPos(HWND_TOPMOST)` + 标准 `AttachThreadInput` / `SetForegroundWindow` 组合，失败则 `FlashWindowEx` 兜底并保持置顶
- 单实例：命名互斥量 `Local\PomodoroTimerSingleton`，已存在则向已有面板窗口发自定义消息打开面板后退出
- 图标不清：托盘通知需要 `NOTIFYICONDATA` 的 `uID` 与回调消息 `WM_APP+1` 保持稳定
- 托盘图标生命周期：用 `RegisterWindowMessage(L"TaskbarCreated")` 注册消息；收到后重新 `NIM_ADD` 图标并恢复提示文字。否则 Explorer 重启后图标消失，而重复启动只会激活已有实例，用户将无法从托盘恢复或退出
- 资源：清单（DPI 感知、通用控件 v6）、图标、版本信息通过 `windres` 编进 exe

### 构建与测试

- 交叉编译：`x86_64-w64-mingw32-gcc -O2 -s -Wall -Wextra -municode -mwindows -static -static-libgcc ... -o build/PomodoroTimer.exe -lshell32 -luser32 -lgdi32 -lwinmm`；资源用 `x86_64-w64-mingw32-windres` 编译
- 逻辑测试：`logic.c` + `tests/test_logic.c` 交叉编译为控制台 exe `build/test_logic.exe`，通过 WSL 互操作运行（失败返回非零并打印断言）
- 测试覆盖：各状态转换、工作结束计数与短/长休息判定、长休息后归零、跳过短休息不归零 / 跳过长休息归零（含之后不再每段触发长休息）、+5 分钟推迟与只提醒一次、重置/暂停/继续的剩余时间计算、跨天归零（含面板显示时跨天）、`cycle_progress` 持久化恢复与间隔改小、ini 解析与非法值钳制、`mm:ss` 格式化
- 手动验证（PowerShell 辅助脚本）：启动、托盘图标与静态提示、控制面板各按钮、两种提醒方式、置顶/焦点、提示音开关（通知方式下关闭声音时确认系统通知也不发声）、结束 explorer.exe 后托盘图标自动恢复、设置保存与重启保留、重复启动单实例、退出无残留
- 指标测量：PowerShell `(Get-Process PomodoroTimer).WorkingSet64` 记录常驻内存；重复启动计时到「托盘图标就绪」（程序可在调试构建记录就绪时间或由进程创建时间估算）

## 风险与已知限制

- Windows 前台锁定可能阻止 `SetForegroundWindow`：用标准技巧提高成功率，并以置顶 + 任务栏闪烁兜底
- 系统通知可能被「专注助手 / 通知关闭」抑制：这是系统设置，不归程序控制；用户可改用置顶窗口模式；README 说明
- 托盘气泡在 Win10/11 上以 toast 形态出现，点击事件通过 `NIN_BALLOONUSERCLICK` 获得
- 睡眠期间计时继续流逝（按墙上时间），唤醒后立即到点提醒——这是有意选择，符合番茄钟对真实时长的预期

## 留给实现者决定的细节

- 番茄图标的绘制细节与配色
- 各窗口具体像素尺寸、留白、字号与配色（保持系统浅色/深色下可读即可）
- 内部模块边界与命名的小调整（保持 `logic.c` 不依赖 Win32）
- 错误处理的措辞与日志方式（原则上静默）
