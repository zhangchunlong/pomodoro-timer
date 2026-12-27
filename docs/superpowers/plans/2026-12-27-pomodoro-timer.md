# Windows 番茄钟实现计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 一个常驻 Windows 托盘的番茄钟：单个原生 exe、启动几十毫秒、常驻 3–4 MB，到点用置顶窗口或系统通知提醒，下一段等用户点击开始。

**Architecture:** 纯 C 分两层：`logic.c` 不依赖 Win32，放状态机、计时推算、ini 文本解析/序列化，可单测；`settings.c` 负责 `%APPDATA%` 路径与文件读写；`main.c` 只做 Win32 外壳（托盘、面板、提醒窗、设置窗、定时器、提示音）。用 Zig 交叉编译成 x86_64 Windows GUI exe，通过 WSL 互操作直接运行验证。

**Tech Stack:** C11、Win32 API（user32 / gdi32 / shell32 / winmm）、Zig 0.17.1（`zig cc -target x86_64-windows-gnu`、`zig rc`）、GNU Make、PowerShell 冒烟脚本。

**Spec:** `docs/superpowers/specs/2026-12-27-pomodoro-timer-design.md`

## Global Constraints

- 目标平台 Windows 10 / 11 x64；只用系统 DLL，无第三方库或运行时
- 工具链已装在 `~/.local/opt/zig-x86_64-linux-0.17.1/zig`（Zig 0.17.1）；不用 sudo、不装系统包；Makefile `ZIG ?= $(shell command -v zig 2>/dev/null || echo $(HOME)/.local/opt/zig-x86_64-linux-0.17.1/zig)`
- 源码 UTF-8；界面全部中文；Win32 调用一律用宽字符（`W`/`wWinMain`）API；链接参数 `-municode -Wl,--subsystem,windows`（入口 `wWinMain`），资源用 `zig rc <in.rc> <out.res>`
- 硬指标：exe ≤ 500 KB（期望 150–300 KB）；常驻工作集 ≤ 8 MB（期望 3–4 MB）；启动到托盘窗口创建 ≤ 200 ms（期望几十毫秒）
- 逻辑常量：默认 25 / 5 / 15 / 4；范围 工作 1–180、短休息 1–60、长休息 1–180、长休息间隔 1–12；推迟提醒固定 5 分钟 `SNOOZE_MS = 300000`
- 设置文件固定为 `%APPDATA%\PomodoroTimer\settings.ini`（UTF-8 无 BOM），精确格式：
  ```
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
- 行为规则：托盘图标静态、悬停提示固定「番茄钟」；空闲时无任务栏按钮；每段结束进入 ALERTING 等用户点击，绝不自动开始下一段；`cycle_progress ∈ [0, long_break_every]`（等于间隔 = 下一个休息是长休息）；跳过长休息时 `cycle_progress` 归零、跳过短休息不变；跨天时今日完成数与 `cycle_progress` 归零（含面板显示/刷新时检测）
- 计时用 `GetTickCount64()` 截止时间（睡眠期间照常流逝），`WM_TIMER` 1 秒只在 RUNNING 或 ALERTING(snoozed) 时开启
- 系统通知必须带 `NIIF_NOSOUND`；提示音只用 `PlaySoundW(L"SystemNotification", NULL, SND_ALIAS | SND_ASYNC | SND_NODEFAULT)`
- 单实例互斥量 `Local\PomodoroTimerSingleton`；托盘 `uID = 1`、回调消息 `WM_APP + 1`；处理 `TaskbarCreated` 重新 `NIM_ADD`
- 窗口类名固定为 `PomodoroPanelWnd`、`PomodoroAlertWnd`、`PomodoroSettingsWnd`；自定义消息 `WM_APP_SHOW_PANEL = WM_APP + 2`
- 仓库当前无提交，所有提交直接落在 `main`；每个任务末尾提交一次

## Review Focus

1. 系统睡眠或长时间卡顿后 tick 时 `now` 远超截止时间：应立即结算一次且只计一次，不重复计数，不连环触发后续段（Task 2 `test_overshoot_single_finish`）
2. 正在计时的段跨过午夜：只把今日完成数和 `cycle_progress` 归零，当前段继续计时，结束后从 1 重新计数（Task 3 `test_check_date_resets_and_keeps_running`）
3. 重复或非法操作（RUNNING 时再点开始、非 ALERTING 时推迟/跳过/关闭、提醒窗口重复触发按钮）：状态和计数保持不变（Task 2 / Task 3 的 no-op 与 guard 测试）
4. 极端设置与脏 ini（`long_break_every` 改得比当前 `cycle_progress` 小、负数/超大/非数字/CRLF/缺 section/未知键）：钳制到合法范围或用默认值（Task 3 `test_set_settings`、Task 4 `test_parse_settings_dirty`）
5. `%APPDATA%` 目录不存在、路径含中文或空格、或写盘失败：自动建目录；读失败用默认值；写失败返回 false 但程序继续运行（Task 5 的 3 个 settings 测试）

---

### Task 1: 构建骨架与逻辑基础（默认设置、钳制、时长、格式化）

**Files:**
- Create: `.gitignore`, `Makefile`, `src/logic.h`, `src/logic.c`, `tests/test_logic.c`

**Interfaces:**
- Produces（后续所有任务依赖的完整 `logic.h` API，本任务只实现前 4 个函数 + 常量，其余声明先占位）:
  - 常量：`DEFAULT_WORK_MINUTES 25`、`DEFAULT_SHORT_BREAK_MINUTES 5`、`DEFAULT_LONG_BREAK_MINUTES 15`、`DEFAULT_LONG_BREAK_EVERY 4`、`MIN_MINUTES 1`、`MAX_WORK_MINUTES 180`、`MAX_SHORT_BREAK_MINUTES 60`、`MAX_LONG_BREAK_MINUTES 180`、`MAX_LONG_BREAK_EVERY 12`、`SNOOZE_MS (5 * 60 * 1000)`
  - 类型：
    ```c
    typedef enum { PHASE_WORK = 0, PHASE_SHORT_BREAK = 1, PHASE_LONG_BREAK = 2 } Phase;
    typedef enum { STATE_IDLE = 0, STATE_RUNNING = 1, STATE_PAUSED = 2, STATE_ALERTING = 3 } TimerState;
    typedef enum { ALERT_WINDOW = 0, ALERT_NOTIFICATION = 1 } AlertMode;
    typedef struct {
        int work_minutes; int short_break_minutes; int long_break_minutes; int long_break_every;
        AlertMode alert_mode; bool sound;
    } Settings;
    typedef struct {
        Settings settings;
        Phase phase;           /* 当前阶段；IDLE/ALERTING 时为等待开始的下一段 */
        TimerState state;
        int64_t remaining_ms;  /* PAUSED/IDLE 时有效 */
        int64_t deadline_ms;   /* RUNNING 时有效 */
        bool snoozed;          /* ALERTING 且处于推迟提醒中 */
        int64_t snooze_deadline_ms;
        int cycle_progress;    /* 0..settings.long_break_every */
        int today_count;
        char today_date[11];   /* "YYYY-MM-DD" */
    } Pomodoro;
    ```
  - 函数（全部声明在 `src/logic.h`，本任务实现前 4 个）：
    ```c
    void logic_default_settings(Settings *s);
    void logic_clamp_settings(Settings *s);
    int64_t logic_phase_duration_ms(const Settings *s, Phase phase);
    void logic_format_mmss(int64_t ms, char out[8]);
    void logic_init(Pomodoro *p, const Settings *s, const char *today);
    void logic_start(Pomodoro *p, int64_t now_ms);
    void logic_pause(Pomodoro *p, int64_t now_ms);
    void logic_reset(Pomodoro *p);
    bool logic_tick(Pomodoro *p, int64_t now_ms);
    int64_t logic_remaining_ms(const Pomodoro *p, int64_t now_ms);
    void logic_snooze(Pomodoro *p, int64_t now_ms);
    bool logic_can_skip_break(const Pomodoro *p);
    void logic_skip_break(Pomodoro *p);
    void logic_dismiss_alert(Pomodoro *p);
    bool logic_check_date(Pomodoro *p, const char *today);
    void logic_set_settings(Pomodoro *p, const Settings *s);
    void logic_restore_state(Pomodoro *p, const char *saved_date, int today_count, int cycle_progress, const char *today);
    void logic_parse_settings(Settings *s, const char *ini_text);
    int  logic_serialize_settings(const Settings *s, char *buf, size_t cap);
    void logic_parse_saved_state(const char *ini_text, char today_date[11], int *today_count, int *cycle_progress);
    int  logic_serialize_state(const Pomodoro *p, char *buf, size_t cap);
    ```
  - 测试约定：`tests/test_logic.c` 定义 `CHECK(e)` 宏并把失败数作进程返回值；`make test` 通过 WSL 互操作运行 `./build/test_logic.exe`

- [ ] **Step 1: 写失败测试**

创建 `tests/test_logic.c`（用 `#include "logic.h"`，编译带 `-Isrc`）：

