# M7.11 命令行调试入口 实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 让 M7 的三条开启路径（overdraw 视图、线框、计时 HUD）能从命令行复现，从而进入离屏回归；并把三个计时口径（`T` 段/整帧 ms/`--bench` total）在 `--help` 与 README 说清。

**Architecture:** 旗标解析全部留在不含 Win32 的 TU（`view_mode.cpp` 的 `parseViewMode` + `cmdline.cpp` 的选项校验），`main.cpp` 只把 `AppOptions` 落到既有的四个全局初值；`--timing` 在离屏走 stdout 而不画进像素（否则同一命令两次跑出的 BMP 不同，"可逐字节回归"这个立身理由自己先失效）。

**Tech Stack:** C++20；CMake + MSVC（主路径）/ MSYS2 g++（次路径）；自建 harness（只有 `SR_TEST`/`SR_ASSERT`/`SR_ASSERT_FALSE`/`SR_ASSERT_NEAR`/`SR_ASSERT_EQ` 五个宏，且 `SR_ASSERT_EQ` 只吃整型/枚举——比字符串用 `SR_ASSERT(a == b)`）；CTest。

**Spec:** [`docs/superpowers/specs/2026-11-29-soft-raster-m7.11-cli-flags-design.md`](../specs/2026-11-29-soft-raster-m7.11-cli-flags-design.md) —— §2 目标/非目标/反目标、§4 方案（含 W1 的 `--timing` 取舍）、§5 验收全部权威。上游是 M7 设计 `2026-11-28-soft-raster-m7-interaction-design.md`（其 §8 Q2 裁定 `B` 只作用程序立方体，本计划原样继承）。

## Global Constraints

- **锚不许破**：不加新旗标时离屏帧必须仍是 `4d988faaa4e2541e85ed5e6a2f7ee214`；三条 golden md5 必须仍是 `e3b881c12c47aa8fc61d045152af3862`（m3）/ `1f767a114a49d38c454448eec4465d51`（m4）/ `7ffdeca771d7cc41a4c60fbb7a347bfc`（m6lit）。**不新增、不重生成任何参考图**（纪律 ④）。
- **W1（已定）**：`--timing` 在离屏**不画进像素**，改为 stdout 一行；`renderFrame` 的第 4 行条件变成 `if (g_showTiming && !opts.offscreen)`。代价与理由见 spec §4.1。
- **反目标：休眠旗标**。每个新选项必须有可见消费者 + 断言（现役教材：`input.h` 的 `windowResized` 有声明、从不赋值也从不读，499 条用例全绿）。
- **反目标：与 golden 入口混用**。`--view/--wireframe/--backfaces/--timing` 与 `--golden-write*` / `--emit-checker-tga` **互斥**，冲突即报错——golden 路径走 `renderGoldenScene*` 函数，**根本不读 `g_viewMode`**，静默忽略比报错危险得多（Ruling 38 同因）。
- **C4**：`<windows.h>` 只在 `src/app/`；`parseViewMode` 进 `view_mode.cpp`（该 TU 已被 tests 链接，M6.5 先例）。
- **`parseViewMode` 与 `parseShadeMode` 必须不同形**：后者"非法值回默认"（`scene.cpp:163-168`），前者"非法值必须报错"——CLI 上静默回退意味着"回归跑的是 COLOR 而你以为在测 OVERDRW"。注释里写这条区别。
- **两套名字不许合并**：输入名是 `color` / `depth` / `gray` / `normal` / `overdraw`（小写、全称；报错文案里连写的形式一律用竖线分隔 `color|depth|gray|normal|overdraw`，那串是**契约**、测试断言它），HUD 显示名是 `COLOR/DEPTH/GRAY/NORMAL/OVERDRW`（大写、`OVERDRW` 是 7 字符的位图字体宽度预算）。复用 `planView(...).name` 当输入接口会把显示契约变成 CLI 契约。
- **零警告地板**：MSVC `/W4 /utf-8`、GNU `-Wall -Wextra -ffp-contract=off`。
- **行数中性**：改既有注释时保持行数（`docs/guide` 对 `main.cpp` 有 **31 处出现 / 29 个不同的 (文件:行号) 对**，口径 `docs/guide/*.md`、`src/app/` 前缀与裸文件名两种写法都计入，命令 `grep -o 'main\.cpp:[0-9]\+' docs/guide/*.md | wc -l`（对数再 `| sort -u`）；`docs/notes/` 另有 **18 处**（`cf843a8` 上实测快照，口径含 `tests/main.cpp` 的同名命中、已计入；该数随 notes 追加而增长，只作参考、判据是命令本身：`grep -rho 'main\.cpp:[0-9][0-9,-]*' docs/notes/ | wc -l`）。旧值"34 条"不可复现、修复波首稿的"17 处"也被自身追加作废（微型补波改正），计数教训见 notes 的 M7.11 待办小节；对 `cmdline.cpp` 有若干 `file:line` 引用）。加代码不可避免地理赔不了 ⇒ 收尾任务统一重锚。
- **用例数口径 = 测试二进制打印的执行条数**（起点 **505**）。
- **新文件**：本计划**不新建任何文件**，所以 `CMakeLists.txt` 不该出现在 diff 里。
  - **终审修复波放宽（主控裁定 2026-11-30）**：唯一例外是 `scripts/verify-m711-debug-flags.sh`——旗标生效性证据原只活在 gitignored 报告里，不补这条可重跑的关系校验，M8 的后端一致性工作就没有任何 debug 视图守卫；脚本走黑盒 CLI 断言、不接入 CMake/CTest，`CMakeLists.txt` 仍不进 diff。
