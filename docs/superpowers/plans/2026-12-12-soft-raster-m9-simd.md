# M9 实施计划：SIMD Backend C（8×8 微 tile + 前向差分）

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 新增 opt-in 的 Backend C：复用分箱/线程池/几何阶段，用 8×8 微 tile 的 SSE2（AVX2 可选）像素阶段加速覆盖、深度比较与属性插值；C 与 A/B 的覆盖/深度/计数严格相等，颜色每通道 ≤1，默认 A/B 锚一个字节不动。

**Architecture:** 先把 B 的 `drawRange` 公共部分抽成 `tiledDrawRange`（B/C 共用，B 字节输出不变），再让 C 以"标量微 tile"形态接上 CLI/HUD/TILEBIN/`--flat`；随后分两步把像素阶段 SIMD 化：先 SIMD 覆盖+深度（此时 C 仍逐字节等于 A），再加 `attr/w` 前向差分（此时 C 颜色允许 ±1）。AVX2 只编译 `simd_pixel.cpp` 一个 TU，A/B 的标量目标不受影响。

**Tech Stack:** C++20、SSE2 `<emmintrin.h>`、AVX2 `<immintrin.h>`（CMake option `SR_SIMD_AVX2`）、MSVC 19.x、MSYS2 g++、现有 TileBin/ThreadPool/geometryPass/pixelPass。

**Spec:** `docs/superpowers/specs/2026-12-12-soft-raster-m9-simd-design.md`（权威；上游 `2026-11-21-soft-raster-design.md` §7.3/§8）

## Global Constraints

- 默认 Backend A 的离屏帧 `4d988faaa4e2541e85ed5e6a2f7ee214`、B 的逐字节 parity、三张 golden `e3b881…`/`1f767a…`/`7ffdeca…` **一个字节都不许变**；不重生成 `assets/golden/`。
- C 的契约：覆盖掩码、深度测试的接受/拒绝序列、7 个三角形计数 + 4 个片元计数 + `interpClampedCount` **完全相等**；深度缓冲与 overdraw 缓冲**逐位相等**；颜色每通道 **≤1**。
- A/B 仍是逐字节；±1 只属于 C，不许把 A/B 的锚改成容差。
- `--backend c` 是 opt-in；默认仍是 A；C 不与 golden/资产入口组合（cmdline 拒绝）。
- SSE2 是基线；AVX2 是编译期 option，只作用于 `src/render/simd_pixel.cpp`，不许给全局 `/arch:AVX2` 或 `-mavx2`。
- SIMD 算术只用分离的 `_mm_mul_ps`/`_mm_add_ps`（AVX2 同理），不用 `_mm_fmadd_ps`；MSVC `/fp:precise`、g++ `-ffp-contract=off`。
- 测试条数只认二进制 `[done] N 个用例，失败 0 个`；三侧（MSVC Debug/Release、g++）零警告。
- 不许加休眠旗标/字段：`--backend c`、`SR_SIMD_AVX2`、8×8 微 tile、`--flat` 都必须有生产消费者 + 断言。
- 性能数字进 notes，不写 fps 测试断言；不许为了好看改夹具或门。
- 新增/改动的注释必须说代码实际做的事；不确定的写"推导"而不是"实测"。

## Review Focus

1. **C 在 lit/textured 场景颜色 >±1**：前向差分的 normal/uv 误差会被 normalize/纹理采样放大。先按 spec D4 的回退顺序（normal → uv → color）把 offending varying 改成逐 lane 精确；仍 >1 则 C 不交付，**不放宽门**。捕手：Task 5 的 `backend_c_color_within_one_step_on_every_fixture`。
2. **边缘像素的覆盖/深度完全相等**：top-left 边界、extent∩microTile 的尾部、3×3 小三角形、160×90 不满 tile。捕手：Task 4 的 `simd_coverage_and_depth_match_scalar_on_edge_triangles` + C parity。
3. **AVX2 构建改变 A/B 标量代码生成**：全局 `/arch:AVX2` 可能让 A/B 的像素/深度变化，golden 红。捕手：Task 6 的 `SR_SIMD_AVX2=ON` 构建跑 A/B 锚与三张 golden。
4. **`--flat` 夹具被几何阶段主导**：大量小三角形会让 VS/clip/setup 吃掉收益。捕手：Task 7 的 dense/flat A/B/C 性能表（几何 ms < raster ms 的实测判据，不写成单元测试以免时间抖动）。
5. **C 的 app 面撒谎**：TILEBIN 读错后端、`--bench` bin 列报 A 的 n/a、N 从 C 进死循环、golden 用 C 写非参考图。捕手：Task 2 的 `backend_c_exposes_its_own_bin_snapshot`、`next_backend_choice_from_c_resets_to_a`、`cmdline_rejects_backend_c_with_golden_entries`。

