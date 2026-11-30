# M7 交互打磨 实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 把 M5/M6 已经存在但看不见摸不着的内部状态（逐像素覆盖次数、网格边、分阶段耗时）接到屏幕上，并补齐轨道相机的 pan 与 W/B/T 三个键位——交付 spec 定义的"导入模型、转视角、切视图、看统计"终态可演示版本。

**Architecture:** 两个新的 debug 通道（overdraw 计数缓冲、线框线段缓冲）都挂在 `RenderTarget` 上，**开关就是指针本身**（`values == nullptr` / `wireframe == nullptr` = 关闭，沿 `state.stats != nullptr` 的既有房风）；线框走**延迟描边**：`drawRange` 期间只收集屏幕空间边，帧末在 sink **之后**、HUD **之前**统一用整数 Bresenham 描一遍并读真实深度做 hidden-line，因此线框在五种视图下都叠得上。`Varyings`、`PipelineState`、`drawModel` 签名、`surface.cpp` 一个都不动——这是"关闭时逐字节不变"验收能成立的结构原因。

**Tech Stack:** C++20；CMake + MSVC（主路径）/ MSYS2 g++（次路径）；自建 harness（`SR_TEST`/`SR_ASSERT`/`SR_ASSERT_NEAR`/`SR_ASSERT_EQ`）；CTest；零第三方渲染依赖。

**Spec:** [`docs/superpowers/specs/2026-11-28-soft-raster-m7-interaction-design.md`](../specs/2026-11-28-soft-raster-m7-interaction-design.md) —— §2 的目标/非目标/反目标、§4 的方案（W1 延迟描边、overdraw 语义、pan 形状、键位重映射）、§7 的验收全部权威；§8 的两问裁定（Q1 延迟描边、Q2 `B` 保持 fallback-cube-only）**已定，不要重开**。上游是 `2026-11-21-soft-raster-design.md`。**本计划对 §4.4/§9 有三处偏离，全部列在下面的"本会话复核"一节，实施时照计划做并把偏离记进 ledger。**

## Global Constraints

逐字来自设计文档 §2/§3 与上游 spec，每个任务的隐含要求都包含这一节：

- **反目标 #1（硬验收）**：**破坏任何既有 golden 的逐字节一致性即算失败**。overdraw/线框关闭时 color 与 depth 路径必须与 M6 完全相同。**本里程碑不重生成任何 golden**（纪律 #4：参考图只在产品方肉眼验收后才可重生）。
- **反目标 #2**：不许动 `Varyings` 的 12-float 无填充不变量（`src/render/vertex.h:22-24` 的 `kVaryingFloatCount` 与 `static_assert`）。W2 方案已否决，不要"顺手"实现它。
- **反目标 #3 / C5**：overdraw 累加与线框画点必须是内联的直写，不许虚派发、不许在覆盖循环里分配内存。
- **反目标 #4**：关闭时不许有成本——overdraw 关闭 = 热路径只多一个恒假分支；线框关闭 = 零额外遍历。
- **反目标 #5（假注释）**：任何"某键做某事""某缓冲存某值"的注释必须与落地代码一致。本项目已因此扫掉 27+ 处。
- **C4**：`<windows.h>` 只出现在 `src/app/`。新逻辑进 core（`src/render/`、`src/scene/`）或不含 Win32 的 app TU（`view_mode.cpp`/`scene.cpp` 先例），要能被 tests 链接。
- **C8**：core 输出一律 top-down（第 0 行 = 顶部）。pan 的屏幕→世界换算与线框的 y 坐标都遵守这条；翻转只在既有 `Viewport::project` 点发生。
- **C1′**：数值断言一律容差；含 `pow` 的字节值只在端点与"同输入两次调用"上断言（见 M7.3 的色阶测试写法）。
- **零警告地板**：MSVC `/W4 /utf-8`、GNU `-Wall -Wextra -ffp-contract=off`。
- **新文件必须手工列进 CMakeLists**：core 源列表在 `CMakeLists.txt:23-42`（**不是 GLOB**），tests 源列表在 `:92-147`。漏列 tests 文件会让整个 TU 被链接器丢掉，**一条用例都不跑且不报错**（`:86-88` 的注释解释了为什么）。
- **行数中性**：改既有注释时保持行数。加代码躲不开漂移，而 `docs/guide/` 里 `file:line` 引用最密的两处正是 `render_backend.cpp` 与 `main.cpp`。实测（**快照于 251dd0e；判据是命令，不是这里的数字**——guide/notes 一改计数就漂，本里程碑这种自指漂移已犯过两次，对账前重跑即可）：`for f in main.cpp render_backend.cpp; do printf "%s 处数=%s 去重=%s\n" "$f" "$(grep -o "$f:[0-9]\+" docs/guide/*.md | wc -l)" "$(grep -o "$f:[0-9]\+" docs/guide/*.md | sort -u | wc -l)"; done` ⇒ `main.cpp` 31 处（去重 29 对）、`render_backend.cpp` 33 处（去重 32 对）。口径两条：该模式同样命中 `tests/main.cpp:…`（测试端 main，9 处）；`main.cpp` 裸文件名与 `src/app/` 前缀两种写法并存（前缀 7 处，都计入同一处数）。⇒ 统一在 M7.10 修，不要留到"以后再对"。
- **数字纪律**：本计划每个数字都标了产生命令；实施时**落地前重新 grep 复核行号**（设计文档 §9 自己就有一处失效陈述，见下）。
- **验证纪律四条**（产品方定的）：① 每个新测试文件配一轮变异验证，一次 abort 的变异运行不算证据（必须给断言级红）；② 构建失败时绝不读测试结果（规程 A 的形状已内置）；③ Release 一律 `--clean-first`；④ golden 前必先肉眼验收。
- **一个文件同一时刻只有一个代理在写**；代理声称交付时先 `wc -l` 确认文件真在盘上。

## Review Focus

设计文档隐含、但没有任何一条快乐路径测试会抓到的五类失败。每行都有归属任务与具名测试：

1. **帧序**：描边若在 `g_sink.present()` **之前**，切到 DEPTH/GRAY/OVERDRW 时线框被整张覆写掉、**整体消失**，而在 COLOR 视图下一切正常——快乐路径抓不到。合理期待：五种视图下线框都看得见。⇒ **M7.2 `wireframe_strokes_survive_the_depth_sink_when_applied_after_it`**（把顺序不变式编码进 core 级测试）。
2. **后画的填充把先画的线抹掉**：就地"扇形填完就描边"时，任何**内部覆盖到该像素**的后续三角形都会擦掉它。**（实测纠正：共边三角形擦不掉——第二个三角形自己会重描同一条边，所以"共享边"不是正确的夹具；真正的症状来自**不共边**的后画三角形覆盖前一条边的中段。）** 合理期待：一条边的像素在**所有**填充完成后仍然完整。⇒ **M7.2 `wireframe_edge_survives_a_later_non_adjacent_overlap`**（第三片三角形覆盖第一条边的中段，其自身边界不与该边重合）。
3. **计数点位置**：`++` 若落在深度测试**之后**，被遮挡的浪费就看不见（那不是 overdraw 的本义，§4.2 已定）。合理期待：重叠区计数含被深度拒绝的片元，且逐像素计数之和 == `fragmentsCovered`。⇒ **M7.3 `overdraw_counts_fragments_rejected_by_depth_test` + `overdraw_pixel_counts_sum_to_fragments_covered`**。
4. **pan 的两轴符号**：与 `orbit` 同一族坑（`camera.h:34-40` 记录了第一版两轴都写 `+=` 导致水平反向）。写反一轴的症状不是崩溃而是"模型往反方向跑"。合理期待：光标下的点跟着光标走，两轴**各自**成立。⇒ **M7.4 `pan_keeps_the_cursor_point_under_the_cursor`**（投影断言，不是断言内部基向量）。
5. **休眠接线 / 关闭时零成本**：新增的 `toggleBackfaces`/`toggleTiming` 若 win32 设了、main 不消费，键位"没反应"而 468 条用例全绿（现役教材：`input.h:83` 的 `windowResized` 从被赋值过、没人读）。合理期待：每个新事件字段既有 setter 又有唯一消费者；关闭的两个通道一个字节都不写。⇒ **M7.0/M7.2/M7.3 的哨兵断言 + M7.7 的消费者 grep 门**。

---

## 文件结构

**新建**

| 文件 | target | 责任 |
|---|---|---|
| `src/render/wireframe.h` / `.cpp` | core | `WireSegment`、`WireframeBuffer`、`collectPolygonEdges`（屏幕空间轮廓边收集 + 平凡剔除）、`strokeLine`（整数 Bresenham + 深度内插 + hidden-line）、`strokeWireframe`（帧末统一描边）。**均不含 Win32，可单测** |
| `tests/unit/test_wireframe.cpp` | tests | 线步进器、边收集、描边与 sink/深度交互的断言（M7.1 建文件，M7.2 扩） |
| `docs/notes/M7-交互打磨与调试视图.md` | 文档 | 学习笔记（每章一篇的惯例） |

**修改**

| 文件 | 改什么 | 文档引用条数（快照 251dd0e；判据是命令 = `grep -o "<文件名>:[0-9]\+" docs/guide/*.md \| wc -l`；子串匹配，误配见表注） |
|---|---|---|
| `src/render/render_target.h` | `OverdrawTarget` 新类型；`RenderTarget` 加 `overdraw` + `wireframe` 两字段；`struct WireframeBuffer;` 前向声明 | 6 |
| `src/render/render_target.cpp` | `OverdrawTarget::clear()` | 2（净 1） |
| `src/render/render_backend.cpp` | 覆盖判定后 `target.overdraw.add(x, y)` 一行；裁剪后 `collectPolygonEdges(...)` 一处 | **33** |
| `src/render/sink.h` | `View` 加 `Overdraw`（同一行，**行数中性**）；`kOverdrawRampTop`；**更正 D23 那句"以后的 overdraw 计数走普通 FS"**（行数中性） | 6 |
| `src/render/sink.cpp` | `case View::Overdraw` 色阶 | 12（净 7） |
| `src/app/view_mode.h` | `ViewMode` 加 `Overdraw`（同一行）；**更正同一句预言**（行数中性） | 3 |
| `src/app/view_mode.cpp` | `planView` 加 `Overdraw` 路由 | 8（净 2） |
| `src/scene/camera.h` | `pan()` | **1**（近零：guide 10 的 pan 锚一处） |
| `src/app/scene.h` / `.cpp` | `timingHudLine()` 纯函数（**追加在文件末尾**，不动既有行号） | 6（净 1）/ 16（净 10） |
| `src/app/input.h` | `toggleBackfaces`、`toggleTiming`（追加在结构体末尾 `windowResized` 之前） | 1 |
| `src/app/win32_window.cpp` | `case 'B'`、`case 'T'`；`WM_RBUTTONDOWN/UP` 补 `SetCapture/ReleaseCapture` | 4 |
| `src/app/main.cpp` | 全局开关、`g_overdraw`/`g_wireBuf` 通道接线、W/B/T 消费、右键 pan + 转台门控、sink 后描边、HUD 第 4 行与状态位、`%4`→`%5` | **31（净 22）** |
| `tests/unit/`：`test_render_target.cpp`、`test_sink.cpp`、`test_view_mode.cpp`、`test_draw_range.cpp`、`test_camera.cpp`、`test_scene.cpp`、`test_input.cpp` | 各自的用例 | — |
| `CMakeLists.txt` | `:42` 后加 `src/render/wireframe.cpp`；`:146` 后加 `tests/unit/test_wireframe.cpp` | — |
| `README.md`、`docs/superpowers/specs/2026-11-21-soft-raster-design.md`（§7.6 回写）、`docs/guide/05,09,10` | 键位表 / 视图循环 / 分界更正 / **file:line 修复** | — |

表注：判据命令是子串匹配，会顺带命中同尾文件——快照日（251dd0e）的误配数：`main.cpp` 9（`tests/main.cpp`）、`view_mode.cpp` 6（`test_view_mode.cpp`）、`scene.cpp` 6（`golden_scene.cpp`/`obj_scene.cpp`/`test_scene.cpp`）、`scene.h` 5（`golden_scene.h`）、`sink.cpp` 5（`test_sink.cpp`）、`model.cpp` 3（`test_model.cpp`）、`render_target.cpp` 1（`test_render_target.cpp`）⇒ 带"净"括号的格 = 表值−误配。**本列只有一个口径**：格值一律是上式命令的处数；数字是快照，判据是命令，对账前重跑（:27、:1103 同一句话）。最密两处仍是 `render_backend.cpp`（33）与 `main.cpp`（31）。

**不动**（这是设计的证据，不是遗漏；括号内为上式快照值——pipeline/stats/surface 无同尾误配，model.cpp 的 13 含 3 处 `test_model.cpp` 误配（见表注，净 10））：`src/render/pipeline.h`（11）、`src/render/stats.h`（11；overdraw 复用 `fragmentsCovered`，不加新计数）、`src/render/vertex.h`、`src/loader/model.h/.cpp`（5+13）、`src/app/surface.cpp`（5）、`src/scene/golden_scene.cpp`、任何 `assets/golden/*`。

