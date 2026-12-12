# M8 计划（二）：表露与验收（M8.6）实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 把 M8 计划（一）已经做对但还看不见/还没验收的一半补齐：TILEBIN 视图、窗口内 `N` 键后端梯子与 HUD `BACKEND/THR`、M7 结转的 isfinite 与鼠标捕获、计划（一）C1–C9 的欠账，最后用 Release 实测表、观察者效应对照与文档重锚把 M8 收口。

**Architecture:** 三个纯 app 路由函数（`nextViewMode` / `nextBackendChoice` / `viewHudLabel`）承担可单测的决策；`DebugViewSink` 新增 `TileBin` 视图与 `tileCounts` 指针，数据来自 `BackendB::lastTileEntryCounts()` 的 app 级快照（`g_tileCounts`），Backend A 下 sink 不画假图、标签显式写 `NO BINS`。isfinite 与鼠标捕获是两处小而独立的加固，各自先写红测试。测量与文档不和代码混在一个任务里：代码任务全绿后才跑 Release 矩阵与临时"计时编译出去"的对照构建。

**Tech Stack:** C++20、MSVC 19.x（主路径）、MSYS2 g++（core+tests）、CMake/CTest、Win32 GDI；无新增第三方依赖。

**Spec:** `docs/superpowers/specs/2026-11-30-soft-raster-m8-tiled-mt-design.md`（D6/D9/D11/D14、§5 验收、§7 文档交付）；上游 `docs/superpowers/specs/2026-11-21-soft-raster-design.md` §7.2/§7.3/§8。

## Global Constraints

- 默认 Backend A 的像素与字节锚**一个都不许变**：离屏帧 `4d988faaa4e2541e85ed5e6a2f7ee214`、三张 golden 参考图 `e3b881…`/`1f767a…`/`7ffdeca…`；不新增、不重生成 `assets/golden/` 下任何文件。
- A/B 一致性仍是**逐字节**；不许为任何新视图引入 ±1 容差。
- 测试条数只认二进制打印的 `[done] N 个用例，失败 0 个`；计划里的数字不是判据。
- 三侧构建都要零警告：MSVC Debug、MSVC Release（`--clean-first`）、g++ `build-gcc`（`-DSR_BUILD_APP=OFF`）。g++ 构建前 `export PATH="/c/msys64/ucrt64/bin:$PATH"`。
- 不许加休眠旗标/休眠字段：每个新增字段都必须有生产消费者与断言（spec A4）。
- 不许把 fps 写进测试断言（spec A5）；性能数字只进 notes，带可整行粘贴的命令。
- 所有新增/改动的注释必须说代码**实际做的事**；不确定的写"推导"而不是"实测"。
- 现有 `file:line` 引用随本轮改动重锚；文档只改本轮受影响的行号，不做全仓库重排。

## Review Focus

1. **`--view tilebin` + Backend A 的标签**：A 下必须画正常 COLOR 帧并在第二行显示 `TILEBIN (BACKEND A: NO BINS)`，不许画一张按 0 上色的假图。Task 1/2 的 `viewHudLabel` 与 sink 无数据早退各自钉一半；窗口里的整行由 Task 8 的肉眼门确认。
2. **`N` 键连续快按**：梯子必须在 `A → B@1 → B@2 → B@4 → B@auto → A` 上严格循环，`setThreads` 重建池时不能把上一帧的 tile 任务丢掉。纯梯子由 Task 3 真值表钉；窗口行为归 Task 8 肉眼门。
3. **`pan` 收到 `+inf`**：`+inf > 0` 为真，旧守卫放行后 `tan(inf)=NaN` 会永久污染跨帧 `target`。Task 4 必须用 `std::isfinite` 把 ±inf 与 NaN 一起挡在门外，且不改变任何合法输入。
4. **左右键同时按住的释放顺序**：左键先抬起时不能 `ReleaseCapture` 掉仍然按着的右键。Task 5 的 `MouseButtons::shouldReleaseCapture()` 钉纯逻辑；Win32 接线由编译与窗口冒烟兜底。
5. **TILEBIN 只显示最后一次 draw call 的分箱**：`--dense` 有 8 次 DC，最后一张快照是最外层壳的分箱。这是 spec 的"快照"口径，不是整帧累计；Task 2 与 notes ⑤ 必须写明，避免下一个人把它当 bug 改掉。

---

## 文件结构

| 文件 | 职责 | 任务 |
|---|---|---|
| `src/app/view_mode.h/.cpp` | 第六档 `ViewMode::TileBin`、`kViewModeCount` 哨兵、`nextViewMode`、`viewHudLabel`、`parseViewMode("tilebin")` | 1 |
| `src/render/sink.h/.cpp` | `DebugViewSink::View::TileBin`、`tileCounts` 快照指针、色阶复用 | 1/2 |
| `src/app/main.cpp` | V 键改走 `nextViewMode`、`g_tileCounts` 快照、N 键、HUD 第一行后端标签、dense 下 B 键文案 | 1/2/3 |
| `src/app/scene.h/.cpp` | `BackendChoice` / `nextBackendChoice` / `backendHudTag` / `backfacesToggleMessage` | 3 |
| `src/app/input.h` | `InputState::cycleBackend`、`MouseButtons::shouldReleaseCapture()` | 3/5 |
| `src/app/win32_window.cpp` | `N` 键映射、按键各持捕获 | 3/5 |
| `src/scene/camera.h` | `pan` 的 isfinite 守卫 | 4 |
| `src/scene/fit.h` | `fitCamera` 的 isfinite 守卫 | 4 |
| `src/math/transform.h` | `makePerspective` 的 isfinite 守卫 | 4 |
| `tests/unit/test_view_mode.cpp` | 第六档路由/解析/循环/标签 | 1 |
| `tests/unit/test_sink.cpp` | TILEBIN 上色与无数据早退 | 2 |
| `tests/unit/test_scene.cpp` | 后端梯子、HUD 标签、dense 下 B 键文案 | 3 |
| `tests/unit/test_camera.cpp` / `test_fit.cpp` / `test_transform.cpp` | +inf 守卫 | 4 |
| `tests/unit/test_input.cpp` | 捕获释放纯逻辑、新事件字段 | 3/5 |
| `tests/unit/test_cmdline.cpp` | `--view tilebin`、dense 组合、错误文案 | 1 |
| `tests/unit/test_render_target.cpp` | C8 假注释改正 | 6 |
| `docs/notes/M8-tile分箱与多线程.md` | ④ 观察者效应、⑤ 交接账销账、C4/C5/C9 | 6/7 |
| `docs/guide/12-tile 分箱与多线程.md` | 新教学章 | 8 |
| `docs/guide/10-调试视图与计时.md` | TILEBIN + CPU 计时 | 8 |
| `README.md` / `docs/guide/README.md` / 上游 spec | M8 状态、运行块、键位、计时口径、§7.1 管线行 | 8 |

