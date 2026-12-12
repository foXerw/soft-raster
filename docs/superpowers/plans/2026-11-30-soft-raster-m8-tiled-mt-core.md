# M8 实施计划（一）：tile 分箱 + 多线程 Backend B 的核心（M8.0–M8.5）

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 落地 Backend B（tile 分箱 + 自建线程池），与 Backend A **逐字节相同**；并造出能让 A 明显达不到 15 fps 的高密度验收夹具，把 A/B × 线程数的表变成可复现的命令。

**Architecture:** `drawRange` 内两阶段——单线程几何阶段（VS/裁剪/投影/Setup 跑**一次**、在**全帧坐标**里，产物进 arena，bin 只存 slot id）→ 并行 tile pass（每 tile 一个任务，持三个 target 的子矩形 view，按提交顺序遍历本 tile 的 bin）。每个 draw call 内部完成分箱 + tile pass + 一次屏障，**不引入 app 可见的 `flush()`**。

**Tech Stack:** C++20；`std::thread` + `std::condition_variable`（自建池，不用 `std::async`）；CMake `find_package(Threads)`；MSVC 主路径 / MSYS2 g++ 次路径；自建 harness（`SR_TEST`/`SR_ASSERT`/`SR_ASSERT_FALSE`/`SR_ASSERT_NEAR`/`SR_ASSERT_EQ` 五个宏，**`SR_ASSERT_EQ` 只吃整型/枚举**——浮点、字符串、指针比较一律 `SR_ASSERT(a == b)`，harness 没有 GT/GE）；CTest。

**Spec:** [`docs/superpowers/specs/2026-11-30-soft-raster-m8-tiled-mt-design.md`](../specs/2026-11-30-soft-raster-m8-tiled-mt-design.md) —— §2 目标/非目标/反目标、§3 方案（D1–D17）、§4 交接账裁定、§5 验收全部权威。上游是 [`2026-11-21-soft-raster-design.md`](../specs/2026-11-21-soft-raster-design.md) §7.2/§7.8/§8/§10.1。

**本计划的范围**：M8.0（交接账）→ M8.5（一致性与 golden-under-B）。**不在本计划内**：`N` 键梯子与 HUD 的 `BACKEND/THR`、TILEBIN 第 6 视图、`%5` 哨兵、`isfinite` 族、`SetCapture` 修法、A/B 性能表的正式成文、`docs/guide` 与 README 的重锚——这些进 M8 计划（二），在真实数字出来之后写（理由：TILEBIN 的颜色映射与表的结论互相影响，先写会返工）。

## Global Constraints

- **锚不许破**（每条都是命令，不是记忆）：
  - 三条 golden md5 必须仍是 `e3b881c12c47aa8fc61d045152af3862`（m3）/ `1f767a114a49d38c454448eec4465d51`（m4）/ `7ffdeca771d7cc41a4c60fbb7a347bfc`（m6lit）。
  - 默认离屏帧必须仍是 `4d988faaa4e2541e85ed5e6a2f7ee214`：
    `./build/Debug/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --out sr_tmp_bmp/anchor.bmp && md5sum sr_tmp_bmp/anchor.bmp`
  - **不新增、不重生成任何参考图**（纪律 ④／spec 反目标 A6）。
- **用例数口径 = 测试二进制打印的执行条数**，基线 **514**（2026-11-30 实测 `./build/Debug/soft_raster_tests.exe | tail -1`）。grep 恒多 8 条，别用它。各任务 Step 里的"→ N"是**写计划时的快照**，多处已与实测不符（4.1 的实施者按实测报 `547 → 550`，与计划快照不一致）。**自 4.1 起，计划里所有"→ N"一律作废**：每个任务只认两个数——**开始前的二进制打印基线**与**结束后的二进制打印终值**，两者都写进报告与 ledger。当前基线（控制器在 `e3e430d` 实测）：MSVC Debug `550/0`、Release `549/0`、g++ `550/0`；离屏 md5 `4d988faaa4e2541e85ed5e6a2f7ee214`。
- **C4**：`<windows.h>` 只许出现在 `src/app/`。本计划新建的 `dense_scene`、`thread_pool`、`tile_bin`、`backend_b` 全进 `soft_raster_core`，因此必须不含 Win32（否则 tests 链接不上）。
- **C5**：虚调用每个 draw call 一次；逐像素内层不许间接派发（`forEachCoveredPixelIn` 必须是模板 + `inline`）。
- **零警告地板**：MSVC `/W4 /utf-8`；GNU `-Wall -Wextra -ffp-contract=off`。新文件必须手工列进 `CMakeLists.txt`（core 与 tests 都不用 GLOB；漏列 tests 的症状是**该 TU 静默贡献 0 条用例**，不报错）。
- **性能数字必须能归因到构建**：一律 Release + `cmake --build build --config Release --clean-first`，并记下 `buildInfoString()` 原文与机器（Intel Core Ultra 9 275HX / Windows 11）。Debug 的数字不许进任何表。
- **验证纪律四条**：① 每个新测试配变异验证，**abort/段错误不算证据**（必须是断言级红）；② 构建失败时绝不读测试结果；③ Release 一律 `--clean-first`；④ 生成 golden 前必须产品方肉眼验收（本计划不生成）。
- **`ctest` 一律带 `--timeout 60`**：Windows 上"缺 DLL"与"线程池挂住不退出"的表现都是进程起不来/不结束，CTest 记成 Timeout。线程池的析构必须 join（Task 3.1），否则整个测试二进制会挂在退出上。
- **行号是快照，判据是命令**：本计划引用的 `file:line` 是 HEAD `0cdef1d` 上的值；改动会漂移，定位一律先 `grep -n` 内容锚。
- **本计划不改 `docs/guide/` 与 `docs/notes/` 的既有行号引用**（M8 会动 `render_backend.cpp`、`render_target.h`、`triangle_geom.h`、`main.cpp`、`texture.h`、`wireframe.cpp`、`CMakeLists.txt`，中途重锚会漂两次）。唯一例外：**新建** `docs/notes/M8-tile分箱与多线程.md` 并在 Task 1.3 写入基线数字（新文件不动既有锚；数字只留在 gitignored ledger 里等于销毁，见 M7 的教训）。
- **一个文件同一时刻只有一个代理在写**；代理声称交付时先确认文件真在盘上。

## Review Focus

规格里隐含、但没有一条快乐路径测试会抓到的六类失败。每行有归属任务与具名测试：

1. **按 tile 局部原点重算 setup ⇒ 边缘像素与 A 差一个**。真 GPU 就是这么做的（M9 的微 tile 也要），但 `f(x,y)=a·x+b·y+c` 平移后 c 变、大坐标下舍入不同，症状是"偶尔一个像素不对"，几乎不可能定位。合理期待：几何只跑一次、坐标永远是全帧的，tile 只限制循环范围。⇒ **Task 4.3 起、Task 4.4 扩成矩阵的 `backend_b_matches_a_byte_for_byte_at_every_thread_count`（矩阵含 B@1）** + 变异"把插值坐标改成 `lx/ly`"。
2. **bin 顺序不保 ⇒ 深度 `<=` 的"后画者赢"翻转**。症状只在**有重叠**的场景出现（单三角形、无 overdraw 的场景全绿）。合理期待：每个 tile 的 bin 按提交顺序追加、按同序遍历。⇒ **Task 4.2 的 `tile_bin_preserves_submission_order_within_a_tile`** + **Task 5.1 用 8 层同心壳当夹具**（overdraw≈8）+ 变异"反转 bin 遍历顺序"。
3. **子矩形寻址 off-by-one（global vs local）**。症状是画面被切成错位的方块，或邻居 tile 被啃。合理期待：`x - tileX0` 的减法只写在一处，且有"经 view 写 → 经父缓冲读"的 round-trip 锚。⇒ **Task 2.1 的三条 `*_view_round_trips_into_the_parent_buffer`** + Task 4.3 的整帧 parity。
4. **per-thread `FrameStats` 漏 merge 或 merge 两次**。症状是 HUD/`--bench` 的计数变成 A 的 1/N 或 N 倍，而**像素全对**——只看图永远抓不到。合理期待：12 个计数字段与 A **完全相等**。⇒ **Task 5.1 的 `parity_counters_match_exactly_across_backends_and_thread_counts`** + 变异"最后一个 tile 的 stats 不 merge"。
5. **`--dense` 变成休眠旗标，或夹具根本没让 A 失败**。症状是 A/B 表里 A 也过了 15 fps，M8 的验收沦为自说自话（spec §3.8 的算术：单层铺满屏 ≈ 177 ns × 40 万片元 ≈ 16 fps，A 自己就过门）。合理期待：夹具的 overdraw 层级是**机器可查的**，且 A 的 fps 被实测记录。⇒ **Task 1.2 的 `dense_scene_covers_the_silhouette_about_shell_count_times`**（断言 `fragmentsCovered ≈ kDenseShells × 轮廓像素`）+ **`dense_shells_*` 的字面量锚**（`dense_shells_spec_identity_values_are_anchored` 等）+ **notes §① 的 A fps 实测**。
6. **线程池挂住不退出 / 任务丢失**。症状是 `ctest` 全绿但二进制不结束（被记成 Timeout），或者 `parallelFor` 提前返回导致画面只画了一半——后者在 1 线程下不可见（Task 3.1 的 `n==1` 内联执行会掩盖它）。合理期待：析构 join；`parallelFor` 返回时所有任务**已完成**（不是已提交）。⇒ **Task 3.1 的 `parallel_for_completes_every_index_exactly_once`**（用 per-index 计数数组断言每格恰好 1）+ `parallel_for_returns_only_after_all_work_is_done`（在 fn 里 sleep，返回后立刻断言计数已满）。

---

## 文件结构

**新建**

| 文件 | 责任 | 层 |
|---|---|---|
| `src/scene/dense_scene.h` / `.cpp` | 同心壳验收夹具：`makeDenseShells` + `renderDenseScene`（测试与 CLI 同一函数） | core |
| `src/render/thread_pool.h` / `.cpp` | 自建固定大小池：`parallelFor` + 一次屏障；`n==1` 内联执行 | core |
| `src/render/tile_bin.h` / `.cpp` | `PreparedTriangle` arena + 每 tile 的 slot 列表 + per-tile 计数快照 | core |
| `src/render/backend_b.h` / `.cpp` | `BackendB::drawRange`：几何阶段 + tile pass；持有池与 bin | core |
| `src/render/geometry_pass.h` | A/B 共用的几何阶段模板（VS→裁剪→扇形→投影→Setup→计数/计时）。**唯一一份**（R-P2，M5 `lex.h` 判例） | core |
| `src/render/pixel_pass.h` | A/B 共用的像素阶段模板（覆盖循环→深度→FS→写回）。**唯一一份**（R-P31，同上判例；Task 4.3 评审后新增） | core |
| `tests/unit/test_dense_scene.cpp` | 夹具的形状断言（Task 1.1） | tests |
| `tests/unit/test_thread_pool.cpp` | 池的完成性/一次性/内联/析构（Task 3.1） | tests |
| `tests/unit/test_tile_bin.cpp` | 分箱的范围、顺序、复用（Task 4.2） | tests |
| `tests/unit/test_backend_parity.cpp` | A/B/N 的逐字节 + 计数全等矩阵（Task 5.1） | tests |