## 本会话复核（2026-11-29，写计划时实测）

设计文档 §9 的"已核实事实"我逐条重新 grep 过：`camera.h:41-48/50-55`、`render_target.h:52-55`、`render_backend.cpp:83-120/152`、`sink.h:18-30`、`view_mode.h:14-20`、`view_mode.cpp:8-23`、`pipeline.h:113-123`、`stats.h:24/39-43`、`input.h:48/54`、`win32_window.cpp:161-182/236-257`、`main.cpp:130/157/175/205/216-217/225/244/403/407/480-487/494-501`、`scene.h:144`、`scene.cpp:204`、`overlay_font.h:21`、`model.h:123`、`CMakeLists.txt:23-42/92-147` —— **全部成立**。B/T 确实空闲（键表 `:236-257` 无冲突）。

**三处偏离已于 2026-11-29 经产品方逐条批准（"三处全认"），按本计划做：**

1. **开关的位置**：§9 建议"按 `depthTest` 先例在 `PipelineState` 加默认 false 的新字段"。本计划把开关做成 `RenderTarget` 上的**指针本身**。理由：(a) 于是 `pipeline.h`、`model.h`、`model.cpp` 一字不动（省下其文档引用 11+5+13 处的漂移，快照 251dd0e、判据同文件结构表；也省下给 `drawModel` 加第 9、10 个参数）；(b) 开关与缓冲是同一个事实，不会出现"flag 开了但缓冲没接"的休眠组合；(c) 与 `bump(stats, ...)` 靠 `stats != nullptr` 门控完全同形。
2. **overdraw 缓冲的拥有者**：§9 说在 `surface.cpp` 两处各加一块 `m_overdraw` 并"在 resize 时清零"。**"resize 时清零"没有对应代码路径**：上游 spec `:245` 定"窗口尺寸不可拖拽缩放"，且实测 `grep -n "WM_SIZE" src/app/*.cpp` 零命中、`windowResized` 从无赋值。本计划让 `main.cpp` 的命名空间级 `g_overdraw` 持有内存、`renderFrame` 仅在该视图那一帧 `assign` 清零。理由：Surface 拥有的话，golden/离屏路径的 target 会被无条件接上缓冲 ⇒ 关掉也在计数 ⇒ 直接违背反目标 #4。
3. **`pan` 的签名**：§4.4 写的是 `pan(float dxPixels, float dyPixels)`。本计划取四参数 `pan(dx, dy, fovYRadians, viewportHeightPx)`。理由：世界/像素比必须来自投影本身；默认 1280×720 + 60° fov + distance 5 下，任何 `distance × 常数` 的系数都与真值差约 2 倍，"跟手"会肉眼可见地失败（§7.2 的门），而四参数让这条门可被 M7.4 的投影断言钉死。`camera.h` 的文档引用设计时为 0；快照 251dd0e 复测 1 处（guide 10 的 pan 锚）⇒ 漂移代价仍近零。

**基线（实测于 2026-11-29，HEAD `4f8aa1f`，工作区干净）**

- 用例数：**基线 468**，判据是测试**二进制打印的执行条数**（`./build/Debug/soft_raster_tests.exe` 的收尾行）。
  `grep -rho "SR_TEST(" tests/ | wc -l` 会得 **476**，恒多 **8** —— 来源是 `harness.h:5`（注释里的用法示例）
  与 `harness.h:65`（`#define SR_TEST(name)`）两处字面量，加上 `test_golden_lit.cpp` 的 `#else` 分支里
  那些只为"图缺失时报错"存在的 skip 桩。**验收数字一律用二进制口径**；grep 口径只能用来发现
  "某个 TU 一条都没登记"（那是漏列 CMakeLists 的征兆），不能当执行数。
  （M7.0 实施时实跑核对：基线 468、加 4 条后打印 472、grep 480 ⇒ 差 8 得到两次独立复现。）
- golden md5：`md5sum assets/golden/*.bmp` ⇒
  `e3b881c12c47aa8fc61d045152af3862  m3_cube.bmp` /
  `1f767a114a49d38c454448eec4465d51  m4_textured_cube.bmp` /
  `7ffdeca771d7cc41a4c60fbb7a347bfc  m6_lit_sphere.bmp`
  （注意：M3 从来不做 md5 门禁，参考图停在 `3f8cc2a`；这三条只是"同一个树前后一致"的证据，不是绝对判据。）
- 离屏帧基线（M7.0 Step 2 生成、M7.9 收尾核对，**必须逐字节相同**）：这是唯一覆盖 `renderFrame` 的锚——ctest 的 golden 比对走 `golden_scene.cpp`，**不经过 `renderFrame`**，所以 main.cpp 的接线错误在单元测试里是隐形的。

## 验证规程

**规程 A（每个任务的收尾，MSVC 主路径）**——构建失败时绝不读测试结果：

```bash
cmake --build build --config Debug 2>&1 | tee /tmp/m7-build.log
out=$(grep -E "warning|error" /tmp/m7-build.log); if [ -n "$out" ]; then echo "结论作废：$out"; else ctest --test-dir build -C Debug --timeout 60; fi
```

**规程 B（g++ 次路径，在 M7.1/M7.3/M7.4/M7.7/M7.10 各跑一次）**：

```bash
cmake --build build-gcc 2>&1 | tee /tmp/m7-gcc.log
out=$(grep -E "warning|error" /tmp/m7-gcc.log); if [ -n "$out" ]; then echo "结论作废：$out"; else ctest --test-dir build-gcc --timeout 60; fi
```

若 `build-gcc` 未配置过：`cmake -S . -B build-gcc -G "MSYS Makefiles" -DCMAKE_MAKE_PROGRAM=/c/msys64/usr/bin/make.exe -DCMAKE_CXX_COMPILER=/c/msys64/ucrt64/bin/g++.exe -DSR_BUILD_APP=OFF -DCMAKE_BUILD_TYPE=Debug`（README:26-29）。

**单条用例**（CTest 只注册了一个 `unit` 用例，过滤要走可执行文件）：

```bash
./build/Debug/soft_raster_tests.exe --only <名字子串>
./build-gcc/soft_raster_tests.exe   --only <名字子串>
```

`--only` 过滤的是**用例名**（`SR_TEST(...)` 的标识符）子串，**不是文件名或 TU 名**：`--only pipeline_integration` 匹配 0 条而且不报错，看起来像"全绿"。要跑某个文件的全部用例就写该文件用例名的公共前缀，或者直接跑全量（M7.2 实测踩到）。

---

## Task M7.0: `OverdrawTarget` —— 逐像素计数缓冲（core 地板）

**Files:**
- Modify: `src/render/render_target.h`（在 `DepthTarget` 之后、`RenderTarget` 之前插入新类型；`RenderTarget` 在 `:52-55`）
- Modify: `src/render/render_target.cpp`
- Test: `tests/unit/test_render_target.cpp`（末尾追加）

（本任务**不碰 `main.cpp`**——开关全局要到真正消费它的 M7.8/M7.9 才声明，提前 nine 个任务放三个没人读的变量，既可能被 g++ 的 `-Wunused` 系列挑出来，也正是本项目"声明了没人读的字段"那一族反面教材。）

**Interfaces:**
- Produces: `sr::OverdrawTarget{uint8_t* values; int width; int height; int stride;}` + `clear()/add(int,int)/read(int,int) const/contains(int,int) const`；`sr::RenderTarget` 多一个字段 `overdraw`（默认 `values == nullptr` = 本帧不计数）。M7.3 消费 `add`，M7.3 的 sink 消费 `read`。

- [ ] **Step 1: 建分支**（本仓库惯例：不开 worktree，直接在分支上走）

```bash
git checkout -b feat/m7-interaction
```

- [ ] **Step 2: 记录三条基线**，把输出原样贴进 `.superpowers/sdd/` 的 M7 ledger（ledger 不在 git 里，别只写进会话）

```bash
grep -rho "SR_TEST(" tests/ | wc -l
md5sum assets/golden/*.bmp
cmake --build build --config Debug
./build/Debug/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --out build/m7-baseline.bmp
md5sum build/m7-baseline.bmp        # 这一条是 renderFrame 的锚，M7.9 收尾必须逐字节相同
```

- [ ] **Step 3: 写失败用例**（`tests/unit/test_render_target.cpp` 末尾）

夹具的牙齿在 `stride != width` 与 `nullptr` 两处；饱和与越界是 `ColorTarget::writePacked` 的同族纪律。

```cpp
SR_TEST(overdraw_target_add_saturates_at_255_and_does_not_touch_neighbours) {
    std::vector<uint8_t> mem(4 * 2, 0);
    sr::OverdrawTarget od{mem.data(), 4, 2};
    for (int i = 0; i < 300; ++i) od.add(1, 0);
    SR_ASSERT_EQ(od.read(1, 0), 255);        // 饱和：uint8_t 回绕成 44 是最坏症状（画面闪）
    SR_ASSERT_EQ(od.read(0, 0), 0);          // 邻居一个没加到
    SR_ASSERT_EQ(od.read(2, 0), 0);
}

SR_TEST(overdraw_target_addresses_by_stride_not_width) {
    // 4 列的视图放在跨度 6 的父缓冲里（DepthTarget 复审 I1 的同一条教训：
    // 用 width 当跨度时 y>0 会落到上一行的第 4 列，而单测里 width==stride 看不出）。
    std::vector<uint8_t> mem(6 * 3, 0);
    sr::OverdrawTarget od;
    od.values = mem.data(); od.width = 4; od.height = 3; od.stride = 6;
    od.add(2, 2);
    SR_ASSERT_EQ(mem[2 * 6 + 2], 1);
    SR_ASSERT_EQ(mem[1 * 6 + 2], 0);
    SR_ASSERT_EQ(od.read(4, 2), 0);          // x 越界：静默丢弃
    SR_ASSERT_EQ(od.read(2, 3), 0);          // y 越界
    SR_ASSERT_FALSE(od.contains(4, 2));
    SR_ASSERT(od.contains(3, 2));
}

SR_TEST(overdraw_target_with_null_values_is_a_noop_not_a_crash) {
    sr::OverdrawTarget od;                   // 这就是"关闭"的样子
    od.clear();
    od.add(0, 0);
    SR_ASSERT_EQ(od.read(0, 0), 0);
    SR_ASSERT_FALSE(od.contains(0, 0));
}

SR_TEST(overdraw_target_clear_zeroes_the_view_rect_only) {
    std::vector<uint8_t> mem(6 * 2, 7);      // 跨度 6，视图只有 4 列 ⇒ 每行末尾两列是 padding
    sr::OverdrawTarget od;
    od.values = mem.data(); od.width = 4; od.height = 2; od.stride = 6;
    od.clear();
    for (int y = 0; y < 2; ++y)
        for (int x = 0; x < 4; ++x) SR_ASSERT_EQ(od.read(x, y), 0);
    SR_ASSERT_EQ(mem[4], 7);                 // padding 不许被清：越出 width 去 memset 整行的实现
    SR_ASSERT_EQ(mem[5], 7);                 // 会让"计数"写到邻居 tile 的地盘上（M8 的 tile 前因）
    SR_ASSERT_EQ(mem[10], 7);
}
```

- [ ] **Step 4: 跑一次确认编译失败**（`OverdrawTarget` 还不存在）

Run: 规程 A。Expected: `error C2039: "OverdrawTarget" 不是 "sr" 的成员`（g++ 侧 `has not been declared`）。

- [ ] **Step 5: 在 `render_target.h` 实现 `OverdrawTarget`**

`add`/`read`/`contains` **内联在头文件里**（它们在 `forEachCoveredPixel` 的最热循环上：一个非内联的 out-of-line 调用在"关闭"时也要付 call 开销，那就不再是"只多一个恒假分支"）；`clear()` 走 `.cpp`（每帧一次，不在热路径）。

```cpp
// 逐像素覆盖计数的非拥有视图（M7 的 overdraw 诊断）。values == nullptr 表示
// **本帧不计数**——开关与缓冲是同一个事实，不会出现"开关开着但没接缓冲"的休眠组合。
// uint8_t 饱和到 255：overdraw 的诊断价值在 1..8 这一档（色阶上限 kOverdrawRampTop 由 M7.3 在 sink 侧定义），
// 255 层重叠的场景在本项目里不存在，而为它翻一倍内存不值。
struct OverdrawTarget {
    uint8_t* values = nullptr;
    int width = 0;
    int height = 0;
    int stride = 0;                    // 单位：元素。与 width 分开（DepthTarget 复审 I1）

    OverdrawTarget() = default;
    OverdrawTarget(uint8_t* v, int w, int h) : values(v), width(w), height(h), stride(w) {}

    void clear();                                   // values == nullptr ⇒ 无动作
    bool contains(int x, int y) const { return values != nullptr && x >= 0 && x < width && y >= 0 && y < height; }
    void add(int x, int y) {                        // 越界/nullptr：静默丢弃（同 ColorTarget::writePacked）
        if (!contains(x, y)) return;
        uint8_t& v = values[static_cast<size_t>(y) * stride + x];
        if (v < 255) ++v;
    }
    uint8_t read(int x, int y) const { return contains(x, y) ? values[static_cast<size_t>(y) * stride + x] : 0; }
};
```