---

## 文件结构

| 文件 | 职责 | 任务 |
|---|---|---|
| `src/render/tiled_draw_range.h` | B/C 共用的 drawRange：夹钳、pool 懒建、geometryPass、tiledPass、per-tile merge、msTotal | 1 |
| `src/render/tiled_pass.h` | 32×32 tile 循环 + 线程池 + per-tile stats + 按索引 merge + msRaster | 1 |
| `src/render/backend_b.cpp` | 改成调 `tiledDrawRange`，字节输出不变 | 1 |
| `src/render/backend_c.{h,cpp}` | Backend C：标量微 tile → SIMD 微 tile；bin/thread 访问器 | 2/4/5 |
| `src/render/micro_pixel.h` | 8×8 微 tile 的标量形态（Task 2）与 C 的像素阶段入口 | 2 |
| `src/render/simd_pixel.{h,cpp}` | SSE2/AVX2 微 tile 像素阶段（覆盖/深度/插值） | 4/5/6 |
| `src/app/scene.{h,cpp}` | `BackendMode`/`BackendChoice`/`backendHudTag`/`viewHudLabel`/`setFlatFixtureLabel` | 2/3 |
| `src/app/cmdline.cpp` | `--backend c`、`--flat`、互斥/文案 | 2/3 |
| `src/app/main.cpp` | BackendKind→BackendMode、C 实例、TILEBIN/bench/HUD/N、flat 分支 | 2/3 |
| `src/scene/flat_scene.{h,cpp}` | 分层四边形夹具（屏幕空间、unlit、4 层） | 3 |
| `tests/unit/test_backend_parity.cpp` | C 的 parity 矩阵（±1 颜色、其余逐位） | 2/4/5 |
| `tests/unit/test_simd_pixel.cpp` | 微 tile 覆盖/深度/前向差分单测 | 4/5 |
| `tests/unit/test_flat_scene.cpp` | 夹具几何/绘制/像素主导 | 3 |
| `tests/unit/test_cmdline.cpp` / `test_scene.cpp` / `test_input.cpp` | C 的 CLI、HUD、N 梯子 | 2/3 |
| `CMakeLists.txt` | backend_c/simd_pixel/flat_scene、`SR_SIMD_AVX2` 选项与源文件 flags | 1/2/3/6 |
| `docs/notes/M9-SIMD与着色瓶颈.md` | 验收表、±1 分布、AVX2、为什么 shader 要 SIMT | 7 |
| `docs/guide/13-SIMD 与着色瓶颈.md` | 教学章 | 7 |
| `README.md` / 上游 spec / M9 spec | M9 状态、运行块、键位 | 7 |

---

## Task 1: 抽取共享 `tiledDrawRange`/`tiledPass`（B 字节不变）

**Files:**
- Create: `src/render/tiled_pass.h`, `src/render/tiled_draw_range.h`
- Modify: `src/render/backend_b.cpp`
- Test: 现有 `tests/unit/test_backend_parity.cpp`、`test_draw_range.cpp`、全部锚

**Interfaces:**
- Consumes: `TileGrid`、`TileBin`、`ThreadPool`、`geometryPass`、`pixelPass`、`FrameStats`、`Timer`。
- Produces:
  ```cpp
  // tiled_pass.h
  struct TileJob {
      int tileX = 0, tileY = 0, tileW = 0, tileH = 0;
      Rect rect;                              // inclusive, 全帧坐标
      const std::vector<uint32_t>* slots = nullptr;
      FrameStats* stats = nullptr;            // 本 tile 的 per-tile stats
  };
  template <class OnTile>
  void tiledPass(const TileGrid& grid, int width, int height, TileBin& bin,
                 ThreadPool& pool, FrameStats* stats, OnTile&& onTile);

  // tiled_draw_range.h
  template <class PixelStage>
  void tiledDrawRange(const Mesh& mesh, const PipelineState& state, uint32_t firstIndex,
                      uint32_t indexCount, TileBin& bin, std::unique_ptr<ThreadPool>& pool,
                      unsigned requestedThreads, bool& binned, PixelStage&& pixelStage);
  ```
  `PixelStage` 形如 `void(const TileJob&, RenderTarget&)`；`tiledDrawRange` 负责 `drawCalls`、早退、夹钳、pool 懒建、grid、`bin.begin`、`geometryPass`、`tiledPass`、`stats->msTotal`。