```c
#include <stdio.h>
#include <string.h>
#include "logic.h"

static int g_checks, g_failures;
static void check_impl(bool ok, const char *expr, int line) {
    g_checks++;
    if (!ok) { g_failures++; printf("FAIL line %d: %s\n", line, expr); }
}
#define CHECK(e) check_impl((e), #e, __LINE__)
#define MIN_MS(m) ((int64_t)(m) * 60000)

static void test_default_settings(void) {
    Settings s; logic_default_settings(&s);
    CHECK(s.work_minutes == 25 && s.short_break_minutes == 5);
    CHECK(s.long_break_minutes == 15 && s.long_break_every == 4);
    CHECK(s.alert_mode == ALERT_WINDOW && s.sound == true);
}

static void test_clamp_settings(void) {
    Settings s = { 0, -3, 999, 0, ALERT_NOTIFICATION, false };
    logic_clamp_settings(&s);
    CHECK(s.work_minutes == 1 && s.short_break_minutes == 1);
    CHECK(s.long_break_minutes == 180 && s.long_break_every == 1);
    CHECK(s.alert_mode == ALERT_NOTIFICATION && s.sound == false);
    Settings t = { 200, 61, 200, 13, ALERT_WINDOW, true };
    logic_clamp_settings(&t);
    CHECK(t.work_minutes == 180 && t.short_break_minutes == 60);
    CHECK(t.long_break_minutes == 180 && t.long_break_every == 12);
}

static void test_phase_duration(void) {
    Settings s; logic_default_settings(&s);
    CHECK(logic_phase_duration_ms(&s, PHASE_WORK) == MIN_MS(25));
    CHECK(logic_phase_duration_ms(&s, PHASE_SHORT_BREAK) == MIN_MS(5));
    CHECK(logic_phase_duration_ms(&s, PHASE_LONG_BREAK) == MIN_MS(15));
}

static void test_format_mmss(void) {
    char out[8];
    logic_format_mmss(0, out);           CHECK(strcmp(out, "00:00") == 0);
    logic_format_mmss(1000, out);        CHECK(strcmp(out, "00:01") == 0);
    logic_format_mmss(59999, out);       CHECK(strcmp(out, "01:00") == 0);
    logic_format_mmss(60001, out);       CHECK(strcmp(out, "01:01") == 0);
    logic_format_mmss(MIN_MS(25), out);  CHECK(strcmp(out, "25:00") == 0);
    logic_format_mmss(MIN_MS(180), out); CHECK(strcmp(out, "180:00") == 0);
    logic_format_mmss(-5, out);          CHECK(strcmp(out, "00:00") == 0);
}

int main(void) {
    test_default_settings();
    test_clamp_settings();
    test_phase_duration();
    test_format_mmss();
    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
```

- [ ] **Step 2: 创建 `Makefile`、`.gitignore`、`src/logic.h`、空的 `src/logic.c`，运行测试确认失败**

`.gitignore`：`build/`

`Makefile` 初版（后续任务只往里加规则，不改已有变量）：

```make
ZIG ?= $(shell command -v zig 2>/dev/null || echo $(HOME)/.local/opt/zig-x86_64-linux-0.17.1/zig)
WINCC := $(ZIG) cc -target x86_64-windows-gnu
CFLAGS := -std=c11 -O2 -Wall -Wextra -finput-charset=UTF-8 -Isrc

.PHONY: all test run clean
build:
	@mkdir -p build
build/test_logic.exe: tests/test_logic.c src/logic.c src/logic.h | build
	$(WINCC) $(CFLAGS) tests/test_logic.c src/logic.c -o $@
test: build/test_logic.exe
	./build/test_logic.exe
clean:
	rm -rf build
```

`src/logic.h` 写入上面 Interfaces 的常量、类型、全部函数声明（带 include guard `POMODORO_LOGIC_H`，`#include <stdbool.h> <stddef.h> <stdint.h>`）。`src/logic.c` 先写 4 个空实现（返回 0 等）以让测试能链接。

Run: `make test`
Expected: FAIL —— 测试进程打印若干 `FAIL line ...` 并以非零退出（make 报错）

- [ ] **Step 3: 实现 4 个基础函数**

`src/logic.c`：
- `logic_default_settings`：25 / 5 / 15 / 4、`ALERT_WINDOW`、`sound = true`
- `logic_clamp_settings`：工作 `[1,180]`、短休息 `[1,60]`、长休息 `[1,180]`、间隔 `[1,12]`，逐项钳制
- `logic_phase_duration_ms`：`(int64_t)分钟数 * 60000`，按 `phase` 取对应分钟
- `logic_format_mmss`：`ms <= 0` 输出 `"00:00"`；否则总秒数向上取整 `(ms + 999) / 1000`，`snprintf(out, 8, "%02d:%02d", sec / 60, sec % 60)`

- [ ] **Step 4: 运行测试确认通过**

Run: `make test`
Expected: `N checks, 0 failures`，退出码 0

- [ ] **Step 5: 提交**

```bash
git add .gitignore Makefile src/logic.h src/logic.c tests/test_logic.c docs/
git commit -m "feat: add pomodoro logic core foundation, build setup, and design docs"
```

---

### Task 2: 状态机——开始/暂停/继续/重置/倒计时结算

**Files:**
- Modify: `src/logic.c`, `tests/test_logic.c`

**Interfaces:**
- Consumes: Task 1 的 `logic.h` 类型与基础函数
- Produces: `logic_init`、`logic_start`、`logic_pause`、`logic_reset`、`logic_tick`、`logic_remaining_ms`（签名见 Task 1）
  - 语义：`logic_start` 在 IDLE 从整段时长开始、PAUSED 从 `remaining_ms` 继续、ALERTING 开始 `phase`（即下一段）、RUNNING 时无操作；`logic_reset` 任何状态回到 IDLE、`remaining_ms = 当前 phase 完整时长`、清除 snooze；`logic_tick` 在 RUNNING 且 `now >= deadline_ms` 时结算一次并返回 true（WORK 结算：`today_count++`、`cycle_progress++`、`phase = (cycle_progress >= long_break_every) ? PHASE_LONG_BREAK : PHASE_SHORT_BREAK`；SHORT_BREAK 结算：`phase = PHASE_WORK`；LONG_BREAK 结算：`cycle_progress = 0`、`phase = PHASE_WORK`；结算后 `state = STATE_ALERTING`、`snoozed = false`、`remaining_ms = 0`）；`logic_remaining_ms`：RUNNING 返回 `max(0, deadline - now)`，IDLE/PAUSED 返回 `remaining_ms`，ALERTING 返回 0

- [ ] **Step 1: 在 `tests/test_logic.c` 追加失败测试**

```c
static Pomodoro make_idle(int every) {
    Settings s; logic_default_settings(&s); s.long_break_every = every;
    Pomodoro p; logic_init(&p, &s, "2026-12-27");
    return p;
}

static void test_init_idle(void) {
    Pomodoro p = make_idle(4);
    CHECK(p.state == STATE_IDLE && p.phase == PHASE_WORK);
    CHECK(p.remaining_ms == MIN_MS(25));
    CHECK(p.cycle_progress == 0 && p.today_count == 0);
    CHECK(strcmp(p.today_date, "2026-12-27") == 0);
}

static void test_start_pause_resume(void) {
    Pomodoro p = make_idle(4);
    logic_pause(&p, 0);                       /* IDLE 时暂停无操作 */
    CHECK(p.state == STATE_IDLE);
    logic_start(&p, 10000);
    CHECK(p.state == STATE_RUNNING && p.deadline_ms == 10000 + MIN_MS(25));
    CHECK(logic_remaining_ms(&p, 10000) == MIN_MS(25));
    CHECK(logic_remaining_ms(&p, 10999) == MIN_MS(25) - 999);
    logic_start(&p, 10500);                   /* 运行中再次开始无操作 */
    CHECK(p.deadline_ms == 10000 + MIN_MS(25));
    logic_pause(&p, 70000);
    CHECK(p.state == STATE_PAUSED && p.remaining_ms == MIN_MS(25) - 60000);
    CHECK(logic_remaining_ms(&p, 999999) == MIN_MS(25) - 60000);
    logic_pause(&p, 80000);                   /* 暂停中再次暂停无操作 */
    CHECK(p.remaining_ms == MIN_MS(25) - 60000);
    logic_start(&p, 1000000);
    CHECK(p.state == STATE_RUNNING);
    CHECK(p.deadline_ms == 1000000 + MIN_MS(25) - 60000);
}

static void test_reset(void) {
    Pomodoro p = make_idle(4);
    logic_start(&p, 0); logic_pause(&p, 60000); logic_reset(&p);
    CHECK(p.state == STATE_IDLE && p.phase == PHASE_WORK);
    CHECK(p.remaining_ms == MIN_MS(25));
}

static void test_work_finish_short_break(void) {
    Pomodoro p = make_idle(4);
    logic_start(&p, 0);
    CHECK(!logic_tick(&p, MIN_MS(25) - 1));
    CHECK(p.state == STATE_RUNNING);
    CHECK(logic_tick(&p, MIN_MS(25)));
    CHECK(p.state == STATE_ALERTING && p.phase == PHASE_SHORT_BREAK);
    CHECK(p.today_count == 1 && p.cycle_progress == 1);
    CHECK(!logic_tick(&p, MIN_MS(25)));       /* 同一时刻不重复结算 */
    CHECK(p.today_count == 1 && p.cycle_progress == 1);
}

static void test_cycle_to_long_break_and_back(void) {
    Pomodoro p = make_idle(4);
    int64_t t = 0;
    for (int i = 1; i <= 3; i++) {
        logic_start(&p, t); t += MIN_MS(25);
        CHECK(logic_tick(&p, t));
        CHECK(p.phase == PHASE_SHORT_BREAK && p.cycle_progress == i);
        logic_start(&p, t); t += MIN_MS(5);
        CHECK(logic_tick(&p, t));
        CHECK(p.phase == PHASE_WORK && p.today_count == i);
    }
    logic_start(&p, t); t += MIN_MS(25);
    CHECK(logic_tick(&p, t));
    CHECK(p.phase == PHASE_LONG_BREAK && p.cycle_progress == 4);
    logic_start(&p, t); t += MIN_MS(15);
    CHECK(logic_tick(&p, t));
    CHECK(p.phase == PHASE_WORK && p.cycle_progress == 0 && p.today_count == 4);
}

static void test_overshoot_single_finish(void) {
    Pomodoro p = make_idle(4);
    logic_start(&p, 0);
    CHECK(logic_tick(&p, MIN_MS(25) * 3));    /* 睡眠唤醒后已远超截止时间 */
    CHECK(p.state == STATE_ALERTING && p.today_count == 1);
    CHECK(!logic_tick(&p, MIN_MS(25) * 4));
    CHECK(p.today_count == 1 && p.phase == PHASE_SHORT_BREAK);
}
```