**修改**

| 文件 | 改什么 | 任务 |
|---|---|---|
| `src/render/render_target.h` / `.cpp` | `ColorTarget::view`、`OverdrawTarget::view` | 2.1 |
| `src/render/triangle_geom.h` | `forEachCoveredPixelIn(g, scissor, fn)`；`forEachCoveredPixel` 变内联包装 | 4.1 |
| `src/render/render_backend.h` / `.cpp` | 注释指向 `backend_b.h`；**A 的 drawRange 改调共享 `geometryPass` + `pixelPass`**（像素阶段也是唯一一份，R-P31） | 4.3 |
| `src/render/stats.h` | 新字段 `msRasterCpu` + `merge` 里加一行 | 4.3 |
| `src/render/texture.h` / `sampler.cpp` | `outOfRangeTexelSamples` → `std::atomic<int64_t>`（仅 `!NDEBUG`） | 0.3 |
| `src/render/wireframe.cpp` | `whollyOutside` 改用视口局部坐标（含 `Viewport::x/y` 偏移） | 0.2 |
| `src/scene/golden_scene.h` / `.cpp`、`src/loader/obj_scene.h` / `.cpp` | 三个 golden 场景函数加默认 `nullptr` 的 `RenderBackend*` 尾参 | 5.2 |
| `src/app/cmdline.cpp` | `--dense` 解析 + 与 `--obj`/golden 互斥 + `usageString()` | 1.2 |
| `src/app/cmdline.h` | `AppOptions::denseTriangles` | 1.2 |
| `src/app/main.cpp` | `--dense` 消费；后端选择（A/B + 线程数）；删 `[提示] --backend b 要到 M8` 行；`--bench` 加 `rasterCpu` 列 | 1.2 / 4.4 |
| `CMakeLists.txt` | 4 个新 core TU、4 个新 test TU、`find_package(Threads)` + 链接；`:7` 注释改正 | 1.1 / 3.1 / 4.2 / 5.1 |
| `tests/unit/test_render_target.cpp` | 写死的 `i < 24` 与两处裸 `2*6+2`；新增 view 用例 | 0.1 / 2.1 |
| `tests/unit/test_sink.cpp` | overdraw 色阶画布与 `kOverdrawRampTop` 解耦 | 0.1 |
| `tests/unit/test_wireframe.cpp` | 四侧 + 防御分支用例 | 0.2 |
| `tests/unit/test_texture.cpp` | 计数器改 atomic 后读法（`:208`） | 0.3 |
| `docs/notes/M8-tile分箱与多线程.md` | **新建**，Task 1.3 先写基线数字节 | 1.3 |

**不动**：`assets/golden/*`、`src/loader/obj.cpp`、`src/render/sampler.cpp` 的采样数学（只改计数器类型）、`src/app/win32_window.cpp`（`SetCapture` 归计划二）、`src/app/view_mode.*`（TILEBIN 归计划二）、`scripts/verify-m711-debug-flags.sh`。

---

## Task 0.1: 两条静默失效的锚（M7「开工前必须处理」#1、#3）

**为什么在 M8 的第一步**：这两条的失效方式是"将来改动让它们静默失去牙齿而不是变红"，而 M8 恰好要动它们守的东西（tile 子矩形的越界写、overdraw 色阶上限）。终审原话只到 fix-later，归到"开工前"是本计划的裁定（spec §4 #9/#11）。

**Files:**
- Modify: `tests/unit/test_render_target.cpp`（`overdraw_target_addresses_by_stride_not_width`，HEAD 上循环在 `:159`、两处裸 `2 * 6 + 2` 在 `:145` 与 `:162`；先 `grep -n "i < 24" tests/unit/test_render_target.cpp` 定位）
- Modify: `tests/unit/test_sink.cpp`（`overdraw_view_ramp_goes_cold_to_warm_and_plateaus_at_the_top`，HEAD 上 `:113-131`）

**纯测试改动，生产代码一行不动。**

- [ ] **Step 1: `test_render_target.cpp`** — 夹具是 `std::vector<uint8_t> mem(6 * 4, 0)`（stride 6、4 行）。把扫描循环的界从字面量 `24` 改成 `mem.size()`（`for (size_t i = 0; i < mem.size(); ++i)`），并把命中下标 `2 * 6 + 2` 提成两个具名常量（`constexpr int kStride = 6; constexpr size_t kHitIndex = 2 * kStride + 2;`）供 `:145` 与循环内两处共用。注释里写明"界取 `mem.size()`：stride 改了扫描不会静默跳过尾部槽位"。**不改夹具尺寸、不改任何断言的语义**。
  - **R-P10 追加（评审 Minor-1）**：夹具里第三条越界坐标 `od.add(-6, 1)` 的 `-6` 同样是 stride 的耦合字面量（按"回绕后落在 mem[0]"选的）。改成 `-kStride`，否则注释声称"stride 的字面量只出现在一处"是假陈述，且 `kStride < 6` 时该落点会回绕成未分配内存（越界写从"可断言"退化成 UB）。
- [ ] **Step 2: `test_sink.cpp`** — 画布宽从写死的 `16` 改成 `const int canvasW = std::max(16, sr::kOverdrawRampTop + 8);`，三处 `16`（`Canvas c{16,1}`、`od(16)`、`OverdrawTarget{...,16,1}`）与填充循环、以及平台断言里的 `readPacked(15, 0)` 全部改用 `canvasW`（平台断言改成 `readPacked(top, 0) == readPacked(canvasW - 1, 0)`）。加一行注释说明耦合方向：**这条断言要求两格都在画布内且不是同一格**，即 `kOverdrawRampTop < canvasW - 1`；上限抬到 ≥ canvasW−1 时它必须编译期就响。用 `constexpr int canvasW = std::max(16, sr::kOverdrawRampTop + 8);` + `static_assert(sr::kOverdrawRampTop < canvasW - 1, ...)` 把**真不变量**钉死。
  - **R-P10（预检后改正，评审证伪了原稿）**：原稿写"`canvasW` 含运行期 max，编译期只能拿下限 16，所以 static_assert 钉 `< 16`"——**这句理由是假的**：`std::max` 自 C++14 起是 constexpr、`kOverdrawRampTop` 是 `inline constexpr int`（`src/render/sink.h:40`）、本项目 C++20 ⇒ `canvasW` 可以且必须是 `constexpr`。钉 `< 16` 留的洞在另一个方向：若有人把画布公式改小（如 `max(9, top+1)` ⇒ canvasW=9、top=8），平台断言退化成 `readPacked(8,0) == readPacked(8,0)` **恒绿假测试**，而 `static_assert(8 < 16)` 一声不响。
- [ ] **Step 3: 跑** — `cmake --build build --config Debug --target soft_raster_tests && ./build/Debug/soft_raster_tests.exe --only overdraw`；Expected: 全 PASS，执行条数**仍是 514**（本任务不增删用例）。
- [ ] **Step 4: 变异验证** — ① 把 `OverdrawTarget::add` 的 `if (!contains(x, y)) return;` 删掉 ⇒ `overdraw_target_addresses_by_stride_not_width` 必须断言级红（不是段错误；夹具的下标特意选成落在已分配内存上，见该用例 fix round 1 的注释）；② 把 `sink.cpp` 里 overdraw 色阶的 `min(n, kOverdrawRampTop)` 夹取删掉 ⇒ `test_sink` 的平台断言红。两条都记录实际输出。
- [ ] **Step 5: Commit** — `test(M8.0): 两条静默锚修复——overdraw 越界扫描界取 mem.size()、色阶画布与 kOverdrawRampTop 解耦`

---

## Task 0.2: `whollyOutside` 挪进视口局部坐标 + 四侧用例（M7 ⑥.3 +「开工前」#2）

**为什么必须同一个任务做完**：M7 notes 的原话是"届时不补用例，就是给只测一半的剔除层改判据"。

**Files:**
- Modify: `src/render/wireframe.cpp`（`whollyOutside` 在 `:19-22`，两个调用点在 `:44-45`；`collectPolygonEdges` 的防御返回在 `:28` 附近）
- Test: `tests/unit/test_wireframe.cpp`（末尾追加；既有的 `collect_polygon_edges_drops_edges_wholly_outside_one_side` 在 `:313` 附近）

**Interfaces:**
- Consumes: `sr::Viewport`（有 `x`/`y`/`width`/`height` 四个字段，`src/render/viewport.h:13-18`；今天所有调用点的 `x/y` 都是 0）
- Produces: 签名不变（`collectPolygonEdges(const ClipVertex*, int, const Viewport&, WireframeBuffer&)`），**判据改成视口局部**：把 `a.pos.x` 与 `vp.x`、`vp.x + vp.width` 比，而不是与 `0`、`vp.width` 比。

- [ ] **Step 1: 先写失败用例**（4 条，每条只触发一侧；再补 2 条防御分支）

```cpp
// 四侧各一条：夹具用带偏移的视口（vp.x = vp.y = 10），这样"忽略偏移"的旧判据必然漏剔。
SR_TEST(collect_polygon_edges_drops_edges_wholly_outside_each_of_the_four_sides) { ... }
// 视口带偏移时，落在 [0, vp.x) 的边必须被剔（旧判据用绝对 0 ⇒ 保留 ⇒ 本条红）
SR_TEST(collect_polygon_edges_honours_the_viewport_origin_offset) { ... }
SR_TEST(collect_polygon_edges_rejects_polygons_with_fewer_than_three_vertices) { ... }   // n = 0, 1, 2
SR_TEST(collect_polygon_edges_rejects_polygons_above_kMaxClippedVerts) { ... }           // n = 11
```
  断言用 `out.segs.size()`（整型，可 `SR_ASSERT_EQ`）。带偏移那条的期望值必须**先手算**再写：一条边两端都在 `x < vp.x` ⇒ 剔除。