- **验证纪律四条**：① 每个新测试配变异验证，**abort 不算证据**；② 构建失败时绝不读测试结果（规程 A 已内置）；③ Release 一律 `--clean-first`；④ 生成 golden 前必须产品方肉眼验收（本计划不生成）。
- **一个文件同一时刻只有一个代理在写**；代理声称交付时先确认文件真在盘上。

## Review Focus

规格里隐含、但没有一条快乐路径测试会抓到的五类失败。每行有归属任务与具名测试：

1. **`--view` 与 golden 入口共存 ⇒ 视图被静默忽略**：用户以为在回归 OVERDRW，实际跑的是 golden 场景（它不读 `g_viewMode`），症状是"重新生成基准图之后一切正常"。合理期待：这条组合**报错**而不是忽略。⇒ **Task 2 的 `cmdline_rejects_debug_flags_with_golden_entries`**。
2. **`--timing` 若画进离屏像素 ⇒ 同一命令两次跑出不同 BMP**：那会让"可逐字节回归"这个本里程碑的存在理由失效，而且失败方式是"偶发不一致"，最难归因。合理期待：带不带 `--timing` 的离屏 BMP **逐字节相同**，计时数字出现在 stdout。⇒ **Task 3 的两次跑 md5 相等 + 与不带旗标的那次也相等**。
3. **非法 `--view` 值静默回默认**：回归跑了 COLOR 却被当成 OVERDRW 记录。合理期待：报错且列出可取值。⇒ **Task 2 的 `cmdline_rejects_unknown_view`**（含文案断言）。
4. **`--view color`（显式默认值）被当成"未指定"**：任何用"值 == 默认值"判断存在性的写法都会犯这个错，后果是 §2 的互斥守卫与"旗标真生效"断言双双失效。合理期待：显式给 `color` 与不给是**可区分**的。⇒ **Task 2 的 `cmdline_distinguishes_explicit_default_view`**（`viewGiven` 字段）。
5. **`--backfaces` 带 `--obj` 时不产生画面变化**：`g_showBackfaces` 只被 fallback-cube 分支读（`main.cpp:203`），带模型时它是 no-op——这是设计 §8 Q2 的裁定，不是 bug。合理期待：**文档说清 + 有一条断言把这个"故意无变化"钉住**，否则将来会有人"修好"它从而违反裁定。⇒ **Task 3 的 `--obj` 下带/不带 `--backfaces` 逐字节相同** + `--help` 文案。

---

## 文件结构

**修改（无新建）**

| 文件 | 责任 | 行数 |
|---|---|---|
| `src/app/view_mode.h` / `.cpp` | 新增 `parseViewMode`：CLI 输入名 ↔ `ViewMode` 的唯一映射（不含 Win32、被 tests 链接） | 36 / 29 |
| `src/app/cmdline.h` | `AppOptions` 加 5 个字段（`view`/`viewGiven`/`wireframe`/`backfaces`/`timing`） | 83 |
| `src/app/cmdline.cpp` | 四个旗标的解析、非法值报错、与 golden 入口互斥、`usageString()`（`:323` 起）新增条目 | 373 |
| `src/app/main.cpp` | `runOffscreen`（`:335` 起）与 `runWindow`（`:393` 起）把选项落到四个全局；`renderFrame` 第 4 行加 `&& !opts.offscreen`；离屏 `[timing]` 汇总行 | — |
| `tests/unit/test_view_mode.cpp` / `test_cmdline.cpp` | 各自的解析断言 | 已有 |
| `README.md` | 运行块加四个旗标 + 计时口径说明；**不改** `M7` 里程碑行 | — |