并在 `main` 里调用这 6 个新测试。

- [ ] **Step 2: 运行确认失败**

Run: `make test`
Expected: FAIL（未定义符号链接错误，或断言失败）

- [ ] **Step 3: 在 `src/logic.c` 实现这 6 个函数**

`logic_init`：`p->settings = *s`（先 `logic_clamp_settings`）、`phase = PHASE_WORK`、`state = STATE_IDLE`、`remaining_ms = logic_phase_duration_ms(...)`、`deadline_ms = 0`、`snoozed = false`、`snooze_deadline_ms = 0`、`cycle_progress = 0`、`today_count = 0`、`today_date` 最多拷 10 字符并补 `'\0'`。

其余语义按 Interfaces 实现；`logic_tick` 先处理 RUNNING 到点，失败再返回 false。

- [ ] **Step 4: 运行测试确认通过**

Run: `make test`
Expected: `N checks, 0 failures`

- [ ] **Step 5: 提交**

```bash
git add src/logic.c tests/test_logic.c
git commit -m "feat: add pomodoro timer state machine core"
```

---

### Task 3: 状态机——提醒交互、跨天与设置应用

**Files:**
- Modify: `src/logic.c`, `tests/test_logic.c`

**Interfaces:**
- Consumes: Task 2 的状态机
- Produces（签名见 Task 1）：
  - `logic_snooze(p, now)`：仅 ALERTING 生效：`snoozed = true`、`snooze_deadline_ms = now + SNOOZE_MS`（可反复推迟）；`logic_tick` 在 ALERTING 且 `snoozed` 且 `now >= snooze_deadline_ms` 时置 `snoozed = false` 并返回 true（状态仍 ALERTING）
  - `logic_can_skip_break(p)`：`state == STATE_ALERTING && phase != PHASE_WORK`
  - `logic_skip_break(p)`：仅 `logic_can_skip_break` 为真时生效：若 `phase == PHASE_LONG_BREAK` 则 `cycle_progress = 0`；然后 `phase = PHASE_WORK`、`state = STATE_IDLE`、`snoozed = false`、`remaining_ms = 工作完整时长`
  - `logic_dismiss_alert(p)`：仅 ALERTING：`state = STATE_IDLE`（`phase` 保持为待开始下一段）、`snoozed = false`、`remaining_ms = 当前 phase 时长`
  - `logic_check_date(p, today)`：`today` 与 `p->today_date` 不同则更新日期、`today_count = 0`、`cycle_progress = 0` 并返回 true；不改变 `state`/`phase`/计时字段
  - `logic_set_settings(p, s)`：`p->settings = *s` 后钳制；`cycle_progress = min(cycle_progress, long_break_every)`；仅当 `state == STATE_IDLE` 时把 `remaining_ms` 更新为新 `phase` 时长
  - `logic_restore_state(p, saved_date, count, progress, today)`：拷日期、`today_count = max(0, count)`、`cycle_progress` 钳到 `[0, long_break_every]`，再调 `logic_check_date(p, today)`

- [ ] **Step 1: 在 `tests/test_logic.c` 追加失败测试**

```c
static Pomodoro finished_work(int every) {
    Pomodoro p = make_idle(every);
    logic_start(&p, 0);
    logic_tick(&p, MIN_MS(25));
    return p;                                    /* ALERTING，下一段是休息 */
}

static void test_snooze_and_realert(void) {
    Pomodoro p = finished_work(4);
    logic_snooze(&p, MIN_MS(25));
    CHECK(p.snoozed && p.snooze_deadline_ms == MIN_MS(25) + SNOOZE_MS);
    CHECK(!logic_tick(&p, p.snooze_deadline_ms - 1));
    CHECK(logic_tick(&p, p.snooze_deadline_ms));
    CHECK(!p.snoozed && p.state == STATE_ALERTING && p.phase == PHASE_SHORT_BREAK);
    CHECK(!logic_tick(&p, p.snooze_deadline_ms + 1));
    logic_snooze(&p, p.snooze_deadline_ms + 1);  /* 可再次推迟 */
    CHECK(p.snoozed);
}

static void test_snooze_requires_alerting(void) {
    Pomodoro p = make_idle(4);
    logic_snooze(&p, 0); CHECK(!p.snoozed);
    logic_start(&p, 0); logic_snooze(&p, 1000); CHECK(!p.snoozed);
}

static void test_skip_short_break(void) {
    Pomodoro p = finished_work(4);
    CHECK(logic_can_skip_break(&p));
    logic_skip_break(&p);
    CHECK(p.state == STATE_IDLE && p.phase == PHASE_WORK);
    CHECK(p.cycle_progress == 1 && p.today_count == 1);
    CHECK(p.remaining_ms == MIN_MS(25) && !p.snoozed);
}

static void test_skip_long_break_resets_progress(void) {
    Pomodoro p = make_idle(2);
    logic_start(&p, 0); logic_tick(&p, MIN_MS(25));   /* -> ALERTING 短休息 */
    CHECK(p.phase == PHASE_SHORT_BREAK);
    logic_start(&p, 0); logic_tick(&p, MIN_MS(5));    /* -> ALERTING 工作 */
    CHECK(p.phase == PHASE_WORK && p.state == STATE_ALERTING);
    logic_start(&p, 0); logic_tick(&p, MIN_MS(25));   /* 第 2 个番茄 -> 长休息 */
    CHECK(p.phase == PHASE_LONG_BREAK && p.cycle_progress == 2);
    logic_skip_break(&p);
    CHECK(p.state == STATE_IDLE && p.phase == PHASE_WORK && p.cycle_progress == 0);
    logic_start(&p, 0); logic_tick(&p, MIN_MS(25));
    CHECK(p.phase == PHASE_SHORT_BREAK);              /* 不再每段触发长休息 */
}

static void test_skip_break_guard(void) {
    Pomodoro p = make_idle(4);
    CHECK(!logic_can_skip_break(&p));
    logic_skip_break(&p);
    CHECK(p.state == STATE_IDLE && p.phase == PHASE_WORK);
    logic_start(&p, 0);
    logic_skip_break(&p);
    CHECK(p.state == STATE_RUNNING && p.phase == PHASE_WORK);
    logic_tick(&p, MIN_MS(25));
    logic_start(&p, 0); logic_tick(&p, MIN_MS(5));    /* ALERTING，下一段工作 */
    CHECK(!logic_can_skip_break(&p));
    logic_skip_break(&p);
    CHECK(p.state == STATE_ALERTING && p.phase == PHASE_WORK);
}

static void test_dismiss_alert(void) {
    Pomodoro p = finished_work(4);
    logic_snooze(&p, MIN_MS(25));
    logic_dismiss_alert(&p);
    CHECK(p.state == STATE_IDLE && p.phase == PHASE_SHORT_BREAK);
    CHECK(p.remaining_ms == MIN_MS(5) && !p.snoozed);
    CHECK(p.today_count == 1 && p.cycle_progress == 1);
}

static void test_check_date_resets_and_keeps_running(void) {
    Pomodoro p = make_idle(4);
    logic_start(&p, 0);
    logic_tick(&p, MIN_MS(25));                       /* 计数 1 */
    logic_start(&p, 1000);                            /* 正在短休息 */
    CHECK(!logic_check_date(&p, "2026-12-27"));
    CHECK(p.today_count == 1);
    CHECK(logic_check_date(&p, "2026-12-28"));
    CHECK(p.today_count == 0 && p.cycle_progress == 0);
    CHECK(strcmp(p.today_date, "2026-12-28") == 0);
    CHECK(p.state == STATE_RUNNING);                  /* 当前段不被打断 */
    logic_tick(&p, 1000 + MIN_MS(5));
    logic_start(&p, 0); logic_tick(&p, MIN_MS(25));
    CHECK(p.today_count == 1 && p.cycle_progress == 1);
}

static void test_set_settings(void) {
    Settings s; logic_default_settings(&s);
    Pomodoro p = make_idle(4);
    s.work_minutes = 40;
    logic_set_settings(&p, &s);
    CHECK(p.settings.work_minutes == 40 && p.remaining_ms == MIN_MS(40));
    logic_start(&p, 0);
    Settings t = s; t.work_minutes = 10;
    logic_set_settings(&p, &t);                       /* 运行中：剩余不变 */
    CHECK(p.settings.work_minutes == 10 && p.deadline_ms == MIN_MS(40));
    Pomodoro q = make_idle(4);
    q.cycle_progress = 3;
    Settings u; logic_default_settings(&u); u.long_break_every = 2;
    logic_set_settings(&q, &u);                       /* 间隔改小：进度钳制 */
    CHECK(q.cycle_progress == 2);
    Settings v = { 0, 0, 0, 0, ALERT_NOTIFICATION, false };
    logic_set_settings(&q, &v);                       /* 越界设置被钳制 */
    CHECK(q.settings.work_minutes == 1 && q.settings.long_break_every == 1);
    CHECK(q.cycle_progress <= 1);
}

static void test_restore_state(void) {
    Pomodoro p = make_idle(4);
    logic_restore_state(&p, "2026-12-27", 5, 3, "2026-12-27");
    CHECK(p.today_count == 5 && p.cycle_progress == 3);
    CHECK(strcmp(p.today_date, "2026-12-27") == 0);
    logic_restore_state(&p, "2026-12-27", 5, 9, "2026-12-27");
    CHECK(p.cycle_progress == 4 && p.today_count == 5);   /* 钳到间隔 */
    logic_restore_state(&p, "2026-12-27", 5, 3, "2026-12-28");
    CHECK(p.today_count == 0 && p.cycle_progress == 0);
    CHECK(strcmp(p.today_date, "2026-12-28") == 0);
    logic_restore_state(&p, "", -2, -1, "2026-12-28");
    CHECK(p.today_count == 0 && p.cycle_progress == 0);
}
```