---

## Task 1: 第六档视图 + `kViewModeCount` + dense 感知的 V 循环（C1、#13）

**Files:**
- Modify: `src/app/view_mode.h`, `src/app/view_mode.cpp`
- Modify: `src/app/cmdline.cpp`（`--view` 错误文案与 usage）
- Modify: `src/render/sink.h`（只加枚举值，让 `planView` 能编译；上色在 Task 2）
- Modify: `src/app/main.cpp`（V 键改调 `nextViewMode`）
- Test: `tests/unit/test_view_mode.cpp`, `tests/unit/test_cmdline.cpp`

**Interfaces:**
- Consumes: 现有 `planView`、`parseViewMode`、`sr::DebugViewSink::View`。
- Produces:
  - `enum class ViewMode : uint8_t { Color, Depth, Gray, Normal, Overdraw, TileBin, kViewModeCount };`
  - `ViewMode nextViewMode(ViewMode current, bool denseActive);`
  - `std::string viewHudLabel(ViewMode mode, bool backendB);`
  - `planView(TileBin, defaultFS) -> {defaultFS, DebugViewSink::View::TileBin, "TILEBIN"}`
  - `parseViewMode("tilebin") -> true`

- [ ] **Step 1: 写失败测试（枚举、路由、解析、循环、标签）**

在 `tests/unit/test_view_mode.cpp` 追加：

```cpp
SR_TEST(view_mode_sixth_entry_is_tilebin_and_the_count_sentinel_is_its_successor) {
    SR_ASSERT_EQ(static_cast<int>(app::ViewMode::TileBin), 5);
    SR_ASSERT_EQ(static_cast<int>(app::ViewMode::kViewModeCount), 6);
    const app::ViewPlan p = app::planView(app::ViewMode::TileBin, sr::texturedFS);
    SR_ASSERT(p.fragmentShader == sr::texturedFS);          // 不劫持着色
    SR_ASSERT(p.sink == sr::DebugViewSink::View::TileBin);
    SR_ASSERT(std::strcmp(p.name, "TILEBIN") == 0);
    SR_ASSERT(std::strlen(p.name) <= 8);
}

SR_TEST(parseViewMode_accepts_tilebin_but_not_the_hud_abbreviation) {
    app::ViewMode v = app::ViewMode::Color;
    SR_ASSERT(app::parseViewMode("tilebin", v));
    SR_ASSERT_EQ(static_cast<int>(v), static_cast<int>(app::ViewMode::TileBin));
    v = app::ViewMode::Color;
    SR_ASSERT(app::parseViewMode("TileBin", v));
    SR_ASSERT_EQ(static_cast<int>(v), static_cast<int>(app::ViewMode::TileBin));
    SR_ASSERT_FALSE(app::parseViewMode("tile", v));          // 旧测试的"M8 的东西现在不许存在"改为只拒缩写
    SR_ASSERT_EQ(static_cast<int>(v), static_cast<int>(app::ViewMode::TileBin));
}

SR_TEST(next_view_mode_cycles_all_six_and_skips_normal_under_dense) {
    // 非 dense：Color→Depth→Gray→Normal→Overdraw→TileBin→Color
    const app::ViewMode expected[] = {app::ViewMode::Color,    app::ViewMode::Depth,
                                      app::ViewMode::Gray,     app::ViewMode::Normal,
                                      app::ViewMode::Overdraw, app::ViewMode::TileBin};
    app::ViewMode m = app::ViewMode::Color;
    for (int i = 0; i < 6; ++i) {
        m = app::nextViewMode(m, false);
        SR_ASSERT_EQ(static_cast<int>(m), static_cast<int>(expected[(i + 1) % 6]));
    }
    // dense：Normal 永远不可达，且每一档的下一跳都等于"跳过 Normal 后的下一档"
    app::ViewMode d = app::ViewMode::Color;
    for (int i = 0; i < 12; ++i) {
        d = app::nextViewMode(d, true);
        SR_ASSERT(d != app::ViewMode::Normal);
    }
    SR_ASSERT_EQ(static_cast<int>(app::nextViewMode(app::ViewMode::Gray, true)),
                 static_cast<int>(app::ViewMode::Overdraw));
    SR_ASSERT_EQ(static_cast<int>(app::nextViewMode(app::ViewMode::Normal, true)),
                 static_cast<int>(app::ViewMode::Overdraw));
    SR_ASSERT_EQ(static_cast<int>(app::nextViewMode(app::ViewMode::TileBin, true)),
                 static_cast<int>(app::ViewMode::Color));
}

SR_TEST(view_hud_label_tells_the_truth_about_backend_a_tilebin) {
    SR_ASSERT(app::viewHudLabel(app::ViewMode::TileBin, false) == "TILEBIN (BACKEND A: NO BINS)");
    SR_ASSERT(app::viewHudLabel(app::ViewMode::TileBin, true) == "TILEBIN");
    SR_ASSERT(app::viewHudLabel(app::ViewMode::Color, false) == "COLOR");
    SR_ASSERT(app::viewHudLabel(app::ViewMode::Overdraw, true) == "OVERDRW");
}
```

并把原 `planView_routes_normal_...` 里的枚举序数断言改为 `TileBin == 5`、`kViewModeCount == 6`，把两两不同断言扩到六档。

- [ ] **Step 2: 跑测试确认失败**

Run: `./build/Debug/soft_raster_tests.exe --only view_mode`
Expected: 编译期先红在 `ViewMode::TileBin` / `nextViewMode` / `viewHudLabel` 不存在；如果编译过了，断言红在 `sink == View::TileBin`。

- [ ] **Step 3: 实现枚举、哨兵、路由与循环**

`src/app/view_mode.h`：

```cpp
enum class ViewMode : uint8_t { Color, Depth, Gray, Normal, Overdraw, TileBin, kViewModeCount };

ViewMode nextViewMode(ViewMode current, bool denseActive);
std::string viewHudLabel(ViewMode mode, bool backendB);
```

`src/app/view_mode.cpp`：

```cpp
ViewMode nextViewMode(ViewMode current, bool denseActive) {
    int next = (static_cast<int>(current) + 1) % static_cast<int>(ViewMode::kViewModeCount);
    if (denseActive && next == static_cast<int>(ViewMode::Normal))
        next = (next + 1) % static_cast<int>(ViewMode::kViewModeCount);
    return static_cast<ViewMode>(next);
}

std::string viewHudLabel(ViewMode mode, bool backendB) {
    if (mode == ViewMode::TileBin && !backendB) return "TILEBIN (BACKEND A: NO BINS)";
    return planView(mode, sr::texturedFS).name;
}
```