**不动**：`src/render/*`、`src/scene/*`、`src/loader/*`、`CMakeLists.txt`、`assets/golden/*`、`input.h`、`win32_window.cpp`（按键语义一个都不改）。

---

## Task 1: `parseViewMode` —— CLI 视图名的唯一映射（core-adjacent，可单测）

**Files:**
- Modify: `src/app/view_mode.h`（在 `ViewPlan` 之后、`planView` 声明附近追加声明）
- Modify: `src/app/view_mode.cpp`（文件末尾追加实现）
- Test: `tests/unit/test_view_mode.cpp`（末尾追加）

**Interfaces:**
- Consumes: 既有 `enum class app::ViewMode : uint8_t { Color, Depth, Gray, Normal, Overdraw };`（`view_mode.h:20`）
- Produces: `bool app::parseViewMode(const std::string& text, app::ViewMode& out);` —— **大小写不敏感**接受 `color|depth|gray|normal|overdraw`；未知值返回 `false` 且 **`out` 一字不动**。Task 2 用它做校验，Task 3 用它把字符串落进全局。

- [ ] **Step 1: 写失败用例**（`test_view_mode.cpp` 末尾）

```cpp
SR_TEST(parseViewMode_accepts_the_five_cli_names) {
    // 输入名是全称小写，**不是** HUD 的大写缩写（OVERDRW 只有 7 字符是显示预算，
    // 拿它当 CLI 契约会让"改显示名"变成"改接口"）。两套名字的分界见 spec §4.2。
    app::ViewMode v = app::ViewMode::Normal;   // 故意从非 Color 起步：默认值不该参与判定
    SR_ASSERT(app::parseViewMode("color", v));    SR_ASSERT_EQ(static_cast<int>(v), static_cast<int>(app::ViewMode::Color));
    v = app::ViewMode::Normal;
    SR_ASSERT(app::parseViewMode("depth", v));    SR_ASSERT_EQ(static_cast<int>(v), static_cast<int>(app::ViewMode::Depth));
    v = app::ViewMode::Normal;
    SR_ASSERT(app::parseViewMode("gray", v));     SR_ASSERT_EQ(static_cast<int>(v), static_cast<int>(app::ViewMode::Gray));
    v = app::ViewMode::Normal;
    SR_ASSERT(app::parseViewMode("normal", v));   SR_ASSERT_EQ(static_cast<int>(v), static_cast<int>(app::ViewMode::Normal));
    v = app::ViewMode::Color;
    SR_ASSERT(app::parseViewMode("overdraw", v)); SR_ASSERT_EQ(static_cast<int>(v), static_cast<int>(app::ViewMode::Overdraw));
}

SR_TEST(parseViewMode_is_case_insensitive) {
    app::ViewMode v = app::ViewMode::Color;
    SR_ASSERT(app::parseViewMode("OverDraw", v));
    SR_ASSERT_EQ(static_cast<int>(v), static_cast<int>(app::ViewMode::Overdraw));
}

SR_TEST(parseViewMode_rejects_unknown_and_leaves_out_untouched) {
    // 与 parseShadeMode（scene.cpp:163 "非法回默认"）**必须不同形**：CLI 上静默回退
    // 意味着回归跑的是 COLOR 而记录写着 OVERDRW。out 不动是这条契约的一半。
    const app::ViewMode before = app::ViewMode::Overdraw;
    app::ViewMode v = before;
    SR_ASSERT_FALSE(app::parseViewMode("OVERDRW", v));    // HUD 名不是输入名
    SR_ASSERT_EQ(static_cast<int>(v), static_cast<int>(before));
    SR_ASSERT_FALSE(app::parseViewMode("", v));
    SR_ASSERT_FALSE(app::parseViewMode("wireframe", v));  // 那是另一个旗标，不是视图
    SR_ASSERT_FALSE(app::parseViewMode("tile", v));       // M8 的东西，现在不许存在
    SR_ASSERT_EQ(static_cast<int>(v), static_cast<int>(before));
}
```