并在 `main` 里调用这 9 个新测试。

- [ ] **Step 2: 运行确认失败**

Run: `make test`
Expected: FAIL

- [ ] **Step 3: 在 `src/logic.c` 实现这些函数**（语义与边界完全按 Interfaces；`logic_tick` 的 snooze 分支放在 RUNNING 分支之后）

- [ ] **Step 4: 运行测试确认通过**

Run: `make test`
Expected: `N checks, 0 failures`

- [ ] **Step 5: 提交**

```bash
git add src/logic.c tests/test_logic.c
git commit -m "feat: add alert actions, date rollover, and settings application"
```

---

### Task 4: ini 文本解析与序列化

**Files:**
- Modify: `src/logic.c`, `tests/test_logic.c`

**Interfaces:**
- Consumes: Task 1–3 的 `Settings`、`Pomodoro`
- Produces:
  - `logic_serialize_settings(s, buf, cap)`：输出精确文本（末尾换行），返回 `snprintf` 语义长度：
    ```
    [settings]
    work_minutes=25
    short_break_minutes=5
    long_break_minutes=15
    long_break_every=4
    alert_mode=window
    sound=1
    ```
    `alert_mode` 取 `window`/`notification`，`sound` 取 `1`/`0`
  - `logic_serialize_state(p, buf, cap)`：
    ```
    [state]
    today_date=2026-12-27
    today_count=2
    cycle_progress=1
    ```
  - `logic_parse_settings(s, ini_text)`：先 `logic_default_settings(s)`；按行解析（去 `\r`、去首尾空格/制表符、跳过空行与 `#`/`;` 注释、`[name]` 切换当前 section）；只认 `[settings]` 段内 6 个键，键与值两侧空白忽略；数字用 `strtol` 全串匹配，非数字/空/溢出忽略（保留默认），越界交给 `logic_clamp_settings`；`alert_mode` 仅 `window`/`notification` 生效；`sound` 仅 `0`/`1` 生效；未知键忽略；`ini_text == NULL` 等同空串；解析完调用 `logic_clamp_settings(s)`
  - `logic_parse_saved_state(ini_text, today_date, today_count, cycle_progress)`：先置默认 `""`/`0`/`0`；只认 `[state]` 段内键；`today_date` 仅当恰好 10 字符且形如 `YYYY-MM-DD`（4 数字 `-` 2 数字 `-` 2 数字）才接受；`today_count`、`cycle_progress` 非数字或负数为 0（上界由 `logic_restore_state` 钳制）

- [ ] **Step 1: 在 `tests/test_logic.c` 追加失败测试**

```c
static void test_serialize_settings_exact(void) {
    Settings s; logic_default_settings(&s);
    char buf[256];
    int n = logic_serialize_settings(&s, buf, sizeof buf);
    const char *want =
        "[settings]\nwork_minutes=25\nshort_break_minutes=5\nlong_break_minutes=15\n"
        "long_break_every=4\nalert_mode=window\nsound=1\n";
    CHECK(strcmp(buf, want) == 0 && n == (int)strlen(want));
}

static void test_serialize_settings_notification_silent(void) {
    Settings s = { 40, 7, 20, 3, ALERT_NOTIFICATION, false };
    char buf[256];
    logic_serialize_settings(&s, buf, sizeof buf);
    CHECK(strstr(buf, "work_minutes=40\n") != NULL);
    CHECK(strstr(buf, "alert_mode=notification\n") != NULL);
    CHECK(strstr(buf, "sound=0\n") != NULL);
}

static void test_parse_settings_roundtrip(void) {
    Settings in = { 40, 7, 20, 3, ALERT_NOTIFICATION, false }, out;
    char buf[256];
    logic_serialize_settings(&in, buf, sizeof buf);
    logic_parse_settings(&out, buf);
    CHECK(out.work_minutes == 40 && out.short_break_minutes == 7);
    CHECK(out.long_break_minutes == 20 && out.long_break_every == 3);
    CHECK(out.alert_mode == ALERT_NOTIFICATION && out.sound == false);
}

static void test_parse_settings_dirty(void) {
    Settings s;
    logic_parse_settings(&s, "");
    CHECK(s.work_minutes == 25 && s.alert_mode == ALERT_WINDOW && s.sound == true);
    const char *dirty =
        "garbage line\r\n"
        "[other]\r\nwork_minutes=99\r\n"
        "[settings]\r\n; comment\r\n"
        "work_minutes = 40 \r\n"
        "short_break_minutes=-3\r\n"
        "long_break_minutes=abc\r\n"
        "long_break_every=999\r\n"
        "alert_mode=bogus\r\n"
        "sound=yes\r\n"
        "unknown_key=1\r\n";
    logic_parse_settings(&s, dirty);
    CHECK(s.work_minutes == 40);
    CHECK(s.short_break_minutes == 1);
    CHECK(s.long_break_minutes == 15);
    CHECK(s.long_break_every == 12);
    CHECK(s.alert_mode == ALERT_WINDOW && s.sound == true);
}

static void test_parse_saved_state(void) {
    const char *text =
        "[settings]\nwork_minutes=50\n\n[state]\n"
        "today_date=2026-12-27\ntoday_count=3\ncycle_progress=2\n";
    char date[11]; int count = -1, prog = -1;
    logic_parse_saved_state(text, date, &count, &prog);
    CHECK(strcmp(date, "2026-12-27") == 0 && count == 3 && prog == 2);
    logic_parse_saved_state("", date, &count, &prog);
    CHECK(date[0] == '\0' && count == 0 && prog == 0);
    logic_parse_saved_state(
        "[state]\ntoday_date=2026-12-27\ntoday_count=-5\ncycle_progress=x\n",
        date, &count, &prog);
    CHECK(strcmp(date, "2026-12-27") == 0 && count == 0 && prog == 0);
    logic_parse_saved_state(
        "[state]\ntoday_date=2026-12-27\ntoday_count=1\ncycle_progress=-1\n",
        date, &count, &prog);
    CHECK(count == 1 && prog == 0);
    logic_parse_saved_state(
        "[state]\ntoday_date=bad\ntoday_count=2\ncycle_progress=1\n",
        date, &count, &prog);
    CHECK(date[0] == '\0');
}

static void test_serialize_state_exact(void) {
    Pomodoro p = make_idle(4);
    p.today_count = 2; p.cycle_progress = 1;
    char buf[256];
    int n = logic_serialize_state(&p, buf, sizeof buf);
    const char *want =
        "[state]\ntoday_date=2026-12-27\ntoday_count=2\ncycle_progress=1\n";
    CHECK(strcmp(buf, want) == 0 && n == (int)strlen(want));
}
```

并在 `main` 里调用这 6 个新测试。

- [ ] **Step 2: 运行确认失败**

Run: `make test`
Expected: FAIL

- [ ] **Step 3: 在 `src/logic.c` 实现解析与序列化**（行缓冲拷贝到 256 字节局部缓冲再处理；序列化用 `snprintf` 拼接并累加返回值）

- [ ] **Step 4: 运行测试确认通过**

Run: `make test`
Expected: `N checks, 0 failures`

- [ ] **Step 5: 提交**

```bash
git add src/logic.c tests/test_logic.c
git commit -m "feat: add ini settings and state parsing/serialization"
```

---

### Task 5: settings.c——%APPDATA% 读写

**Files:**
- Create: `src/settings.h`, `src/settings.c`, `tests/test_settings.c`
- Modify: `Makefile`（加 `build/test_settings.exe` 规则，`test` 目标追加运行它）

**Interfaces:**
- Consumes: `logic.h` 全部函数
- Produces:
  ```c
  bool settings_load(Pomodoro *p, const char *today);   /* 读 %APPDATA%\PomodoroTimer\settings.ini；成功返回 true，文件缺失/读失败返回 false */
  bool settings_save(const Pomodoro *p);                /* 写同一文件；成功 true，任何失败 false（不崩、静默） */
  ```
  - 路径：`GetEnvironmentVariableW(L"APPDATA", ...)`（长度上限 1024；缺失/空回退 `L"."`）拼 `\PomodoroTimer\settings.ini`
  - `settings_load`：读整文件（上限 64 KB）为 UTF-8 文本并补 `'\0'`；缺失时用空串。流程：`logic_default_settings` → `logic_parse_settings` → `logic_init(p, &s, today)` → `logic_parse_saved_state` → `logic_restore_state(p, date, count, progress, today)`。无论文件是否存在，`p` 都被初始化成合法状态
  - `settings_save`：`char buf[1024]`，先 `logic_serialize_settings` 再在同缓冲追加 `"\n"` 与 `logic_serialize_state`；`CreateDirectoryW` 建目录（忽略 `ERROR_ALREADY_EXISTS`）；`CreateFileW(CREATE_ALWAYS)` + `WriteFile` 写 UTF-8 字节（无 BOM）后关闭；任一步失败返回 false

- [ ] **Step 1: 创建 `tests/test_settings.c` 失败测试**