- [ ] **Step 2: 跑一次确认失败** — `./build/Debug/soft_raster_tests.exe --only collect_polygon_edges`；Expected: 偏移那条红（旧判据 `a < 0.0f` 对 `x ∈ [0,10)` 判"在内"），其余按实际记录。
- [ ] **Step 3: 实现** — `whollyOutside(float a, float b, float lo, float hi)`（多一个下界参数），两个调用点传 `vp.x`/`vp.x + vp.width` 与 `vp.y`/`vp.y + vp.height`。注释写清"绝对坐标判据在 tile 视口带偏移后会剔错（M7 ⑥.3）"。
- [ ] **Step 4: 跑用例通过 + 全套** — Expected: 新增 4 条 PASS，执行条数 514 → **518**；`ctest --test-dir build -C Debug --timeout 60` 全绿（线框的既有锚不许破：`strokeWireframe` 的行为在全屏视口下逐字节不变）。
- [ ] **Step 5: 变异验证** — ① 把 `lo` 参数传成 `0.0f` ⇒ 偏移那条红；② 把防御分支 `n < 3 || n > kMaxClippedVerts` 删掉 ⇒ 两条防御用例红，**必须是确定性断言红，不是崩溃**。
  - **R-P11（预检后改正，评审证伪了原处方）**：原稿写"夹具准备 11 个有效顶点就能让删守卫的后果是 UB"——**不成立**：`collectPolygonEdges` 里的 `ScreenVertex sv[kMaxClippedVerts]`（`wireframe.cpp:42`）定容 10，放行 `n = 11` 必然写 `sv[10]` 越界，与 `clipped` 数组准备多少元素**无关**。修法沿用本仓库 M7.0 overdraw 夹具的先例（把非法落点选在**已分配**内存里，使越界"可断言、可失败，而不是 UB 崩溃"）：**给 `sv` 留一格哨兵** `sv[kMaxClippedVerts + 1]` 并注释写明"这一格只为变异可复现而存在，守卫不许删/不许放宽"。
  - 证据必须在**两个构建配置**下都取：Debug（现状）与 Release（`--clean-first`，纪律③）——因为 RTC 只在 Debug 生效，而"删守卫"的旧证据正是靠 RTC 报而不 abort。
- [ ] **Step 6: 离屏锚** — `./build/Debug/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --out sr_tmp_bmp/anchor.bmp && md5sum sr_tmp_bmp/anchor.bmp` ⇒ `4d988faaa4e2541e85ed5e6a2f7ee214`。
- [ ] **Step 7: Commit** — `fix(render)+test(M8.0): whollyOutside 判据挪进视口局部坐标——tile 视口带偏移前补四侧与防御分支用例`

---

## Task 0.3: `Texture::outOfRangeTexelSamples` 原子化（M6 交接 #1）

**Files:**
- Modify: `src/render/texture.h:47`（`mutable int64_t outOfRangeTexelSamples = 0;`）
- Modify: `src/render/sampler.cpp:55`（`++t.outOfRangeTexelSamples;`）
- Test: `tests/unit/test_texture.cpp:208`（`SR_ASSERT(t.outOfRangeTexelSamples > 0)`）
- Modify: `CMakeLists.txt`（**R-P8**：`find_package(Threads REQUIRED)` + `target_link_libraries(soft_raster_core PUBLIC Threads::Threads)` 在本任务落地——本任务的 Step 6 用 `std::thread`，两侧构建当场验证；同时改正 `:7` 的注释："不出现 FetchContent；`find_package(Threads)` 只在本机查找线程库、不联网"。Task 3.1 因此只改源文件列表）

- [ ] **Step 1: 改类型** — `mutable std::atomic<int64_t> outOfRangeTexelSamples{0};`，**保留 `#ifndef NDEBUG` 守卫**（Release 热路径一个字节都不许多）。`sampler.cpp` 的 `++` 改成 `fetch_add(1, std::memory_order_relaxed)`（计数器的值不参与任何渲染决定，relaxed 足够；注释写明为什么不是 seq_cst）。
- [ ] **Step 2: 修读点** — `atomic<int64_t>` 不能直接进 `SR_ASSERT(... > 0)` 吗？可以（隐式 `load()`），但 `test_texture.cpp` 里若有别的读法（比如取地址、赋值给引用）会编译失败。先 `grep -rn "outOfRangeTexelSamples" src tests` 把所有读点列出来再改。
- [ ] **Step 3: 编译两侧** — MSVC Debug + `cmake --build build-gcc`（g++ 侧 `atomic<int64_t>` 在 ucrt64 上无锁，不需要 `-latomic`；若链接报错，加 `Threads::Threads` 并把原因写进注释）。
- [ ] **Step 4: 跑** — `ctest --test-dir build -C Debug --timeout 60`；Expected: 全绿，**条数不变**（此时应为 518）。
- [ ] **Step 5: 变异验证** — 把 `sampler.cpp` 的 `fetch_add` 删掉 ⇒ `test_texture.cpp:208` 红。
- [ ] **Step 6: 加一条"并行采样下计数不丢"的锚**（为 Task 3.1 之后的真实并行做准备，但本任务先用 `std::thread` 直接写）：8 个线程各对同一张 `Texture` 做 1000 次越界采样，最后断言计数 `== 8000`。**这条用例只在 `!NDEBUG` 下编译**（计数器本身如此），用 `#ifndef NDEBUG` 包住整个 `SR_TEST`，并在注释写明"Release 下这条不存在，因为字段不存在"。Expected: 条数 518 → **519**（Debug；Release 构建下少一条，属预期，报告里记两个数）。
- [ ] **Step 7: Commit** — `fix(render)+test(M8.0): outOfRangeTexelSamples 改 atomic relaxed——并行采样的前置条件（M6 交接 #1）`

---

## Task 1.1: 密集夹具的几何 `makeDenseShells`

**Files:**
- New: `src/scene/dense_scene.h` / `.cpp`
- New: `tests/unit/test_dense_scene.cpp`
- Modify: `CMakeLists.txt`（core 源列表在 `:43` 的 `wireframe.cpp` 之后追加；tests 源列表在 `:148` 的 `test_wireframe.cpp` 之后追加）

**Interfaces:**
```cpp
namespace sr {
inline constexpr int kDenseShells = 8;          // 同心壳层数 = 目标 overdraw
inline constexpr float kDenseShellRadiusStep = 0.02f;   // r_i = rOuter·(1 − step·i)
// 按**总**三角形预算生成 kDenseShells 层同心球壳，半径升序（内层在前 ⇒ 提交顺序 = 绘制顺序，
// 每层都通过深度测试 ⇒ 都着色；spec §3.8）。返回实际生成的总三角形数（不承诺精确等于预算）。
int makeDenseShells(int triangleBudget, std::vector<Mesh>& out);
}
```
- Consumes: `makeUVSphere(radius, stacks, slices)`（`src/scene/mesh.h:38`；三角形数 = `2·slices·(stacks−1)`，`stacks` 被夹到 ≥2、`slices` ≥3）
- Produces: `out` 是 `kDenseShells` 个 Mesh，`out[0]` 最小（最内层）。**out 先 clear**。

- [ ] **Step 1: 写失败用例**
```cpp
SR_TEST(dense_shells_are_concentric_and_radius_ascending)      // 每层 bounds.center() 相同；boundRadius() 严格递增
SR_TEST(dense_shells_triangle_count_is_within_five_percent_of_the_budget)  // budget=8000 ⇒ 实际 ∈ [7600, 8400]，且 out.size() == kDenseShells
SR_TEST(dense_shells_have_normals_uvs_and_no_nonfinite_positions)          // 逐顶点 isfinite；normals/uvs 与 positions 同长
SR_TEST(dense_shells_zero_or_negative_budget_yields_empty_not_a_crash)     // budget = 0 / -5 ⇒ out.empty()，返回 0
```
- [ ] **Step 2: 跑确认失败**（编译失败按规程 A 处理：先确认失败形状是"符号不存在"，不是别的）。
- [ ] **Step 3: 实现** — 每层预算 `per = max(6, budget / kDenseShells)`；由 `2·slices·(stacks−1) ≈ per` 反解：取 `slices = max(3, round(sqrt(per)))`、`stacks = max(2, round(per / (2·slices)) + 1)`；`r_i = 1.0f · (1 − kDenseShellRadiusStep·(kDenseShells−1−i))`（**i 越大半径越大**，这样 `out[0]` 是最内层）。注释写明反解公式与"不承诺精确"的理由。
- [ ] **Step 4: 跑通过 + CMake 列全** — Expected: 4 条 PASS，条数 519 → **523**。**必须确认新 TU 真的被编进去了**：`./build/Debug/soft_raster_tests.exe --only dense_shells` 打印 4 条（漏列 CMake 的症状是 0 条且不报错）。
- [ ] **Step 5: 变异验证** — ① 把半径公式的 `(kDenseShells−1−i)` 改成 `i`（顺序反转）⇒ 第一条的"严格递增"红；② 把 `out.clear()` 删掉 ⇒ 第二次调用时 `out.size() == kDenseShells` 的断言红（用例里要**连调两次**才能抓到这条，写进用例）。
- [ ] **Step 6: Commit** — `feat(scene)+test(M8.1): makeDenseShells——8 层同心球壳的验收夹具几何（半径升序=绘制顺序）`

---

## Task 1.2: `renderDenseScene` + `--dense` 旗标

**Files:**
- Modify: `src/scene/dense_scene.h` / `.cpp`（加渲染函数）
- Modify: `src/app/cmdline.h`（`int denseTriangles = 0;`，紧跟 `int threads`）、`src/app/cmdline.cpp`（解析在 `--threads` 附近 `:212`；互斥在 `goldenEntries` 块 `:321-352`；`usageString()`）
- Modify: `src/app/main.cpp`（`runOffscreen` 与 `runWindow` 的场景选择分支：`denseTriangles > 0` 时走密集夹具而不是 fallback 立方体；`scene.model == nullptr` 的既有分支不许动）
- Test: `tests/unit/test_dense_scene.cpp`（追加）、`tests/unit/test_cmdline.cpp`（追加）

**Interfaces:**
```cpp
// 与 renderGoldenScene* 同一形状（多一个后端参数：A/B 对照是它的用途）
void renderDenseScene(int triangleBudget, RenderTarget& target, FrameStats* stats, RenderBackend& backend);
```
- 状态：`blinnPhongPerPixelFS` + `transformVS` + `goldenCheckerTexture()` + `goldenSampler()`（三线性 + mip）+ `goldenLitRig()` + `litDefaultMaterialShade()`；背景 `goldenBackground(target.color)`；相机 `fitCameraTo`（对**最外层**壳的包围盒）+ `goldenView` 的姿态约定（eye 在 +Z）。**不读任何 app 全局**（core 层，C4）。

- [ ] **Step 1: 写失败用例**
```cpp
// 夹具自己的锚（Review Focus 5）：overdraw 层级必须是 kDenseShells 量级，不是 1
SR_TEST(dense_scene_covers_the_silhouette_about_shell_count_times) {
    // 小预算（1600 三角形）+ 160x120 target，overdraw 缓冲接上，A 后端渲染。
    // 断言：fragmentsShaded > 0；overdraw 缓冲里的**最大值** == kDenseShells（内层先画 ⇒ 每层都计数）；
    //       fragmentsCovered == overdraw 缓冲的总和（两个独立计数互相印证）。
}
SR_TEST(dense_scene_is_deterministic_across_two_runs)            // 同一 target 渲两次，memcmp == 0
SR_TEST(cmdline_parses_dense_and_rejects_negative)               // --dense 8000 ⇒ 8000；--dense -1 ⇒ 报错
SR_TEST(cmdline_rejects_dense_with_obj)                          // 两个模型来源不能同时生效
SR_TEST(cmdline_rejects_dense_with_golden_entries)               // golden 有自己的场景（Ruling 38 同因）
SR_TEST(cmdline_allows_dense_with_backend_and_view_flags)        // 反面对照：--dense + --backend b --view overdraw 合法
```
  `SR_ASSERT_EQ` 只吃整型 ⇒ `memcmp == 0` 写成 `SR_ASSERT(std::memcmp(a.data(), b.data(), n) == 0)`。