- [ ] **Step 1: 先跑现有锚作基线**

Run:
```bash
./build/Debug/soft_raster_tests.exe --only backend_b
./build/Debug/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --out sr_tmp_bmp/m9_base_a.bmp
./build/Debug/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --backend b --threads 8 --out sr_tmp_bmp/m9_base_b.bmp
md5sum sr_tmp_bmp/m9_base_a.bmp sr_tmp_bmp/m9_base_b.bmp
```
Expected: `backend_b` 全绿；两个 md5 都是 `4d988faa…`。

- [ ] **Step 2: 写 `tiled_pass.h`，把 B 的 tile 循环搬进去**

`tiledPass` 必须逐字保留 B 的语义：`tilesX`、边界 `tw/th`、`Rect`、per-tile `FrameStats`、`parallelFor`、merge 顺序、`msRasterCpu` 先加后置零、`msRaster` 墙钟。实现后先不接 B；用一个临时编译检查（或直接下一步接线）。不新增测试：这是行为保持重构，现有 parity/锚就是测试；接线后必须全绿。

- [ ] **Step 3: 写 `tiled_draw_range.h`，把 B 的 drawRange 公共段搬进去**

B 的 `drawRange` 变成：
```cpp
void BackendB::drawRange(const Mesh& mesh, const PipelineState& state,
                         uint32_t firstIndex, uint32_t indexCount) {
    tiledDrawRange(mesh, state, firstIndex, indexCount, bin_, pool_, requested_, binned_,
                   [](const TileJob& job, RenderTarget& target) {
        // B 的 32×32 标量像素阶段：三个 tile view + 原点 + tileRect
        // for (slot : *job.slots) pixelPass(...);
    });
}
```
回调里的三个 view、原点、scissor 必须与 B 现在的代码逐字一致；`trianglesRasterized` 仍在 geometryPass 的接受回调里计一次。

- [ ] **Step 4: 跑全套 + 锚**

Run: 全套 Debug；`--only backend_b`；两个离屏 md5；Release 全套。
Expected: 全绿、零警告、两个 md5 不变。若 md5 变，说明抽取改变了像素序列，回退查 tile view/原点/merge 顺序。

- [ ] **Step 5: Commit**

```bash
git add src/render/tiled_pass.h src/render/tiled_draw_range.h src/render/backend_b.cpp
git commit -m "refactor(render)(M9): 抽取 tiledPass/tiledDrawRange——B 字节输出不变"
```

---

## Task 2: Backend C 标量微 tile + CLI/HUD/TILEBIN/N/golden 接线

**Files:**
- Create: `src/render/backend_c.h`, `src/render/backend_c.cpp`, `src/render/micro_pixel.h`
- Modify: `src/app/scene.h`, `src/app/scene.cpp`, `src/app/cmdline.cpp`, `src/app/main.cpp`
- Modify: `CMakeLists.txt`
- Test: `tests/unit/test_backend_parity.cpp`, `test_scene.cpp`, `test_cmdline.cpp`, `test_input.cpp`

**Interfaces:**
- Consumes: Task 1 的 `tiledDrawRange`；`pixelPass`。
- Produces:
  ```cpp
  class BackendC final : public RenderBackend {
    public:
      const char* name() const override { return "tiled-simd"; }
      void drawRange(...) override;
      void setThreads(unsigned n);
      unsigned threads() const;
      const std::vector<uint32_t>& lastTileEntryCounts() const;
      int lastBinEntryCount() const;
      int lastTileCount() const;
  };
  enum class BackendMode : uint8_t { A, B, C };
  struct BackendChoice { BackendMode mode = BackendMode::A; unsigned threads = 0; };
  BackendChoice nextBackendChoice(BackendChoice current);
  std::string backendHudTag(BackendChoice choice);
  std::string viewHudLabel(ViewMode mode, BackendMode backend);
  ```

- [ ] **Step 1: 写 C 的失败 parity 测试（标量微 tile 应逐字节等于 A）**

在 `test_backend_parity.cpp` 加 `BackendC` 和夹具矩阵；先只对 cube/bigtri/coplanar 跑 `C@{1,2,auto}`，断言 `colorMem`、`depthMem`、`overdraw` 三者 **memcmp 相等**、全部计数相等。测试名：
```cpp
SR_TEST(backend_c_scalar_micro_tiles_match_a_byte_for_byte)
```
夹具复用现有 `drawFixture` 的 A/B 路径；新增 `sr::BackendC` include 与 `C` 分支。