- [ ] **Step 2: 跑一次确认失败** — Run: `./build/Debug/soft_raster_tests.exe --only parseViewMode`；Expected: 编译失败 `parseViewMode 不是 app 的成员`（按规程 A 的作废形状处理）。
- [ ] **Step 3: 实现** — 签名见 Interfaces，`view_mode.h` 需要 `#include <string>`（先核它现在有没有）。做法：小写化后 `if/else` 到枚举，末尾 `return false`。注释写清"大小写不敏感"与"未知值不动 out"两条契约，以及"与 `parseShadeMode` 不同形"的理由。
- [ ] **Step 4: 跑用例通过 + 规程 A** — Expected: 3 条 PASS；执行条数 505 → **508**。
- [ ] **Step 5: 变异验证** — ①`overdraw` 误映射成 `Gray` ⇒ 第一条红；②把 `return false` 前写成"回退 Color" ⇒ 第三条的 `out` 不变断言红；③大小写敏感（去掉小写化）⇒ 第二条红。三条都要断言级红。
- [ ] **Step 6: Commit** — `feat(app)+test: M7.11.1 parseViewMode（CLI 视图名唯一映射，未知值报错且不动出参）`

---

## Task 2: `AppOptions` 字段 + 解析 + 互斥 + usage

**Files:**
- Modify: `src/app/cmdline.h`（`AppOptions` 加字段，位置紧跟 `bool noFit = false;` 之后）
- Modify: `src/app/cmdline.cpp`（旗标解析加在 `--no-fit` 一带；互斥校验加在 `:294-311` 的 `goldenEntries` 块内；`usageString()`（`:323` 起）加条目）
- Test: `tests/unit/test_cmdline.cpp`（末尾追加）

**Interfaces:**
- Consumes: Task 1 的 `bool app::parseViewMode(const std::string&, app::ViewMode&)`
- Produces: `app::AppOptions` 新增五个字段，**默认值即"未指定"**：
  ```cpp
  app::ViewMode view = app::ViewMode::Color;   // 只在 viewGiven 为真时有意义
  bool viewGiven = false;                       // 显式 --view color 也必须为真（Review Focus 4）
  bool wireframe = false;
  bool backfaces = false;
  bool timing = false;
  ```
  `cmdline.h` 因此需要 `#include "app/view_mode.h"`（该头不含 Win32，C4 无虞）。Task 3 消费这五个字段。

- [ ] **Step 1: 写失败用例**（`test_cmdline.cpp` 末尾；沿用文件里现成的 `Args` / `parse` 辅助，别自己造 argv）