- [ ] **Step 2: 跑确认失败** — Expected: 编译失败（`renderDenseScene` 不存在）／解析用例红。
- [ ] **Step 3: 实现** — 渲染函数 + CLI + main.cpp 的分支。**`--dense` 与 `--obj` 同时给必须报错**，报错文案点名两个旗标（"参数冲突"这种泛文案等于没写，M7.11 Task 4 的先例）。
- [ ] **Step 4: 跑通过** — Expected: 新增 6 条，条数 523 → **529**；`ctest --test-dir build -C Debug --timeout 60` 全绿。
- [ ] **Step 5: 离屏锚 + 一次真跑** —
  - 默认帧 md5 仍是 `4d988faaa4e2541e85ed5e6a2f7ee214`（`--dense` 不给时一行代码都不该走到）。
  - `./build/Debug/soft-raster.exe --offscreen --frames 1 --width 320 --height 180 --dense 4000 --out sr_tmp_bmp/dense.bmp` 成功写图，终端打印的三角形数 ≈ 4000。
  - **肉眼验收（纪律 ④ 的同族要求）**：把 `dense.bmp` 打开看一眼——应该是一个贴着棋盘的球（不是黑屏、不是碎片、不是全白）。看不见就别往下走。
- [ ] **Step 6: 变异验证** — ① 把提交顺序改成半径降序（外层先画）⇒ **`fragmentsDepthRejected == 0` 与 `fragmentsShaded == fragmentsCovered` 两条断言红**（外层先画时内层全被深度拒掉）。
  - **R-P16（预检后改正，实施者证伪了原处方）**：原稿写"最大值 == kDenseShells 会红"——**不成立**：overdraw 是**覆盖口径**（`render_backend.cpp:86` 在深度测试**之前**计数），与提交顺序无关，反转顺序后 max 仍是 8。真正随顺序变化的是**着色工作量**（内层先画 ⇒ 8 层都过深度测试 ⇒ `shaded == covered`；反转 ⇒ 7 层被拒 ⇒ `shaded ≈ covered/8`），而"让 8 层都着色"正是这个夹具存在的全部理由（spec §3.8 的 177 ns/片元预算算的是着色片元）。所以顺序锚挂在 depthRejected/shaded 上，**比挂在 overdraw 上更强**；`max == kDenseShells` 保留为"层数没被腰斩"的锚（由 Task 1.1 的字面量锚 + 它共同守）。② 把 `--dense` 的互斥校验删掉 ⇒ `cmdline_rejects_dense_with_obj` 红；③ 把 main.cpp 的分支条件写反（`denseTriangles > 0` 时仍走立方体）⇒ 步骤 5 的三角形数对不上。
- [ ] **Step 7: Commit** — `feat(scene+app)+test(M8.1): renderDenseScene 与 --dense 旗标——验收夹具进得了离屏回归`

---

## Task 1.3: Backend A 的基线实测（数字进 git，不进 ledger）

**这个任务不写生产代码。**它存在的理由：spec §3.8 的算术是**估算**，而"夹具必须让 A 达不到 15 fps"是验收判据（§5.6）。先量，再决定要不要动夹具。

- [ ] **Step 1: Release 构建** — `cmake --build build --config Release --clean-first`（纪律 ③），零警告。记下 `./build/Release/soft-raster.exe --version`（或 `buildInfoString()` 的输出）原文。
- [ ] **Step 2: 量 A** —
```bash
for t in 40000 100000; do
  ./build/Release/soft-raster.exe --bench 60 --dense $t
done
```
  记录每行的 `ms/帧`、`total`、三角形/帧、着色片元/帧、DC/帧，换算 fps = 1000/整帧 ms（**注意口径**：`--bench` 的 `total` 是 drawRange 时间，fps 要用整帧；README 的"计时口径三行"）。整帧 ms 从 HUD 第一行同源的 `[offscreen]` 平均取。
- [ ] **Step 3: 判据** — `--dense 100000` 下 A 的整帧 fps **必须 < 15**。若 ≥15：把 `kDenseShells` 提到 12 或 16（**改夹具，不改门**），重跑 Step 2，并在 notes 里写明"第一版夹具不够狠，实测 A = X fps"。若 A 慢到单次跑超过 30 s（60 帧 × >500 ms），把 `--bench` 的帧数降到 20 并在表注里写明。
- [ ] **Step 4: 写 notes 骨架** — 新建 `docs/notes/M8-tile分箱与多线程.md`，先只写两节：`## ① 验收夹具与 A 的基线`（含 Step 2 的原始输出、构建标识、机器、命令）与 `## 待补`（列出计划二要填的小节）。**数字必须是命令的输出粘贴，不许凭记忆写**（M7 的引用计数教训：数字是快照，判据是命令）。
- [ ] **Step 5: Commit** — `docs(notes)+chore(M8.1): 密集夹具的 A 基线实测——<实测 fps> fps @1280x720，15 fps 门在 A 上确实过不去`

---

## Task 2.1: `ColorTarget::view` 与 `OverdrawTarget::view`

**Files:**
- Modify: `src/render/render_target.h`（`ColorTarget` 加 `view`；`OverdrawTarget` 加 `view`）、`src/render/render_target.cpp`
- Test: `tests/unit/test_render_target.cpp`

**Interfaces:**（语义**照抄 `DepthTarget::view`**，`render_target.cpp:64-83`）
```cpp
ColorTarget    ColorTarget::view(int x0, int y0, int w, int h) const;     // pitch 继承；pixels 偏移 y0*(pitch/4)+x0
OverdrawTarget OverdrawTarget::view(int x0, int y0, int w, int h) const;  // stride 继承；values 偏移 y0*stride+x0
```
- 约定：**偏移指针 + 局部坐标 + 继承跨度**（spec D6）。Debug 断言 + Release 夹取（两个都做，`render_target.cpp:68-76` 的先例：只有 assert 等于没做）。
- 注意 `OverdrawTarget::view` 在 `values == nullptr` 时必须返回 `values == nullptr` 的空 view（"开关就是指针"的房风，`render_target.h:53-56`），不许断言。

- [ ] **Step 1: 写失败用例**（6 条）
```cpp
SR_TEST(color_view_round_trips_into_the_parent_buffer)      // 经 view 写 (1,1) ⇒ 父缓冲 (x0+1, y0+1) 变；view 外不变
SR_TEST(color_view_inherits_pitch_not_width)                // 父 pitch > width*4（用非连续夹具）⇒ view 的第 2 行落在父的正确行上
SR_TEST(color_view_clamps_out_of_range_requests)            // view(30, 30, 100, 100) 在一个 40x40 的父上 ⇒ width/height 被夹到 10，且写 (9,9) 落在父的 (39,39)
SR_TEST(color_view_clear_only_touches_its_own_pixels)       // view.clear() 不碰父缓冲的邻居像素（含 pitch 尾随填充）
SR_TEST(overdraw_view_round_trips_into_the_parent_buffer)
SR_TEST(overdraw_view_with_null_values_stays_null)          // 空 view：add/read 是 no-op，不崩
```
  每条的夹具用**非连续跨度**（`pitch != width*4`、`stride != width`），这是 `render_target.cpp:38-40` 复审 I1 的原话理由：`width == stride` 的夹具看不出跨度写错。
- [ ] **Step 2: 跑确认失败** — Expected: 编译失败（`view` 不是成员）。
- [ ] **Step 3: 实现** — 两个 `view`。`ColorTarget` 的偏移是 `y0 * (pitch/4) + x0`（**pitch 单位是字节**，`render_target.h:20`），`OverdrawTarget` 的是 `y0 * stride + x0`（元素）。注释里各写一行"跨度继承父缓冲"。
- [ ] **Step 4: 跑通过 + 全套** — Expected: 新增 6 条，条数 529 → **535**；`ctest --test-dir build -C Debug --timeout 60` 全绿；默认离屏帧 md5 不变。
- [ ] **Step 5: 变异验证** — ① `ColorTarget::view` 的偏移用 `y0 * width + x0` 而不是 `pitch/4` ⇒ `color_view_inherits_pitch_not_width` 红；② 删掉 Release 的夹取（只留 assert）⇒ `color_view_clamps_out_of_range_requests` 在 Debug 下会 abort——**abort 不算证据**，所以这条变异要在 **Release** 构建下跑（`cmake --build build --config Release`），断言级红才算；③ `OverdrawTarget::view` 忘记继承 stride ⇒ round-trip 那条红。
- [ ] **Step 6: Commit** — `feat(render)+test(M8.2): ColorTarget/OverdrawTarget 的子矩形 view——tile 并行安全的寻址地基`

---

## Task 3.1: 自建线程池

**Files:**
- New: `src/render/thread_pool.h` / `.cpp`
- New: `tests/unit/test_thread_pool.cpp`
- Modify: `CMakeLists.txt`（**只改两处源文件列表**：core 源列表加 `thread_pool.cpp`、tests 源列表加 `test_thread_pool.cpp`。`find_package(Threads)` 已在 Task 0.3 落地（R-P8），本任务不再碰链接配置）

**Interfaces:**
```cpp
namespace sr {
class ThreadPool {
  public:
    explicit ThreadPool(unsigned threadCount);   // 0 ⇒ std::thread::hardware_concurrency()（至少 1）
    ~ThreadPool();                                // 置停止标志 + notify_all + join（绝不 detach）
    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    // 把 [0, count) 切成连续块投给 worker；**调用者线程也干活**；返回时所有 fn 已完成（不是已提交）。
    // count <= 0 ⇒ 什么都不做。workerCount() == 1 ⇒ 在调用者线程上内联跑完，一次都不入队。
    template <class Fn> void parallelFor(int count, const Fn& fn);   // fn(int index)
    unsigned workerCount() const;
};
}
```
- `parallelFor` 是模板（`Fn` 要能内联，C5）⇒ 实现放头文件，`.cpp` 只放非模板部分（构造/析构/`enqueueRange`）。
- 块切分：`chunks = min(count, workerCount())`，第 k 块 = `[k*count/chunks, (k+1)*count/chunks)`。**静态切分**，不做窃取（spec §6）。
  - **余数怎么分（R-P28：原稿"分给前几块"错，我 R-P27 的订正"落在最后一块"同样错——两个版本都是把 `r=1` 的特例当全称）**。正确表述：块大小恒为 `q` 或 `q+1`（`q = count/chunks`，**至多差 1**），**恰好 `r = count mod chunks` 个块各得 +1**，其分布是 `floor((k+1)r/chunks) − floor(kr/chunks)`，即**准均匀摊开**、末块必含其一。实测（`python` 算 `beginOf` 差分）：`10/3 ⇒ 3,3,4`（r=1，全在末块）、`11/3 ⇒ 3,4,4`（r=2，块 1 也得 1）、`1000/7 ⇒ 142,143×6`（r=6，六个块各得 1）、`100/7 ⇒ 14,14,14,15,14,14,15`（r=2）。⇒ 任何"余数全在末块/全在前几块"的说法都是假命题。
  - 另一条不变式：`chunks = min(count, workers)` ⇒ `chunks ≤ count` ⇒ **每块至少 1 个索引**（不会出现空块；`count=2, workers=7` 走的是 `chunks=2`，不是 7）。