并在 `RenderTarget` 里加一个字段（`wireframe` 到 M7.2 才加，别提前塞一个没人写的指针）：

```cpp
struct RenderTarget {
    ColorTarget color;
    DepthTarget depth;
    OverdrawTarget overdraw;   // M7：values == nullptr ⇒ 光栅一个计数都不写
};
```

- [ ] **Step 6: 跑用例通过 + 规程 A 全量**

Expected: 4 条新用例 PASS；**二进制打印的执行条数 468 → 472**（grep 口径同时 476 → 480，恒差 8，见上面"基线"）；既有 golden 三条仍 PASS。

- [ ] **Step 7: 变异验证**（逐个改实现、重跑、**每次都必须断言级红而不是崩溃**，改完全部还原）

| 变异 | 预期变红的用例 |
|---|---|
| `add` 里 `values[y * width + x]`（拿 width 当 stride） | `..._addresses_by_stride_not_width` |
| `add` 去掉 `if (v < 255)`（回绕） | `..._saturates_at_255...` |
| `add` 去掉 `contains` 守卫 | `..._addresses_by_stride_not_width` 的**越界 `add` 段**（界外坐标写进来会污染 padding/邻居格）。**实跑教训**：只喂界内坐标的 add 断言杀不掉这个变异，而 `nullptr` 用例只会段错误——crash 不是证据，所以越界 `add` 必须有自己的断言。 |
| `clear` 按 `width` 而非 `stride` 逐行推进（或整块 memset） | `..._clear_zeroes_the_view_rect_only`（padding 槽位被清 ⇒ 红） |
| `read` 越界返回 `255` | `..._addresses_by_stride_not_width`（`read(4,2)`/`read(2,3)` 两处越界读；**实测纠正**：`..._null_values...` 与 `..._clear...` 的读全在界内或走 null 分支，杀不掉它） |

- [ ] **Step 8: Commit**

```bash
git add src/render/render_target.h src/render/render_target.cpp tests/unit/test_render_target.cpp
git commit -m "feat(render)+test: M7.0 OverdrawTarget 计数缓冲（开关即指针，stride 与 null 两条纪律各自有锚）

Co-Authored-By: Claude Code <noreply@anthropic.com>"
```

---

## Task M7.1: 屏幕空间线步进器 `strokeLine`（core，新文件）

**Files:**
- Create: `src/render/wireframe.h`
- Create: `src/render/wireframe.cpp`
- Modify: `CMakeLists.txt:42`（`src/scene/golden_scene.cpp` 之后加一行 core 源）
- Create: `tests/unit/test_wireframe.cpp`
- Modify: `CMakeLists.txt:146`（`tests/unit/test_view_mode.cpp` 之后加一行 tests 源）

**Interfaces:**
- Consumes: `ColorTarget::writePacked/readPacked/contains`、`DepthTarget::read`（越界返回 `+inf`）——`render_target.h:15-50`。
- Produces: `sr::WireSegment`、`sr::strokeLine(ColorTarget&, const DepthTarget&, const WireSegment&, uint32_t packed, bool hiddenLine)`、`sr::kWireDepthBias`。M7.2 用它实现 `strokeWireframe`。

- [ ] **Step 1: 建 `src/render/wireframe.h` 的 `WireSegment` + `strokeLine` 声明**

```cpp
#pragma once

#include <cstdint>
#include <vector>

#include "math/vec.h"
#include "render/render_target.h"
#include "render/vertex.h"     // ClipVertex（M7.2 的收集入口用）
#include "render/viewport.h"   // Viewport（同上）

namespace sr {

// 一条**屏幕空间**线段。坐标与 ScreenVertex::pos 同一系（像素、top-down，C8）。
// 带两端点的深度：hidden-line 要把线段的深度沿参数线性内插后与深度缓冲比。
struct WireSegment {
    float x0 = 0.0f, y0 = 0.0f, d0 = 0.0f;
    float x1 = 0.0f, y1 = 0.0f, d1 = 0.0f;
};

// 端点与表面**重合**的边必须画得出来，但两条路径算出的深度不会逐位相等
// （填充走平面方程在像素中心的值，描边走两端点深度沿屏幕直线的内插值——
// 同一平面上两者数学相同、浮点不同）。偏差取 1e-4：深度域是 [0,1]（非 reverse-Z），
// 1e-4 远大于 float 在这量级的累计误差，又远小于"藏在另一个面后面"的间距
// （M7.2 的 hidden-line 用例用一个被推后 0.01 的边来证明上界仍然拒得了）。
inline constexpr float kWireDepthBias = 1e-4f;

// 整数 Bresenham（循环内无除法——深度内插的 `1/steps` 提到循环外算一次，循环体里只有乘法与
// 加法）：把线段以 1px 写进颜色目标。**八角对称只在非 tie 处严格成立**：端点按 (y,x) 规范化之后，
// 偶数增量的 tie 一律堆向规范化后的起点，所以"镜像/转置后像素集合互逆"在 tie 处不再成立——
// 这是刻意换来绕向无关性（mesh 共享边必被相邻三角形反向各生成一次），不是漏改。
// hiddenLine == true ⇒ 逐点比较内插深度与 depth，只画可见的一段。
// **只写 color，绝不写 depth**：描边发生在帧末 sink 之后，污染深度就会让后画的线
// 遮住先画的线（以及 HUD 之后任何一次深度读）。
void strokeLine(ColorTarget& color, const DepthTarget& depth, const WireSegment& seg,
                uint32_t packed, bool hiddenLine);

}  // namespace sr
```

- [ ] **Step 2: 写失败用例**（`tests/unit/test_wireframe.cpp`；`Canvas` 来自 `test_util.h`）

```cpp
#include <cmath>
#include <cstdint>
#include <vector>

#include "harness.h"
#include "math/vec.h"
#include "render/color.h"
#include "render/wireframe.h"
#include "test_util.h"

namespace {

constexpr int kN = 16;
const uint32_t kInk = 0xFF123456u;

// 把画布上所有非 0 像素的坐标收集出来。断言写成"像素集合"而不是"第几个像素"，
// 因为步进顺序不是接口的一部分（断顺序会让一个正确的镜像实现假红）。
std::vector<std::pair<int, int>> inked(const sr::ColorTarget& c, uint32_t want) { ... }

sr::WireSegment seg(float x0, float y0, float x1, float y1, float d0 = 0.5f, float d1 = 0.5f) {
    return sr::WireSegment{x0, y0, d0, x1, y1, d1};
}

}  // namespace
```

用例（名字与断言按下面五条落地；`inked()` 填上实现）：

- `wire_line_horizontal_writes_every_pixel_from_x0_to_x1_inclusive`：`Canvas c{16,16}` 颜色先清 0；描 `(3,7)-> (8,7)` ⇒ `inked` 恰好 6 个像素 `{3..8}×{7}`，且第 2/9 列仍是 0（端点闭区间是接口，写 `dx` 次而不是 `dx+1` 次是最常见的少一格）。
- `wire_line_uses_all_eight_octant_symmetry`：描 `(2,1)->(9,4)`（正斜率、非 45°）记下像素集合 A；描 `(1,2)->(4,9)`（转置）记 B；断言 `B == {(y,x) for (x,y) in A}`。夹具刻意不对称（`dx != dy`），把 `dx`/`dy` 对调的变异在这里必须红——**别用 45° 或方形线段**（M4 的"纯棋盘在转置下恒等"是同一族坑）。
- `wire_line_degenerate_segment_writes_exactly_one_pixel`：`(5,5)->(5,5)` ⇒ 1 个像素；再加一条 `(|Δx|,|Δy|) = (0,0)` 但坐标带 `.4` 小数（`(5.4,5.4)->(5.4,5.4)`）证明是取整后重合而不是浮点相等。
- `wire_line_clips_out_of_range_without_writing_neighbours`：描 `(-10,3)->(20,3)`（两端都在盒外，中间穿过）⇒ 只写 `x ∈ [0,15]` 的第 3 行，第 2/4 行全 0（`writePacked` 的静默丢弃纪律，越界写坏内存是本项目最贵的一类 bug）。
- `wire_line_never_writes_depth_and_honours_the_hidden_line_test`：`Canvas c{16,16}`；先把 `depth` 的第 3 行第 2 列写成 `0.2f`（线深度 0.5 ⇒ 这一点被拒），其余留 `1.0f`。`hiddenLine = true` 描 `(0,3)->(4,3)` ⇒ 颜色只有 `{0,1,3,4}×{3}` 四点，缺 `x=2`；同一条线 `hiddenLine = false` ⇒ 五点全上。两半各断言一次，"忘了读深度"与"读了但方向反"都能分辨。
- `wire_line_is_direction_independent`（**M7.1 修复轮追加**）：同一条线两个绕向 `(0,0)->(4,2)` 与 `(4,2)->(0,0)` 描出的**像素集合必须逐格相同**。Bresenham 在偶数增量的 tie 处默认是绕向敏感的（`(0,0)->(4,2)` 走 `(1,1),(3,2)`，反向走 `(1,0),(3,1)`），而 mesh 的共享边会被相邻两个三角形按相反绕向各生成一次 ⇒ 同一条边描成两排错开 1px 的线，直接撞 §7.2 的"完整白色线框"。**修法在步进器里而不是收集侧**：`strokeLine` 入口把端点按字典序规范化（连深度一起换），于是任何调用方都不可能生成"第二条错开的线"，M7.2 不必再去重。
- **bias 必须在本任务就有锚**（计划初稿把它推给 M7.2，那是错的：`kWireDepthBias` 住在 `strokeLine` 里，锚就该在这里，M7.2 只能端到端重验）。`hiddenLine = true` 时判定是 `线深 <= 缓冲深 + bias`，所以两个锚要各夹住 bias 的一侧（**方向别写反**，计划初稿写反过一次，实施时实测纠正）：缓冲深 = `0.5f - 5e-5f`（表面挡在线前**半个 bias** 以内）⇒ **必须画得出**；缓冲深 = `0.5f - 1e-3f`（表面挡在**前 10 个 bias**）⇒ **必须拒**。写反成 `0.5f + 1e-3f` 的话，那是"表面在线后面"＝画得出，任何 bias 变异都杀不掉。为什么不能用"深度正好相等"当锚：`<=` 是非严格的，去掉 bias 后相等仍然通过，那条断言永远杀不掉这个变异。

- [ ] **Step 3: 跑一次确认失败**

Run: `./build/Debug/soft_raster_tests.exe --only wire_line_`
Expected: 链接错误（`strokeLine` 未定义）——因为新 `.cpp` 刚建还没实现；确认 CMake 已把两个新文件列进去（否则报的是"一条用例都没匹配上"，那是漏列的征兆，见 `:86-88`）。

- [ ] **Step 4: 实现 `strokeLine`**（`src/render/wireframe.cpp`）

取整 → Bresenham → 每步算 `t = i / steps` 内插深度；`steps == 0` 自然退化成一次写。骨架（算法由签名与测试确定，实现者按此写）：

```cpp
void sr::strokeLine(ColorTarget& color, const DepthTarget& depth, const WireSegment& s,
                    uint32_t packed, bool hiddenLine) {
    int x = static_cast<int>(std::lroundf(s.x0));
    int y = static_cast<int>(std::lroundf(s.y0));
    const int x1 = static_cast<int>(std::lroundf(s.x1));
    const int y1 = static_cast<int>(std::lroundf(s.y1));
    const int dx = std::abs(x1 - x);  const int sx = (x < x1) ? 1 : -1;
    const int dy = -std::abs(y1 - y); const int sy = (y < y1) ? 1 : -1;
    const int steps = std::max(dx, -dy);        // 0 ⇒ 退化边，循环体正好走一次
    int err = dx + dy;
    for (int i = 0; i <= steps; ++i) {
        const float t = (steps > 0) ? static_cast<float>(i) / static_cast<float>(steps) : 0.0f;
        const float d = s.d0 + (s.d1 - s.d0) * t;
        // depth 越界返回 +inf（render_target.h:46）⇒ 盒外像素自然通过测试，交给 writePacked 丢弃。
        if (!hiddenLine || d <= depth.read(x, y) + kWireDepthBias) color.writePacked(x, y, packed);
        if (i == steps) break;
        const int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x += sx; }
        if (e2 <= dx) { err += dx; y += sy; }
    }
}
```

- [ ] **Step 5: 规程 A + 规程 B**（本任务起 g++ 侧必须过：新 TU + 新类型是两侧差异最容易冒的地方）

Expected: `wire_line_*` 5 条 PASS，执行条数 472 → **477**；两侧零警告。

- [ ] **Step 6: 变异验证**