```cpp
SR_TEST(cmdline_debug_flag_defaults_are_off) {
    Args a{{}};   bool ok = false; std::string err;
    const auto o = parse(a, ok, err);
    SR_ASSERT(ok); SR_ASSERT(err.empty());
    SR_ASSERT_FALSE(o.viewGiven); SR_ASSERT_FALSE(o.wireframe);
    SR_ASSERT_FALSE(o.backfaces); SR_ASSERT_FALSE(o.timing);
}

SR_TEST(cmdline_parses_the_four_debug_flags) {
    Args a{{"--view", "overdraw", "--wireframe", "--backfaces", "--timing"}};
    bool ok = false; std::string err;
    const auto o = parse(a, ok, err);
    SR_ASSERT(ok); SR_ASSERT(err.empty());
    SR_ASSERT(o.viewGiven);
    SR_ASSERT_EQ(static_cast<int>(o.view), static_cast<int>(app::ViewMode::Overdraw));
    SR_ASSERT(o.wireframe); SR_ASSERT(o.backfaces); SR_ASSERT(o.timing);
}

SR_TEST(cmdline_distinguishes_explicit_default_view) {   // Review Focus 4
    Args a{{"--view", "color"}};
    bool ok = false; std::string err;
    const auto o = parse(a, ok, err);
    SR_ASSERT(ok); SR_ASSERT(err.empty());
    SR_ASSERT(o.viewGiven);                              // 值等于默认 ≠ 没给过
    SR_ASSERT_EQ(static_cast<int>(o.view), static_cast<int>(app::ViewMode::Color));
}

SR_TEST(cmdline_rejects_unknown_view) {                  // Review Focus 3
    for (const char* bad : {"bogus", "OVERDRW", "wire", ""}) {
        Args a{{"--view", bad}};
        bool ok = false; std::string err;
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("color|depth|gray|normal|overdraw") != std::string::npos);  // 必须列可取值
    }
    Args missing{{"--view"}};                            // 缺值也要报错
    bool ok = false; std::string err;
    parse(missing, ok, err);
    SR_ASSERT_FALSE(ok);
}

SR_TEST(cmdline_rejects_debug_flags_with_golden_entries) {   // Review Focus 1
    // golden 路径走 renderGoldenScene*，根本不读 g_viewMode ⇒ 让这些旗标"生效"等于静默忽略。
    // 每组**直接列字面量**，别用固定长度的 const char* 数组装可变个数的 token：
    // 数组留空的那格是 nullptr，进 std::string(nullptr) 是 UB —— 初稿这么写过，
    // 症状是测试二进制**段错误**（不是断言红），差点被当成"用例挂了"。
    //（终审修复波补一句：**逐槽显式跳过 nullptr 的**固定长度数组形状同样可接受——盘上
    // shipped 版本正是 `const char* flags[4]` + `if (f != nullptr)` 守卫并经评审接受，
    // 禁令针对的是"不带守卫地"把 nullptr 喂进 std::string；勿拿本注释去"修"那个正确测试。）
    const std::vector<std::vector<const char*>> cases = {
        {"--view", "overdraw", "--golden-write", "x.bmp"},
        {"--wireframe", "--golden-write-textured", "x.bmp"},
        {"--timing", "--golden-write-lit", "x.bmp"},
        {"--backfaces", "--emit-checker-tga", "x.tga"},
    };
    for (const auto& c : cases) {
        Args a{std::vector<std::string>(c.begin(), c.end())};
        bool ok = false; std::string err;
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(!err.empty());
    }
    // 反面对照：旗标 + 普通离屏是**合法**的（否则上一段可能只是"什么都报错"）
    Args fine{{"--view", "depth", "--offscreen", "--out", "x.bmp"}};
    bool ok = false; std::string err;
    parse(fine, ok, err);
    SR_ASSERT(ok); SR_ASSERT(err.empty()); SR_ASSERT(ok);
}

SR_TEST(cmdline_timing_coexists_with_bench) {
    // 两者都是"要数字"的入口，口径不同（drawRange 分段 vs 整帧），不互斥。
    Args a{{"--bench", "10", "--timing"}};
    bool ok = false; std::string err;
    const auto o = parse(a, ok, err);
    SR_ASSERT(ok); SR_ASSERT(err.empty());
    SR_ASSERT(o.timing); SR_ASSERT_EQ(o.bench, 10);
}
```

- [ ] **Step 2: 跑一次确认失败** — Run: `--only cmdline_`；Expected: 编译失败（字段不存在）。
- [ ] **Step 3: 实现**（三个位置各一处）
  - `cmdline.h`：五个字段 + `#include "app/view_mode.h"`；注释写明"`view` 只在 `viewGiven` 为真时有意义"与"为什么不用值判存在"。
  - `cmdline.cpp` 解析块：`--view` 用 `p.nextString` 拿值 → `parseViewMode` 失败则 `p.fail("--view 只接受 color|depth|gray|normal|overdraw，收到 '<值>'")`（**子串 `color|depth|gray|normal|overdraw` 必须逐字出现**，测试断言它）；三个布尔旗标同 `--offscreen` 的形状。
  - 互斥：在既有 `goldenEntries` 计数块里加一条判断——`viewGiven || wireframe || backfaces || timing` 任一为真且（`goldenEntries > 0 || !emitCheckerTga.empty()`）⇒ `p.fail(...)`，报错文案要点名"golden 路径不读这些开关"这个真实原因，不许写成泛泛的"参数冲突"。
  - `usageString()`：四条旗标各一行；`--timing` 那行**必须**写清"离屏只打印 `[timing]` 汇总行、不画进像素；窗口画 HUD 第 4 行"；另加一段三行说明口径：`T 段 = drawRange`、`第一行 N MS = 整帧`、`--bench total = drawRange`（spec §4.5）。**只加行，不改既有条目的文字**（有 guide 引用）。