- [ ] **Step 2: 跑测试确认失败**

Run: `./build/Debug/soft_raster_tests.exe --only backend_c_scalar`
Expected: 编译红（`BackendC` 不存在）。

- [ ] **Step 3: 实现 `BackendC` 的标量微 tile 形态**

`micro_pixel.h`：
```cpp
inline void microPixelPassTile(const TileJob& job, const TriangleSetup& setup,
                               const PipelineState& state, ColorTarget& color,
                               DepthTarget& depth, OverdrawTarget& overdraw) {
    // 只迭代与 setup.extent ∩ job.rect 相交的 8×8 micro tile；
    // 每个 micro tile 调 pixelPass（标量），scissor 用 micro rect ∩ extent。
}
```
`BackendC::drawRange` 调 `tiledDrawRange`，回调里：
- 三个 tile view（同 B）；
- 对 `job.slots` 按提交顺序，对每个 `PreparedTriangle` 调 `microPixelPassTile`。

`BackendC` 的 `setThreads/threads/last*` 照抄 B 的生命周期（但 **不要**复制 tile 循环；drawRange 已共享）。

- [ ] **Step 4: app 接线**

- `app::BackendMode` 替换 `BackendChoice.backendB`；`nextBackendChoice`：
  A→B@1→B@2→B@4→B@auto→A；**C→A**（off-ladder reset）。
- `backendHudTag`：A "BACKEND A"；B "BACKEND B THR n"；C "BACKEND C THR n"（0 显示 auto）。
- `viewHudLabel`：TileBin + A ⇒ `TILEBIN (BACKEND A: NO BINS)`；B/C ⇒ `TILEBIN`。
- `main.cpp`：`BackendKind` 改成 `app::BackendMode`；新增 `g_backendC`；后端选择三分支；`runOffscreen/runWindow` 解析 `o.backend=="c"`；`g_backendC.setThreads`；N 键从 C→A；HUD 标签；TILEBIN 快照取当前 B/C 的 `lastTileEntryCounts()`；`--bench` 的 bin 列对 B/C 打印，A 仍 n/a。
- `cmdline.cpp`：`--backend` 接受 `a|b|c`；`--backend c` 与 `--golden-write*`/`--emit-checker-tga` 互斥并报错（文案点名 C 的 ±1 契约）；usage 更新。
- `CMakeLists.txt` 加 `backend_c.cpp`；`simd_pixel.cpp` 等 Task 4。

- [ ] **Step 5: 测试**

新增/更新：
```cpp
SR_TEST(next_backend_choice_from_c_resets_to_a) { ... }
SR_TEST(backend_hud_tag_names_c_and_threads) { ... }
SR_TEST(view_hud_label_tilebin_shows_no_bins_only_for_a) { ... }
SR_TEST(cmdline_parses_backend_c) { ... }
SR_TEST(cmdline_rejects_backend_c_with_golden_entries) { ... }
```
Run: `--only backend_c`、`--only backend_choice`、`--only cmdline`、全套；锚 A/B 不变。
Expected: C 的标量 parity 全绿（逐字节）；全套 0 失败。

- [ ] **Step 6: Commit**

```bash
git add src/render/backend_c.h src/render/backend_c.cpp src/render/micro_pixel.h src/app/scene.h src/app/scene.cpp src/app/cmdline.cpp src/app/main.cpp CMakeLists.txt tests/unit/test_backend_parity.cpp tests/unit/test_scene.cpp tests/unit/test_cmdline.cpp tests/unit/test_input.cpp
git commit -m "feat(render+app)+test(M9): Backend C 标量微 tile 与 app 接线——C 先逐字节等于 A"
```

---

## Task 3: `--flat` 分层四边形夹具

**Files:**
- Create: `src/scene/flat_scene.h`, `src/scene/flat_scene.cpp`
- Modify: `src/app/scene.h/.cpp`, `src/app/cmdline.cpp`, `src/app/main.cpp`, `CMakeLists.txt`
- Test: `tests/unit/test_flat_scene.cpp`, `test_cmdline.cpp`, `test_scene.cpp`

**Interfaces:**
- Consumes: `RenderBackend`、`Mesh`、`FrameStats`、`transformVS`（无 FS 时管线 baseColor 路径）。
- Produces:
  ```cpp
  inline constexpr int kFlatLayers = 4;
  void makeFlatQuads(int triangleBudget, std::vector<sr::Mesh>& out);
  void renderFlatScene(int triangleBudget, sr::RenderTarget&, sr::FrameStats*, sr::RenderBackend&);
  void setFlatFixtureLabel(SceneState&, const AppOptions&);   // HUD 标签 FLAT
  ```