- [ ] **Step 1: 写失败用例**（Review Focus 6）
```cpp
SR_TEST(parallel_for_completes_every_index_exactly_once)   // count=1000、threads=7：per-index 计数数组，每格必须恰好 1（atomic 或分块不重叠 ⇒ 用普通 int 数组也行，因为块不重叠；但断言前必须 join，parallelFor 返回即已 join）
SR_TEST(parallel_for_returns_only_after_all_work_is_done)  // fn 里 sleep 1ms，返回后立刻断言计数已满（抓"提前返回"）
SR_TEST(parallel_for_with_count_zero_or_negative_is_a_noop)
SR_TEST(parallel_for_with_one_worker_runs_inline)          // threads=1：断言 fn 在**调用者线程**上跑（记 std::this_thread::get_id 比较）
SR_TEST(parallel_for_zero_threads_means_hardware_concurrency)  // ThreadPool(0).workerCount() >= 1
SR_TEST(pool_destructor_waits_for_queued_work)             // R-P5：作用域内 parallelFor，fn 里 sleep 后置一个作用域外的 flag；**出作用域后**断言 flag 已置 ⇒ "detach 或不等待"会让它偶发未置。原稿那条"只确认 fn 跑过"的写法几乎不断言，已废
SR_TEST(nested_parallel_for_is_not_supported_and_documented) // 池内再调 parallelFor 会死锁 ⇒ **不写这条用例**，改成在头文件注释里写明"不支持嵌套"，并在此处记录裁定（休眠用例比没有用例危险）
```
  最后一条按注释处理，**不要**写成会死锁的测试（会把整个 ctest 挂成 Timeout）。执行条数按实际新增 6 条算。
- [ ] **Step 2: 跑确认失败** — Expected: 编译失败。
- [ ] **Step 3: 实现** — `std::vector<std::thread>` + `std::mutex` + `std::condition_variable` + 任务队列（`std::deque<std::function<void()>>`）+ `unsigned pending` 计数 + `std::condition_variable doneCv`。`parallelFor` 入队 chunks−1 个（第 chunk 个自己跑），然后 `doneCv.wait` 到 `pending == 0`。**异常安全**：`fn` 抛异常会怎样？本项目不抛（`-fno-exceptions` 未开，但代码里没有 throw）；用 `try/catch(...)` 包住 fn 并在 catch 里 `std::terminate()`？——裁定：**不 catch**，让异常穿透（worker 线程里的未捕获异常本来就会 terminate），但在头文件注释写明"fn 不许抛"。
- [ ] **Step 4: 跑通过 + 全套（带 timeout）** — `ctest --test-dir build -C Debug --timeout 60`；Expected: 新增 6 条，条数 535 → **541**，**且整个二进制正常退出**（挂住 ⇒ 析构没 join）。g++ 侧同样跑一遍（`cmake --build build-gcc && ctest --test-dir build-gcc --timeout 60`），确认 `Threads::Threads` 在 MSYS2 下也找得到。
- [ ] **Step 5: 变异验证** — ① `parallelFor` 只入队不等待（删掉 `doneCv.wait`）⇒ `parallel_for_returns_only_after_all_work_is_done` 红（**这条变异可能表现为偶发红**，跑 5 次记录次数；偶发也是证据，但要写明）；② 块切分写成 `count / chunks` 固定长度而不处理余数 ⇒ `completes_every_index_exactly_once` 红（尾部索引没人跑）；③ `threads=1` 时仍入队（走 worker）⇒ `runs_inline` 的线程 id 断言红；④ 析构不 join（detach）⇒ 进程退出时可能崩，**崩不算证据**，所以这条变异用"析构里 `if (false) join` + 在 fn 里对 `stopFlag` 断言"的形状，或者干脆记录为"由 Step 4 的正常退出守护"。
- [ ] **Step 6: Commit** — `feat(render)+test(M8.3): 自建固定大小线程池——parallelFor 一次屏障、n==1 内联、析构 join`

---

## Task 4.1: scissor 版逐像素循环

**Files:**
- Modify: `src/render/triangle_geom.h`（`forEachCoveredPixel` 在 `:80-95`）
- Test: `tests/unit/test_raster_scalar.cpp` 或 `tests/unit/test_triangle_setup.cpp`（哪个文件已经在测 `forEachCoveredPixel` 就加在哪里，先 grep）

**Interfaces:**
```cpp
// scissor 是**闭区间**像素矩形（与 Rect 的房风一致），会与 g.extent 求交后作为循环界。
// 覆盖判定仍用全帧像素中心 (x+0.5, y+0.5)：scissor 只改循环范围，不改判定（spec D4/D5）。
template <class Fn> inline int forEachCoveredPixelIn(const TriangleGeom& g, const Rect& scissor, Fn&& paint);
template <class Fn> inline int forEachCoveredPixel(const TriangleGeom& g, Fn&& paint) {
    return forEachCoveredPixelIn(g, g.extent, paint);
}
```
- 交集为空 ⇒ 返回 0，一次 `paint` 都不调。
- `g.extent` 已经被 `setupTriangle` 夹进 target（`triangle_setup.cpp:37`），所以 `forEachCoveredPixel(g, g.extent)` 的行为与今天**逐位相同**。

- [ ] **Step 1: 写失败用例**
```cpp
SR_TEST(for_each_covered_pixel_in_scissor_visits_only_the_intersection)  // 一个跨 4 个 32x32 tile 的三角形：给左上 tile 的 scissor ⇒ paint 的坐标全部落在该 tile 内，且总数 == 该 tile 内的覆盖数
SR_TEST(scissored_and_unscissored_visits_partition_the_full_coverage)    // 把 extent 切成 2x2 四块 scissor，四块的 paint 坐标集合之并 == 不切时的集合，且两两不交（这条是"分箱不漏不重"的最小模型）
SR_TEST(empty_scissor_visits_nothing)                                    // 完全在 extent 外 / 反区间
```
  第二条是 Review Focus 3 的最小模型：tile pass 的正确性完全依赖"各 tile 的 scissor 之并 == extent 且互不重叠"。
- [ ] **Step 2: 跑确认失败** — Expected: 编译失败。
- [ ] **Step 3: 实现** — 循环界取 `max(g.extent.x0, scissor.x0)` … `min(g.extent.y1, scissor.y1)`；若 `x0 > x1 || y0 > y1` 直接 `return 0`。**不改覆盖判定、不改 paint 的坐标语义（仍是全帧 x,y）**。
- [ ] **Step 4: 跑通过 + 全套 + 离屏锚** — Expected: 新增 3 条，条数 541 → **544**；`ctest` 全绿；默认离屏帧 md5 仍是 `4d988faaa4e2541e85ed5e6a2f7ee214`（A 的调用点行为不变的直接证据）；三条 golden md5 不变（跑 `ctest` 就覆盖了）。
- [ ] **Step 5: 变异验证** — ① scissor 交集写成"只用 scissor 不夹 extent" ⇒ 第一条红（越界坐标进 paint）；② `paint(x + scissor.x0, ...)`（多减一次原点）⇒ 第二条的集合之并断言红；③ 空交集时不 return 而是让循环自然结束 ⇒ 第三条仍绿（**这条变异抓不到**，如实记录"③ 无杀伤力，判据靠 ①②"）。
- [ ] **Step 6: Commit** — `feat(render)+test(M8.4): forEachCoveredPixelIn——scissor 只改循环界不改覆盖判定，A 的行为逐位不变`

---

## Task 4.2: `PreparedTriangle` arena 与 tile bin

**Files:**
- New: `src/render/tile_bin.h` / `.cpp`
- New: `tests/unit/test_tile_bin.cpp`
- Modify: `CMakeLists.txt`（两处源列表）

**Interfaces:**
```cpp
namespace sr {
// 几何阶段的产物：一个已经 Setup 完的三角形 + 画它需要的状态引用。
// **状态用指针不用拷贝**：一个 draw call 里所有三角形共享同一份 PipelineState。
struct PreparedTriangle {
    TriangleSetup setup;              // 全帧坐标（spec D4）
    const PipelineState* state = nullptr;
};

// 一个 draw call 的分箱容器。跨 draw call 复用（clear() 保留 capacity）。
class TileBin {
  public:
    void begin(const TileGrid& grid, const PipelineState& state);  // 清空 + 记住 grid/state
    uint32_t push(const TriangleSetup& setup);   // 进 arena，按 setup.tileRange 把 slot id 追加进每个覆盖的 tile；返回 slot
    void clear();
    int tileCount() const;                       // grid.tilesX * grid.tilesY
    const std::vector<uint32_t>& tile(int idx) const;   // 该 tile 的 slot 列表（**追加顺序 = 提交顺序**）
    const PreparedTriangle& triangle(uint32_t slot) const;
    int entryCount() const;                      // 所有 tile 的条目总数（TILEBIN 视图与 bench 用）
    const std::vector<uint32_t>& tileEntryCounts() const;   // per-tile 条目数快照
    //   R-P4：**计划二**的 TILEBIN 视图是它的生产消费者；在此之前它有两个消费者——
    //   本任务的用例（断言与 bins_ 逐项一致）与 Task 4.4 的 `--bench` 行（打印总数）。
    //   注释必须点名"当前生产消费者是 --bench 的总数、per-tile 数组待计划二"，别让它看起来像休眠接口。
  private:
    std::vector<PreparedTriangle> arena_;
    std::vector<std::vector<uint32_t>> bins_;
    std::vector<uint32_t> counts_;
    TileGrid grid_;
};
}
```
- `bins_` 是 `tilesX*tilesY` 个小 vector（1280×720 ⇒ 40×23 = 920）。**不用 counting sort**（spec §6 记录为 M9 选项）。
- `push` 遍历 `grid_.rangeOf(setup.extent)` 的闭区间 tile 矩形（`rangeOf` 已经在 `grid.valid()` 时夹进网格，`triangle_setup.h:29-42`）。