- [ ] **Step 4: 跑用例通过 + 规程 A + 规程 B** — Expected: 6 条新用例 PASS；执行条数 508 → **514**。
- [ ] **Step 5: 变异验证** — ①去掉 `viewGiven`（改成"值非空即给过"）⇒ `cmdline_distinguishes_explicit_default_view` 红；②`--view` 非法值改成静默回 Color ⇒ `cmdline_rejects_unknown_view` 红；③删掉互斥判断 ⇒ `cmdline_rejects_debug_flags_with_golden_entries` 红；④互斥条件写成"只查 `view` 不查三个 bool" ⇒ 该用例第 2/3/4 例红。都要断言级红。
- [ ] **Step 6: Commit** — `feat(app)+test: M7.11.2 --view/--wireframe/--backfaces/--timing 解析与 golden 入口互斥`

---

## Task 3: `main.cpp` 落地 + `--timing` 的 W1 行为

**Files:**
- Modify: `src/app/main.cpp`（`renderFrame` 第 4 行条件 `:282`；`runOffscreen` 开头 `:335` 一带；`runWindow` 里 `g_gradientBackground = o.gradient;` 同段 `:380` 一带；离屏 `[timing]` 打印点在 `--bench` 块附近）

**Interfaces:**
- Consumes: Task 2 的 `opts.view/viewGiven/wireframe/backfaces/timing`；既有全局 `g_viewMode`（`:69`）、`g_wireframe`（`:73`）、`g_showTiming`（`:75`）、`g_showBackfaces`（`:65`）；既有 `app::timingHudLine(const sr::FrameStats&)`（M7.6）
- Produces: 无新接口（本任务只接线）。行为契约：`--view X` 同时影响窗口与离屏初值；`--timing` 在离屏**只**产生 stdout。

**这个任务没有单元测试层**（`main.cpp` 不在 `soft_raster_tests` 的源列表里，`CMakeLists.txt:93-149`），所以证据全部来自 CLI 的 md5 关系。**不许为了"有测试"去给 main.cpp 造接缝**——那是休眠接口那一族的另一种形态。

**终审修复波放宽（主控裁定 2026-11-30）**："本里程碑不新增文件"为 `scripts/verify-m711-debug-flags.sh` 让路——替代方案是把 md5 关系的证据永远留在 gitignored 报告里，让 M8 的后端一致性工作没有任何可重跑的调试视图校验；脚本是黑盒 CLI 断言，**没有**给 `main.cpp` 造任何接缝，本条反目标原样有效。

- [ ] **Step 1: 落地四个全局**（离屏与窗口**同一套**，spec §4.3）

```cpp
    // M7.11：调试视图从命令行取初值。窗口模式下按键（V/W/B/T）仍可在运行时改，
    // 所以这里是**初值**而不是覆盖；离屏没有按键，旗标就是全部真相。
    g_viewMode = opts.view;          // 离屏/窗口都在建面之后、循环之前落一次
    g_wireframe = opts.wireframe;
    g_showTiming = opts.timing;
    g_showBackfaces = opts.backfaces;   // 只作用 fallback-cube：drawModel 用默认 cull（设计 §8 Q2）
```
放在 `runOffscreen` 与 `runWindow` 各自设 `g_gradientBackground` 的同一段（两处都要，别只做离屏——那样 `--view overdraw` 开窗口就是两套行为）。

- [ ] **Step 2: `--timing` 的 W1**：把 `renderFrame` 里 `if (g_showTiming)` 改成 `if (g_showTiming && !opts.offscreen)`，并在同一行注释里写明"离屏画墙钟数字会破坏逐字节回归"。然后在 `runOffscreen` 里：把传给 `renderFrame` 的 `statsOut` 条件从 `o.bench > 0 ? &benchStats : nullptr` 改成 `(o.bench > 0 || o.timing) ? &benchStats : nullptr`，循环结束后 `o.timing` 为真时打印一行：

```cpp
        std::printf("[timing] %s（离屏只打印不画进像素；N 帧均值见 --bench）\n",
                    app::timingHudLine(benchStats).c_str());
```
**打印格式与措辞是 builder 的余地**，但"必须是一行、必须前缀 `[timing]`、必须是 stdout、必须不产生像素"是硬要求。

- [ ] **Step 3: 构建并跑门** — 规程 A + 规程 B；执行条数仍 **514**（本任务不加测试，变了就说明动了别处）。

- [ ] **Step 4: 关闭态锚（本里程碑最重要的一条）**