```c
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "logic.h"
#include "settings.h"

static int g_checks, g_failures;
static void check_impl(bool ok, const char *expr, int line) {
    g_checks++;
    if (!ok) { g_failures++; printf("FAIL line %d: %s\n", line, expr); }
}
#define CHECK(e) check_impl((e), #e, __LINE__)

static wchar_t g_root[MAX_PATH];

static void set_appdata(const wchar_t *sub) {       /* SetEnvironmentVariableW(L"APPDATA", g_root\sub) */
    wchar_t buf[MAX_PATH];
    swprintf(buf, MAX_PATH, L"%ls\\%ls", g_root, sub ? sub : L"");
    SetEnvironmentVariableW(L"APPDATA", buf);
}

static bool write_file_bytes(const wchar_t *rel, const char *data, DWORD len) { /* CreateFileW(CREATE_ALWAYS) + WriteFile */ }
static void remove_tree(void) { /* DeleteFileW 已知文件 + RemoveDirectoryW：PomodoroTimer\settings.ini、PomodoroTimer、子目录、g_root */ }

static void test_load_missing_defaults(void) {
    set_appdata(L"missing");
    Pomodoro p;
    CHECK(!settings_load(&p, "2026-12-27"));
    CHECK(p.state == STATE_IDLE && p.settings.work_minutes == 25);
    CHECK(strcmp(p.today_date, "2026-12-27") == 0);
}

static void test_roundtrip_and_day_change(void) {
    set_appdata(L"roundtrip");
    Pomodoro p;
    settings_load(&p, "2026-12-27");
    p.settings.work_minutes = 40; p.settings.short_break_minutes = 7;
    p.settings.long_break_minutes = 20; p.settings.long_break_every = 3;
    p.settings.alert_mode = ALERT_NOTIFICATION; p.settings.sound = false;
    p.today_count = 3; p.cycle_progress = 2;
    CHECK(settings_save(&p));
    Pomodoro q;
    CHECK(settings_load(&q, "2026-12-27"));
    CHECK(q.settings.work_minutes == 40 && q.settings.short_break_minutes == 7);
    CHECK(q.settings.long_break_minutes == 20 && q.settings.long_break_every == 3);
    CHECK(q.settings.alert_mode == ALERT_NOTIFICATION && q.settings.sound == false);
    CHECK(q.today_count == 3 && q.cycle_progress == 2);
    Pomodoro r;
    CHECK(settings_load(&r, "2026-12-28"));            /* 跨天恢复 → 状态归零、设置保留 */
    CHECK(r.today_count == 0 && r.cycle_progress == 0);
    CHECK(strcmp(r.today_date, "2026-12-28") == 0 && r.settings.work_minutes == 40);
}

static void test_unicode_and_space_path(void) {
    set_appdata(L"番茄 测试");
    Pomodoro p; settings_load(&p, "2026-12-27");
    p.settings.work_minutes = 44;
    CHECK(settings_save(&p));
    Pomodoro q;
    CHECK(settings_load(&q, "2026-12-27"));
    CHECK(q.settings.work_minutes == 44);
}

static void test_corrupt_file(void) {
    set_appdata(L"corrupt");
    /* 建目录 + 写入 "garbage\n[settings]\nwork_minutes=abc\n" 到 PomodoroTimer\settings.ini */
    Pomodoro p;
    settings_load(&p, "2026-12-27");
    CHECK(p.settings.work_minutes == 25 && p.state == STATE_IDLE);
}

static void test_save_failure(void) {
    set_appdata(L"fail");
    /* 建 g_root\fail 目录，并在其中创建一个名为 PomodoroTimer 的普通文件（让建目录失败） */
    Pomodoro p; settings_load(&p, "2026-12-27");
    CHECK(!settings_save(&p));
}

int main(void) {
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    swprintf(g_root, MAX_PATH, L"%lsPomodoroTimerTest-%llu", tmp,
             (unsigned long long)GetTickCount64());
    CreateDirectoryW(g_root, NULL);
    set_appdata(NULL);
    test_load_missing_defaults();
    test_roundtrip_and_day_change();
    test_unicode_and_space_path();
    test_corrupt_file();
    test_save_failure();
    remove_tree();
    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
```

（`write_file_bytes`、`remove_tree` 的具体实现自行补齐：`CreateDirectoryW` 建子目录，`CreateFileW`/`DeleteFileW`/`RemoveDirectoryW` 清理；每个测试前 `set_appdata(...)` 后先 `CreateDirectoryW` 目标子目录。注意 `test_save_failure` 里先在 `fail` 下建 `PomodoroTimer` 普通文件再调 `settings_save`。）

- [ ] **Step 2: 更新 `Makefile`，运行确认失败**

新增：
```make
build/test_settings.exe: tests/test_settings.c src/settings.c src/settings.h src/logic.c src/logic.h | build
	$(WINCC) $(CFLAGS) tests/test_settings.c src/settings.c src/logic.c -o $@
test: build/test_logic.exe build/test_settings.exe
	./build/test_logic.exe
	./build/test_settings.exe
```
Run: `make test`
Expected: FAIL（`src/settings.c` 不存在或未实现）

- [ ] **Step 3: 实现 `src/settings.h` 与 `src/settings.c`**（行为按 Interfaces；宽字符路径用固定 `wchar_t[MAX_PATH]` 缓冲）

- [ ] **Step 4: 运行测试确认通过**

Run: `make test`
Expected: 两个测试程序均输出 `N checks, 0 failures`

- [ ] **Step 5: 提交**

```bash
git add Makefile src/settings.h src/settings.c tests/test_settings.c
git commit -m "feat: add settings persistence in APPDATA"
```

---

### Task 6: 图标生成脚本与资源（清单、版本信息、资源编译）

**Files:**
- Create: `tools/make_icon.py`, `src/app.ico`（脚本生成并入库）, `src/app.manifest`, `src/app.rc`, `src/resource.h`
- Modify: `Makefile`（加 `build/app.res` 规则）

**Interfaces:**
- Produces:
  - `python3 tools/make_icon.py src/app.ico`：仅用 Python 标准库（`zlib`、`struct`、`math`），生成 16/32/48 三个尺寸、32 位 RGBA、PNG 压缩条目（ICO 头 + 目录项 + PNG 载荷）；图案：红色圆形番茄主体（`#E53935`）、左上高光（`#FF8A80`）、顶部绿色叶片与茎（`#43A047` / `#2E7D32`）、透明背景，4×4 超采样抗锯齿
  - `src/resource.h`：`IDI_APP 101` 加全部界面 ID：
    ```c
    #define IDM_SHOW_PANEL 1001
    #define IDM_TOGGLE     1002
    #define IDM_RESET      1003
    #define IDM_SETTINGS   1004
    #define IDM_EXIT       1005
    #define IDC_PANEL_TITLE    1101
    #define IDC_PANEL_STATE    1102
    #define IDC_PANEL_TIME     1103
    #define IDC_PANEL_PRIMARY  1104
    #define IDC_PANEL_RESET    1105
    #define IDC_PANEL_SNOOZE   1106
    #define IDC_PANEL_SKIP     1107
    #define IDC_PANEL_COUNT    1108
    #define IDC_PANEL_SETTINGS 1109
    #define IDC_PANEL_CLOSE    1110
    #define IDC_ALERT_TITLE    1201
    #define IDC_ALERT_SUBTITLE 1202
    #define IDC_ALERT_TIME     1203
    #define IDC_ALERT_PRIMARY  1204
    #define IDC_ALERT_SNOOZE   1205
    #define IDC_ALERT_SKIP     1206
    #define IDC_SET_WORK       1301
    #define IDC_SET_SHORT      1302
    #define IDC_SET_LONG       1303
    #define IDC_SET_EVERY      1304
    #define IDC_SET_MODE_WINDOW 1305
    #define IDC_SET_MODE_NOTIFY 1306
    #define IDC_SET_SOUND      1307
    #define IDC_SET_SAVE       1308
    #define IDC_SET_CANCEL     1309
    ```
  - `src/app.manifest`：`Microsoft.Windows.Common-Controls` 6.0.0.0 依赖、`dpiAwareness` `PerMonitorV2`、`dpiAware` `true/pm`、`supportedOS` Win10 GUID `{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}`
  - `src/app.rc`：
    ```rc
    #include "resource.h"
    IDI_APP ICON "app.ico"
    1 24 "app.manifest"
    1 VERSIONINFO
    FILEVERSION 1,0,0,0
    PRODUCTVERSION 1,0,0,0
    BEGIN
      BLOCK "StringFileInfo"
      BEGIN
        BLOCK "040904B0"
        BEGIN
          VALUE "FileDescription", "Pomodoro Timer"
          VALUE "FileVersion", "1.0.0.0"
          VALUE "InternalName", "PomodoroTimer"
          VALUE "OriginalFilename", "PomodoroTimer.exe"
          VALUE "ProductName", "Pomodoro Timer"
          VALUE "ProductVersion", "1.0.0.0"
        END
      END
      BLOCK "VarFileInfo"
      BEGIN
        VALUE "Translation", 0x409, 1200
      END
    END
    ```
    （若 `zig rc` 拒绝 VERSIONINFO 段，删掉该段只保留图标与清单两行）
  - Makefile 规则：
    ```make
    build/app.res: src/app.rc src/app.manifest src/app.ico src/resource.h | build
    	cd src && $(ZIG) rc app.rc ../build/app.res
    ```

- [ ] **Step 1: 写 `tools/make_icon.py` 并生成图标**

Run: `python3 tools/make_icon.py src/app.ico && file src/app.ico`
Expected: `file` 识别为 MS Windows icon resource，包含 3 个图标（16x16 / 32x32 / 48x48，PNG）