- [ ] **Step 1: 写失败用例**
```cpp
SR_TEST(tile_bin_puts_a_triangle_into_every_tile_its_extent_touches)   // 一个跨 2x3 个 tile 的 extent ⇒ 恰好 6 个 tile 各有一条，其余为空
SR_TEST(tile_bin_preserves_submission_order_within_a_tile)             // Review Focus 2：推 5 个都覆盖同一 tile 的三角形 ⇒ 该 tile 的列表是 {0,1,2,3,4}
SR_TEST(tile_bin_entry_count_equals_the_sum_of_all_tiles)              // entryCount() == Σ tile(i).size()，也 == Σ tileEntryCounts()
SR_TEST(tile_bin_clear_keeps_arena_capacity_but_drops_entries)         // clear 后 tileCount 不变、所有 tile 空、arena 空；capacity 不减（断言 capacity() > 0 而不是精确值）
SR_TEST(tile_bin_clamps_a_huge_extent_to_the_grid)                     // extent 覆盖整帧 ⇒ 条目数 == tileCount()（每 tile 一条），不越界
SR_TEST(tile_bin_rejects_an_invalid_grid_without_writing)              // begin(TileGrid{}) 后 push ⇒ 不进任何 bin（arena 仍收下，返回有效 slot），且不崩
```
  夹具用手工填的 `TriangleSetup`（`extent` + 其余字段留默认）——`push` 只读 `extent`，用例注释里写明这个契约。
- [ ] **Step 2: 跑确认失败** — Expected: 编译失败。
- [ ] **Step 3: 实现** — 注意 `begin` 里 `bins_.assign(tileCount, {})` 会释放 capacity ⇒ 改成"resize 一次 + 逐个 clear()"（`clear()` 保留每个小 vector 的 capacity，这是跨 draw call 复用的全部意义；注释写明）。
- [ ] **Step 4: 跑通过 + 全套** — Expected: 新增 6 条，条数 544 → **550**。
- [ ] **Step 5: 变异验证** — ① `push` 里 tile 矩形遍历用 `rangeOf` 的结果但**排序后插入**（比如按 slot 从大到小）⇒ 顺序那条红；② `begin` 用 `assign` ⇒ capacity 那条红（**先确认 `assign` 真的减 capacity**：MSVC 的 `vector::assign(n, T{})` 在 n 小于 capacity 时不减；若不减，这条变异无杀伤力，如实记录并改成断言"clear 后 tile(i).empty()"）；③ 越界夹取删掉 ⇒ `clamps_a_huge_extent` 红或崩（崩不算证据，夹具要保证夹取缺失时是写越界到 `bins_` 之外 ⇒ 用 `huge extent` 但 grid 很小的夹具，让缺失夹取变成 `bins_[idx]` 越界，Debug 下 iterator debugging 会 abort——**那就改成断言 `entryCount() == tileCount()`，abort 之外的路径靠这条抓**）。
- [ ] **Step 6: Commit** — `feat(render)+test(M8.4): TileBin——几何产物 arena + 每 tile 的提交顺序列表`

---

## Task 4.3: `BackendB::drawRange`（单线程形态先行）

**Files:**
- New: `src/render/backend_b.h` / `.cpp`、`src/render/geometry_pass.h`（R-P2 的共享几何阶段）、`src/render/pixel_pass.h`（R-P31 的共享像素阶段，Task 4.3 评审后新增）
- Modify: `src/render/render_backend.cpp`（**A 的 drawRange 改成调 `geometryPass` + 共享像素阶段**；这是本计划唯一一次动 A 的代码路径，判据 = 四条锚不变）
- Modify: `src/render/render_backend.h`（`BackendA` 的注释里"M8/M9 的所有优化都必须与它逐像素一致"这句指向 `backend_b.h`）
- Modify: `src/render/stats.h`（加 `double msRasterCpu = 0;` + `merge` 里加一行 + 注释写明"Σ 各线程 raster 墙钟，N 线程下 ≈ N×msRaster"；**A 写 `msRasterCpu == msRaster`**，spec D9 的 A 列，R-P32）
- Modify: `CMakeLists.txt`
- Test: `tests/unit/test_backend_parity.cpp`（**本任务先建这个文件，只写 A vs B@1 的一条**；Task 5.1 扩成矩阵）

**Interfaces:**
```cpp
namespace sr {
class BackendB final : public RenderBackend {
  public:
    const char* name() const override { return "tiled"; }
    void drawRange(const Mesh&, const PipelineState&, uint32_t firstIndex, uint32_t indexCount) override;
    void setThreads(unsigned n);          // 重建池；n==0 ⇒ hardware_concurrency
    unsigned threads() const;
    const std::vector<uint32_t>& lastTileEntryCounts() const;   // 计划二的 TILEBIN 视图消费
  private:
    TileBin bin_;
    std::unique_ptr<ThreadPool> pool_;    // 懒建：第一次 drawRange 或 setThreads 时
    unsigned requested_ = 1;
};
}
```
**本任务把线程数固定为 1（`parallelFor` 内联执行）**，先证明"分箱 + tile pass"这条路本身与 A 逐字节相同；Task 4.4 才开多线程。这是刻意的两步：**一次只引入一个变量**（spec §3.1 的同一条理由）。

- [ ] **Step 1: 写失败用例**（`test_backend_parity.cpp` 的第一条）
```cpp
SR_TEST(backend_b_at_one_thread_matches_a_byte_for_byte) {
    // 夹具：程序立方体（applyPositionColors）+ 一个跨多 tile 的大三角形 + twomats.obj 若方便（Task 5.1 再扩）
    // 分辨率 320x180（tile 网格 10x6，边界 tile 不满）与 160x90（5x3）
    // 断言：color memcmp == 0、depth 逐位相等、overdraw memcmp == 0、12 个计数字段完全相等
}
```
  深度"逐位相等"用 `std::memcmp`（float 的 `==` 对 NaN 与 −0.0 有坑，而深度缓冲里不会有 NaN；用 memcmp 更严格且能抓 −0.0）。
- [ ] **Step 2: 跑确认失败** — Expected: 编译失败（`BackendB` 不存在）。
- [ ] **Step 3: 抽出共享几何阶段（R-P2，本任务最大的一块）** — **不许照搬** `BackendA::drawRange` 的 VS/裁剪/扇形/投影/Setup 段落：本仓库 M5 的 `lex.h` 判例写明"逐字重复的逻辑块必须唯一一份，副本会各自悄悄漂移"，两份副本会被评审按缺陷提。做法是新建 header-only 模板：

```cpp
// src/render/geometry_pass.h
// 一次 draw call 的几何阶段：VS → 六面裁剪 → 线框收集 → 扇形重三角化 → 投影 → Setup。
// 每个**被接受**的三角形调一次 onAccepted(setup, state)；拒绝原因的计数与 V/C/S 三段 lap
// 全在这里（唯一一份），msRaster 的 lap 留给调用者的回调（A 跑像素、B 进 bin）。
// grid 由调用者给：A 传 TileGrid{}（tileRange 停在空 Rect），B 传 forTarget(...)。
template <class OnAccepted>
void geometryPass(const Mesh& mesh, const PipelineState& state, size_t begin, size_t end,
                  const TileGrid& grid, Timer& stage, OnAccepted&& onAccepted);
```
  `BackendA::drawRange` 改成"早退检查 + `geometryPass(..., [&](const TriangleSetup& s, const PipelineState& st){ 像素阶段; trianglesRasterized; msRaster lap; })`"，**像素循环体同样不许照搬**（R-P31，Task 4.3 评审后新增）：原 `rasterOne` 的 body 搬进 `pixel_pass.h` 的 header-only 模板，A/B 各自实例化——A 传整帧三个 target + 原点 `(0,0)` + scissor=`setup.geom.extent`（与 `forEachCoveredPixel` 包装逐位同界），B 传三个 tile view + `(tileX,tileY)` + tileRect；减法 `lx = x - originX` 全仓只写一处。`BackendB::drawRange` 传有效 grid，回调体只有 `bin_.push(s)` + `trianglesRasterized`。
  - 回归证明（必须在同一任务内跑，不接受"逻辑上等价"）：默认离屏帧 md5 `4d988faaa4e2541e85ed5e6a2f7ee214` + 三条 golden md5 全部不变 + 551 条全绿 + g++ 侧全绿。M5.7 收紧 5 的先例就是这条：**提出去的证明是旧参考图仍然匹配**。
  - `geometryPass` 是模板 ⇒ 放头文件；`render_backend.cpp` 里 A 的调用点因此需要 `#include "render/geometry_pass.h"`。
- [ ] **Step 4: 实现 tile pass** — `pool_->parallelFor(bin_.tileCount(), [&](int t){ ... })`：
  - 由 `t` 算 `tileX = (t % tilesX) * kTileSizePx`、`tileY = (t / tilesX) * kTileSizePx`，`tw = min(kTileSizePx, width - tileX)`、`th` 同理。
  - 三个 view：`target.color.view(tileX, tileY, tw, th)`、`target.depth.view(...)`、`target.overdraw.values ? target.overdraw.view(...) : OverdrawTarget{}`。
  - **`Viewport` 与 `PipelineState` 的 target 指针不许换成 view**：`state` 里的 `target` 仍指全帧（几何阶段已经用完），tile pass 直接用局部 view 变量。
  - 逐 slot：`const PreparedTriangle& p = bin_.triangle(slot);` scissor = `Rect{tileX, tileY, tileX+tw-1, tileY+th-1}`（`forEachCoveredPixelIn` 内部会与 `p.setup.extent` 求交，直接传 tile 矩形即可）；像素阶段调 `pixel_pass.h` 的共享模板（**唯一一份**，R-P31）：传三个 view 与原点 `(tileX,tileY)`，模板内 `lx = x - tileX, ly = y - tileY` 是全仓唯一一处减法，之后 `depth.read(lx,ly)` / `color.writePacked(lx,ly,…)` / `overdraw.add(lx,ly)`，而 `interpolateAt(setup, x + 0.5f, y + 0.5f, …)` 用**全帧** x,y（Review Focus 1）。
  - **R-P6**：per-tile 统计 = 预分配的 `std::vector<FrameStats> perTile(bin_.tileCount())`，每格**只由它自己的 tile 任务写**（tile 互不重叠 ⇒ 无锁、无原子，spec D8 的房风）；`parallelFor` 返回后主线程按 tile 索引顺序 `merge` 成一份（顺序固定 ⇒ `msRasterCpu` 的求和顺序恒定，跨线程数逐位相同）。920 个 FrameStats × 144 B = 132 480 B ≈ 129 KiB，可接受；注释写明"为什么不是原子（`stats.h:6-8`）、为什么不是 per-chunk（`parallelFor` 给的是 tile 索引）"。
  - 计时：`msRaster` = tile pass 墙钟（join 前后各一次读，**主线程**）；`msRasterCpu` = Σ `perTile[t].msRaster`（每个 tile 的 lambda 内部自己 lap 一次）。