`planView` 加 `case ViewMode::TileBin: return {defaultFS, sr::DebugViewSink::View::TileBin, "TILEBIN"};`；`parseViewMode` 加 `"tilebin"`。`src/render/sink.h` 的 `DebugViewSink::View` 先加 `TileBin` 枚举值（sink 的 switch 在 Task 2 补 case；为了让 Task 1 编译，先给 `case View::TileBin: return;` 的临时恒等分支——Task 2 替换成真正上色）。

`main.cpp` 的 V 键：

```cpp
g_viewMode = app::nextViewMode(g_viewMode, opts.denseTriangles > 0);
const std::string line = std::string("[view] ") + app::viewHudLabel(g_viewMode, g_backendKind == BackendKind::B);
```

- [ ] **Step 4: 更新 cmdline 文案与测试**

`cmdline.cpp` 的 `--view` 错误串改为 `color|depth|gray|normal|overdraw|tilebin`，usage 的 `--view` 行同步。`test_cmdline.cpp`：
- 非法值断言改用新串；
- 加 `--view tilebin` 成功且 `o.view == TileBin`；
- `--dense 4000 --view tilebin` 必须成功（加入 `{"color","depth","gray","overdraw"}` 的合法循环）。

- [ ] **Step 5: 跑测试**

Run: `./build/Debug/soft_raster_tests.exe --only view_mode` → 全 PASS；`./build/Debug/soft_raster_tests.exe --only cmdline` → 全 PASS；再跑全套。
Expected: `[done] N 个用例，失败 0 个`（N = 当前二进制打印值，不看写死数字）。

- [ ] **Step 6: Commit**

```bash
git add src/app/view_mode.h src/app/view_mode.cpp src/render/sink.h src/app/cmdline.cpp src/app/main.cpp tests/unit/test_view_mode.cpp tests/unit/test_cmdline.cpp
git commit -m "feat(app+render)+test(M8.6): 第六档 TILEBIN 视图与 kViewModeCount 哨兵——dense 下 V 跳过 NORMAL"
```

---

## Task 2: TILEBIN 上色 + 分箱快照（G4、#8）

**Files:**
- Modify: `src/render/sink.h`, `src/render/sink.cpp`
- Modify: `src/app/main.cpp`
- Test: `tests/unit/test_sink.cpp`

**Interfaces:**
- Consumes: `BackendB::lastTileEntryCounts()`（Task 4.2 起存在，返回 `const std::vector<uint32_t>&`）、`sr::kOverdrawRampTop`。
- Produces:
  - `DebugViewSink::tileCounts`：`const std::vector<uint32_t>*`，默认 nullptr。
  - `View::TileBin` 的 `present` 行为：nullptr/空 ⇒ 不改颜色（A 的正常 COLOR 帧）；非空 ⇒ 按 `ceil(width/32) × ceil(height/32)` 的网格给每个 tile 涂色阶色。

- [ ] **Step 1: 写失败测试**

在 `tests/unit/test_sink.cpp` 追加：

```cpp
SR_TEST(tilebin_view_paints_each_tile_with_its_own_bin_count) {
    Canvas c{64, 64};
    c.rt.color.clear(0xFF112233u);
    std::vector<uint32_t> counts{0, 1, 8, 3};   // 2x2 tiles
    sr::DebugViewSink sink;
    sink.view = sr::DebugViewSink::View::TileBin;
    sink.tileCounts = &counts;
    sink.present(c.rt);

    SR_ASSERT_EQ(c.rt.color.readPacked(0, 0), 0xFF000000u);          // 0 条 = 黑
    const uint32_t one = c.rt.color.readPacked(32, 0);
    const uint32_t eight = c.rt.color.readPacked(0, 32);
    const uint32_t three = c.rt.color.readPacked(32, 32);
    SR_ASSERT(one != eight);
    SR_ASSERT(three != one);
    SR_ASSERT(three != eight);
    // 同一 tile 内逐字节相同（按 tile 涂色，不是按像素计数）。
    SR_ASSERT_EQ(c.rt.color.readPacked(40, 40), three);
    // 顶部 = kOverdrawRampTop ⇒ 与 overdraw 视图同色（复用色阶的唯一证据）。
    Canvas o{1, 1};
    std::vector<uint8_t> od{static_cast<uint8_t>(sr::kOverdrawRampTop)};
    o.rt.overdraw = sr::OverdrawTarget{od.data(), 1, 1};
    sr::DebugViewSink os;
    os.view = sr::DebugViewSink::View::Overdraw;
    os.present(o.rt);
    SR_ASSERT_EQ(eight, o.rt.color.readPacked(0, 0));
}

SR_TEST(tilebin_view_without_counts_leaves_the_color_frame_untouched) {
    // Backend A 没有分箱：sink 必须是恒等，标签由 viewHudLabel 说 NO BINS。
    Canvas c{70, 40};   // 3x2 tiles，最后一个不满
    c.rt.color.clear(0xFF445566u);
    sr::DebugViewSink sink;
    sink.view = sr::DebugViewSink::View::TileBin;
    sink.tileCounts = nullptr;
    sink.present(c.rt);
    for (int y = 0; y < 40; ++y)
        for (int x = 0; x < 70; ++x) SR_ASSERT_EQ(c.rt.color.readPacked(x, y), 0xFF445566u);

    // 空数组也按"没有分箱"处理，而不是把整帧涂黑。
    std::vector<uint32_t> empty;
    sink.tileCounts = &empty;
    sink.present(c.rt);
    SR_ASSERT_EQ(c.rt.color.readPacked(69, 39), 0xFF445566u);
}

SR_TEST(tilebin_view_colors_the_partial_edge_tile_by_its_own_count) {
    Canvas c{70, 40};                       // 3x2 = 6 tiles
    std::vector<uint32_t> counts{1, 2, 3, 4, 5, 6};
    sr::DebugViewSink sink;
    sink.view = sr::DebugViewSink::View::TileBin;
    sink.tileCounts = &counts;
    sink.present(c.rt);
    SR_ASSERT(c.rt.color.readPacked(69, 39) != 0xFF000000u);   // 右下不满 tile 也有色
    SR_ASSERT_EQ(c.rt.color.readPacked(69, 39), c.rt.color.readPacked(64, 32));
}
```

- [ ] **Step 2: 跑测试确认失败**

Run: `./build/Debug/soft_raster_tests.exe --only tilebin`
Expected: FAIL（`tileCounts` 成员不存在或 sink 恒等不改色）。