- [ ] **Step 2: 写 `src/resource.h`、`src/app.manifest`、`src/app.rc`，加 Makefile 规则并编译资源**

Run: `make build/app.res && ls -la build/app.res`
Expected: 生成 `build/app.res`（非空），`rc` 无报错

- [ ] **Step 3: 提交**

```bash
git add tools/make_icon.py src/app.ico src/app.manifest src/app.rc src/resource.h Makefile
git commit -m "feat: add tomato icon, manifest, and Windows resources"
```

---

### Task 7: 托盘外壳——单实例、托盘图标、面板窗口显示、退出

**Files:**
- Create: `src/main.c`
- Modify: `Makefile`（加 exe 与 `all`/`run` 规则）

**Interfaces:**
- Consumes: `logic.h`、`settings.h`、`resource.h`
- Produces（`main.c` 内部约定，Task 8–10 沿用）：
  - 常量：`PANEL_CLASS L"PomodoroPanelWnd"`、`ALERT_CLASS L"PomodoroAlertWnd"`、`SETTINGS_CLASS L"PomodoroSettingsWnd"`、`WM_APP_TRAY (WM_APP + 1)`、`WM_APP_SHOW_PANEL (WM_APP + 2)`、`TIMER_ID_TICK 1`、`TRAY_UID 1`
  - 全局状态：`static HINSTANCE g_hInst; static Pomodoro g_p; static HWND g_panel, g_alert, g_settings; static HICON g_hIcon; static NOTIFYICONDATAW g_nid; static UINT g_msgTaskbarCreated;`
  - 工具函数：`static void today_string(char out[11])`（`GetLocalTime` → `"%04d-%02d-%02d"`）；`static int S(HWND hwnd, int px)`（`MulDiv(px, GetDpiForWindow(hwnd), 96)`）
  - 托盘与面板：`static void tray_add(void)`、`static void tray_remove(void)`、`static void panel_show(void)`、`static void panel_hide(void)`、`static void handle_menu_command(UINT id)`、`static LRESULT CALLBACK panel_proc(...)`
  - 窗口过程 `panel_proc` 消息处理约定：
    - `WM_CREATE`：创建子控件；返回 0
    - `WM_APP_TRAY`：`LOWORD(lParam) == WM_LBUTTONUP` → `panel_show()`；`WM_RBUTTONUP` → 显示右键菜单（`TrackPopupMenu(..., TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY, ...)`，之后 `PostMessageW(hwnd, WM_NULL, 0, 0)`），返回值交给 `handle_menu_command`；`NIN_BALLOONUSERCLICK` → `panel_show()`；`NIN_BALLOONTIMEOUT` → 无操作
    - `WM_APP_SHOW_PANEL` → `panel_show()`
    - `g_msgTaskbarCreated` → `tray_add()`
    - `WM_ACTIVATE` 且 `LOWORD(wParam) == WA_INACTIVE` → `panel_hide()`
    - `WM_KEYDOWN` 且 `wParam == VK_ESCAPE` → `panel_hide()`
    - `WM_CLOSE` → `panel_hide()`（面板关闭不退出程序）
    - `WM_COMMAND`：`HIWORD(wParam) == BN_CLICKED` 时调 `handle_command(LOWORD(wParam))`；`HIWORD(wParam) == 0` 且 `LOWORD(wParam)` 在 1000–1999 → `handle_menu_command(LOWORD(wParam))`
    - `WM_DESTROY` → `PostQuitMessage(0)`
  - `panel_show` 定位：取光标所在显示器 `MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST)` 的 `rcWork`，面板放右下角（边距 `S(g_panel, 12)`），`SetWindowPos(HWND_TOPMOST, ..., SWP_SHOWWINDOW)` 后 `SetForegroundWindow`
  - 菜单项（本任务）：打开面板（`IDM_SHOW_PANEL`）、分隔线、退出（`IDM_EXIT`）
  - `WinMain`（实际入口 `wWinMain`）：读设置 `settings_load(&g_p, today)`；`CreateMutexW(NULL, FALSE, L"Local\\PomodoroTimerSingleton")`，若 `GetLastError() == ERROR_ALREADY_EXISTS` 则 `FindWindowW(PANEL_CLASS, NULL)` 后 `PostMessageW(existing, WM_APP_SHOW_PANEL, 0, 0)` 并返回 0；注册面板类（`hIcon = LoadIconW(g_hInst, MAKEINTRESOURCEW(IDI_APP))`，背景 `(HBRUSH)(COLOR_WINDOW+1)`，光标 `LoadCursorW(NULL, IDC_ARROW)`）；`CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, PANEL_CLASS, L"番茄钟", WS_POPUP, 0,0,0,0, NULL, NULL, g_hInst, NULL)`（不显示）；`RegisterWindowMessageW(L"TaskbarCreated")`；`tray_add()`（`cbSize`、`hWnd = g_panel`、`uID = TRAY_UID`、`uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP`、`uCallbackMessage = WM_APP_TRAY`、`hIcon = g_hIcon`、`szTip = L"番茄钟"`）；`NIM_ADD`；消息循环
  - `handle_menu_command` 本任务：`IDM_SHOW_PANEL` → `panel_show()`；`IDM_EXIT` → `tray_remove(); DestroyWindow(g_panel);`（`WM_DESTROY` 触发退出循环）
  - Makefile 追加：
    ```make
    all: build/PomodoroTimer.exe
    build/PomodoroTimer.exe: src/main.c src/logic.c src/settings.c build/app.res | build
    	$(WINCC) $(CFLAGS) -s -municode -Wl,--subsystem,windows \
    		src/main.c src/logic.c src/settings.c build/app.res \
    		-o $@ -luser32 -lgdi32 -lshell32 -lwinmm
    run: all
    	./build/PomodoroTimer.exe
    ```

- [ ] **Step 1: 写 `src/main.c`（本任务范围：空面板窗口、托盘、菜单打开/退出、单实例、TaskbarCreated），补 Makefile 规则并构建**

Run: `make && ls -la build/PomodoroTimer.exe`
Expected: 生成 exe，大小 < 500 KB

- [ ] **Step 2: 在 Windows 上验证运行与单实例**

Run（WSL 内）：
```bash
./build/PomodoroTimer.exe &
sleep 1
powershell.exe -NoProfile -Command "$p = Get-Process PomodoroTimer -ErrorAction SilentlyContinue; if ($p) { 'PID ' + $p.Id + ' WS ' + [int]($p.WorkingSet64/1KB) + ' KB' } else { 'NOT RUNNING' }"
./build/PomodoroTimer.exe; echo "second exit=$?"
powershell.exe -NoProfile -Command "(Get-Process PomodoroTimer -ErrorAction SilentlyContinue | Measure-Object).Count"
powershell.exe -NoProfile -Command "Stop-Process -Name PomodoroTimer -Force"
```
Expected: 第一个实例存活并给出工作集 KB（≤ 8 MB）；第二个实例立刻退出（exit=0）；进程数仍为 1；最后清理成功

- [ ] **Step 3: 验证中文宽字符串与图标资源进了 exe**

Run: `python3 -c "d=open('build/PomodoroTimer.exe','rb').read(); print('tip-utf16:', '番茄钟'.encode('utf-16le') in d)"`
Expected: `tip-utf16: True`

- [ ] **Step 4: 提交**

```bash
git add src/main.c Makefile
git commit -m "feat: add tray shell with single instance and panel window"
```

---

### Task 8: 控制面板界面、计时器与持久化（尚无提醒弹窗）

**Files:**
- Modify: `src/main.c`

**Interfaces:**
- Consumes: Task 7 的全局状态与 `panel_proc` 约定
- Produces（Task 9–10 沿用）：
  - `static void app_refresh(void)`：`today_string` → 若 `logic_check_date(&g_p, today)` 为真则 `app_persist()`；更新面板控件文本与可见性；调用 `app_sync_timer()`
  - `static void app_sync_timer(void)`：`need = (g_p.state == STATE_RUNNING) || (g_p.state == STATE_ALERTING && g_p.snoozed)`；`need` 时 `SetTimer(g_panel, TIMER_ID_TICK, 1000, NULL)`，否则 `KillTimer(g_panel, TIMER_ID_TICK)`
  - `static void app_persist(void)`：`settings_save(&g_p)`
  - `static void app_emit_alert(void)`：本任务先写空函数体（Task 9 实现）
  - `static void alert_hide(void)`：`if (g_alert) ShowWindow(g_alert, SW_HIDE);`（Task 9 建窗口，这里先按空指针安全处理）
  - `static void handle_command(UINT id)`：统一处理面板/菜单/（后续）提醒窗命令
  - `static void panel_layout(void)`：按 `S(g_panel, ...)` 摆放子控件（尺寸布局由实现者定，满足以下控件齐全、不重叠、DPI 缩放）