- [ ] **Step 1: 写失败测试（几何与绘制）**

`test_flat_scene.cpp`：
```cpp
SR_TEST(flat_quads_are_layered_screen_space_and_budgeted) {
    std::vector<sr::Mesh> layers;
    sr::makeFlatQuads(50000, layers);
    SR_ASSERT_EQ(layers.size(), static_cast<size_t>(sr::kFlatLayers));
    int64_t total = 0;
    for (const auto& m : layers) {
        SR_ASSERT(m.triangleCount() > 0);
        for (const auto& p : m.positions) {
            SR_ASSERT(p.x >= -1.0f && p.x <= 1.0f);
            SR_ASSERT(p.y >= -1.0f && p.y <= 1.0f);
            SR_ASSERT(p.z >= -1.0f && p.z <= 1.0f);
        }
        total += m.triangleCount();
    }
    SR_ASSERT(total > 40000 && total <= 50000);   // 反锯齿预算口径：实测数进报告
}

SR_TEST(flat_scene_draws_every_layer_and_is_unlit) {
    Canvas c{320, 180};
    sr::FrameStats s;
    sr::BackendA a;
    sr::renderFlatScene(8000, c.rt, &s, a);
    SR_ASSERT_EQ(s.drawCalls, sr::kFlatLayers);
    SR_ASSERT(s.fragmentsWritten > 320 * 180);   // 4 层覆盖 ⇒ 明显 > 一屏
    SR_ASSERT(s.fragmentsShaded == s.fragmentsWritten);
    // 中心像素是最后一层（最近）的颜色，未受光照影响
    SR_ASSERT(c.rt.color.readPacked(160, 90) != 0xFF000000u);
}
```
**像素主导是 Task 7 的实测判据，不写成单元测试**：同一帧的 ms 受调度抖动影响，放进测试会变成抽奖；Task 7 的 `--bench` 表必须显示 `raster > VS+clip+setup`，否则回 Task 3 调 `kFlatLayers`/预算。Task 3 只钉几何/绘制/标签的确定性性质。

- [ ] **Step 2: 跑测试确认失败**

Run: `./build/Debug/soft_raster_tests.exe --only flat`
Expected: 编译红（`makeFlatQuads` 不存在）。

- [ ] **Step 3: 实现夹具**

`makeFlatQuads`：每层一个 `Mesh`，四边形网格覆盖 NDC [-1,1]^2；每层 z 从远到近（draw 顺序 = 层序，远先画），unlit 颜色由 `renderFlatScene` 逐层设 `fu.baseColor`；顶点位置 w=1，索引 6/quad。`triangleBudget` 按层均分，实际数可能略少（写进报告，不承诺精确等于 N）。
`renderFlatScene`：清深度；`PipelineState` 用 `transformVS` + **`fragmentShader = nullptr` 的 baseColor 路径**（不是 flatColorFS：要让 SIMD 的覆盖/插值不被逐像素 FS 调用掩盖；dense 保留完整 FS 作对照）、`depthTest/depthWrite=true`、`backfaceCull=false`、identity vu、`fu.baseColor` 每层；按层序 draw。

- [ ] **Step 4: app 接线**

`--flat <N>`（0=关）；与 `--dense/--obj/golden/资产` 互斥；与会被夹具吞掉的旗标（`--shade`/光照批/`--yaw/--pitch/--distance/--no-fit/--backfaces/--gradient`）互斥；`--view normal` 也拒（fixture 硬编 unlit、NORMAL 是 FS 覆写，会撒谎）；`--view color/depth/gray/overdraw/tilebin`、`--backend`、`--threads`、`--wireframe`、`--timing` 可组合。
`main.cpp` 的 renderFrame 在 dense 分支旁加 `flatTriangles > 0` 分支：`setFlatFixtureLabel(scene, opts); sr::renderFlatScene(...)`。HUD 模型标签 "FLAT"。

- [ ] **Step 5: 测试 + 锚**

Run: `--only flat`、`--only cmdline`、全套；A/B 离屏锚不变（flat 是 opt-in）。
Expected: 全绿；`--flat 50000` 在 B 下可出图/窗口可跑。

- [ ] **Step 6: Commit**

```bash
git add src/scene/flat_scene.h src/scene/flat_scene.cpp src/app/scene.h src/app/scene.cpp src/app/cmdline.cpp src/app/main.cpp CMakeLists.txt tests/unit/test_flat_scene.cpp tests/unit/test_cmdline.cpp tests/unit/test_scene.cpp
git commit -m "feat(scene+app)+test(M9): --flat 分层四边形夹具——像素阶段主导的 SIMD 验收场景"
```