- [ ] **Step 3: 实现 sink**

`src/render/sink.h`：

```cpp
#include <vector>
...
enum class View : uint8_t { Color, Depth, Gray, Overdraw, TileBin };
...
const std::vector<uint32_t>* tileCounts = nullptr;
```

`src/render/sink.cpp` 把 Overdraw 的色阶计算提成文件内函数 `LinearColor rampColor(uint32_t n)`（0 ⇒ 黑；n ≥ kOverdrawRampTop 平台），Overdraw case 改调它。TileBin case：

```cpp
case View::TileBin: {
    if (tileCounts == nullptr || tileCounts->empty()) return;   // A / 无分箱：恒等
    const int tilesX = (target.color.width + kTileSizePx - 1) / kTileSizePx;
    const int tilesY = (target.color.height + kTileSizePx - 1) / kTileSizePx;
    for (int ty = 0; ty < tilesY; ++ty) {
        for (int tx = 0; tx < tilesX; ++tx) {
            const size_t idx = static_cast<size_t>(ty) * tilesX + tx;
            const uint32_t n = idx < tileCounts->size() ? (*tileCounts)[idx] : 0u;
            const uint32_t packed = encodeSRGB(rampColor(n));
            const int x0 = tx * kTileSizePx, y0 = ty * kTileSizePx;
            const int x1 = std::min(x0 + kTileSizePx, target.color.width);
            const int y1 = std::min(y0 + kTileSizePx, target.color.height);
            for (int y = y0; y < y1; ++y)
                for (int x = x0; x < x1; ++x) target.color.writePacked(x, y, packed);
        }
    }
    return;
}
```

`sink.cpp` 需要 `#include "render/triangle_setup.h"`（kTileSizePx）。

- [ ] **Step 4: main.cpp 接快照**

在 `g_overdraw` 旁加 `std::vector<uint32_t> g_tileCounts;`。在 `g_sink.view = plan.sink;` 之前：

```cpp
g_sink.tileCounts = nullptr;
if (plan.sink == sr::DebugViewSink::View::TileBin && g_backendKind == BackendKind::B) {
    g_tileCounts = g_backendB.lastTileEntryCounts();
    if (!g_tileCounts.empty()) g_sink.tileCounts = &g_tileCounts;
}
```

第二行 HUD 的 `plan.viewName` 改为 `app::viewHudLabel(g_viewMode, g_backendKind == BackendKind::B).c_str()`（先存成 `std::string`，避免悬垂）。

- [ ] **Step 5: 跑测试 + 锚**

Run: `./build/Debug/soft_raster_tests.exe --only tilebin` → PASS；全套 → 0 失败。
Run: `./build/Debug/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --out sr_tmp_bmp/t2_anchor.bmp`，`md5sum` 必须仍是 `4d988faa…`。
Run: `./build/Debug/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --backend b --threads 4 --view tilebin --out sr_tmp_bmp/t2_tilebin.bmp`，必须退出 0 且写出 BMP（像素与标签在 Task 8 肉眼确认）。

- [ ] **Step 6: Commit**

```bash
git add src/render/sink.h src/render/sink.cpp src/app/main.cpp tests/unit/test_sink.cpp
git commit -m "feat(render)+feat(app)+test(M8.6): TILEBIN 视图——Backend B 分箱快照按 tile 上色，A 下恒等并由标签说 NO BINS"
```

---

## Task 3: 窗口 `N` 键后端梯子 + HUD `BACKEND/THR`（G3）

**Files:**
- Modify: `src/app/scene.h`, `src/app/scene.cpp`
- Modify: `src/app/input.h`, `src/app/win32_window.cpp`
- Modify: `src/app/main.cpp`
- Test: `tests/unit/test_scene.cpp`, `tests/unit/test_input.cpp`

**Interfaces:**
- Consumes: 现有 `g_backendB.setThreads`、`BackendKind`（main.cpp 内部）。
- Produces:
  - `struct BackendChoice { bool backendB = false; unsigned threads = 0; };`
  - `BackendChoice nextBackendChoice(BackendChoice current);`
  - `std::string backendHudTag(BackendChoice choice);`
  - `bool InputState::cycleBackend;`

- [ ] **Step 1: 写失败测试**

`tests/unit/test_scene.cpp`：

```cpp
SR_TEST(next_backend_choice_walks_a_b_1_2_4_auto_a) {
    app::BackendChoice c;
    c = app::nextBackendChoice(c); SR_ASSERT(c.backendB); SR_ASSERT_EQ(c.threads, 1u);
    c = app::nextBackendChoice(c); SR_ASSERT(c.backendB); SR_ASSERT_EQ(c.threads, 2u);
    c = app::nextBackendChoice(c); SR_ASSERT(c.backendB); SR_ASSERT_EQ(c.threads, 4u);
    c = app::nextBackendChoice(c); SR_ASSERT(c.backendB); SR_ASSERT_EQ(c.threads, 0u);   // auto
    c = app::nextBackendChoice(c); SR_ASSERT_FALSE(c.backendB); SR_ASSERT_EQ(c.threads, 0u);
    c = app::nextBackendChoice(c); SR_ASSERT(c.backendB); SR_ASSERT_EQ(c.threads, 1u);   // 循环回起点
}

SR_TEST(backend_hud_tag_names_backend_and_threads_without_lying_about_auto) {
    SR_ASSERT(app::backendHudTag({false, 0}) == "BACKEND A");
    SR_ASSERT(app::backendHudTag({true, 1}) == "BACKEND B THR 1");
    SR_ASSERT(app::backendHudTag({true, 4}) == "BACKEND B THR 4");
    SR_ASSERT(app::backendHudTag({true, 0}) == "BACKEND B THR auto");
}

SR_TEST(backfaces_toggle_message_is_honest_under_dense) {
    const std::string cube = app::backfacesToggleMessage(true, false);
    SR_ASSERT(cube.find("只作用于程序立方体") != std::string::npos);
    SR_ASSERT(cube.find("dense") == std::string::npos);
    const std::string dense = app::backfacesToggleMessage(true, true);
    SR_ASSERT(dense.find("只作用于程序立方体") != std::string::npos);
    SR_ASSERT(dense.find("dense") != std::string::npos);
    SR_ASSERT(dense.find("不影响") != std::string::npos || dense.find("不一致") != std::string::npos);
    SR_ASSERT(app::backfacesToggleMessage(false, true).find("关") != std::string::npos);
}
```

`tests/unit/test_input.cpp`：