| 变异 | 必须变红 |
|---|---|
| 循环条件 `i < steps` | `..._inclusive`（少写端点）、`..._degenerate_...`（写 0 个像素） |
| `if (e2 >= dy)` 与 `<= dx` 两支的 `dx`/`dy` 互换 | **实测：单靠"转置后像素集合互逆"这条断言杀不掉它**（变异后 A 退化成水平线、B 退化成竖线，`B == transpose(A)` 照样成立）。必须在同一条用例里再钉住 A 的**绝对落点**（逐格坐标集合，先跑出实测再写死），转置关系只当对称性检查用 |
| 去掉 `+ kWireDepthBias` | `wire_line_never_writes_depth_and_honours_the_hidden_line_test` 的 `0.5 - 5e-5` 半段（**bias 的锚在本任务，不在 M7.2**）|
| `lroundf` 换成 `(int)` 截断 | `..._degenerate_segment...` 的 `.4` 半段（截断后仍是同一点，故需 `x=5.6` 的另一半：补进该用例，断言 `(5.6,5.6)` 也落在第 5 列还是第 6 列——**先跑一次打印实际值再写死**，别猜） |

- [ ] **Step 7: Commit**

```bash
git add src/render/wireframe.h src/render/wireframe.cpp tests/unit/test_wireframe.cpp CMakeLists.txt
git commit -m "feat(render)+test: M7.1 整数 Bresenham 线步进器（八角对称、只写 color、hidden-line 带 bias）

Co-Authored-By: Claude Code <noreply@anthropic.com>"
```

---

## Task M7.2: 延迟描边 —— `WireframeBuffer` + 收集 + 帧末 `strokeWireframe`

**Files:**
- Modify: `src/render/wireframe.h` / `.cpp`
- Modify: `src/render/render_target.h`（`RenderTarget` 加 `wireframe`；`struct WireframeBuffer;` 前向声明）
- Modify: `src/render/render_backend.cpp`（`:147-152` 一带，裁剪之后、扇形之前）
- Test: `tests/unit/test_wireframe.cpp`

**Interfaces:**
- Consumes: M7.1 的 `WireSegment`/`strokeLine`/`kWireDepthBias`；`Viewport::project`（`viewport.h:19`）；`clipPolygonToFrustum` 的输出 `ClipVertex clipped[kMaxClippedVerts]` 与顶点数 `n`（`render_backend.cpp:142-152`）。
- Produces: `sr::WireframeBuffer`、`sr::collectPolygonEdges(const ClipVertex*, int, const Viewport&, WireframeBuffer&)`、`sr::strokeWireframe(RenderTarget&, const WireframeBuffer&, uint32_t)`；`RenderTarget.wireframe`（`nullptr` = 不收集）。M7.3 之后 `main.cpp` 消费。

- [ ] **Step 1: 写失败用例**（追加到 `tests/unit/test_wireframe.cpp`）

一个三角形进 `drawRange` 的接线证明 + 两条"设计 §4.1 的动机"证明。夹具用 `transformVS`（单位矩阵 uniforms）把顶点直接写在 clip 空间，`w = 1`，同 `test_draw_range.cpp:29-42` 的写法。

- `collecting_edges_changes_no_pixel_at_all`（反目标 #4 在 core 侧的锚）：同一张 `Canvas c{32,32}`、同一个三角形、同一条 `drawRange`，跑两遍——第一遍 `c.rt.wireframe == nullptr`，第二遍接一个真的 `WireframeBuffer` 但**不调用** `strokeWireframe`。断言两遍的颜色像素逐点相等，且第二遍 `buf.size() == 3`。为什么这样切：只断"指针没被改"证明不了任何东西；这条断言钉的是**收集这件事本身对画面零影响**——线的成本只在描边那一次遍历里，这正是 W1 相对就地描边的全部理由。
- `collect_polygon_edges_returns_the_outline_not_the_fan_spokes`：直接调 `collectPolygonEdges`，喂一个**四边形**（`n = 4`，模拟一个被裁出近平面的三角形）⇒ 断言 `size() == 4` 且四条边恰是 `(0,1)(1,2)(2,3)(3,0)`（**闭合边在**、**扇形辐条 `(0,2)` 不在**）。端点坐标按 `Viewport` 投影算，先打印一次实测再写死（数字纪律）。
- `collect_polygon_edges_drops_edges_wholly_outside_one_side`：`vp.width/height` 设 16×16；一条两端都在 `x < 0` 的边不入缓冲（平凡剔除，挡住 `x = -1e7` 那种巨型线段把一帧拖成几十万次循环）；一条跨边界的仍入。
- `wireframe_triangle_has_three_edges_after_one_drawRange`：接线的端到端证据 —— `Canvas` + 32×32 的 `WireframeBuffer buf`，`c.rt.wireframe = &buf`，`backend.drawRange(triangle, st, 0, 3)` ⇒ `buf.size() == 3`。
- `wireframe_edge_survives_a_later_non_adjacent_overlap`（**Review Focus 2**，原写法"两个共边三角形"已被实测否决）：16×16 画布上先画三角形 A，再画**与 A 不共边**的三角形 C，使 C 的**内部**盖住 A 某条边的中段（C 的边界不与该边重合，故 C 自己的描边补不回被擦的像素）。`strokeWireframe` 在**全部填充之后**调用 ⇒ 沿该边取样若干像素，断言全是线色。判定的牙齿在于"就地描边"变体下**最终像素断言**必须红（而不是只靠 `buf.size()` 或某个时序快照红）：那才是 W1 存在的理由本身。共享边的两片三角形仍值得留一组断言，但它的作用是证明"重复描同一批像素无害"，不是啃边锚。
- `wireframe_strokes_survive_the_depth_sink_when_applied_after_it`（**Review Focus 1**）：`present(Depth)` 之后再 `strokeWireframe` ⇒ 描边像素仍是线色；把顺序反过来（先描边再 present(Depth)）的等价写法作为对照断言"那时线色会被覆写掉"——**这条断言本身要写进测试**，否则将来有人把描边提前而无人察觉。
- `wireframe_coincident_edge_survives_the_bias` / `wireframe_edge_behind_the_surface_is_culled`（hidden-line 两侧）：先画一个不透明面写进深度，再描一条端点深度与该面**相同**（`d == 已存深度`）的边 ⇒ 画得出（bias 兑现）；同一条边深度 `+0.01` ⇒ 拒。两条放一起才能证明 bias 既不是 0 也不是天文数字。

- [ ] **Step 2: 跑一次确认失败** — Run: `./build/Debug/soft_raster_tests.exe --only wireframe_` / `--only collect_polygon`；Expected: 未定义符号。

- [ ] **Step 3: 实现 `WireframeBuffer` + `collectPolygonEdges` + `strokeWireframe`**

```cpp
// 每帧的线段收集缓冲（设计 §4.1 的"延迟描边"落在类型上）。调用方拥有本对象并
// 每帧 clear()；RenderTarget 只存指针，nullptr = 本帧根本不收集（关时零遍历）。
struct WireframeBuffer {
    std::vector<WireSegment> segs;
    void clear() { segs.clear(); }                 // 保留容量：稳态下每帧零分配
    bool empty() const { return segs.empty(); }
    size_t size() const { return segs.size(); }
};

// 收集一个裁剪后凸多边形的**轮廓**边：相邻顶点对 + 闭合边，共 n 条（不是扇形的辐条）。
// 平凡剔除：两端点都在同一侧之外 ⇒ 不入缓冲。
void collectPolygonEdges(const ClipVertex* clipped, int n, const Viewport& vp, WireframeBuffer& out);

// 帧末统一描边（必须在 sink 之后、HUD 之前调用，见 §4.1 Q1）。
inline void strokeWireframe(RenderTarget& target, const WireframeBuffer& buf, uint32_t packed) {
    for (const WireSegment& s : buf.segs) strokeLine(target.color, target.depth, s, packed, true);
}
```

`collectPolygonEdges` 的做法：把 `n` 个顶点各投影一次（`vp.project(clipped[k])` ⇒ `ScreenVertex` 的 `pos` 与 `depth`），再按 `(k, k+1 mod n)` 追加；`n < 3` 直接返回（防御：`clipPolygonToFrustum` 只会给 0 或 ≥3）。

- [ ] **Step 4: 在 `render_backend.cpp` 接线**——**只加两行**（`render_backend.cpp` 有 33 处 guide 引用，快照 251dd0e、判据同 :27 命令；能不加行就不加）

在 `:147`（`if (n == 0) { ... continue; }`）之后、扇形循环 `:151` 之前：

```cpp
        if (target.wireframe != nullptr) collectPolygonEdges(clipped, n, vp, *target.wireframe);
```

`#include "render/wireframe.h"` 加在 `:11` 附近。深度累加留到 M7.3，别在这里顺手写。

- [ ] **Step 5: 规程 A + 规程 B** — Expected: `wireframe_*` + `collect_polygon_*` 全 PASS；`stage_timers_partition_the_total`、`test_pipeline_integration`、三条 golden 仍绿（收集发生在 clip 段与 setup 段之间 ⇒ 归段口径没变，四段仍是划分；若该用例红，说明你把 lap 动了）。

- [ ] **Step 6: 变异验证**

| 变异 | 必须变红 |
|---|---|
| 收集范围写成扇形边 `(0,k),(0,k+1)` | `..._outline_not_the_fan_spokes` |
| 去掉闭合边（`k < n-1`） | 同上（size 3≠4） |
| 描边提到 `present()` 之前 | `..._survives_the_depth_sink_...` |
| 就地描边（在 `rasterOne` 末尾直接 stroke，不收集） | `..._survives_a_later_non_adjacent_overlap` 的**最终像素断言**（不是 `buf.size()`、不是时序快照）——**实测教训**：两片共边三角形杀不掉这个变异，因为后画那片会自己重描共享边 |
| 去掉平凡剔除 | `..._drops_edges_wholly_outside_one_side` |

- [ ] **Step 7: Commit** `feat(render): M7.2 线框延迟描边（轮廓边收集 + sink 后统一描边，帧序不变式有锚）`

---

## Task M7.3: overdraw 累加 + 第 4 个 sink 视图（含 D23 预言更正）

**Files:**（本任务**只碰 core**：`view_mode.h/.cpp` 的枚举与注释全部留给 M7.5，一个文件一个任务写）
- Modify: `src/render/render_backend.cpp:83-84`（覆盖判定处）
- Modify: `src/render/sink.h:18-30`、`src/render/sink.cpp:16-53`
- Test: `tests/unit/test_sink.cpp`、`tests/unit/test_draw_range.cpp`

**Interfaces:**
- Consumes: `RenderTarget::overdraw`（M7.0）。
- Produces: `sr::DebugViewSink::View::Overdraw`（值 3）、`sr::kOverdrawRampTop`。app 侧的 `ViewMode::Overdraw` 与路由由 **M7.5** 在此之上加；M7.9 的 `main.cpp` 消费 `plan.sink == View::Overdraw`。

- [ ] **Step 1: 写 `test_draw_range.cpp` 的累加用例**

```cpp
SR_TEST(overdraw_counts_fragments_rejected_by_depth_test) {   // Review Focus 3
    // 语义（设计 §4.2）：计"通过覆盖判定、进入深度测试之前"的片元 = fragmentsCovered 的逐像素版。
    // 两个三角形完全重叠，先画的赢深度；若 ++ 被挪到深度测试之后，重叠区会数成 1 而不是 2。
    ...两个同位置、深度不同的三角形（第二个更远）...
    SR_ASSERT_EQ(od.read(cx, cy), 2);
}

SR_TEST(overdraw_pixel_counts_sum_to_fragments_covered) {
    // 跨校验：逐像素计数之和必须 == stats.fragmentsCovered（设计 §4.2 说"复用现有语义"，
    // 这条把那句话变成可执行的定义，而不是注释里的一句承诺）。
    ...
    SR_ASSERT_EQ(sumOverdraw(od, c.rt), stats.fragmentsCovered);
}

SR_TEST(overdraw_channel_off_writes_not_a_byte) {   // 反目标 #4
    std::vector<uint8_t> od(64 * 64, 0xAB);          // 哨兵值：写脏就看得见
    Canvas c{64, 64};   // c.rt.overdraw 保持默认（values == nullptr）
    ...画两个三角形...
    for (size_t i = 0; i < od.size(); ++i) SR_ASSERT_EQ(od[i], 0xAB);
}
```

- [ ] **Step 2: 写 `test_sink.cpp` 的色阶用例**