- [ ] **Step 5: 跑通过 + 全套 + 三个锚** — Expected: 新增 1 条，条数 550 → **551**；`ctest` 全绿；默认离屏帧 md5 与三条 golden md5 全不变——注意 R-P2 之后这三条锚的**含义变了**：A 的像素循环没动，但它的几何阶段被搬进了 `geometry_pass.h`，所以这三条锚现在是"抽取没有改变行为"的证据，不是"没人碰过 A"的证据。报告里要写清这一点。
- [ ] **Step 6: 变异验证**（每条都要断言级红，记录实际首差像素坐标）
  - ① 把 `interpolateAt` 的坐标改成 `lx + 0.5f, ly + 0.5f`（tile 局部）⇒ parity 红（Review Focus 1）。
  - ② 把 tile 遍历改成 `for (int i = tile.size()-1; i >= 0; --i)`（反转 bin 顺序）⇒ 在**有 overdraw 的夹具**上红；若立方体夹具抓不到，加一个"两个共面四边形后画者赢"的夹具（`coplanar_triangles_last_writer_wins` 的同族），并在报告里写明"① 号夹具抓不到顺序，必须靠共面夹具"（Review Focus 2）。
  - ③ 把 `ly` 的减法漏掉（`ly = y`）⇒ parity 红（Review Focus 3）。
  - ④ 把 per-tile stats 的 merge 循环少跑最后一个 ⇒ 计数断言红（Review Focus 4）。
  - ⑤ 把**某一个 tile** 的深度写去掉、⑥ 把 scissor 换成 `extent`（spec §5.2 点名的两条，Task 4.3 评审时补回；原计划把它们换成了 ①②③④，四条都保留）。
- [ ] **Step 7: Commit** — `feat(render)+test(M8.4): BackendB 单线程形态——分箱+tile pass 与 A 逐字节相同（三个变异各有一条红）`

---

## Task 4.4: 开多线程 + `--backend b --threads N` 落地

**Files:**
- Modify: `src/render/backend_b.cpp`（`setThreads` 真的重建池；`requested_` 从 1 变成 CLI 给的值）
- Modify: `src/app/main.cpp`（`static sr::BackendA backend;`（`:158`）改成"A/B 两个 static + 一个引用选择"；删掉 `:417` 的 `[提示] --backend b 要到 M8 才存在` 那行；`--bench` 的输出加 `rasterCpu` 列；**R-P4**：再加 `bin entries N / tiles M` 两列，让 `TileBin::entryCount()` 从落地那天起就有生产消费者——B 下 N>0，A 下打印 `a/b: n/a`（不许给 A 编一个 0，那会把"没有分箱"和"分箱全空"混成同一个数字）
- Test: `tests/unit/test_backend_parity.cpp`（扩成 B@1/B@2/B@all）

- [ ] **Step 1: 扩用例** — 把 Task 4.3 的那条参数化成"对 `{1, 2, hardware_concurrency}` 各跑一遍"，夹具加上 `twomats.obj`（三组多材质 ⇒ DC=3 ⇒ 三次分箱 + 三次屏障）与密集夹具的小预算（`makeDenseShells(1600)` ⇒ overdraw 8，抓顺序问题最灵）。**分辨率必须含 160×90**（tile 网格 5×3，边界 tile 只有 0×0… 实际是 160=5×32 整除、90=2×32+26 ⇒ 最后一行 tile 高度 26，**不满**，正是边界锚）。
- [ ] **Step 2: 实现** — `setThreads(n)`：`requested_ = n; pool_.reset();`（下次 `drawRange` 懒建）。main.cpp 的后端选择：
```cpp
static sr::BackendA backendA;
static sr::BackendB backendB;
sr::RenderBackend& backend = (g_backendKind == app::BackendKind::B)
    ? static_cast<sr::RenderBackend&>(backendB) : static_cast<sr::RenderBackend&>(backendA);
```
  `g_backendKind` / `g_threadCount` 是 main.cpp 的命名空间级应用状态（与 `g_viewMode` 同层级、同注释房风：**单线程应用状态**，只在 renderFrame 之前改）。`runOffscreen` 与 `runWindow` 都从 `opts` 落初值（M7.11 的"离屏与窗口同一套初值"规矩）。**同一 Step 还改 HUD 第 4 行**：`src/app/scene.cpp` 的 `timingHudLine` 在既有五段后追加 `CPU`（= `stats.msRasterCpu`，spec D9；`rasterCpu / R` ≈ 有效并行度），`scene.h` 的格式注释与两条精确串用例同步更新——精确串里的 CPU 取与 R **不同**的值，否则"读了但读错字段"抓不到。
- [ ] **Step 3: 跑通过 + 全套** — Expected: 条数按实际（参数化后可能不增条数，只增断言；如实记录）；`ctest --test-dir build -C Debug --timeout 60` 全绿；g++ 侧同样全绿（parity 测试**两侧都跑**，spec D17）。
- [ ] **Step 4: 三个锚 + 一次多线程真跑** —
  - 默认离屏帧 md5 `4d988faaa4e2541e85ed5e6a2f7ee214`、三条 golden md5 不变。
  - `./build/Debug/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --backend b --threads 8 --out sr_tmp_bmp/b.bmp` 与 `--backend a` 的输出 **md5 相同**（这是"多线程不改变像素"的命令行级证据，比单元测试更接近产品面）。
  - `--threads 0`（用满逻辑核）同样 md5 相同。
- [ ] **Step 5: 变异验证** — ① 把 `parallelFor` 的块切分改成"所有块都投给 worker 0"⇒ parity 仍绿（**这条变异抓不到，如实记录**：它证明 parity 对负载均衡不敏感，这是好事）；② 把 per-tile FrameStats 改成所有 tile 共享一个对象（不加锁）⇒ 计数断言在多线程下**偶发**红（跑 10 次记录红几次；偶发也是证据，但必须在报告里写明"这条锚对竞争的敏感度是概率性的"）；③ 把 `msRaster` 写成 Σ per-tile（而不是墙钟）⇒ `stage_timers_partition_the_total`（既有测试）在 B 下红——**先确认那条测试是否覆盖 B**；若不覆盖，本步骤改成"在 parity 文件里加一条 `b_stage_timers_partition_the_total`"，并记录这个发现。
- [ ] **Step 6: Commit** — `feat(render+app)+test(M8.4): BackendB 多线程落地——--backend b/--threads N 生效，A/B/N 逐字节相同`

---

## Task 5.1: 一致性矩阵 + golden-under-B

**Files:**
- Modify: `tests/unit/test_backend_parity.cpp`（补全 spec §3.10 的矩阵）
- Modify: `src/scene/golden_scene.h` / `.cpp`（三个函数加默认 `nullptr` 的 `RenderBackend*` 尾参：`renderGoldenScene:66`、`renderGoldenSceneTextured:100`、`renderGoldenSceneLit:166`，各自的 `BackendA backend;` 在 `:91/:131/:202`）
- Modify: `src/loader/obj_scene.h` / `.cpp`（`renderObjGoldenScene:12`，`BackendA` 在 `:34`）
- Test: `tests/unit/test_golden_scene_textured.cpp` / `test_obj_golden.cpp` / `test_golden_lit.cpp`（各加一条 B 版本）
- Modify: `src/app/main.cpp` / `tests/golden/golden.cpp`（R-P36：六个**取函数地址**的调用点各包一层两参 lambda——默认实参不经过函数指针，函数类型变了就不再能转成 `void(*)(RenderTarget&, FrameStats*)`）

**Interfaces:**
```cpp
// backend == nullptr ⇒ 内部 static BackendA（直接调用点一行不改、输出一个字节不变；取函数地址的调用点见 R-P36）
void renderGoldenScene(RenderTarget& target, FrameStats* stats, RenderBackend* backend = nullptr);
```
- **为什么用指针默认参而不是重载**：重载要维护两份函数体（M5 的 `lex.h` 判例：逐字重复的逻辑块必须唯一一份）；默认 `nullptr` 让"谁是真源"只有一处。

- [ ] **Step 1: 补全矩阵用例**（spec §3.10）
  夹具 = {程序立方体（`applyPositionColors`）、`twomats.obj`、密集壳（1600 预算）、lit 球（`makeUVSphere(1.0f, 12, 15)` + `blinnPhongPerPixelFS` + `goldenLitRig()`）} × 后端 = {A, B@1, B@2, B@all} × 分辨率 = {320×180, 160×90}。
  **一个循环 + 一条用例**（不是 32 条用例：条数会虚高，而失败信息用 `SR_ASSERT` 的消息带夹具名即可）。断言：color/depth/overdraw 三块 memcmp == 0 + 12 个计数字段全等。
  `twomats.obj` 需要 loader ⇒ 本用例文件必须链 `soft_raster_loader`（tests 目标已经链了，`CMakeLists.txt:150`）；**载入路径用测试里现成的夹具加载辅助**（先 grep `test_obj_golden.cpp` 怎么拿模型，别自己造路径）。若拿不到稳定的资产路径，就把它降级成"密集壳 + lit 球 + 立方体"三个夹具，并在报告里写明降级理由。
- [ ] **Step 2: golden-under-B 用例**（3 条）
```cpp
SR_TEST(golden_textured_under_backend_b_is_byte_identical_to_a)   // 320x180，两个 target，memcmp == 0
SR_TEST(golden_lit_under_backend_b_is_byte_identical_to_a)
SR_TEST(obj_golden_under_backend_b_is_byte_identical_to_a)
```
  **不写盘、不比参考图**：比的是"同一函数、两个后端"的输出。参考图的 md5 由既有 golden 测试守（它们走 `nullptr` 默认参 ⇒ 仍是 A）。