```cpp
SR_TEST(cycle_backend_is_an_independent_event_field) {
    app::InputState f;
    SR_ASSERT_FALSE(f.cycleBackend);
    f.cycleBackend = true;
    SR_ASSERT(f.cycleBackend);
    SR_ASSERT_FALSE(f.cycleView);
}
```

- [ ] **Step 2: 跑测试确认失败**

Run: `./build/Debug/soft_raster_tests.exe --only backend_choice` / `--only backfaces_toggle_message` / `--only cycle_backend`
Expected: 编译红（类型/函数不存在）。

- [ ] **Step 3: 实现纯函数与事件字段**

`scene.h` 增加 `#include <cstdint>`（已有经其他头间接，但显式更稳）与三个声明；`scene.cpp`：

```cpp
BackendChoice nextBackendChoice(BackendChoice current) {
    if (!current.backendB) return {true, 1};
    if (current.threads == 1) return {true, 2};
    if (current.threads == 2) return {true, 4};
    if (current.threads == 4) return {true, 0};
    return {false, 0};
}

std::string backendHudTag(BackendChoice c) {
    if (!c.backendB) return "BACKEND A";
    return "BACKEND B THR " + (c.threads == 0 ? std::string("auto") : std::to_string(c.threads));
}

std::string backfacesToggleMessage(bool enabled, bool denseActive) {
    std::string s = enabled ? "[backfaces] 开（只作用于程序立方体" : "[backfaces] 关（只作用于程序立方体";
    s += denseActive ? "；--dense 夹具不受影响，按了画面也不会变）" : "）";
    return s;
}
```

`input.h` 加 `bool cycleBackend = false;`；`win32_window.cpp` 键表加 `case 'N': in->cycleBackend = true; break;`。

- [ ] **Step 4: main.cpp 接线**

在键位处理里：

```cpp
if (input.cycleBackend) {
    const app::BackendChoice cur{g_backendKind == BackendKind::B, g_threadCount};
    const app::BackendChoice next = app::nextBackendChoice(cur);
    g_backendKind = next.backendB ? BackendKind::B : BackendKind::A;
    g_threadCount = next.threads;
    g_backendB.setThreads(g_threadCount);
    const std::string line = "[backend] " + app::backendHudTag(next);
    std::puts(line.c_str());
}
```

B 键的打印改为 `app::backfacesToggleMessage(g_showBackfaces, o.denseTriangles > 0)`。状态行在 `FPS … MS` 之后插入 `  %s`，实参 `app::backendHudTag({g_backendKind == BackendKind::B, g_threadCount}).c_str()`。默认 A 的窗口 HUD 会多 `BACKEND A`，离屏 statusLine 不动（默认离屏锚不破）。

- [ ] **Step 5: 跑测试 + 全套**

Run: `./build/Debug/soft_raster_tests.exe --only backend` → PASS；再跑全套。
Run: `./build/Debug/soft-raster.exe --auto-close 30 --dense 4000 --width 640 --height 360` → 退出 0（窗口冒烟；N 键肉眼门归 Task 8）。

- [ ] **Step 6: Commit**

```bash
git add src/app/scene.h src/app/scene.cpp src/app/input.h src/app/win32_window.cpp src/app/main.cpp tests/unit/test_scene.cpp tests/unit/test_input.cpp
git commit -m "feat(app)+test(M8.6): N 键走 A→B@1→B@2→B@4→B@auto→A，HUD 第一行显示 BACKEND/THR；dense 下 B 键文案说真话"
```

---

## Task 4: isfinite 守卫族（#12）

**Files:**
- Modify: `src/scene/camera.h:80`、`src/scene/fit.h:46`、`src/math/transform.h:18`
- Test: `tests/unit/test_camera.cpp`, `tests/unit/test_fit.cpp`, `tests/unit/test_transform.cpp`

**Interfaces:**
- Consumes: `<cmath>`（三个文件已含）。
- Produces: 三个函数在 `fovYRadians`/`aspect`/`nearZ`/`farZ` 为 ±inf 时与 NaN 同样"不动作"（pan/fit 保持原状，makePerspective 返回单位阵）。

- [ ] **Step 1: 写失败测试**

`test_camera.cpp`：

```cpp
SR_TEST(pan_with_infinite_fov_does_nothing) {
    sr::OrbitCamera c;
    c.target = sr::Vec3{1.0f, 2.0f, 3.0f};
    const sr::Vec3 before = c.target;
    c.pan(10.0f, 10.0f, std::numeric_limits<float>::infinity(), 100);
    SR_ASSERT_NEAR(c.target.x, before.x, 0.0f);
    SR_ASSERT_NEAR(c.target.y, before.y, 0.0f);
    SR_ASSERT_NEAR(c.target.z, before.z, 0.0f);
}
```

`test_fit.cpp`：

```cpp
SR_TEST(fit_returns_base_unchanged_for_infinite_fov_or_aspect) {
    const sr::OrbitCamera base = guardTestBase();
    const sr::BBox bounds = /* 与 fit_returns_base_unchanged_for_zero_fov 同一夹具 */;
    const float inf = std::numeric_limits<float>::infinity();
    const sr::FittedCamera a = sr::fitCamera(bounds, inf, 16.0f / 9.0f, base);
    SR_ASSERT_NEAR(a.camera.distance, base.distance, 0.0f);
    const sr::FittedCamera b = sr::fitCamera(bounds, sr::kDefaultFovYRadians, inf, base);
    SR_ASSERT_NEAR(b.camera.distance, base.distance, 0.0f);
}
```

`test_transform.cpp`：

```cpp
SR_TEST(perspective_rejects_nonfinite_arguments) {
    const float inf = std::numeric_limits<float>::infinity();
    const sr::Mat4 id = sr::Mat4::identity();
    SR_ASSERT(std::memcmp(&sr::makePerspective(inf, 1.6f, 0.1f, 100.0f), &id, sizeof id) == 0);
    SR_ASSERT(std::memcmp(&sr::makePerspective(sr::kDefaultFovYRadians, inf, 0.1f, 100.0f), &id, sizeof id) == 0);
    SR_ASSERT(std::memcmp(&sr::makePerspective(sr::kDefaultFovYRadians, 1.6f, inf, 100.0f), &id, sizeof id) == 0);
    SR_ASSERT(std::memcmp(&sr::makePerspective(sr::kDefaultFovYRadians, 1.6f, 0.1f, inf), &id, sizeof id) == 0);
}
```

（`Mat4` 的比较若既有测试用逐元素而非 memcmp，按既有写法改；`test_transform.cpp` 已有 identity 断言可抄。）

- [ ] **Step 2: 跑测试确认失败**