```bash
./build/Debug/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --out /tmp/m711-off.bmp
md5sum /tmp/m711-off.bmp
```
Expected：**`4d988faaa4e2541e85ed5e6a2f7ee214`**。若变，说明旗标默认没关严（多半是 Step 1 无条件写了 `g_viewMode` 而初值取错，或 Step 2 的 `!opts.offscreen` 写反）。

- [ ] **Step 5: 生效性与确定性（Review Focus 1/2/5 的机器证据）**

```bash
S="./build/Debug/soft-raster.exe --offscreen --frames 1 --width 640 --height 360"
$S --out /tmp/a.bmp                       >/dev/null
$S --view depth  --out /tmp/d.bmp        >/dev/null
$S --view gray   --out /tmp/g.bmp        >/dev/null
$S --view overdraw --out /tmp/o1.bmp     >/dev/null
$S --view overdraw --out /tmp/o2.bmp     >/dev/null
$S --wireframe   --out /tmp/w.bmp        >/dev/null
$S --timing      --out /tmp/t.bmp        >/dev/null
$S --backfaces   --out /tmp/b0.bmp       >/dev/null      # 无 --obj ⇒ 立方体；COLOR 下**必然与 a 相同**（背面被深度挡住，M2 notes §4），所以生效性证据在下面两行
$S --view overdraw --out /tmp/ov0.bmp    >/dev/null      # overdraw 数的是覆盖片元（含被深度拒掉的）
$S --view overdraw --backfaces --out /tmp/ov1.bmp >/dev/null
$S --backfaces --obj assets/obj/twomats.obj --out /tmp/b1.bmp >/dev/null
$S --obj assets/obj/twomats.obj --out /tmp/b2.bmp >/dev/null
md5sum /tmp/a.bmp /tmp/d.bmp /tmp/g.bmp /tmp/o1.bmp /tmp/o2.bmp /tmp/w.bmp /tmp/t.bmp /tmp/b0.bmp /tmp/ov0.bmp /tmp/ov1.bmp /tmp/b1.bmp /tmp/b2.bmp
$S --bench 20 --backfaces 2>&1 | grep -E "\[bench\]"
$S --bench 20 2>&1 | grep -E "\[bench\]"
```
Expected，逐条判定并写进报告（**只贴 md5 不算判定**）：
- `o1 == o2`（确定性）；`a` 与 `d`/`g`/`w` 两两不同（旗标真生效）；
- **`t == a`**（W1：`--timing` 不产生像素差）；同时那次运行的 stdout 里必须有 `[timing]` 行——把整段输出贴进报告；
- **`b0 == a` 是正确结果，不是 bug**（Task 3 实测证伪了原预期）：COLOR 视图 `depthTest=true`，闭凸立方体的背面必然被正面挡住 ⇒ 关掉剔除**看不见**。生效性改用两个**看得见**的证据：① `--view overdraw --backfaces` 与 `--view overdraw` 的 md5 **必须不同**（overdraw 数的是覆盖片元，被深度拒绝的也算 ⇒ 背面可见）；② `--bench` 打印的片元计数在带/不带 `--backfaces` 时不同（实测 15014 → 22820）。
- **`b1 == b2`**（带 `--obj` 时 `--backfaces` 是 no-op，Review Focus 5 的钉）；
- 为什么不用 COLOR 差当锚：**开放网格的背面本来就可能可见**，那条断言对夹具形状敏感；overdraw/片元计数对"覆盖了多少次"是单调的，闭网格、开放网格都成立。
- 锚 `a == 4d988faa…`（Step 4 已测）。

- [ ] **Step 6: 窗口冒烟** — `./build/Debug/soft-raster.exe --width 640 --height 360 --view overdraw --wireframe --timing --auto-close 30; echo rc=$?` ⇒ rc=0、无 `[错误]`。窗口里第 4 行**应当出现**（这是离屏不画、窗口画的分界）。
- [ ] **Step 7: 变异验证** — 把 `&& !opts.offscreen` 删掉 ⇒ Step 5 的 `t == a` 必须破（这是 W1 的唯一锚，虽然它是 CLI 级断言而不是单测；把破的过程与前后 md5 贴进报告）。若你的环境跑不动这条，明确写"未跑 + 理由"，不要留一句"应该能抓到"。
- [ ] **Step 8: Commit** — `feat(app): M7.11.3 命令行调试旗标落地；--timing 离屏只打印（W1），关闭态锚逐字节不变`