```cpp
SR_TEST(overdraw_view_paints_zero_as_black) {
    // n == 0 ⇒ encodeSRGB(黑) == 0xFF000000。背景与"被画过一次"必须一眼分得开。
    Canvas c{4, 4};
    std::vector<uint8_t> od(16, 0);
    c.rt.overdraw = sr::OverdrawTarget{od.data(), 4, 4};
    sr::DebugViewSink sink; sink.view = sr::DebugViewSink::View::Overdraw;
    sink.present(c.rt);
    for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) SR_ASSERT_EQ(c.rt.color.readPacked(x, y), 0xFF000000u);
}

SR_TEST(overdraw_view_ramp_goes_cold_to_warm_and_plateaus_at_the_top) {
    // C1′ 纪律：不写死中段字节（含 pow），只断言**通道关系 + 同输入两次相等 + 平台**。
    const int top = sr::kOverdrawRampTop;                    // = 8
    Canvas c{16, 1};                                         // 16 格放 n = 1..16
    std::vector<uint8_t> od(16);
    for (int i = 0; i < 16; ++i) od[i] = static_cast<uint8_t>(i + 1);
    c.rt.overdraw = sr::OverdrawTarget{od.data(), 16, 1};
    sr::DebugViewSink sink; sink.view = sr::DebugViewSink::View::Overdraw;
    sink.present(c.rt);

    // packed 布局是 BGRA：bits 0-7 = B、bits 16-23 = R（test_sink.cpp 的 0xFF112233u 同形）
    const uint32_t lo = c.rt.color.readPacked(0, 0);         // n = 1 ⇒ 冷
    SR_ASSERT((lo & 0xFF) > ((lo >> 16) & 0xFF));             // 蓝 > 红（harness 没有 GT/GE，只有四个宏）
    const uint32_t hi = c.rt.color.readPacked(top - 1, 0);    // n = top ⇒ 暖
    SR_ASSERT(((hi >> 16) & 0xFF) > (hi & 0xFF));             // 红 > 蓝
    // 平台：n = top+1 与 n = 16 必须**逐字节相等**（同一个夹取值走两次 pow，两侧编译器都相等）。
    // 它证明夹住画面的是**可视化上限**，不是 uint8_t 的 255 饱和。
    SR_ASSERT_EQ(c.rt.color.readPacked(top, 0), c.rt.color.readPacked(15, 0));
    // 单调：n 从 1 到 top 时 (R − B) 不降。**必须转成有符号再相减**：`(uint32)R - (uint32)B`
    // 在冷端（R < B）会回绕成一个巨大正数，于是这条断言会把**正确实现**判红（M7.3 实测踩到，
    // 变异 2 的证据顺带证明了它抓不到 min 夹取——那是平台段断言的活）。
    int prev = -256;
    for (int i = 0; i < top; ++i) {
        const uint32_t p = c.rt.color.readPacked(i, 0);
        const int diff = static_cast<int>((p >> 16) & 0xFF) - static_cast<int>(p & 0xFF);
        SR_ASSERT(diff >= prev);
        prev = diff;
    }
}

SR_TEST(overdraw_view_without_a_buffer_paints_black_and_leaves_depth_alone) {
    // values == nullptr（"本帧没开计数"）⇒ 整帧黑，不崩；且 depth 缓冲一个值都没变（sink 不碰深度，
    // 这条同时是 M7.2 hidden-line 在帧末仍能读到真深度的前提）。
}
```

- [ ] **Step 3: 跑一次确认失败** — Run: `--only overdraw_`；Expected: `View::Overdraw` 不存在（编译失败即证据，按规程 A 的作废形状处理）。

- [ ] **Step 4: 实现累加（`render_backend.cpp` 一行）**

紧跟 `:84` 的 `bump(stats, &FrameStats::fragmentsCovered);` 之后加一行：

```cpp
            target.overdraw.add(x, y);   // 覆盖即计（含随后被深度拒掉的）；nullptr 时立刻返回
```

放在深度测试（`:92-102`）**之前**是设计 §4.2 的语义，不是风格问题——移动它会让 `overdraw_pixel_counts_sum_to_fragments_covered` 红。

- [ ] **Step 5: 实现 sink 侧**

`sink.h`：`View` 枚举加第 4 个值（**改同一行，保持行数中性**——guide 对 `sink.h` 共 6 处引用，落点 `:18`×2/`:19`/`:28`/`:36`/`:40`（快照 251dd0e，判据同文件结构表命令））：

```cpp
    enum class View : uint8_t { Color, Depth, Gray, Overdraw };
```

并在 `kOverdrawRampTop` 定义处 + 原分界注释里**更正 D23 的那句预言**：`sink.h:19` 原文"能逐像素判定的视图走普通 FS（法线视图 debugNormalFS；以后的 overdraw 计数）"里**删去"；以后的 overdraw 计数"、换成一句说明为什么 overdraw 天生是 sink 侧**（计数要跨所有片元累加到同一像素，而 FS 只看得到自己那一个——该注释后半段自己就论证了这点）。**D23 的规则本身不变**（逐像素→FS / 整张缓冲→sink），更正的是把 overdraw 挂错了边。约束：替换后行数与原文相同；`sink.h:28-30` 那句"只有 Color/Depth/Gray … 不加 Normal"要跟着改成四个值但**仍说不加 Normal**（Normal 是 FS 视图，不是 sink 视图）。

`kOverdrawRampTop` 定义在 **`sink.h`**（`sr` 命名空间，测试与 `sink.cpp` 都读它），`sink.cpp` 里加 `case View::Overdraw:`：

`sink.h`：

```cpp
inline constexpr int kOverdrawRampTop = 8;   // 可视化上限（不是缓冲上限 255）：真实模型的重叠
                                             // 大多落在 1..6，铺满 255 档会把有用区间挤成最暗几格。
```

`sink.cpp` 的 `present()` 里加一个 case（`Color`/`Depth`/`Gray` 三个 case 之后）：

```cpp
case View::Overdraw: {
    for (int y = 0; y < target.color.height; ++y) {
        for (int x = 0; x < target.color.width; ++x) {
            const int n = target.overdraw.read(x, y);
            if (n == 0) { target.color.writePacked(x, y, encodeSRGB(LinearColor{0, 0, 0})); continue; }
            const float t = std::min(static_cast<float>(n), static_cast<float>(kOverdrawRampTop)) /
                            static_cast<float>(kOverdrawRampTop);
            // 冷 → 暖：蓝单调降、红单调升，绿走中段。诊断视图要的是"越叠越暖"，不是好看。
            target.color.writePacked(x, y, encodeSRGB(LinearColor{t, 0.25f + 0.5f * t, 1.0f - t}));
        }
    }
    return;
}
```

- [ ] **Step 6: 规程 A + 规程 B** — Expected: `overdraw_*` 全 PASS；三条 golden 仍绿（golden 路径上 `RenderTarget::overdraw` 从来没人接：`golden.cpp` 的 `Buffers` 与本仓库所有 `RenderTarget` 构造点都不写它，而写它需要 `values != nullptr`）。

- [ ] **Step 7: 变异验证**：把 `add()` 移到深度测试之后（`..._rejected_by_depth_test` 与 `..._sum_to_fragments_covered` 双红）；把色阶的 `min(..., top)` 去掉（平台断言红）；把 `LinearColor{t, ..., 1-t}` 的 r/b 写反（冷暖气断言红）。

- [ ] **Step 8: Commit** `feat(render)+test: M7.3 overdraw 计数（覆盖即计）+ View::Overdraw 色阶；D23 预言的挂错边就地更正、行数中性`

---

## Task M7.4: 相机 `pan` —— 右键平移的世界换算

**Files:**
- Modify: `src/scene/camera.h`（`dolly` 之后追加）
- Test: `tests/unit/test_camera.cpp`（末尾追加）

**Interfaces:**
- Consumes: 既有 `yaw`/`pitch`/`distance`/`target`/`eye()`。
- Produces: `void OrbitCamera::pan(float dxPixels, float dyPixels, float fovYRadians, int viewportHeightPx)`。M7.9 的 `main.cpp` 以 `sr::kDefaultFovYRadians`（`scene/fit.h:18`）与 `target.color.height` 调用。

- [ ] **Step 1: 写失败用例**

基向量在本文件里可以精确写出（不做归一化除法，`yaw/pitch` 的 cos/sin 组合天然是单位向量——推导见 Step 3 的注释）：yaw=0,pitch=0 ⇒ `right = (1,0,0)`、`up = (0,1,0)`；yaw=π/2 ⇒ `right = (0,0,-1)`。世界/像素比 `wpp = 2·distance·tan(fovY/2)/heightPx`。

- `pan_at_identity_moves_target_along_camera_axes`：`yaw = pitch = 0`、`distance = 4`、`fovY = π/2`（`tan = 1`）、`height = 100` ⇒ `wpp = 0.08`。`pan(10, 0, ...)` ⇒ `target == (-0.8, 0, 0)`（**往右拖 ⇒ 相机往左走**）；`pan(0, 10, ...)` ⇒ `target == (0, +0.8, 0)`（**往下拖 ⇒ 相机往上走**）。两轴分开各来一次，一次一个符号写反就红。
- `pan_at_yaw_90_uses_the_rotated_right_axis`：`yaw = π/2` 时 `pan(10, 0, ...)` ⇒ `target == (0, 0, +0.8)`（抓 `sin/cos` 写反的变异）。
- `pan_scales_linearly_with_distance`：`distance` 从 4 改成 8，同样像素位移 ⇒ 世界位移翻倍。
- `pan_translates_eye_with_the_target_and_keeps_orientation`：pan 前后 `yaw/pitch/distance` 一字不变，且 `eye() - target` 这个向量不变（相机是**平移**，不是绕新点转）。
- `pan_with_degenerate_viewport_height_does_nothing`：`height = 0` ⇒ 六个字段一个都不动（`wpp` 会除 0；上游 `fit.h:34-46` 的退化守卫是同族先例）。
- **`pan_keeps_the_cursor_point_under_the_cursor`**（**Review Focus 4**，把 §7.2 的"跟手"变成断言）：

```cpp
SR_TEST(pan_keeps_the_cursor_point_under_the_cursor) {
    // "抓住表面"的定义：target 平面上那个世界点，pan(dx,dy) 之后投影到屏幕的位移
    // 必须正好是 (dx, dy) 像素。这条测的是**行为**而不是内部基向量，所以两轴符号
    // 与世界/像素比三件事只要有一件错它就红（camera.h:34-40 的 orbit 注释是同一套推理，
    // 但 orbit 的两轴当时写反过一版 —— 行为断言比"我以为的符号"便宜得多）。
    const int W = 128, H = 72;
    sr::OrbitCamera c; c.yaw = 0.7f; c.pitch = 0.3f; c.distance = 5.0f; c.target = {0, 0, 0};
    const sr::Vec3 p = c.target;                       // 正被光标按住的点 = target 平面中心
    const float fov = 1.0471976f;                      // kDefaultFovYRadians 的 float 值
    const sr::Mat4 proj = sr::makePerspective(fov, float(W) / float(H), 0.1f, 100.0f);
    auto screenOf = [&](const sr::OrbitCamera& cam) {
        sr::ClipVertex cv;
        cv.clip = proj * cam.view() * sr::Vec4{p.x, p.y, p.z, 1.0f};
        const sr::Viewport vp{0, 0, W, H};
        const sr::ScreenVertex s = vp.project(cv);
        return sr::Vec2{s.pos.x, s.pos.y};
    };
    const sr::Vec2 before = screenOf(c);
    c.pan(10.0f, -7.0f, fov, H);
    const sr::Vec2 after = screenOf(c);
    SR_ASSERT_NEAR(after.x - before.x, 10.0f, 0.05f);
    SR_ASSERT_NEAR(after.y - before.y, -7.0f, 0.05f);
}
```

- [ ] **Step 2: 跑一次确认失败** — Run: `--only pan_`；Expected: `no member named 'pan'`。

- [ ] **Step 3: 实现 `pan`**（`camera.h:55` 之后，`orbit`/`dolly` 并列）

```cpp
    // 右键平移：target 在相机的 right/up 平面内移动，位移 ∝ 世界/像素比（远看的东西同样跟手）。
    //
    // 基向量从 eye() 与 makeLookAt(eye, target, (0,1,0)) 的构造里**导出**，不是抄来的：
    //   ẑ = normalize(eye - target) = (cos p·sin y, sin p, cos p·cos y)
    //   x̂ = normalize((0,1,0) × ẑ) = (cos y, 0, -sin y)              ← 与 pitch 无关（cos p > 0 恒成立，pitch 夹在 ±89°）
    //   ŷ = ẑ × x̂ = (-sin p·sin y, cos p, -sin p·cos y)              ← 检查模长：sin²p(sin²y+cos²y) + cos²p = 1
    // 三个向量都是单位的，所以不做归一化除法。
    //
    // 符号（"抓住表面"，与 orbit 同一套推理，两轴方向相反是几何必然）：
    //   水平：往右拖（dx>0）⇒ 画面上的点要往右走 ⇒ 相机必须往**左**移 ⇒ target -= x̂。
    //   垂直：往下拖（dy>0）⇒ 点要往下走 ⇒ 相机必须往**上**移 ⇒ target += ŷ。
    //   （第一版若写成 target -= ŷ，图像会与光标反向滑动；pan_keeps_the_cursor_point_under_the_cursor 红。）
    //
    // worldPerPixel = 2·distance·tan(fovY/2)/heightPx 是"target 深度处的一个像素是多少世界单位"：
    // 视锥在距离 d 处的高度是 2·d·tan(fovY/2)，摊到 heightPx 行上。可执行证明就是上面那条投影断言
    // （代数上：ΔndcX = (cot(fovY/2)/aspect)·(wpp·dx)/distance = 2dx/W ⇒ Δpixel = dx，与 fov/distance 无关）。
    // 为什么收四个参数而不是两个：见实施计划"本会话复核"偏离 3。
    void pan(float dxPixels, float dyPixels, float fovYRadians, int viewportHeightPx) {
        if (viewportHeightPx <= 0) return;   // 退化守卫：宁可不动也不除 0
        const float wpp = 2.0f * distance * std::tan(fovYRadians * 0.5f) / static_cast<float>(viewportHeightPx);
        const float cy = std::cos(yaw), sy = std::sin(yaw);
        const float cp = std::cos(pitch), sp = std::sin(pitch);
        const Vec3 right{cy, 0.0f, -sy};
        const Vec3 up{-sp * sy, cp, -sp * cy};
        target = target - right * (wpp * dxPixels) + up * (wpp * dyPixels);
    }
```