Run: `./build/Debug/soft_raster_tests.exe --only infinite`（pan/fit）与
`./build/Debug/soft_raster_tests.exe --only nonfinite`（transform）。
Expected: pan 的 target 变 NaN/断言红；fit 的 distance 变 inf；perspective 返回非单位阵。

- [ ] **Step 3: 改三处守卫**

```cpp
// camera.h
if (!std::isfinite(fovYRadians) || !(fovYRadians > 0.0f) || viewportHeightPx <= 0) return;

// fit.h
if (!std::isfinite(fovYRadians) || !(fovYRadians > 0.0f) ||
    !std::isfinite(aspect) || !(aspect > 0.0f)) {
    return FittedCamera{base};
}

// transform.h
if (!std::isfinite(fovYRadians) || !std::isfinite(aspect) ||
    !std::isfinite(nearZ) || !std::isfinite(farZ) ||
    !(fovYRadians > 0.0f) || !(aspect > 0.0f) || !(nearZ > 0.0f) || !(farZ > nearZ)) {
    return Mat4::identity();
}
```

三处注释把"!(x>0) 顺带挡 NaN"更新为"isfinite 挡 ±inf，!(x>0) 挡 NaN 与 ≤0"。

- [ ] **Step 4: 跑三组测试 + 全套**

Run: `./build/Debug/soft_raster_tests.exe --only infinite` 与 `--only nonfinite` 分别 PASS（或直接全套）→ 全套 0 失败；锚 md5 不变。

- [ ] **Step 5: Commit**

```bash
git add src/scene/camera.h src/scene/fit.h src/math/transform.h tests/unit/test_camera.cpp tests/unit/test_fit.cpp tests/unit/test_transform.cpp
git commit -m "fix(scene+math)+test(M8.6): pan/fit/makePerspective 同族换成 isfinite 守卫，+inf 不再污染跨帧状态"
```

---

## Task 5: 左右键各持捕获（#14）

**Files:**
- Modify: `src/app/input.h`, `src/app/win32_window.cpp:168-182`
- Test: `tests/unit/test_input.cpp`

**Interfaces:**
- Consumes: `MouseButtons::left()/right()`。
- Produces: `bool MouseButtons::shouldReleaseCapture() const;`（两键都松开才 true）。

- [ ] **Step 1: 写失败测试**

```cpp
SR_TEST(capture_is_released_only_when_both_buttons_are_up) {
    app::MouseButtons b;
    SR_ASSERT(b.shouldReleaseCapture());          // 初始：没有键按着
    b.setLeft(true);
    SR_ASSERT_FALSE(b.shouldReleaseCapture());
    b.setRight(true);
    b.setLeft(false);                             // 右键还按着 ⇒ 不许放捕获
    SR_ASSERT_FALSE(b.shouldReleaseCapture());
    b.setRight(false);
    SR_ASSERT(b.shouldReleaseCapture());
}
```

- [ ] **Step 2: 跑测试确认失败**

Run: `./build/Debug/soft_raster_tests.exe --only capture_is_released`
Expected: 编译红（成员不存在）。

- [ ] **Step 3: 实现并接 Win32**

`MouseButtons`：

```cpp
// 两键都松开才允许 ReleaseCapture。左键先抬起时右键仍按着，释放捕获会让
// 右键拖出窗口后收不到 WM_RBUTTONUP（M7 的已知限制，M8.6 关闭）。
bool shouldReleaseCapture() const { return !m_left && !m_right; }
```

`win32_window.cpp` 两个 UP 分支改为：

```cpp
case WM_LBUTTONUP:
    m_buttons.setLeft(false);
    if (m_buttons.shouldReleaseCapture()) ReleaseCapture();
    if (in != nullptr) in->leftPressed = false;
    return 0;
case WM_RBUTTONUP:
    m_buttons.setRight(false);
    if (m_buttons.shouldReleaseCapture()) ReleaseCapture();
    if (in != nullptr) in->rightPressed = false;
    return 0;
```

- [ ] **Step 4: 跑测试 + 全套 + 窗口冒烟**

Run: `./build/Debug/soft_raster_tests.exe --only capture` → PASS；全套 0 失败。
Run: `./build/Debug/soft-raster.exe --auto-close 30` → 退出 0。

- [ ] **Step 5: Commit**

```bash
git add src/app/input.h src/app/win32_window.cpp tests/unit/test_input.cpp
git commit -m "fix(app)+test(M8.6): 左右键各持捕获——两键都松开才 ReleaseCapture（M7 已知限制关闭）"
```

---

## Task 6: C 表欠账的文本与证据（C4/C5/C8/C9）

**Files:**
- Modify: `tests/unit/test_render_target.cpp:196-197`（C8）
- Modify: `docs/notes/M8-tile分箱与多线程.md`（C4、C5、C9）
- No production code.

**Interfaces:**
- Consumes: 现有测试输出与 M8 notes 的 ①/② 节。
- Produces: 注释与笔记只陈述已发生的事实；C9 用当前树的真实 harness 输出替换压缩转写。

- [ ] **Step 1: 改 C8 假注释**

把 `color_view_clear_only_touches_its_own_pixels` 上方的"跨度膨胀族（基址按字节乘）会先越界写"改为实测算术：

```cpp
// 本夹具对"基址按字节乘"**是盲的**：错误基址 = 2*80+5 = 165，clear 最远写
// = 165 + 2*20 + 5 = 210，二者都 < 280 元素（界内）⇒ 这条用例抓不到该族。
// 要取证请去带 slack 的 inherits_pitch_not_width 夹具（M2 的判例）。
```

- [ ] **Step 2: C9 取真原文**

Run: `./build/Debug/soft_raster_tests.exe --only color_view_clear`，把**完整的** `[case]`/`FAIL`/`[done]` 输出原样贴进 notes ② 的 "D6：tile 寻址" 末尾，并写明：

```text
C9 关闭：Task 2.1 的压缩转写只存在于 gitignored 任务报告；本节改为当前树
`--only color_view_clear` 的逐字输出，行号与用例名可直接复核。
```

如果该过滤器恰好 0 条，改用 `--only color_view` 并记录真实条数（不编）。

- [ ] **Step 3: C4 改 notes ① 的 `depth.clear ×2`**

在 "R-P24 整改" 的非 draw 开销段，把 "纯色 clear + `depth.clear` ×2" 改为：

```text
纯色 clear + `depth.clear`（renderFrame 一次、`renderDenseScene` 内部一次幂等重复；
第二次是契约保留的重复，不是遗漏）
```

- [ ] **Step 4: C5 升级像素闸措辞**

把 "像素级只有背景变了" 的结论句改成集合级表述（基于既有取证数据，不新增数字）：