- 面板控件（`WM_CREATE` 一次性创建，全部为 `STATIC`/`BUTTON` 子控件，字体在 Task 11 统一设置）：
  - `IDC_PANEL_TITLE` 文本「番茄钟」
  - `IDC_PANEL_CLOSE` 按钮「收起」→ `panel_hide()`
  - `IDC_PANEL_STATE` 状态文本：IDLE「准备开始：工作 / 短休息 / 长休息」；RUNNING「工作中 / 短休息中 / 长休息中」；PAUSED「已暂停」；ALERTING snoozed 时「时间到（提醒已推迟）」否则「时间到」
  - `IDC_PANEL_TIME` 大号时间：ALERTING 显示下一段完整时长 `logic_format_mmss(logic_phase_duration_ms(...))`，否则 `logic_format_mmss(logic_remaining_ms(&g_p, now))`
  - `IDC_PANEL_PRIMARY` 主按钮文字：IDLE/ALERTING → `g_p.phase == PHASE_WORK ? L"开始工作" : L"开始休息"`；RUNNING → L"暂停"；PAUSED → L"继续"；点击：RUNNING → `logic_pause(&g_p, now)`，其余 → `logic_start(&g_p, now)`，之后 `app_refresh()`
  - `IDC_PANEL_RESET`「重置」→ `logic_reset(&g_p); app_refresh();`
  - `IDC_PANEL_SNOOZE`「+5 分钟」：仅 `state == STATE_ALERTING` 可见；点击 → `logic_snooze(&g_p, now); alert_hide(); app_refresh();`
  - `IDC_PANEL_SKIP`「跳过休息」：仅 `logic_can_skip_break(&g_p)` 可见；点击 → `app_handle_skip()`：记下 `was_long = (g_p.phase == PHASE_LONG_BREAK)`，`logic_skip_break(&g_p)`，若 `was_long` 则 `app_persist()`，`alert_hide(); app_refresh();`
  - `IDC_PANEL_COUNT`「今日完成 ●●○○ N 个番茄」：圆点数 = `min(cycle_progress, long_break_every)` 实心 `●`，其余 `○`，`N = today_count`
  - 右键菜单加入：开始·暂停（`IDM_TOGGLE` → 同主按钮）、重置（`IDM_RESET` → 同重置）
- `panel_proc` 新增：`WM_TIMER`（`wParam == TIMER_ID_TICK`）：`now = GetTickCount64()`；`today_string` + `logic_check_date` 为真则 `app_persist()`；`if (logic_tick(&g_p, now)) { app_persist(); app_emit_alert(); }`；`app_refresh()`
- `panel_show()`：先 `app_refresh()` 再显示，确保每次显示都刷新与查跨天

- [ ] **Step 1: 修改 `src/main.c` 实现上述面板控件、命令处理、定时器、刷新/持久化，构建**

Run: `make`
Expected: 构建成功，无警告错误

- [ ] **Step 2: 自动验证面板交互**

Run（WSL 内，PowerShell 调 P/Invoke `FindWindowW` / `PostMessageW` / `GetDlgItem` / `SendMessageW`）：
```bash
./build/PomodoroTimer.exe &
sleep 1
powershell.exe -NoProfile -Command @'
Add-Type @"
using System; using System.Runtime.InteropServices; using System.Text;
public class W { [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowW(string c, string t);
[DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
[DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr h, int id);
[DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, StringBuilder l); }
"@
$h = [W]::FindWindowW("PomodoroPanelWnd", $null)
[W]::PostMessageW($h, 0x111, [IntPtr]1104, [IntPtr]0) | Out-Null   # 点主按钮=开始
Start-Sleep -Milliseconds 1300
$sb = New-Object System.Text.StringBuilder 64
[W]::SendMessageW([W]::GetDlgItem($h, 1103), 0x000D, [IntPtr]64, $sb) | Out-Null  # WM_GETTEXT
"TIME=" + $sb.ToString()
'@
powershell.exe -NoProfile -Command "Stop-Process -Name PomodoroTimer -Force"
```
Expected: `TIME=24:59` 或 `TIME=24:58`（已开始倒计时，且每秒刷新）

- [ ] **Step 3: 提交**

```bash
git add src/main.c
git commit -m "feat: add control panel UI, timer loop, and state persistence"
```

---

### Task 9: 到点提醒——置顶窗口、系统通知、提示音

**Files:**
- Modify: `src/main.c`

**Interfaces:**
- Consumes: Task 8 的 `app_refresh`、`app_sync_timer`、`app_persist`、`alert_hide`、`handle_command`
- Produces:
  - 提醒窗口（类 `ALERT_CLASS`，样式 `WS_POPUP | WS_CAPTION | WS_SYSMENU`，扩展样式 `WS_EX_TOPMOST | WS_EX_TOOLWINDOW`，标题「番茄钟」），`WM_CREATE` 创建：`IDC_ALERT_TITLE`、`IDC_ALERT_SUBTITLE`、`IDC_ALERT_TIME`（大号）、`IDC_ALERT_PRIMARY`、`IDC_ALERT_SNOOZE`（「+5 分钟」）、`IDC_ALERT_SKIP`（「跳过休息」）
  - `static void alert_show(void)`：按 `g_p`（此时 `phase` = 下一段）填内容：
    - 下一段是休息（`PHASE_SHORT_BREAK`/`PHASE_LONG_BREAK`）：标题「工作结束」；副标题 短休「休息 %d 分钟」/ 长休「长休息 %d 分钟」；主按钮「开始休息」；`IDC_ALERT_SKIP` 可见
    - 下一段是 `PHASE_WORK`：标题「休息结束」；副标题「开始工作」；主按钮「开始工作」；`IDC_ALERT_SKIP` 隐藏
    - `IDC_ALERT_TIME` = 下一段完整时长 `logic_format_mmss(logic_phase_duration_ms(...))`
    - 居中于光标所在显示器 `rcWork`；`ShowWindow(SW_SHOWNORMAL)`；`SetWindowPos(g_alert, HWND_TOPMOST, ...)`；抢焦点：`GetWindowThreadProcessId(GetForegroundWindow(), NULL)` 与当前线程 `AttachThreadInput(TRUE)` → `BringWindowToTop(g_alert)` → `SetForegroundWindow(g_alert)` → `SetFocus(g_alert)` → `AttachThreadInput(FALSE)`；若 `GetForegroundWindow() != g_alert` → `FlashWindowEx`（`FLASHW_ALL | FLASHW_TIMERNOFG`）
  - `alert_proc`：`WM_CLOSE` → `logic_dismiss_alert(&g_p); alert_hide(); app_refresh();`；`WM_COMMAND` BN_CLICKED：主按钮 → `logic_start(&g_p, now); alert_hide(); app_refresh();`；`WM_DESTROY` → `g_alert = NULL`（不退出程序）
  - `static void notify_alert(void)`：`NOTIFYICONDATAW nid = g_nid; nid.uFlags = NIF_INFO;` 标题「番茄钟」；正文：下一段是休息 → `L"工作结束，休息 %d 分钟"`（短休）或 `L"工作结束，长休息 %d 分钟"`（长休）；下一段工作 → `L"休息结束，开始工作"`；`nid.dwInfoFlags = NIIF_INFO | NIIF_NOSOUND;` 调 `Shell_NotifyIconW(NIM_MODIFY, &nid)`（每次只发一条）
  - `app_emit_alert()` 实现：`if (g_p.settings.sound) PlaySoundW(L"SystemNotification", NULL, SND_ALIAS | SND_ASYNC | SND_NODEFAULT);` 然后 `g_p.settings.alert_mode == ALERT_WINDOW ? alert_show() : notify_alert();`
  - `handle_command` 覆盖 `IDC_PANEL_SNOOZE`/`IDC_PANEL_SKIP`/`IDC_ALERT_PRIMARY`/`IDC_ALERT_SNOOZE`/`IDC_ALERT_SKIP`（`handle_command` 对两个窗口通用）；`WinMain` 注册 `ALERT_CLASS` 并创建（隐藏）`g_alert = CreateWindowExW(..., ALERT_CLASS, L"番茄钟", WS_POPUP | WS_CAPTION | WS_SYSMENU, ...)`
  - 托盘回调 `NIN_BALLOONUSERCLICK` → `panel_show()`（Task 7 已接）；`NIN_BALLOONTIMEOUT` 不改变状态

- [ ] **Step 1: 修改 `src/main.c` 实现提醒窗口、通知与提示音，构建**

Run: `make`
Expected: 构建成功

- [ ] **Step 2: 自动验证 1 分钟工作到点弹窗（置顶窗口模式）**

Run（在 PowerShell 侧设置临时 `APPDATA`，子进程继承；用 `wslpath -w build/PomodoroTimer.exe` 得到 exe 路径）：
```bash
powershell.exe -NoProfile -Command @'
Add-Type @"
using System; using System.Runtime.InteropServices; using System.IO;
public class W2 { [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowW(string c, string t);
[DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
[DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h); }
"@
$tmp = Join-Path $env:TEMP ("PomodoroTimerSmoke-" + [DateTime]::Now.Ticks)
New-Item -ItemType Directory -Force -Path (Join-Path $tmp "PomodoroTimer") | Out-Null
Set-Content -Path (Join-Path $tmp "PomodoroTimer\settings.ini") -Encoding ascii -Value "[settings]`nwork_minutes=1`nshort_break_minutes=1`nlong_break_minutes=1`nlong_break_every=2`nalert_mode=window`nsound=0"
$env:APPDATA = $tmp
$exe = (wslpath -w build/PomodoroTimer.exe).Trim()
Start-Process -FilePath $exe | Out-Null
Start-Sleep -Seconds 1
$h = [W2]::FindWindowW("PomodoroPanelWnd", $null)
[W2]::PostMessageW($h, 0x111, [IntPtr]1104, [IntPtr]0) | Out-Null
Start-Sleep -Seconds 64
$alert = [W2]::FindWindowW("PomodoroAlertWnd", $null)
"ALERT_FOUND=" + ($alert -ne [IntPtr]::Zero)
if ($alert -ne [IntPtr]::Zero) {
  "ALERT_VISIBLE=" + [W2]::IsWindowVisible($alert)
  [W2]::PostMessageW($alert, 0x111, [IntPtr]1204, [IntPtr]0) | Out-Null
  Start-Sleep -Milliseconds 500
  "ALERT_VISIBLE_AFTER_CLICK=" + [W2]::IsWindowVisible($alert)
}
Get-Process PomodoroTimer -ErrorAction SilentlyContinue | Stop-Process -Force
Remove-Item -Recurse -Force $tmp
'@
```
Expected: `ALERT_FOUND=True`、`ALERT_VISIBLE=True`、`ALERT_VISIBLE_AFTER_CLICK=False`