- [ ] **Step 4: 跑用例通过** — Run: `--only pan_`；Expected: 6 条 PASS。若投影断言差 0.1px 以上，先怀疑 `Vec2` 取样用的是 `s.pos`（像素坐标，已经翻过行）而不是 ndc —— 别去调 `wpp` 常数。

- [ ] **Step 5: 规程 A + 规程 B** — Expected: `pan_*` 全 PASS。用例数以 `grep -rho "SR_TEST(" tests/ | wc -l` 与 ctest 打印的数**互相核对**（两者不一致 = 有 TU 没列进 CMakeLists）；别按"应该增加几条"来判绿。

- [ ] **Step 6: 变异验证**：`target += right * ...`（两轴符号各反一次）→ 分别红在对应轴；`wpp` 里 `distance` 拿掉 → `pan_scales_linearly_with_distance` 与投影断言都红。

- [ ] **Step 7: Commit** `feat(scene)+test: M7.4 OrbitCamera::pan（right/up 平面平移，跟手用投影断言钉死，两轴符号各自有锚）`

---

## Task M7.5: 第 5 个视图的 app 侧路由

**Files:**
- Modify: `src/app/view_mode.h:14-20`
- Modify: `src/app/view_mode.cpp:8-23`
- Test: `tests/unit/test_view_mode.cpp:196-202`（枚举顺序断言）与路由用例

**Interfaces:**
- Consumes: `sr::DebugViewSink::View::Overdraw`、`sr::kOverdrawRampTop`（M7.3）。
- Produces: `app::ViewMode::Overdraw`（值 **4**，排在 `Normal` 之后 ⇒ 枚举值仍是 `V` 循环顺序）、`planView(Overdraw, defaultFS) == {defaultFS, View::Overdraw, "OVERDRW"}`。M7.9 靠 `% 5` 消费。

- [ ] **Step 1: 扩既有断言**（`test_view_mode.cpp` 的 `planView_routes_normal_to_an_FS_and_depth_gray_to_sinks`）

在枚举顺序断言里加 `SR_ASSERT_EQ(static_cast<int>(app::ViewMode::Overdraw), 4);`（`Normal` 是 3，`Overdraw` 排它后面——`main.cpp:407` 的 `% 5` 依赖这条，guide 10:24-25 也这么写）。

- [ ] **Step 2: 新用例**（Ruling 67 纪律：`defaultFS` 传 `texturedFS` 与 `flatColorFS` 各一遍）

```cpp
SR_TEST(planView_routes_overdraw_to_the_sink_and_passes_the_FS_through) {
    const app::ViewPlan o1 = app::planView(app::ViewMode::Overdraw, sr::texturedFS);
    SR_ASSERT(o1.fragmentShader == sr::texturedFS);        // 不劫持着色：只加一个帧末 sink
    SR_ASSERT(o1.fragmentShader != sr::debugNormalFS);
    SR_ASSERT(o1.sink == sr::DebugViewSink::View::Overdraw);
    SR_ASSERT(std::strcmp(o1.name, "OVERDRW") == 0);       // 7 字符：位图字体只有 ASCII 字形
    const app::ViewPlan o2 = app::planView(app::ViewMode::Overdraw, sr::flatColorFS);
    SR_ASSERT(o2.fragmentShader == sr::flatColorFS);
    SR_ASSERT(o2.sink == sr::DebugViewSink::View::Overdraw);
    SR_ASSERT(std::strlen(o1.name) <= 8);                  // HUD 第二行 "VIEW %s" 的宽度预算
    for (const char ch : std::string(o1.name)) SR_ASSERT(ch >= 0x20 && ch < 0x80);
}
```

另外把判别力自检扩到五个视图：**名字两两不同**（5 个名字 10 对全查）；**sink 映射只有 `Color ↔ Normal` 是设计上的相等**（两者都走 `View::Color` 恒等），`Overdraw` 的 sink 与其余四个都不同——`kColor.sink == n1.sink` 这条要**显式钉住**（钉住唯一的有意重复，才谈得上其余两两不同）。
**（M7.5 实测纠正：本条原文写"除 Color↔Normal↔Overdraw 外两两不同"是错的——`View::Overdraw` 存在且与谁都不同，设计上的重复只有 Color↔Normal 一对。）**

- [ ] **Step 3: 跑一次确认失败**（`ViewMode::Overdraw` 不存在）→ **Step 4: 实现**：`view_mode.h:20` 的枚举加第 5 个值（**同一行**）；`view_mode.cpp:18` 之后加一条 `case`：

```cpp
        case ViewMode::Overdraw:
            // overdraw 天生是 sink 侧：计数要跨所有片元累加到同一像素，FS 只看自己那一个
            //（本文件头注释原先把它挂在 FS 侧 —— 同 Step 的 view_mode.h 更正把它挪回 sink 侧，D23 规则未变）。
            return {defaultFS, sr::DebugViewSink::View::Overdraw, "OVERDRW"};
```

同一个 Step 4 里把 **`view_mode.h:15`** 那句"（法线；以后的 overdraw 计数）走**普通 FS**"**行数中性**地更正——M7.3 已经在 `sink.h:19` 改了同一句措辞的孪生版本，两处必须说同一件事（两份副本各自悄悄漂移是本项目的判例，`test_util.h` 的注释就为这件事写过）。改完 `view_mode.h` 的枚举注释 `:14-19` 要说清：overdraw 落在 **sink 侧**，而 D23 的规则（逐像素→FS / 整张缓冲→sink）一字未变。

- [ ] **Step 5: 规程 A** — Expected: `planView_*` 全 PASS；`test_scene` 的 `planFrame` 透传用例仍绿（`scene.cpp:177-183` 原样转发 `planView`，本任务不需要改它——如果它红了，说明你在 planFrame 里加了 switch，那是重复路由表，删掉）。

- [ ] **Step 6: 变异验证**：把 `"OVERDRW"` 改成别的字符串 → **`strcmp` 断言红**（M7.5 实测纠正：写成 `"OVERDRAW"` 是 **8** 字符，`strlen <= 8` 那条**不会**红——长度断言只挡得住超过 8 字符的名字，别把它当拼写锚）；把路由写成 `{debugNormalFS, View::Overdraw, ...}` → 透传断言红。

- [ ] **Step 7: Commit** `feat(app)+test: M7.5 第 5 个视图 ViewMode::Overdraw 的路由（枚举值即 V 循环顺序，名字受 ASCII≤8 约束）`

---

## Task M7.6: `timingHudLine` —— 分阶段耗时的 HUD 文本（纯函数）

**Files:**
- Modify: `src/app/scene.h`（**追加在 `reloadObjScene` 声明之后、`namespace app` 收尾之前**：追加在文件末尾 ⇒ `shadeHudLine:144` 等既有引用不漂）
- Modify: `src/app/scene.cpp`（同样**追加在文件末尾**；guide 的 `scene.cpp:` 引用 16 处、净指本文件 10 处（余 6 为 golden/obj/test 同尾误配，见表注；快照 251dd0e），插在前面就全漂）
- Test: `tests/unit/test_scene.cpp`（末尾追加）

**Interfaces:**
- Consumes: `sr::FrameStats` 的 `msVertex/msClip/msSetup/msRaster/msTotal`（`stats.h:39-43`，M6.7/D21 起真被写）。
- Produces: `std::string app::timingHudLine(const sr::FrameStats& stats)`。M7.9 的 `main.cpp` 在 `g_showTiming` 时调用并画在 `line3Y + kGlyphHeightPx + 4`。

- [ ] **Step 1: 写失败用例**

```cpp
SR_TEST(timing_hud_line_prints_the_five_stage_breakdown) {
    // 五个数都取**二进制精确**的值：%.3f 对 0.5/0.25/0.125 这类数是跨编译器逐位稳定的，
    // 而 0.1 那种写不出来的值会让"精确等于"变成 g++ 侧假红（C1′）。
    sr::FrameStats s;
    s.msVertex = 1.5; s.msClip = 0.25; s.msSetup = 0.125; s.msRaster = 2.0; s.msTotal = 4.0;
    // 注意：`SR_ASSERT_EQ` 只吃整型/枚举（harness.h:90 把两边 static_cast<long long>），
    // 比字符串必须用 SR_ASSERT(a == b)——M7.6 实测：原写的 EQ 版本编译不过。
    SR_ASSERT(app::timingHudLine(s) ==
              std::string("TIMING V 1.500  C 0.250  S 0.125  R 2.000  T 4.000 ms"));
}

SR_TEST(timing_hud_line_labels_every_field_so_a_swap_is_visible) {
    // Ruling 67 的两值互换：把 V 与 R 换一组不同的数，输出里前两个与第四个数必须跟着换。
    // "只证明读了、没证明读的是哪一个"是本项目反复扫出来的那一类假测试。
    sr::FrameStats a; a.msVertex = 1.0; a.msClip = 2.0; a.msSetup = 3.0; a.msRaster = 4.0; a.msTotal = 5.0;
    sr::FrameStats b = a; b.msVertex = 4.0; b.msRaster = 1.0;
    const std::string sa = app::timingHudLine(a), sb = app::timingHudLine(b);
    SR_ASSERT(sa != sb);
    SR_ASSERT(sa.find("V 1.000") != std::string::npos && sa.find("R 4.000") != std::string::npos);
    SR_ASSERT(sb.find("V 4.000") != std::string::npos && sb.find("R 1.000") != std::string::npos);
    SR_ASSERT(app::timingHudLine(sr::FrameStats{}) ==
              std::string("TIMING V 0.000  C 0.000  S 0.000  R 0.000  T 0.000 ms"));   // 空帧也是合法输入
}
```

- [ ] **Step 2: 跑一次确认失败** → **Step 3: 实现**（照 `shadeHudLine`（`scene.cpp:204-232`）的范式：栈上 buf + `snprintf`，纯字符串组装，`main.cpp` 只负责画）

```cpp
std::string timingHudLine(const sr::FrameStats& stats) {
    char buf[160];
    // 五段的口径：V/C/S/R 是 drawRange 内的四段划分，T 是 drawRange 总时间（**不含** clear/HUD/sink），
    // 与 --bench 的表同一口径（main.cpp:334-346 的 [bench] 行）。整帧时间在 HUD 第一行的 "N MS"。
    std::snprintf(buf, sizeof(buf), "TIMING V %.3f  C %.3f  S %.3f  R %.3f  T %.3f ms",
                  stats.msVertex, stats.msClip, stats.msSetup, stats.msRaster, stats.msTotal);
    return std::string(buf);
}
```

- [ ] **Step 4: 规程 A + 规程 B** — Expected: 2 条 PASS。
- [ ] **Step 5: 变异验证**：把 `msSetup` 与 `msClip` 对调 → **第一条用例红**（M7.6 实测纠正：原写"第二条"是错的，第一条的整串相等断言就吃掉了它）；把 `msVertex` 与 `msRaster` 对调 → 第二条用例的 V/R 两段红（这条才是"两值互换"的锚）。
- [ ] **Step 6: Commit** `feat(app)+test: M7.6 timingHudLine 纯函数（五段口径注释与 --bench 对齐，两值互换钉住字段对应）`

---

## Task M7.7: Win32 输入接线 —— `B`/`T` 键与右键捕获

**Files:**
- Modify: `src/app/input.h:81`（`stepKeyDown` 之后、`windowResized` 之前追加两个字段）
- Modify: `src/app/win32_window.cpp:173-182`（右键捕获）、`:240`（`case 'W'` 注释）、`:257` 后（加 `case 'B'`、`case 'T'`）
- Test: `tests/unit/test_input.cpp`（末尾追加）

**Interfaces:**
- Produces: `InputState::toggleBackfaces`（`B`）、`InputState::toggleTiming`（`T`）；`toggleWireframe`（`W`，字段名不变、语义变正）。M7.9 的 `main.cpp` 是三者唯一的消费者。

- [ ] **Step 1: 写用例**