```text
差异像素集合 = 改后帧中底色像素集合（42263/42263），且每个差异像素在改后帧
都等于 (60,63,75)、旧帧对应像素均不等于它 ⇒ 全量 D == S，不是抽样。
```

- [ ] **Step 5: 跑测试 + 全套**

Run: `./build/Debug/soft_raster_tests.exe --only color_view_clear`（输出贴进 notes）；全套 0 失败。

- [ ] **Step 6: Commit**

```bash
git add tests/unit/test_render_target.cpp docs/notes/M8-tile分箱与多线程.md
git commit -m "docs+test(M8.6): C8 假注释按算术改正，C4/C5 口径收紧，C9 换成当前树逐字输出"
```

---

## Task 7: Release 性能矩阵 + 观察者效应 + 交接账销账（#4、C7）

**Files:**
- Modify: `docs/notes/M8-tile分箱与多线程.md`（④、⑤、终值）
- No production code (临时测量用工作树除外，测完删除)。

**Interfaces:**
- Consumes: 已提交的 HEAD（Task 1–6 完成后）、`--bench`/`--dense`/`--backend`/`--threads`。
- Produces: 可整行粘贴的 A/B × {1,2,4,auto} 表、计时编译出去的对照行、spec §4 十四行交接账的终表。

- [ ] **Step 1: 干净 Release 重建**

Run:
```bash
cmake --build build --config Release --clean-first
./build/Release/soft_raster_tests.exe 2>&1 | tail -3
```
Expected: `[done] N 个用例，失败 0 个`；构建输出零 warning/error。

- [ ] **Step 2: 跑 A/B × 线程数矩阵**

逐条跑并保存完整 stdout（每条都含 `[offscreen]`/`[dense]`/`[bench]` 三行）：

```bash
./build/Release/soft-raster.exe --bench 60 --dense 100000 --width 1280 --height 720 --out sr_tmp_bmp/m86_a.bmp
./build/Release/soft-raster.exe --bench 60 --dense 100000 --width 1280 --height 720 --backend b --threads 1 --out sr_tmp_bmp/m86_b1.bmp
./build/Release/soft-raster.exe --bench 60 --dense 100000 --width 1280 --height 720 --backend b --threads 2 --out sr_tmp_bmp/m86_b2.bmp
./build/Release/soft-raster.exe --bench 60 --dense 100000 --width 1280 --height 720 --backend b --threads 4 --out sr_tmp_bmp/m86_b4.bmp
./build/Release/soft-raster.exe --bench 60 --dense 100000 --width 1280 --height 720 --backend b --threads 0 --out sr_tmp_bmp/m86_bauto.bmp
```
Expected: A 整帧 < 15 fps；B@auto ≥ 15 fps；B 各档 `rasterCpu / raster > 1`（线程数 >1 时）。若 A 意外 ≥15，按 spec §5.6 加壳数/预算重测，**不许改门**。

- [ ] **Step 3: 观察者效应对照（临时工作树）**

在仓库外建 detached 工作树，避免污染当前树：

```bash
git worktree add ../soft-raster-notiming --detach HEAD
```
在 `../soft-raster-notiming/src/bench/timer.h` 顶部加编译期开关（**只在工作树里**）：

```cpp
#ifdef SR_TIMING_OFF
namespace sr {
class Timer {
  public:
    Timer() = default;
    double elapsedMs() const { return 0.0; }
    double lapMs() { return 0.0; }
};
}  // namespace sr
#else
// ...原文件内容...
#endif
```
配置并构建（只建 app，省时间；定义直接写进工作树的 CMakeLists，接口最稳）：

```bash
# 在 ../soft-raster-notiming/CMakeLists.txt 的 project(...) 之后加一行（仅工作树）：
#   add_compile_definitions(SR_TIMING_OFF)
cmake -S ../soft-raster-notiming -B ../soft-raster-notiming/build-notiming -DSR_BUILD_APP=ON -DSR_BUILD_TESTS=OFF
cmake --build ../soft-raster-notiming/build-notiming --config Release --clean-first
```

每档跑 3 次 60 帧，记录 `[offscreen] 平均`：
```bash
../soft-raster-notiming/build-notiming/Release/soft-raster.exe --bench 60 --dense 100000 --width 1280 --height 720 --out ../soft-raster-notiming/no_t.bmp
```
与 Step 2 的 A / B@auto 平均帧时间对比，算差值百分比。**判据不是"必须可忽略"**：如实写方向与量级，并解释 B 的每 tile 两次时钟读在 920 tile × 8 DC 下的量级。

- [ ] **Step 4: 删除临时工作树**

```bash
git worktree remove --force ../soft-raster-notiming
git worktree list
```
Expected: 只剩主工作树；`git status --short` 干净。

- [ ] **Step 5: 写 notes ④ 与 ⑤**

- ④：把 Step 2 的表与 Step 3 的对照行按 M8 notes 既有表格风格写入；每行标命令、构建配置、帧数；给出"观察者效应在本夹具上占整帧 X%"。
- ⑤：把 spec §4 十四行逐条销账：#1/#2/#5/#6/#7/#9/#10/#11 已在计划（一）关闭；#3 无需改动；#4/#8/#12/#13/#14 在本计划关闭，逐条写代码位置与用例名。再加 C1–C9 的关闭表（C3 已关闭、C9 见 Task 6）。
- 更新 notes 头部的"进行中"为完成态与终值（用例数、锚、性能门）。

- [ ] **Step 6: Commit**

```bash
git add docs/notes/M8-tile分箱与多线程.md
git commit -m "docs(notes)(M8.6): Release A/B×线程数实测表、计时编译出去的观察者效应对照、§4 十四行交接账与 C1–C9 销账"
```

---

## Task 8: 文档重锚与教学章（spec §7）

**Files:**
- Create: `docs/guide/12-tile 分箱与多线程.md`
- Modify: `docs/guide/10-调试视图与计时.md`, `docs/guide/README.md`
- Modify: `README.md`
- Modify: `docs/superpowers/specs/2026-11-21-soft-raster-design.md`（§7.1 管线行、§8 M8 行）
- Modify: `docs/superpowers/specs/2026-11-30-soft-raster-m8-tiled-mt-design.md`（§5.8 状态）

**Interfaces:**
- Consumes: Task 1–7 的最终代码、测试名、性能数字与 notes。
- Produces: 用户能照着复跑的 M8 文档；所有 `file:line` 指向当前树。

- [ ] **Step 1: 写 guide 第 12 章**