---

## Task 4: SIMD 覆盖 + 深度（C 仍逐字节等于 A）

**Files:**
- Create: `src/render/simd_pixel.h`, `src/render/simd_pixel.cpp`
- Modify: `src/render/backend_c.cpp`, `CMakeLists.txt`
- Test: `tests/unit/test_simd_pixel.cpp`, `test_backend_parity.cpp`

**Interfaces:**
- Consumes: `TriangleSetup`、`PipelineState`、三个 target、`pixelPass`（作标量回退/属性）。
- Produces:
  ```cpp
  // simd_pixel.h
  void simdPixelPassTile(const TileJob& job, const TriangleSetup& setup,
                         const PipelineState& state, ColorTarget& color,
                         DepthTarget& depth, OverdrawTarget& overdraw);
  ```
  Task 4 的实现：SIMD 覆盖掩码 + SIMD depth 求值/比较；属性与 FS 调标量 `interpolateAt`/shader（保证逐字节）。Task 5 把属性换成前向差分。

- [ ] **Step 1: 写失败测试（覆盖/深度与标量逐位相同）**

`test_simd_pixel.cpp`：
```cpp
SR_TEST(simd_coverage_and_depth_match_scalar_on_edge_triangles) {
    // 夹具：一个覆盖 3×3 像素的小三角形、一个斜边穿过像素中心的大三角形、
    // 一个 8×8 边界 micro tile；A 的 pixelPass 与 C 的 simdPixelPassTile 各渲一次。
    // 断言 color/depth/overdraw 三块 memcmp == 0，四个片元计数完全相等。
}
SR_TEST(simd_handles_partial_micro_tiles_and_scalar_tails) {
    // extent 只有 2 列宽、1 行高；micro tile 的 min 裁取必须不越界、不丢像素。
}
SR_TEST(simd_micro_tile_count_matches_extent) {
    // 计数器/调试字段：一个 19×11 的三角形覆盖 3×2=6 个 micro tile（8×8），
    // 断言实际进入的 micro tile 数与 extent 的 ceil 网格一致；这是 8×8 形状的可见消费者。
}
```
复用 `test_backend_parity.cpp` 的 `Canvas`/`drawFixture` 风格；测试直接调 `pixelPass` 与 `simdPixelPassTile`，或经 `BackendC` vs `BackendA` 对比。后者更接近真实接线，推荐复用 `BackendA`/`BackendC` 的 `drawRange`。

- [ ] **Step 2: 跑测试确认失败**

Run: `./build/Debug/soft_raster_tests.exe --only simd`
Expected: 编译红（`simdPixelPassTile` 不存在）。

- [ ] **Step 3: 实现 SSE2 覆盖/深度**

`simd_pixel.cpp`：
- 8×8 micro tile 与 `setup.extent ∩ job.rect` 求交；行循环；
- 每 8 列（两个 `__m128`）构造像素中心 `x+0.5`/`y+0.5`；三条边 `n.x*p.x+n.y*p.y+c` 用 `_mm_mul_ps`/`_mm_add_ps`；`>0`/`==0` + top-left 生成掩码；
- 对掩码位：`interpolateAt` 取 depth/invW/varyings（Task 4 仍标量），SIMD 只决定覆盖；或者用 SIMD 求 depth 后与标量 `interpolateAt.depth` 断言相等（测试）。为满足"SIMD 深度"目标，Task 4 用 SIMD 求 depth 并比较；属性仍标量；`overdraw.add`、计数、着色、写色/写深度按标量顺序逐像素执行。
- 宽 <4 或宏 tile 尾部：直接调 `pixelPass` 处理该 micro rect（标量回退）。

`BackendC` 的像素阶段从 `microPixelPassTile` 换成 `simdPixelPassTile`。

- [ ] **Step 4: 跑 C parity + 全套 + 锚**

Run: `--only simd`、`--only backend_c`、全套；A/B 锚不变。
Expected: C 的标量 parity 变严格为 **逐字节** 全绿（因为属性/FS 仍标量）；overdraw/深度/counts 逐位。若 color 有任何差，先查 depth mask/顺序。

- [ ] **Step 5: Commit**

```bash
git add src/render/simd_pixel.h src/render/simd_pixel.cpp src/render/backend_c.cpp CMakeLists.txt tests/unit/test_simd_pixel.cpp tests/unit/test_backend_parity.cpp
git commit -m "feat(render)+test(M9): Backend C 的 SSE2 覆盖/深度——C 仍逐字节等于 A"
```