---

## Task 4: 文档与收尾重锚

**Files:**
- Modify: `README.md`（运行块加四个旗标示例 + 计时口径三行；**不改** 里程碑表 `M7` 行的 ✅）
- Modify: `docs/notes/M7-交互打磨与调试视图.md`（追加一节：M7.11 补的 CLI 入口与"W1 为什么让离屏不画计时行"）
- Modify: `docs/superpowers/specs/2026-11-28-soft-raster-m7-interaction-design.md`（§9 追加一条 M7.11 已落地的指针，行数中性，别改已批准段落）
- Modify: `tests/unit/test_view_mode.cpp`（Task 1 评审留下的三条测试卫生，同文件顺手改，**不新增用例**）：① `parseViewMode_is_case_insensitive` 里补一行 `SR_ASSERT(app::parseViewMode("OVERDRAW", v));`——注释举了两个混合/全大写示例，断言只钉了 `"OverDraw"` 一个；② `parseViewMode_rejects_unknown_and_leaves_out_untouched` 里 `""`/`"wireframe"`/`"tile"` 三次调用**各自**跟一条 `out` 不变断言（现在是三次调用共享一次检查，理论上"某条失败路径恰好写 out"的变异能存活）；③ `src/app/view_mode.cpp:42` 那行 `"overdraw"` 的 `{` 与前四行对齐（纯空白，不改语义）。
- Modify: `tests/unit/test_cmdline.cpp`（Task 2 评审留下的规格缺口，一条断言）：`cmdline_rejects_debug_flags_with_golden_entries` 现在只断言 `!ok && !err.empty()`，**没断言错误文案点名真实原因**（`cmdline.cpp:351-353` 写的是"golden 路径走 renderGoldenScene*，不读这些调试开关 ⇒ 会被静默忽略"）。在该循环里补一条 `SR_ASSERT(err.find("renderGoldenScene") != std::string::npos);`——否则将来把文案退化成泛泛的"参数冲突"仍然全绿，而"报错要说清真实原因"是 Global Constraints 里的一条硬要求。**不改断言以外的任何东西。**
- Test: 无新增测试

- [ ] **Step 1: README** 运行块加两行可复制示例（照 M6 行的既有排版）：`--view overdraw --wireframe` 出图、`--timing` 打印 stdout；并加口径三行（`T` 段=drawRange / 第一行 `N MS`=整帧 / `--bench total`=drawRange），**指向 `src/render/stats.h:31-38`** 这个真源而不是重述数字。
- [ ] **Step 2: notes** 追加一节记三件事：① 为什么开启路径原先没有机器覆盖（`g_*` 只被按键改）；② W1 的取舍与代价（离屏 BMP 与窗口画面在第 4 行上**故意不同**，写清免得将来被当 bug 修）；③ `--backfaces` 带 `--obj` 是 no-op 的裁定来源（设计 §8 Q2）与那条 `b1 == b2` 的断言。
- [ ] **Step 3: 全量重锚**：`cmdline.cpp`（本任务前若干任务加过行）与 `main.cpp` 的 guide 引用逐条按行内容复核；产出一张"引用 → 命中内容"表进报告，**禁止用"原值 + delta"推算**。
- [ ] **Step 4: 门** — 规程 A + 规程 B 全绿；执行条数 **514**；锚与三条 golden md5 未变；Release：`cmake --build build --config Release --clean-first` 后 `grep -nE "warning|error"` 无命中，并跑一次 `ctest --test-dir build -C Release --timeout 120`（Release 若出现超 ±1 的 golden 偏差，**报给产品方，不许调容差**）。
- [ ] **Step 5: Commit** — `docs(readme+notes): M7.11 收尾——旗标示例、计时口径三行、W1 的取舍入档，guide 引用重锚`

---

## 收尾（交产品方）

1. **肉眼门三项**（M7.11 自己的，小）：① `--view overdraw --wireframe` 在**窗口**里与按 `V`/`W` 到达的画面一致；② `--timing` 在窗口里画第 4 行、离屏只在 stdout；③ `--help` 的四条新条目文案读得通、口径三行不与 `stats.h` 矛盾。
2. 通过后按惯例合并回 `main`；推送需产品方同意（本机 `git push` 常 `Recv failure: Connection was reset`，失败交回产品方 `! git push`）。
3. **全程不新增、不重生成任何 golden 参考图**。