结构照 `docs/guide/README.md` 的固定结构：
1. 问题：为什么单线程逐像素在 1280×720 高密度下过不了 15 fps（引用 M8 notes 的 A 基线，不重抄数字）；
2. 最小片段：一个 4×4 tile 的 `TileGrid` 手算 + 一个 `parallelFor` 玩具池（可单文件编译，打印每 tile 的像素集合总和 = 全帧像素数）；
3. 指回仓库：`tile_bin.h`、`geometry_pass.h`、`pixel_pass.h`、`backend_b.cpp`、`thread_pool.h` 的 file:line；
4. 坑：D4 的否决方案、tile 局部坐标错觉、per-tile stats 的 merge 顺序、`view()` 的 stride 继承；
5. "你应该看到 X；如果看到 Y，说明 Z 错了"：至少 3 条（B@1 与 A 逐字节相同、B@N 的 `rasterCpu/raster`、TILEBIN 在 A 下的 `NO BINS`）。
所有片段必须真编译过（在 `build/guide-scratch-12/` 之类 gitignored 目录，测完可删）；数字必须真跑。

- [ ] **Step 2: 更新 guide 10 与 guide README**

- `10-调试视图与计时.md`：V 五档改六档，补 TILEBIN 数据来源与 A 下标签；计时口径补 `CPU`（`msRasterCpu`）与 A/B 的 `R ≈ CPU` / `CPU > R`。
- `guide/README.md`：章节表加第 12 行；更新记录加 `v0.3 — 2026-12-12（批次三：08–12）`，写明 08–11 已写、12 新增、数字来自哪些实跑；删掉"08–11 尚未写出"的过期句。

- [ ] **Step 3: 更新 README**

- 里程碑表 M8 行改 ✅（链接新 notes；验收数字写实测 A/B@auto fps）。
- 运行块补：
  `./build/Release/soft-raster.exe --bench 60 --dense 100000 --backend b --threads 4`
  与 `--view tilebin`。
- 键位表：V 六档（color → depth → gray → normal → overdraw → tilebin）、新增 `N`（A→B@1→B@2→B@4→B@auto→A）。
- HUD 第一行说明补 `BACKEND/THR`；计时口径段补 `CPU`。
- 删除 M7 的"已知限制 SetCapture"段（已关闭），改为指向 M8 notes 的关闭记录。

- [ ] **Step 4: 更新两份 spec**

- 上游 design §7.1 的管线图行按 D1 改成"A: 标量逐像素；B: 分箱 + 多线程（M8）+ 微 tile/SIMD（M9）"。
- 上游 design §8 的 M8 行在 Task 7/8 的实测与肉眼门后标 ✅；若肉眼门未完成，写"机器项 ✅，肉眼门待产品方"。
- M8 spec §5.8 写实际状态：机器可测项通过；肉眼门需产品方按给出的命令确认。

- [ ] **Step 5: 重锚受影响的 file:line**

Run: `grep -rn 'src/app/main.cpp:[0-9]' docs/guide docs/notes/M8-tile分箱与多线程.md`，对照 `nl -ba src/app/main.cpp` 更新本轮改动使其偏移的引用；至少覆盖 guide 10 与 notes 中 main.cpp/cmdline.cpp 的行号。跑 `PYTHONIOENCODING=utf-8 python -I build/lead-check/citecheck.py`（若脚本存在），输出 0 问题。

- [ ] **Step 6: 机器验收（最终）**

```bash
cmake --build build --config Debug
./build/Debug/soft_raster_tests.exe 2>&1 | tail -1
cmake --build build --config Release --clean-first
./build/Release/soft_raster_tests.exe 2>&1 | tail -1
./build/Release/soft_raster_tests.exe --only color_view_clamps 2>/dev/null | grep -c "\[skip\]"   # 必须为 0（M4 防呆）
export PATH="/c/msys64/ucrt64/bin:$PATH"
cmake --build build-gcc && ./build-gcc/soft_raster_tests.exe 2>&1 | tail -1
ctest --test-dir build -C Debug --timeout 60
ctest --test-dir build -C Release --timeout 60
./build/Debug/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --out sr_tmp_bmp/final_a.bmp
./build/Debug/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --backend b --threads 8 --out sr_tmp_bmp/final_b.bmp
md5sum sr_tmp_bmp/final_a.bmp sr_tmp_bmp/final_b.bmp assets/golden/*.bmp out.bmp
git status --short
```
Expected: 三侧 0 失败、零警告；A/B 离屏 md5 都是 `4d988faa…`；三张参考图 md5 不变；`assets/` 干净。

- [ ] **Step 7: 窗口冒烟 + 肉眼门交接**

Run: `./build/Release/soft-raster.exe --dense 100000 --width 1280 --height 720 --backend b --threads 4 --auto-close 120`
Expected: 退出 0、无断言/崩溃；终端无错误。
把以下肉眼门步骤写进最终消息（**由产品方执行**，不由实施者代签）：
1. 窗口里按 `N` 五次：HUD 的 `BACKEND`/`THR` 依次 A → B 1 → B 2 → B 4 → B auto → A，画面不闪不崩、帧率变顺；
2. `V` 走到 `TILEBIN`：B 下看见 40×23 格按 bin 密度上色；切回 A 后同一视图是正常 COLOR 帧且第二行 `TILEBIN (BACKEND A: NO BINS)`；
3. `--dense 100000` 下按 `B`：终端消息说明 dense 夹具不受影响，画面不动；
4. 右键拖出窗口再松开、按住右键时点左键再放开：右键跟手不丢。

- [ ] **Step 8: Commit**

```bash
git add docs/guide/12-tile\ 分箱与多线程.md docs/guide/10-调试视图与计时.md docs/guide/README.md README.md docs/superpowers/specs/2026-11-21-soft-raster-design.md docs/superpowers/specs/2026-11-30-soft-raster-m8-tiled-mt-design.md
git commit -m "docs(guide+README+spec)(M8.6): 第 12 章教学、TILEBIN/CPU 计时重锚、M8 收口状态与 §7.1 管线行"
```

---

## 最终整枝审查

所有 Task 完成后，按 `superpowers:executing-plans` 的终审流程：从分叉点 `426296b` 到 HEAD 生成 review package，派 fresh reviewer 以 spec/plan 为权威复核；Critical/Important 一次修复波（每条 RED→GREEN + 全套），Minor 进 ledger。终审通过后删除本计划的 SDD 工作区（保留其他计划的），再按产品方选择合并/推送。

## 收尾账（必须进最终消息）

- 三侧终值（Debug/Release/g++）与 `[done]` 原文。
- 离屏 A/B md5、三张 golden md5。
- Release A/B × {1,2,4,auto} 的 fps 表（至少 A 与 B@auto 的门结果）。
- 所有 `Ruling:` 行（若有）与 deferred minor。
- 肉眼门四项的**待产品方确认**状态——不许写成已通过。