- [ ] **Step 3: 提交**

```bash
git add src/main.c
git commit -m "feat: add topmost alert window, system notification, and sound"
```

---

### Task 10: 设置窗口

**Files:**
- Modify: `src/main.c`

**Interfaces:**
- Consumes: Task 8/9 的 `app_refresh`、`handle_command`、`handle_menu_command`
- Produces:
  - 设置窗口（类 `SETTINGS_CLASS`，`WS_POPUP | WS_CAPTION | WS_SYSMENU`，标题「设置」，`WS_EX_TOOLWINDOW`），`WM_CREATE` 创建：4 个 `EDIT`（`ES_NUMBER | ES_AUTOHSCROLL`，ID `IDC_SET_WORK`/`IDC_SET_SHORT`/`IDC_SET_LONG`/`IDC_SET_EVERY`）+ 各自 `STATIC` 标签「工作时长（分钟）」「短休息时长（分钟）」「长休息时长（分钟）」「长休息间隔（每几个番茄）」；单选 `IDC_SET_MODE_WINDOW`「醒目置顶窗口」（`BS_AUTORADIOBUTTON | WS_GROUP`）与 `IDC_SET_MODE_NOTIFY`「系统通知」（`BS_AUTORADIOBUTTON`）；复选 `IDC_SET_SOUND`「提示音」（`BS_AUTOCHECKBOX`）；`IDC_SET_SAVE`「保存」（`BS_DEFPUSHBUTTON`）、`IDC_SET_CANCEL`「取消」
  - `static void show_settings(void)`：已打开则仅置前；否则填入当前值（`SetWindowTextW` 数字 / `CheckRadioButton` / `SendMessageW(BM_SETCHECK)`）、居中于光标显示器、`ShowWindow` + `SetForegroundWindow`
  - 保存逻辑：新建 `Settings ns = g_p.settings`；对 4 个数字框 `GetWindowTextW` + `wcstol`：若没有任何数字字符（非法/空）保留 `ns` 原值（即当前设置），否则取解析值；`logic_clamp_settings(&ns)`；提醒方式按 `IsDlgButtonChecked(..., IDC_SET_MODE_NOTIFY) == BST_CHECKED ? ALERT_NOTIFICATION : ALERT_WINDOW`；提示音 `== BST_CHECKED`；`logic_set_settings(&g_p, &ns); app_persist(); ShowWindow(g_settings, SW_HIDE); app_refresh();`
  - 取消 / `WM_CLOSE` / X：隐藏不保存；`WM_DESTROY` → `g_settings = NULL`
  - 菜单与面板入口：`handle_menu_command` 加 `IDM_SETTINGS` → `show_settings()`；面板 `WM_CREATE` 增加按钮 `IDC_PANEL_SETTINGS`「设置」→ `show_settings()`（位置由 `panel_layout` 安排）；`handle_command` 覆盖 `IDC_SET_SAVE`（保存逻辑）、`IDC_SET_CANCEL`（隐藏）
  - `WinMain` 注册 `SETTINGS_CLASS` 并创建隐藏 `g_settings`

- [ ] **Step 1: 修改 `src/main.c` 实现设置窗口，构建**

Run: `make`
Expected: 构建成功

- [ ] **Step 2: 自动验证设置窗口打开与取消**

Run：启动程序后 `PostMessageW(panel, WM_COMMAND, IDM_SETTINGS(1004), 0)`，`FindWindowW("PomodoroSettingsWnd", NULL)` 非空且 `IsWindowVisible` 为真；再 `PostMessageW(settings, WM_COMMAND, IDC_SET_CANCEL(1309), 0)`，`IsWindowVisible` 为假；配置文件未被改写
Expected: 全部符合

- [ ] **Step 3: 提交**

```bash
git add src/main.c
git commit -m "feat: add settings dialog with validation and persistence"
```

---

### Task 11: 收尾——DPI/字体、冒烟脚本、实测指标、README

**Files:**
- Create: `tools/smoke.ps1`, `README.md`
- Modify: `src/main.c`

**Interfaces:**
- Consumes: 全部先前任务
- Produces:
  - 字体与 DPI（`src/main.c`）：`static HFONT make_ui_font(UINT dpi)`（`SystemParametersInfoW(SPI_GETNONCLIENTMETRICS)` 取 `lfMessageFont`，高度按 dpi 缩放）；`static HFONT make_big_font(UINT dpi)`（`Segoe UI`，高度 `MulDiv(34, dpi, 96)`，`FW_SEMIBOLD`）；每个窗口在 `WM_CREATE` 按其 `GetDpiForWindow` 建字体并 `WM_SETFONT` 给子控件；处理 `WM_DPICHANGED`：用建议矩形 `SetWindowPos`、删旧字体重建、重设控件字体、调用该窗口的 layout；`WM_DESTROY` 删字体。大小一律经 `S(hwnd, px)`
  - `tools/smoke.ps1`（在 Windows PowerShell 5.1 下运行，`powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\smoke.ps1 -ExePath <winpath>\PomodoroTimer.exe`），P/Invoke `FindWindowW`、`FindWindowExW`、`PostMessageW`、`SendMessageW`、`IsWindowVisible`、`GetWindowLongPtrW`、`GetForegroundWindow`；断言并输出 PASS/FAIL（失败退出码非 0）：
    1. 用临时目录作 `APPDATA`（`$env:APPDATA = $tmp`），写入 1 分钟各段、`long_break_every=2`、`alert_mode=window`、`sound=0` 的 `settings.ini`
    2. 启动 exe 并计时：轮询 `FindWindowW("PomodoroPanelWnd")` 直到找到，记录 `startup_ms`；断言 `startup_ms <= 200`
    3. 进程工作集 `WorkingSet64` 断言 `<= 8 MB`，输出 exe 大小（断言 `<= 500 KB`）
    4. 再启动一个实例：等待 1 秒后断言进程数仍为 1 且第二个进程已退出
    5. 向面板 `PostMessageW(WM_COMMAND, 1104, 0)` 开始工作；1.2 秒后读 `GetDlgItem(panel, 1103)` 文本，断言匹配 `^00:5\d$`（倒计时进行中）
    6. 最多等 70 秒直到 `FindWindowW("PomodoroAlertWnd")` 非 0；断言 `IsWindowVisible` 为真、`GetWindowLongPtrW(alert, GWL_EXSTYLE) & WS_EX_TOPMOST` 非 0、`GetForegroundWindow() == alert`
    7. 点提醒窗主按钮（`WM_COMMAND 1204`），断言提醒窗变为不可见
    8. 向面板发 `WM_COMMAND 1004`（设置），断言 `SETTINGS_CLASS` 窗口可见；发 `WM_COMMAND 1309`（取消），断言隐藏
    9. `Stop-Process` 清理并删除临时目录，打印各项数值（startup_ms、WorkingSetKB、exe bytes）和总 PASS/FAIL
  - `README.md`：功能简介、使用说明（托盘左键/右键、两种提醒方式、快捷键式操作、设置项）、构建（Zig 工具链路径与 `make`/`make test`/`make run`）、实测指标表（exe 大小、启动到面板窗口创建 ms、常驻工作集 KB/私有内存 KB——从 `smoke.ps1` 输出抄录）、测试（`make test` + `smoke.ps1`）、已知限制（专注助手/通知关闭可能拦截通知；睡眠期间计时继续流逝；仅 Win10/11 x64）

- [ ] **Step 1: 在 `src/main.c` 加入字体与 DPI 处理（UI 字体 + 大号字体 + `WM_DPICHANGED`），构建并确认三个窗口正常显示**

Run: `make`
Expected: 构建成功；运行程序打开面板/提醒窗/设置窗文字可读、不重叠（可用截图或脚本确认窗口存在）

- [ ] **Step 2: 写 `tools/smoke.ps1` 并运行全部断言**

Run: `powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$(wslpath -w tools/smoke.ps1)" -ExePath "$(wslpath -w build/PomodoroTimer.exe)"`
Expected: 所有断言 PASS，退出码 0；记录 startup_ms、WorkingSetKB、exe 大小

- [ ] **Step 3: 跑完整单元测试**

Run: `make test`
Expected: 两个测试程序均 `N checks, 0 failures`

- [ ] **Step 4: 写 `README.md`，填入实测指标；确认目标（exe ≤ 500 KB、启动 ≤ 200 ms、工作集 ≤ 8 MB）达成，未达成则先排查再继续**

- [ ] **Step 5: 提交**

```bash
git add src/main.c tools/smoke.ps1 README.md
git commit -m "feat: add DPI-aware fonts, smoke test script, and README"
```

---

## 完成后的手动确认清单（交给用户）

- 托盘出现静态番茄图标，悬停只显示「番茄钟」，不显示剩余时间；空闲时任务栏和 Alt+Tab 无该程序
- 左键托盘弹出面板（右下角），点别处/Esc 自动收起；右键菜单各项可用
- 开始 → 暂停 → 继续 → 重置；1 分钟工作结束后弹出置顶提醒窗并抢到焦点；点「+5 分钟」5 分钟后再次提醒；「跳过休息」回到待命；工作结束后 X 关闭后仍可从面板开始休息
- 设置里切到「系统通知」：到点弹系统 toast，关闭提示音时完全无声；点通知打开面板；通知超时后状态仍为时间到
- 设置修改保存后重启程序保留；今日完成数跨重启保留、跨天归零
- 任务管理器结束 explorer.exe（或在任务管理器重启资源管理器）后托盘图标自动恢复
- 重复启动 exe 只打开已有程序的面板，不产生第二个进程