---

## Task 5: 属性前向差分（C 颜色 ≤1）

**Files:**
- Modify: `src/render/simd_pixel.cpp`
- Modify: `tests/unit/test_backend_parity.cpp`
- Test: `tests/unit/test_simd_pixel.cpp`

**Interfaces:**
- Consumes: Task 4 的 `simdPixelPassTile`。
- Produces: 同一函数；内部 `attr/w` 行首精确、行内递推；`1/w` 逐 lane 精确；颜色允许 ±1。

- [ ] **Step 1: 改 parity 测试为 C 颜色容差**

新增 `compareColorWithinOne`（`test_util.h` 或本文件）：
- 逐像素逐通道算 `abs(a-b)`，最大 ≤1；首差 >1 时报坐标/通道/两值。
- `backend_c_scalar_micro_tiles_match_a_byte_for_byte` 改名为 `backend_c_matches_a_within_one_color_step`：depth/overdraw memcmp == 0、counts ==、color 每通道 ≤1。
- 先保持 Task 4 的逐字节实现，让新测试绿着通过；然后 Step 2 加前向差分，观察是否仍 ≤1。**注意**：测试必须先在"逐字节实现"上绿，才能证明容差测试不是空转；然后改实现让它仍绿。

- [ ] **Step 2: 实现 attr/w 前向差分**

在 micro tile 行首用 `PlaneEq::sample` 求 12 个 `attr/w` 与 `1/w`；行内 `+= n0`；`1/w` 每像素精确（clamp 逻辑与标量相同，`interpClampedCount` 必须相等）；逐像素 `attr = attrw * (1/invW)`；FS 仍标量。
- 先对所有 varying 做前向差分；若 parity 有 >1，按 spec D4 顺序回退 normal → uv → color（逐 lane 精确），每回退一次重跑 parity。

- [ ] **Step 3: 跑测试 + 全套 + 锚**

Run: `--only backend_c`、`--only simd`、全套；A/B 锚不变。
Expected: C color ≤1、depth/overdraw/counts 逐位；A/B 仍逐字节。

- [ ] **Step 4: Commit**

```bash
git add src/render/simd_pixel.cpp tests/unit/test_backend_parity.cpp tests/unit/test_simd_pixel.cpp
git commit -m "feat(render)+test(M9): 属性前向差分——C 颜色每通道 ≤1，覆盖/深度/计数仍严格相等"
```

---

## Task 6: AVX2 编译开关（只作用于 SIMD TU）

**Files:**
- Modify: `CMakeLists.txt`, `src/render/simd_pixel.cpp`
- Test: 两种构建的 parity/全套/锚

**Interfaces:**
- Consumes: Task 5 的 `simdPixelPassTile`。
- Produces: `option(SR_SIMD_AVX2 ... OFF)`；ON 时 `simd_pixel.cpp` 用 AVX2 intrinsics；接口不变。

- [ ] **Step 1: CMake 加 option 与源文件 flags**

```cmake
option(SR_SIMD_AVX2 "Build Backend C SIMD kernel with AVX2" OFF)
if(SR_SIMD_AVX2 AND MSVC)
  set_source_files_properties(src/render/simd_pixel.cpp PROPERTIES
    COMPILE_OPTIONS "/arch:AVX2" COMPILE_DEFINITIONS "SR_SIMD_AVX2")
elseif(SR_SIMD_AVX2)
  set_source_files_properties(src/render/simd_pixel.cpp PROPERTIES
    COMPILE_OPTIONS "-mavx2" COMPILE_DEFINITIONS "SR_SIMD_AVX2")
endif()
```
不给全局 flags。

- [ ] **Step 2: 实现 AVX2 分支**

`simd_pixel.cpp` 里把 8-wide 循环用 `#ifdef SR_SIMD_AVX2` 分成 `__m256` / 两个 `__m128`；其余逻辑共享。AVX2 只用 `_mm256_mul_ps`/`_mm256_add_ps`，不用 FMA。

- [ ] **Step 3: 两种构建测试**

```bash
cmake -S . -B build-avx2 -DSR_SIMD_AVX2=ON
cmake --build build-avx2 --config Release --clean-first
./build-avx2/Release/soft_raster_tests.exe 2>&1 | tail -1
./build-avx2/Release/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --out sr_tmp_bmp/avx2_a.bmp
md5sum sr_tmp_bmp/avx2_a.bmp   # 必须 4d988faa…
```
Expected: AVX2 构建全套绿、A/B 锚与 golden 不变、C parity 绿。若 AVX2 编译失败/不支持，记录为构建选项边界并回退默认 OFF，不阻塞 SSE2 交付。