- [ ] **Step 3: 实现尾参** — 四个函数各改两处（签名 + 内部 `BackendA backend;` → `RenderBackend* be = backend ? backend : &fallbackA();`，`fallbackA()` 声明在 `scene/golden_scene.h`、定义在 `golden_scene.cpp`（函数内 static 的 `BackendA`，进程内唯一一份））。**直接调用点一行不改；取函数地址的六个调用点各包一层两参 lambda（R-P36）**。**终审 Important 2 追加**：`main.cpp` 的四个 `--golden-write*` 写盘路径也要把所选后端传进 `writeGolden` 与场景函数（A = `nullptr`、B = `g_backendB` 并在写盘前 `setThreads`），否则 spec §5.3 的 `--backend b --golden-write-textured` 与 A 是同一张图、验收空转；`[golden]` 行打印**实际传给场景函数的**后端名（`a（scalar）` / `tiled`）作为可观察证据。
- [ ] **Step 4: 跑通过 + 全套 + 锚** — Expected: 新增 4 条（矩阵 1 + golden 3），条数 551 → **555**；`ctest` 全绿；三条 golden md5 **必须不变**（`--golden-write-textured` 写盘后 md5sum 对一遍，这是"默认参没改变既有路径"的直接证据）；默认离屏帧 md5 不变。
- [ ] **Step 5: g++ 侧** — `cmake --build build-gcc && ctest --test-dir build-gcc --timeout 60` 全绿（parity 与 golden-under-B 都要跑；golden 与**参考图**的比对仍按 C1′ 在 g++ 侧 `[skip]`，但 A-vs-B 的进程内比较不该 skip——若既有 skip 逻辑把它一起跳了，改成只跳参考图那半，并记录这个发现）。
- [ ] **Step 6: 变异验证**（在 Task 4.3 的四条之外补两条）
  - ⑤ 把 `BackendB` 的 tile 高度算成 `kTileSizePx` 而不夹 `height - tileY`（最后一行 tile 越界）⇒ 160×90 的 parity 红（90 = 2×32 + 26，第三行 tile 只有 26 像素高）。
  - ⑥ 把 `renderGoldenSceneTextured` 的默认参改成"总是用 BackendB"⇒ 既有 golden 与参考图的比对**仍然绿**（因为 B 与 A 逐字节相同）——**这条变异抓不到，如实记录**，并写明它的含义：golden 锚不能区分 A 与 B，区分它们的是 parity 测试本身。
- [ ] **Step 7: Commit** — `test+feat(M8.5): A/B 一致性矩阵与 golden-under-B——四个 golden 场景函数加默认 nullptr 的后端尾参`

---

## Task 1.4: 夹具背景改成纯色 clear，并重测 A 基线（R-P24，Task 1.3 实测后新增）

**为什么现在加这个任务**：Task 1.3 实测 A = **4.97 fps** @`--dense 100000`，门成立；但分解出**每帧 40.2–42.2 ms 的"非 draw 开销"**，其中大头是夹具里的 `goldenBackground` 全屏渐变（M0 notes 早量过：640×360 下渐变就吃掉整帧 29 ms 的大部分；720p 是它的 4 倍像素），而且它**重写**了 `renderFrame` 刚 clear 过的那块缓冲——同一次全屏写做两遍。

这条税直接改写验收难度：整帧 15 fps = 66.7 ms，扣掉 42 ms 常数税，**Backend B 的 drawRange 必须压到 ≈24.7 ms**，即对 draw 部分要 **≈6.5× 加速**，而不是表面看到的 3×。让一个渐变生成器决定性能门，测的不是渲染管线。

**Files:**
- Modify: `src/scene/dense_scene.cpp`（去掉 `goldenBackground` 调用，背景交给 `renderFrame` 既有的纯色 clear）
- Modify: `tests/unit/test_dense_scene.cpp`（若有断言依赖背景像素则改正；`at8 < covered` 这类占比断言与背景无关，先 grep 确认）
- Modify: `docs/notes/M8-tile分箱与多线程.md`（重测基线，旧数字保留并标注"改背景前"）

- [ ] **Step 1: 先确认改动面** — `grep -n "goldenBackground" src tests` 列出全部调用点；确认只有 dense 路径被改，**三条 golden 场景函数（`renderGoldenScene*`）与 `obj_scene.cpp` 不许动**（它们的参考图依赖这张背景）。
- [ ] **Step 2: 改 + 跑用例** — dense 夹具不再自铺背景。Expected: 用例全绿、条数不变（除非有断言依赖背景而需要改正，改正要在报告里说明）；默认离屏帧 md5 `4d988faaa4e2541e85ed5e6a2f7ee214` 不变；三条 golden md5 不变。
- [ ] **Step 3: 重测 A** — Release `--clean-first`；`--bench 60 --dense 40000` 与 `--dense 100000`，**各两次**，记录 `VS/clip/setup/raster/total`、整帧 ms、fps、三角形/帧、着色片元/帧、DC/帧。判据仍是 **A < 15 fps**；若改完背景 A 反而 ≥15 fps（说明税占了大头），按 brief Step 3 的老规矩**加壳数/预算，不改门**。
- [ ] **Step 4: 量化省下的常数** — 给出 `整帧 − total` 改前（40.2–42.2 ms）与改后的实测对比，写进 notes 表注；同时说明 `renderFrame` 的 clear 仍在（那是每帧必需，不是冗余）。
- [ ] **Step 5: 肉眼验收** — 渲一张 `--dense 4000` 的 BMP，**用 Read 工具看**：应仍是"贴着棋盘的球"，只是背景从渐变变成纯色。若球本身有任何变化，说明你改的地方不止背景 ⇒ 立刻回退重查。
- [ ] **Step 6: notes 更新** — §① 里加"改背景前/后"两张表（旧表不许删，那是 R-P24 的证据），并写明**验收口径**：G3 的 15 fps 按**整帧**判，`--bench` 的 `total` 是 drawRange，两者差值就是表注里那个常数。
- [ ] **Step 7: Commit** — `fix(scene)+docs(notes)(M8.1): 夹具背景改纯色 clear——42 ms/帧的渐变税不该决定性能门，重测 A 基线`

---

## 计划（二）必须携带的账（gitignored ledger 之外的一份，防止工作区删除即失忆）

M8.1 收尾时仍未关闭的条目。**全部归计划（二）**（理由：它们都落在 `src/app/*` 与 HUD/键位/视图这一族，而计划（二）本来就是"表露与验收"的波；在本计划里插一轮 app 补波会让文件集划定更碎）。计划（二）的任务表必须逐条认领，不许再次顺延。

| # | 条目 | 级别 | 出处 |
|---|---|---|---|
| C1 | **R-P22**：`--dense` 下按 `V` 键仍能进 NORMAL（`main.cpp` 的 V 循环对 dense 无感知）⇒ 画面 lit、HUD 写 `VIEW NORMAL`。R-P21a 只堵了命令行那一半。修法：抽 `scene.cpp` 可单测的 `nextViewMode(ViewMode, bool denseActive)`，dense 下跳过 Normal + 真值表用例 | Important（标签撒谎族） | Task 1.4 复审 out-of-scope；M8.1 补波复审 |
| C2 | `main.cpp:501`：dense 下按 `B` 打印"（只作用于程序立方体）"，而 dense 根本没画立方体 ⇒ 文案偏乐观（HUD 的 `BACK` 位已压住，终端这句未压） | Minor（同族） | M8.1 补波复审 |
| C3 | `main.cpp:190` 注释"它自清深度、**自铺 golden 背景**"已失真（Task 1.4 删掉了自铺） | **已关闭**（终审修复波改正为"自清深度、不自铺背景"，颜色底归 renderFrame 的纯色 clear） | Task 1.4 复审 Minor 1 |
| C4 | notes §① 把 `depth.clear ×2` 概括进"每帧必需项"，与 `dense_scene.cpp` 注释（app 路径那次是重复、本任务不动）口径微抵 ⇒ 改一句"第二次是契约保留的幂等重复" | Minor | Task 1.4 复审 Minor 3 |
| C5 | 像素闸的取证措辞可从"抽样 + 计数相等"升级为"全量 `D == S`，且旧帧底色计数 = 0"（复审员已独立证出集合级相等） | Minor | Task 1.4 复审 Minor 4 |
| C6 | `%5` 魔数与第 6 视图（TILEBIN）绑定；`isfinite` 族；左右键各持 `SetCapture` | spec §4 #12/#13/#14 | M7 notes「M8 顺带」 |
| C7 | 性能表（A/B × 线程数 × 场景）、观察者效应重测、肉眼门、`docs/guide` 与 README 的重锚 | spec §5.5–5.8 | 本计划范围外 |
| C8 | `tests/unit/test_render_target.cpp:196-197` 用例 4 的 M2 边界注释称"跨度膨胀族（基址按字节乘）会先越界写"——**照抄了用例 2 的结论没重算**：该夹具下字节乘基址 = `2*80+5 = 165`、clear 最远写 `210`，均 < 280 元素**界内**（用例 2 的 `307>190` 是对的）。方向保守（劝人别在此取证无害），但属"未核注释"复发 | Minor（假注释） | Task 2.1 修复轮 1 复审 |
| C9 | 变异取证的引文是**压缩转写**而非逐字粘贴（缺 harness 必打的 `[case]` 行、缺 `reportFailureEq` 尾部的 `(0x… vs 0x…)`、`:177` 用十六进制冒充"实际/期望"字段）。内容经复审员逐项复算与真实行为相容，但"标实测必须粘原文"的字面要求只在 F-α 与 `[done]`/md5 上严格成立 ⇒ 收尾时把这几条引文换成真原文 | Minor（证据保真） | Task 2.1 修复轮 1 复审 |

**已裁定不动作**：dense HUD 第二行含 `UNRECOGNIZED 0`（Task 1.4 复审列为"既有漂移"）——那是第二行的固定格式在打印一个真实的 0 计数（无导入模型 ⇒ 0 条未识别 MTL 指令），不是撒谎也不是漂移。裁定：不改，记此以免下一个人再去"修好"它。

---

## 收尾（本计划范围内）

- [ ] **全套两侧构建**：MSVC Debug + Release（`--clean-first`）+ g++（`build-gcc`），三处 `ctest --timeout 60` 全绿，零警告。
  - **M4 防呆（Task 2.1 复审要求）**：Release 那一趟必须**检查输出里没有 `color_view_clamps` 的 `[skip]`** ——该用例的夹取取证分支是 `#ifdef NDEBUG` 的 Release-only 语义锚，若将来有人把 `#ifdef` 方向写反，Release 会变成静默 `[skip]` 而 `ctest` 照样 100% 绿。判据命令：`./build/Release/soft_raster_tests.exe --only color_view_clamps | grep -c "\[skip\]"` ⇒ 必须为 0。
  - 同时核对 `--only` 子集在 Release 下真的执行了断言（报告里那条锚的"跑了什么"要能从输出读出）。
- [ ] **锚总检**：默认离屏帧 md5 + 三条 golden md5 + `--backend b` 与 `--backend a` 的离屏 md5 相同。
- [ ] **用例数**：记录终值（起点 514），口径 = 二进制打印条数。
- [ ] **`docs/notes/M8-tile分箱与多线程.md`**：Task 1.3 的基线节已写；本计划结束时补"② 分箱与 tile pass 的形状（含 D4 的否决方案）"、"③ A/B 一致性的六个变异验证（逐条记实际输出）"两节。
- [ ] **交接账对账**：spec §4 的 14 行里，本计划关闭 #1、#2、#5、#6、#7、#9、#10、#11（8 条）；#4（观察者效应重测）、#8（TILEBIN）、#12（isfinite）、#13（`%5`）、#14（SetCapture）留给计划二，**在 notes 里列出这个分工**，别让下一个人以为全关了。
- [ ] **提交并推送**（产品方定的 git 流程：里程碑内允许更细的 WIP 提交；push 到 `main` 前先让产品方看一眼）。