```cpp
SR_TEST(new_event_fields_default_off_and_are_independent) {
    app::InputState f;
    SR_ASSERT_FALSE(f.toggleBackfaces);
    SR_ASSERT_FALSE(f.toggleTiming);
    f.toggleBackfaces = true;
    SR_ASSERT(f.toggleBackfaces);
    SR_ASSERT_FALSE(f.toggleTiming);      // 两个键不是同一个旗标的别名
    SR_ASSERT_FALSE(f.toggleWireframe);   // W 没被 B 顺带置上
}

SR_TEST(mouse_right_button_is_a_held_state_like_the_left) {
    // 右键从"M7 起有真实用途"，所以它必须与左键同一条纪律：跨帧持续（`MouseButtons`
    // 存在的理由就是这一条，见 input.h:9-15 的"拖拽一卡一卡"教训）。
    app::MouseButtons b;
    b.setRight(true);
    for (int i = 0; i < 3; ++i) { app::InputState f; b.seed(f); SR_ASSERT(f.rightPressed); }
    b.setLeft(true);                       // 左键不抢右键的持续状态（两轴各一份）
    app::InputState after; b.seed(after);
    SR_ASSERT(after.rightPressed && after.leftPressed);
    b.setRight(false);
    app::InputState up; b.seed(up);
    SR_ASSERT_FALSE(up.rightPressed);
}
```

- [ ] **Step 2: 实现 `input.h` 两个字段**（各带一行说明"哪个键、干什么"，假注释比无注释危险）

```cpp
    // M7：`B` = M2 那个"显示背面"穿帮演示的正式键位（从 W 挪出来：W 现在真的是线框）。
    // 作用域是**程序立方体**（fallback-cube）：g_showBackfaces 只在 main.cpp:175 被消费，
    // drawModel 自建 PipelineState 用默认 cull —— §8 Q2 裁定的结果，README 与注释别说反。
    bool toggleBackfaces = false;
    // M7：`T` = 分阶段计时 HUD 第 4 行。
    bool toggleTiming = false;
```

- [ ] **Step 3: 实现 `win32_window.cpp`**

`WM_RBUTTONDOWN`（`:173-178`）补 `SetCapture(hwnd)`、`WM_RBUTTONUP`（`:179-182`）补 `ReleaseCapture()`，**与左键 `:161-172` 逐行对称**。为什么必须补（§4.4 builder check）：没有捕获时右键拖出窗口边界就收不到 `WM_MOUSEMOVE`/`WM_RBUTTONUP`，`m_buttons` 的 `m_right` 会一直停在 `true` ⇒ 转台永久暂停 + 松手后还在平移。

`WM_KEYDOWN` 的键表（`:236-257`）加两条，并把 `case 'W'` 的行尾注释从"借来做背面演示"改成正确的说法：

```cpp
                    case 'B': in->toggleBackfaces = true; break;   // 背面穿帮演示（M2 的件，从 W 挪来）
                    case 'T': in->toggleTiming = true; break;      // 分阶段计时 HUD
```

- [ ] **Step 4: 消费者 grep 门（Review Focus 5，替代跑不到的单测）**

每个新事件字段必须**既有 setter 又有唯一消费者**——`input.h:83` 的 `windowResized` 是"有声明、有清零、从不赋值、从不读"的现役教材，而 468 条用例对它全绿。

```bash
for k in toggleWireframe toggleBackfaces toggleTiming; do
  echo "== $k"; grep -rn "in->$k" src/app/win32_window.cpp; grep -rn "input\.$k" src/app/main.cpp
done
```

Expected: 三条都各出现"setter 一处 + 消费者一处"。**注意**：本任务先只写 setter，消费者在 M7.9；所以这一步的预期是"setter 有、consumer 暂无"，把这条 grep 原样再跑一遍放在 M7.9 的 Step 里当门（别在这里放过）。

- [ ] **Step 5: 规程 A + 规程 B** — Expected: 2 条 PASS，零警告（`/W4` 下未使用的字段不会警告，所以第 4 步的 grep 才是真门）。
- [ ] **Step 6: 变异验证**：把 `case 'B'` 写成 `case '8'`（键表冲突检查：`grep -n "case '" src/app/win32_window.cpp` 确认 `8` 没被占、`B`/`T` 唯一）；删掉 `ReleaseCapture()`（编译通过、单测全绿 ⇒ **说明这条只能靠肉眼门**，把 §7.2 的"拖出窗口"项标为必做）。
- [ ] **Step 7: Commit** `feat(app)+test: M7.7 B/T 键位 + 右键 SetCapture 对称（右键持续状态有锚，捕获缺失记进肉眼门）`

---

## Task M7.8: 转台门控与右键 pan 的应用层接线

**Files:**
- Modify: `src/app/main.cpp:68` 之后（三个应用开关全局，本任务第一次用到它们）
- Modify: `src/app/main.cpp:480-487`（鼠标块）、`:493-501`（HUD 第一行）

**Interfaces:**
- Consumes: M7.4 的 `camera.pan(dx, dy, fovY, heightPx)`、M7.7 的 `input.rightPressed`（既有字段，`input.h:48`）。
- Produces: `g_wireframe`、`g_showTiming`（匿名命名空间，M7.9 的通道接线与 HUD 第 4 行读它们）。HUD 第一行出现 `PAN` / `WIRE` / `BACK` / `TIME` 四个状态词。

- [ ] **Step 1: 声明两个开关全局**（紧跟 `g_viewMode`（`:68`）**之后**插入，别插进 `:62-65` 中间——guide 命中 `main.cpp:62-65` 的 5 处全是 `tests/main.cpp`（app `main.cpp` 该段引用为 0，快照 251dd0e，判据 `grep -rho "main\.cpp:6[2-5]\b" docs/guide/*.md`））

```cpp
// M7 的两个应用开关。默认全关：关掉的画面逐字节等于 M6（§7 的硬验收），
// 而离屏基线帧那条锚就是它的机器证据。
bool g_wireframe = false;     // W：真线框（M2 的背面演示已挪到 B，见 g_showBackfaces）
bool g_showTiming = false;    // T：HUD 第 4 行分阶段 ms。默认关是刻意的：它是墙钟数字，
                              // 常开既糊屏、又会让离屏出图不再是确定性的（M7.9 Step 4）。
```

`g_showBackfaces`（`:64`）已存在，本任务只读它，不改它的声明。

- [ ] **Step 2: 改鼠标块**

```cpp
            dragging = input.leftPressed;
            const bool panning = input.rightPressed;   // M7：右键 = 平移
            if (dragging) {
                scene.camera.orbit(input.dx, input.dy);
            } else if (!panning) {
                // 与帧时间无关的角速度：掉帧时转速不变。
                // **按住任一键都暂停自转**：只认左键时，右键平移期间转台照转，
                // 模型在你手底下跑 ⇒ §7.2 的"跟手"必然失败（设计 §4.4 的 builder check 查出）。
                scene.camera.yaw += kTurntableRadiansPerSecond * static_cast<float>(lastFrameSeconds * 1.0);
            }
            if (panning) scene.camera.pan(input.dx, input.dy, sr::kDefaultFovYRadians, target.color.height);
            if (input.wheel != 0.0f) scene.camera.dolly(input.wheel);
```

`kDefaultFovYRadians` 是 `renderFrame` 建投影用的**同一个**常量（`scene.cpp:192`，P24"投影与 fit 同一个角"）——换个角就是把 M7.4 钉住的跟手关系扔掉。

- [ ] **Step 3: 改 HUD 第一行**：在 `snprintf` 之前加 `const char* dragTag = dragging ? "  DRAG" : (panning ? "  PAN" : "");`，把格式串从 `"...MIP %s  %s%s"` 扩成 `"...MIP %s  %s%s%s%s%s"`，尾参依次 `g_wireframe ? "  WIRE" : ""`、`g_showBackfaces ? "  BACK" : ""`、`g_showTiming ? "  TIME" : ""`、`paused ? (dragging ? "  PAUSED DRAG" : (panning ? "  PAUSED PAN" : "  PAUSED")) : dragTag`。`buf[200]` 不动：最长串实测约 95 字符，`snprintf` 的截断纪律已经写在 `main.cpp:222` 的注释里。平移时**不许**显示 `DRAG`（§4.4 的 minor 裁定）。

- [ ] **Step 4: 规程 A** — Expected: 编译过、全绿（本任务的应用层接线单元测试够不着，靠下面的离屏字节锚 + §7.2 肉眼门；这不是"可以跳过验证"的意思：下面两条必须真跑）。

- [ ] **Step 5: 窗口冒烟**（不是"能开就行"：要确认 40 帧里没有断言级失败、退出码 0）

```bash
./build/Debug/soft-raster.exe --width 640 --height 360 --auto-close 40; echo "rc=$?"
```

Expected: `rc=0`，无 `[错误]`。**（M7.8 实测纠正：原写的"打印 40 帧的 `[frame]` 行"不可能——`[frame]` 由 `fpsPrintAccum >= 500.0` 节流，40 帧在 60fps 下只会出现约 1 行。判据是 rc + 无错误 + 不崩，不是行数。）**
本任务另有一条可用的机器证据（M7.8 实做）：把 `pan` 的 `fovYRadians` 与 `viewportHeightPx` 两个实参对调 ⇒ `/W4` 立刻报两条 **C4244**（float→int 与 int→float）。这说明这两个参数**不会被静默换错**，比"肉眼看看有没有平移"更硬。

- [ ] **Step 6: 离屏字节锚**（开关全关时，`renderFrame` 这条路径本身必须一个像素都没变）

```bash
./build/Debug/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --out build/m7-pan.bmp
md5sum build/m7-pan.bmp build/m7-baseline.bmp
```

Expected: 两个 md5 相同。

- [ ] **Step 7: Commit** `feat(app): M7.8 右键 pan 接线 + 按住任一键暂停转台 + HUD 的 PAN/WIRE/BACK/TIME 状态位`

---

## Task M7.9: `renderFrame` 总装（通道接线、帧末描边、HUD 第 4 行、`V` 循环到 5）

**Files:**
- Modify: `src/app/main.cpp:64`（`g_showBackfaces` 那句"临时开关"注释要作废，**行数中性**）、`:157` 之后、`:217` 之后、`:244` 之后、`:403`、`:405-407`

**Interfaces:**
- Consumes: M7.0 `sr::OverdrawTarget` / M7.2 `sr::WireframeBuffer`+`strokeWireframe` / M7.3 `View::Overdraw` / M7.5 `ViewMode::Overdraw` / M7.6 `app::timingHudLine` / M7.7 三个 `input.*` 字段 / M7.8 的 `panning` 变量。
- Produces: 端到端可用的 M7 画面；无新接口。

- [ ] **Step 1: 全局区加两个通道缓冲**（紧跟 M7.8 加的 `g_wireframe` / `g_showTiming` 之后）

```cpp
std::vector<uint8_t> g_overdraw;   // overdraw 计数内存（仅 OVERDRW 视图那一帧被接进 target）
sr::WireframeBuffer g_wireBuf;     // 每帧 clear；描边在帧末（§4.1 延迟描边）。
                                   // 与 g_sink 同一个层级：**单线程应用状态**。M8 若把 drawRange
                                   // 搬进线程池，这两个都要改成每任务一份（记进 notes 的交接节）。
```

顺手把 `:64` 的 `// 临时开关：M7 会做成正式的视图选项` 改成实话（它现在由 `B` 驱动、只作用于程序立方体），**行数不变**。

- [ ] **Step 2: 帧初接两个通道**（紧跟 `:157` 的 `planFrame` 之后；**必须早于**两个提交分支）

```cpp
    // ---- M7 的两个 debug 通道。关闭时的样子：两个指针都是空的 ⇒ 光栅内层各多一个
    // 恒假分支，除此之外零成本（§2 反目标 #4）。golden 场景函数不经本函数，
    // 所以 M3/M4/M6 三张参考图的结构面就没人碰过（见计划的"文件结构·不动"表）。
    if (plan.sink == sr::DebugViewSink::View::Overdraw) {
        // 只在该视图那一帧清零并接上：assign 既是清零也是尺寸对齐（窗口尺寸不可缩放，
        // 上游 spec:245，所以这里不存在"每帧尺寸都变"的情形）。
        g_overdraw.assign(static_cast<size_t>(target.color.width) * static_cast<size_t>(target.color.height), 0);
        // 三参数构造：stride 就是 width（整帧视图，没有父缓冲要偏移进）。
        target.overdraw = sr::OverdrawTarget{g_overdraw.data(), target.color.width, target.color.height};
    } else {
        target.overdraw = sr::OverdrawTarget{};
    }
    g_wireBuf.clear();
    target.wireframe = g_wireframe ? &g_wireBuf : nullptr;
```

- [ ] **Step 3: 帧末描边**（在 `g_sink.present(target);`（`:217`）**之后**、第一个 `drawText`（`:219`）**之前**）

```cpp
    // 线框必须在 sink **之后**描：Depth/Gray/Overdraw 三个 sink 用整张缓冲覆写颜色，
    // 提前描的线会被抹掉（§4.1 的 Q1 裁定；顺序不变式由 wireframe_strokes_survive_the_depth_sink
    // 在 core 侧钉着）。仍在 HUD 之前 ⇒ 文字永远压在线之上（"该看到什么必须在画面上"）。
    const uint32_t wireColor = sr::encodeSRGB({1.0f, 1.0f, 1.0f});   // 固定白（§4.1 子决策）
    if (target.wireframe != nullptr) sr::strokeWireframe(target, g_wireBuf, wireColor);
```