- [ ] **Step 4: Commit**

```bash
git add CMakeLists.txt src/render/simd_pixel.cpp
git commit -m "build+feat(render)(M9): SR_SIMD_AVX2 只作用于 simd_pixel TU——A/B 标量代码生成不变"
```

---

## Task 7: 性能表、notes、guide、README、spec 与终审

**Files:**
- Create: `docs/notes/M9-SIMD与着色瓶颈.md`, `docs/guide/13-SIMD 与着色瓶颈.md`
- Modify: `README.md`, 上游 spec §7.3/§8, M9 spec 状态
- Test: 全套三侧 + 锚 + 性能命令

**Interfaces:**
- Consumes: 全部前序任务。
- Produces: M9 验收文档与最终状态。

- [ ] **Step 1: 跑 A/B/C 性能表**

Release MSVC，1280×720：
```bash
./build/Release/soft-raster.exe --bench 60 --dense 100000 --out sr_tmp_bmp/m9_dense_a.bmp
./build/Release/soft-raster.exe --bench 60 --dense 100000 --backend b --threads 0 --out sr_tmp_bmp/m9_dense_b.bmp
./build/Release/soft-raster.exe --bench 60 --dense 100000 --backend c --threads 0 --out sr_tmp_bmp/m9_dense_c.bmp
./build/Release/soft-raster.exe --bench 60 --flat 50000 --out sr_tmp_bmp/m9_flat_a.bmp
./build/Release/soft-raster.exe --bench 60 --flat 50000 --backend b --threads 0 --out sr_tmp_bmp/m9_flat_b.bmp
./build/Release/soft-raster.exe --bench 60 --flat 50000 --backend c --threads 0 --out sr_tmp_bmp/m9_flat_c.bmp
```
每档 3 次；记录 ms/帧、fps、`raster`、`rasterCpu`、三角形/秒、片元/秒、overdraw 比。Expected: dense 上 C 提升有限（shading 主导），flat 上 C 明显快于 B（覆盖/插值主导）；若 flat 的几何 ms ≥ raster ms，回 Task 3 调 `kFlatLayers`/预算，不改门。

- [ ] **Step 2: 写 notes**

`docs/notes/M9-SIMD与着色瓶颈.md`：SIMD 范围、8×8 微 tile、前向差分的 ±1 分布（最大通道差/多少像素）、回退记录、dense/flat 两表、SSE2/AVX2、为什么 shader 必须 SIMT 化、失败与边界。所有数字带可粘贴命令。

- [ ] **Step 3: 写 guide 13 + README/spec**

`docs/guide/13-SIMD 与着色瓶颈.md`：一个可独立编译的 4-wide edge function + mask 片段、file:line、坑、验收判据；`docs/guide/README.md` 加第 13 章与 v0.4。
README：M9 行 ✅（机器项；肉眼门待产品方）、运行块补 `--backend c`/`--flat`、HUD 后端说明。
上游 spec §7.3/§8 的 M9 行标 ✅；M9 spec §5 写实际状态。

- [ ] **Step 4: 最终验证**

三侧构建/ctest/锚；A/B 离屏 `4d988faa…`；C 的 parity；`--flat` 窗口冒烟；`citecheck` 0。记录 `[done]` 原文与锚 md5。

- [ ] **Step 5: Commit + 终审**

```bash
git add docs/notes/M9-SIMD与着色瓶颈.md "docs/guide/13-SIMD 与着色瓶颈.md" README.md docs/superpowers/specs/2026-11-21-soft-raster-design.md docs/superpowers/specs/2026-12-12-soft-raster-m9-simd-design.md
git commit -m "docs(notes+guide+README+spec)(M9): SIMD 验收表、教学章与 M9 收口状态"
```
随后按 executing-plans 做整枝终审（fresh reviewer），Critical/Important 一次修复波，Minor 记账。

---

## 收尾账（必须进最终消息）

- 三侧 `[done]` 原文与零警告。
- A/B 离屏 md5、三张 golden md5、C 的 parity 结果。
- dense/flat 的 A/B/C 表（至少 A、B@auto、C@auto）。
- ±1 的实测分布与任何 varying 回退记录。
- AVX2 构建是否通过、是否作为交付条件。
- 所有 `Ruling:` 行、deferred minor、肉眼门待产品方状态。