- [ ] **Step 4: HUD 第 4 行**（在 `line3Y` 的 `drawText`（`:245-246`）之后）

```cpp
    if (g_showTiming) {
        // 行距递进沿用既有那条算术：4 → 24 → 36 → 48（kGlyphHeightPx == 8，overlay_font.h:21）。
        const int line4Y = line3Y + sr::kGlyphHeightPx + 4;
        sr::drawText(target.color, 4, line4Y, hudAscii(app::timingHudLine(stats)),
                     sr::encodeSRGB({0.7f, 0.9f, 0.7f}), bg, 1);
    }
```

`stats` 是本帧的局部量（`renderFrame:144`），在函数末尾 `statsOut->merge` 之前一直有效 ✓。第 4 行只在 `T` 开时画：它是墙钟数字，常开会让离屏基线帧逐字节变化 ⇒ 我们的 app 层锚会失效（这是"默认关"的第二条理由，第一条是糊屏）。

- [ ] **Step 5: 键位消费**（`:403` 一行改成三行，`g_showBackfaces` 与 `:175` 的消费点不动）

```cpp
        if (input.toggleWireframe) g_wireframe = !g_wireframe;          // W：真线框
        if (input.toggleBackfaces) g_showBackfaces = !g_showBackfaces;  // B：M2 的穿帮演示挪到这里
        if (input.toggleTiming) g_showTiming = !g_showTiming;           // T：分阶段计时行
```

- [ ] **Step 6: `V` 循环到 5 个视图**：`:407` 的 `% 4` → `% 5`（同一行），并把 `:405` 那句"M6.5（D23）：%3 → %4"的行尾说明补成"…→ %5（M7 加 overdraw）"，**行数中性**。

- [ ] **Step 7: 跑 M7.7 Step 4 留下的消费者 grep 门**（三个键字段现在都必须有 `input.` 消费者）

- [ ] **Step 8: 全量验证 + 回归锚**

```bash
# 规程 A（MSVC 全量 + 零警告）
# 规程 B（g++ 全量）
md5sum assets/golden/*.bmp                       # 与 M7.0 Step 2 记的三条逐字节相同
./build/Debug/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --out build/m7-done.bmp
md5sum build/m7-done.bmp build/m7-baseline.bmp   # 必须相同
./build/Debug/soft-raster.exe --obj assets/obj/cube.obj --offscreen --frames 1 --out build/m7-obj.bmp; echo "rc=$?"
```

Expected: 三张 golden md5 不变；离屏帧与基线**逐字节相同**；导入模型路径 rc=0。
**不许**重新生成任何 `assets/golden/*`（纪律 #4）。

- [ ] **Step 9: 反目标自检**（§7.3；每条给出你查的命令，别只写"已检查"）

- `Varyings` 不变：`git diff main -- src/render/vertex.h` 必须空。
- 关闭零成本：`grep -n "overdraw\|wireframe" src/render/render_backend.cpp` 只有**三处**（M7.9 实测：`:14` 的 `#include` + `:86` 累加 + `:153` 收集），后两处都在 `nullptr` 守卫之内（`:86` 的门在 `add()` 内部的 `contains()`）。原写"只有两行"漏数了 include。
- 无虚派发：新代码里没有 `virtual`；`strokeLine` 是自由函数、`add` 是头文件内联。
- D23 分界注释仍说清"逐像素→FS / 整张缓冲→sink"，且不再把 overdraw 挂在 FS 侧：`grep -n "overdraw" src/render/sink.h src/app/view_mode.h`。

- [ ] **Step 10: Commit** `feat(app)+test: M7.9 renderFrame 总装——通道接线/帧末描边/HUD 第 4 行/V 循环 5 视图；离屏帧逐字节不变`

---

## Task M7.10: 文档、引用修复与 ledger（含 D23 更正的三处落点）

**Files:**
- Modify: `docs/guide/10-调试视图与计时.md`（视图表加 OVERDRW 一行、`%4`→`%5`、第 4 行 HUD、pan、D23 更正）
- Modify: `docs/guide/05-平面方程与透视正确插值.md:344-345`、`docs/guide/09-光照与线性空间.md`（分界句若含"以后的 overdraw 计数"一并更正）
- Modify: 全部 `docs/guide/*.md` 的 `file:line` 引用（**修复清单见 Step 2**）
- Modify: `README.md`（按键表：`W` 改线框、新增 `B`/`T`、鼠标加右键平移；`V` 循环写 5 个视图）
- Modify: `docs/superpowers/specs/2026-11-21-soft-raster-design.md` §7.6（回写"M7 已落地的键与视图"，M6.6 的回写是同形先例）
- Create: `docs/notes/M7-交互打磨与调试视图.md`

- [ ] **Step 1: 核对 guide 里是否真的复述了那句错预言**。设计文档 §4.3 说要跟改 guide 05/09；实测 `grep -rn "overdraw" docs/guide/ docs/notes/` 在 M7 之前**零命中**（本会话实测），所以大概率"要改的地方不存在"，但 05:344 与 10:21 两段确实在讲同一条分界——**读完再决定改不改，并把结论写进 notes**（别照抄设计文档的说法）。

- [ ] **Step 2: 引用漂移修复**（`docs/guide` 里 `file:line` 最密的两处仍是 `render_backend.cpp` 与 `main.cpp`。下面的条数是**快照于 251dd0e**，判据是命令本身——计数会随 guide/notes 的任何编辑漂移（本里程碑已两次被这种自指漂移打脸），开工前重跑一遍按新数为准：`grep -o "render_backend.cpp:[0-9]\+" docs/guide/*.md | wc -l` → 33 处（去重 32 对）；`grep -o "main.cpp:[0-9]\+" docs/guide/*.md | wc -l` → 31 处（去重 29 对）。口径：模式同时命中 `tests/main.cpp:…` 的测试端引用（9 处），且 `main.cpp` 有裸文件名与 `src/app/` 前缀两种写法并存（前缀 7 处））

```bash
for f in render_backend.cpp main.cpp sink.cpp sink.h view_mode.cpp view_mode.h render_target.h win32_window.cpp camera.h input.h scene.h scene.cpp; do
  echo "== $f"; grep -rn "$f:[0-9][0-9-]*" docs/guide/ docs/notes/
done
```

规则：**插入点之前的引用不动**，之后的逐条按锚点重新定位。产线做法：对每条引用，读该句描述的锚词，再 `grep -n "<锚词>" src/...` 取实际行号——**引用必须指向你亲手 grep 到的行**，不许用"原值 + 猜测的 delta"。收尾抽查 3 条并在 notes 里写下这 3 条的锚命令与输出。

- [ ] **Step 3: 写 guide 10 的增补**：视图表加 `| OVERDRW | defaultFS 原样透传 | Overdraw | 后处理读逐像素覆盖计数 |`；把"枚举值即 V 循环顺序（`main.cpp` 的 `%5`）"与 `test_view_mode.cpp` 的新锚名写进去；分界段落改成更正后的说法（overdraw 归 sink 侧，并写明这是对预言的更正、**不是推翻 D23 规则**）。

- [ ] **Step 4: 写 `docs/notes/M7-交互打磨与调试视图.md`**，至少记四件：① 为什么必须延迟描边（帧序 + 共享边两条测试的名字）；② overdraw 挂错边那次更正（D23 的规则 vs 示例，以及"设计文档 §9 的 resize 说法没有对应代码路径"这条实测）；③ 开关做成指针而不是 bool 的理由（休眠字段那一族的反面教材是 `windowResized`）；④ M8 的交接四件事：`g_overdraw`/`g_wireBuf` 是单线程应用状态、tile 后端要 `OverdrawTarget::view()`（本里程碑刻意没加，YAGNI）、Backend B 的 overdraw 一致性断言、tile bin 可视化在本里程碑被推后（范围裁定 A）。

- [ ] **Step 5: 用例数与 README 同步**：`grep -rho "SR_TEST(" tests/ | wc -l` 与 ctest 打印的数核对一致（不一致 = 有 TU 没列进 `CMakeLists.txt:92-147`，立刻补）；README 的按键表与运行示例逐条改完，并按规程 A/B 最后各跑一次。

- [ ] **Step 5b: 注释失真清扫（前面各任务评审攒下的 deferred 清单，逐条按行内容核后再改，改完仍要过规程 A）**
  - `src/app/input.h:89` — 把新字段类比成"`windowResized` 一样是有人写没人读"：错，`windowResized` **无人写**（全库只有声明 + 每帧 `out = InputState{}` 清零）。改成"它比 `windowResized` 多一个 setter，但同样没人读"。
  - `tests/unit/test_input.cpp:69-70` — "右键从 M7 起有真实用途"是将来时；此刻 `main.cpp` 对 `rightPressed` 的消费要到 M7.8/M7.9 才落。改成"即将有真实用途（M7.8 接线）"或落地后的现在时。
  - `tests/unit/test_draw_range.cpp:251` — 行尾说两个假设变异"当场以断言红"，实际都会 **abort**（null 门改成崩 / 恒开仍写 null 都绕开指针检查），而本仓纪律不承认 abort 是牙齿。措辞收一分。
  - `src/render/wireframe.h:52-53` — "少描轮廓"挂在"辐条 `(0,k),(0,k+1)`"上，而"n>3 才可分辨"是**全扇形边集**的性质（纯辐条在 n=3 就已缺 `(1,2)`）。理顺所指对象。
  - `src/render/wireframe.cpp:30` — 引用 `/fp:precise` 却不在 `CMakeLists.txt` 里（它是 MSVC 默认值，只出现在真实命令行）。按可 grep 的写法改成"MSVC 默认 `/fp:precise`（未在 CMakeLists 显式设置）"。
  - `src/render/sink.h:29` — "视图状态在 `app::ViewMode`（**4 个**）"自 M7.5 起就是假话（现在是 5 个）。M7.10 改成 5 个，**行数中性**。
  - `src/app/main.cpp:558` 一带 — 注释写"最长组合串约 96 字符"，而报告自己复核出的最坏值是 **~101**（`DRAG+PAN`）/**~108**（`PAUSED DRAG+PAN`）。承重结论（`buf[200]` 余量充足、`snprintf` 截断有定义）不变，但数字要与报告对齐，别让下个读者拿 96 当精确上界。
  - `tests/unit/test_scene.cpp:922` — 用例名"labels every field so a swap is visible"略微超卖：这条单独看对 C↔S 是盲的（变异 1 已证），只有第一条精确串钉得住。加一行注释说明分工，**防止将来有人把第一条当冗余删掉**。
- [ ] **Step 6: ledger**（`.superpowers/sdd/` 下 M7 目录；**它在 gitignore 里，删工作区等于销毁全部 Rulings**）—— 记：三条偏离及理由（**含 2026-11-29 产品方"三处全认"的批准记录**——设计文档 §4.4/§9 的原文与计划的差异必须有裁决来源，否则下个里程碑会把它们当未落实的设计改回去）、D23 示例更正（非推翻规则）、§4.4 的两处 builder check 落点、用例数基线（**二进制打印口径 468** → 收尾实测值；grep 口径恒多 8，别混用）、离屏字节锚的前后 md5。

- [ ] **Step 7: 规程 A + 规程 B 各一次全量，然后 commit**

```bash
git add docs/ README.md
git commit -m "docs(guide+notes): M7.10 分界更正落到文档，guide file:line 全量复核，README 键位表与上游 §7.6 回写

Co-Authored-By: Claude Code <noreply@anthropic.com>"
```

---

## 收尾：交产品方的肉眼门清单（§7.2；**代码合并前必须逐条问过**）

1. 导入一个外部 OBJ ⇒ 左键转、**右键平移**、滚轮推拉都跟手；**按住任一键时自转暂停**；把光标拖出窗口边界再拖回来，平移不断、松手即停（`SetCapture` 那条无法单测）。
2. `V` 循环五档：COLOR → DEPTH → GRAY → NORMAL → **OVERDRW**，重叠处显暖色、背景纯黑。
3. `W`：**完整**白色线框叠在模型上（不被后画三角形啃断），且在**五种视图下都叠得上**。
4. `T`：HUD 第 4 行 `TIMING V/C/S/R/T`；再按一次消失，画面回到基线样子。
5. `B`：背面穿帮演示——**只在程序立方体（无 `--obj`）下验证**，不承诺它作用于导入 OBJ（§8 Q2 裁定）。
6. 第一行 HUD 的 `WIRE`/`BACK`/`TIME`/`PAN` 与画面一致（标签不许撒谎）。

产品方说"看到了"之后才谈 golden；本里程碑**不新增也不重生成任何 golden**（§2 非目标）。之后按惯例合并回 `main` 并推送（本机 push 偶发连接重置 ⇒ 失败交产品方用 `! git push` 跑）。
