# M9 — SIMD 与着色瓶颈

- 日期：2026-12-12
- 设计：[`docs/superpowers/specs/2026-12-12-soft-raster-m9-simd-design.md`](../superpowers/specs/2026-12-12-soft-raster-m9-simd-design.md)
- 计划：[`docs/superpowers/plans/2026-12-12-soft-raster-m9-simd.md`](../superpowers/plans/2026-12-12-soft-raster-m9-simd.md)
- 结论先行：**Backend C 在覆盖/插值主导的 `--flat` 上把 raster 段做到 B 的 1.87×，但在
  shader 主导的 `--dense` 上与 B 持平/略慢**。总时间随后被**串行几何阶段**与**逐像素 FS 调用**
  卡住——这就是"为什么 GPU 必须把 shader 也 SIMT 化"的一手证据。

## ① 目标与产品决定

- 新增 opt-in **Backend C**（`--backend c`）：分箱 + 线程池 + 8×8 微 tile SIMD 像素阶段；
  默认仍是 A。
- **一致性契约**：C 与 A/B 的覆盖掩码、深度测试接受/拒绝序列、7 个三角形计数 + 4 个片元
  计数 + `interpClampedCount` **完全相等**；深度缓冲与 overdraw 缓冲**逐位相等**；颜色每通道
  **≤1**。默认 A/B 的逐字节锚与三张 golden 一个字节不动。
- **SSE2 基线；AVX2 编译期可选**（`SR_SIMD_AVX2`），只作用于 `src/render/simd_pixel.cpp`。
- **SIMD 范围**（上游 §7.3）：edge function/覆盖、深度比较掩码、plane-equation 插值的前向
  差分、颜色写入；**不**向量化 Blinn-Phong 与纹理采样，FS 仍是逐像素标量调用。

## ② Backend C 的形状

```
Backend C = TiledBackend（共享 setThreads/bin 快照访问器）
          + tiledDrawRange（与 B 共用的 drawRange 公共段）
          + tiledPass（32×32 tile + ThreadPool + per-tile FrameStats + 按索引 merge）
          + simdPixelPassTile（8×8 微 tile 内的 SSE2/AVX2 像素阶段）
```

- **共享 tile pass**：B/C 的 `drawRange` 只差一个 `PixelStage` 回调；B 传 32×32 标量
  `pixelPass`，C 传 8×8 微 tile。B 的字节输出由 M8 的 parity/锚守住（Task 1 后复验）。
- **8×8 微 tile**：只迭代 `setup.extent ∩ tileRect` 的相交 micro tile；行/列裁到真实范围；
  每行按向量宽切块（SSE2 4 列、AVX2 构建 8 列），不足一个向量宽/极小三角形走标量
  `pixelPass`——不跑 64 lane 掩码空转。
- **覆盖**：三条 edge function 逐 lane 用与标量相同的 `n.x*p.x + n.y*p.y + c`（分离
  `_mm_mul_ps`/`_mm_add_ps`，不用 FMA）；top-left 的 `>0` / `==0` 逐 lane 生成掩码。
- **深度**：`planeDepth` 逐 lane 求值与比较，**不走前向差分**——深度决定后续测试序列，必须
  与标量逐位相同。
- **1/w**：逐 lane 精确求值（夹取/计数与 `interpolateAt` 同语义），**不递推**。
- **属性**：`attr/w` 行首精确、行内按 x 梯度递推（前向差分），再乘 `1/w`；FS 逐像素标量。
- **baseColor 快路**：`fragmentShader == nullptr`（`--flat`）时，不组装 12 个 varying、不调 FS；
  只做覆盖/深度/常量颜色与统计。这是"shader 缺席时 SIMD 能赢"的对照；dense/lit 保留完整
  Blinn-Phong 作为另一张表。
- **AVX2**：`simd_lanes.h` 把 4-wide/8-wide 收成同一份像素逻辑；CMake 只给
  `simd_pixel.cpp` 加源文件级 `/arch:AVX2`（MSVC）或 `-mavx2`（g++），A/B 的标量 TU 不加任何
  全局 arch 旗标。

## ③ 一致性：±1 的真实分布

三侧测试：MSVC Debug **598/0**、MSVC Release **597/0**、g++ **598/0**。C 的 parity 矩阵覆盖
cube / twomats / dense / lit sphere / bigtri / flat × {C@1, C@2, C@all}：
覆盖/深度/overdraw/12 个计数**逐位相等**；颜色按每通道 ≤1 断言。

±1 的实测分布（Debug 640×360，A vs C@4 离屏 BMP 逐像素；`--dense 100000`、`--flat 20000`、
`--obj assets/obj/twomats.obj`）：

| 场景 | 最大通道差 | 有差异的像素 | 差 >1 的像素 |
|---|---:|---:|---:|
| 默认立方体 | 1 | 2 / 230400 | 0 |
| dense（Blinn-Phong） | 0 | 0 | 0 |
| flat（baseColor 快路） | 0 | 0 | 0 |
| twomats（贴图 + 三线性） | 1 | 1 / 230400 | 0 |

- 前向差分在现有夹具上的误差远小于 ±1；**没有触发** spec D4 的 normal→uv→color 回退。
- flat 的 baseColor 路径与 A **逐字节相同**（0 差异）；C 的 ±1 只出现在有 FS 的路径上。
- 计数/深度/overdraw 的严格相等由 `backend_c_color_within_one_step_on_every_fixture` 与
  `simd_coverage_and_depth_match_scalar_on_edge_triangles` 等用例钉住。

## ④ 性能：dense（shader 主导）与 flat（覆盖/插值主导）

Release MSVC、1280×720、每档 `--bench 60` 三次取平均；命令：

```bash
./build/Release/soft-raster.exe --bench 60 --dense 100000 --width 1280 --height 720 [--backend b|c --threads 0] --out x.bmp
./build/Release/soft-raster.exe --bench 60 --flat 50000  --width 1280 --height 720 [--backend b|c --threads 0] --out x.bmp
```

### dense 100000（100352 三角形/帧，761595 着色片元/帧，DC=8，overdraw 比 6.86）

| 后端 | 整帧 ms/帧 | fps | VS | clip | setup | raster | rasterCpu | total | 三角形/秒 | 片元/秒 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| A | 147.80 | 6.77 | 6.97 | 12.08 | 13.85 | 110.67 | 110.67 | 143.57 | 678 985 | 5 152 980 |
| B@auto | 56.82 | 17.60 | 7.54 | 10.86 | 12.53 | 21.55 | 107.18 | 52.60 | 1 766 263 | 13 404 587 |
| C@auto | 59.24 | 16.88 | 7.71 | 11.42 | 12.81 | 23.03 | 112.64 | 55.09 | 1 694 114 | 12 857 034 |

**C ≈ B（甚至略慢 4%）**：dense 的 76 万片元每片都跑 Blinn-Phong + 逐像素 FS 调用；C 的
SIMD 只覆盖"覆盖/插值"那一小段，Varyings 组装与函数指针调用把收益吃掉。这是**负结果**，
也是 M9 最要紧的结论。

### flat 50000（50000 三角形/帧，3684096 着色片元/帧，DC=4，overdraw 比 4.00）

| 后端 | 整帧 ms/帧 | fps | VS | clip | setup | raster | rasterCpu | total | 三角形/秒 | 片元/秒 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| A | 116.90 | 8.55 | 3.71 | 7.16 | 10.94 | 92.85 | 92.85 | 114.66 | 427 722 | 31 515 385 |
| B@auto | 34.69 | 28.82 | 5.50 | 6.57 | 9.37 | 11.41 | 97.80 | 32.93 | 1 441 227 | 106 192 356 |
| C@auto | 27.83 | 35.93 | 5.31 | 5.61 | 8.99 | 6.09 | 47.97 | 26.07 | 1 796 708 | 132 384 927 |

- **C 的 raster 是 B 的 1.87×**（6.09 vs 11.41），整帧 1.25×（27.83 vs 34.69）。
- 但 C 的整帧下限被**串行几何阶段**卡住：VS+clip+setup ≈ 19.9 ms，占 C total 26.07 的 76%。
  即使像素阶段无限快，整帧也到不了 20 ms 以下。B/C 都受同一几何阶段约束。
- flat 用 baseColor 路径（无 FS）是刻意的：它隔离覆盖/插值，让"SIMD 能吃掉哪一段"可测量；
  dense 的完整 FS 路径给出另一半。两张表一起读才是 M9 的答案。

## ⑤ 为什么 shader 必须 SIMT 化

M9 的 SIMD 范围由上游 §7.3 划定：只加速覆盖/插值/深度掩码/颜色写，**不碰 FS**。实测把这条
边界量化了：

1. **shading 主导（dense）**：C ≈ B。SIMD 省下的覆盖/插值被逐像素 FS 调用与 Blinn-Phong
   本体的串行成本淹没；"把 4 个像素的 edge function 向量化"改变不了"每个像素还要调一次
   函数指针"。
2. **覆盖/插值主导（flat，无 FS）**：C 的 raster 1.87×。这证明 SIMD 本身有效，但整帧只快
   1.25×，因为几何阶段是串行的。
3. **要继续提速**，只有两条路：把 shader 也 SIMT 化（批量/SoA/mask，牺牲可读性与可验证性，
   上游 §7.3 明确不在本项目做），或降低几何/shading 成本（更便宜 shader、关 SSAA、降分辨率）。
   这正是 GPU 把整个管线 SIMT 化的理由，也是 M9 的学习产出。

## ⑥ AVX2：正确，但在本机更慢

- `SR_SIMD_AVX2=ON` 只编译 `simd_pixel.cpp`（源文件级 flags）；MSVC Release 与 g++ Debug
  两种构建全套绿、A/B 锚 `4d988faa…`、三张 golden 未变。
- 性能（flat，Release，`--bench 30`）：SSE2 C@1 raster **41.7 ms** vs AVX2 **55.8 ms**；
  C@auto raster 6.1 vs 8.2 ms。AVX2 在本机约慢 25–35%。
- 默认 `OFF`；AVX2 作为可选构建记录为已知边界（8-wide 掩码/`vzeroupper`/频率开销都可能是
  原因，未逐项归因）。M9 的交付性能主张只基于 SSE2。

## ⑦ 复跑

```bash
# 三侧测试
./build/Debug/soft_raster_tests.exe
./build/Release/soft_raster_tests.exe
export PATH="/c/msys64/ucrt64/bin:$PATH" && ./build-gcc/soft_raster_tests.exe

# C 的一致性（±1、深度/overdraw/计数逐位）
./build/Debug/soft_raster_tests.exe --only backend_c

# dense / flat 性能
./build/Release/soft-raster.exe --bench 60 --dense 100000 --width 1280 --height 720 --backend b --threads 0 --out b.bmp
./build/Release/soft-raster.exe --bench 60 --dense 100000 --width 1280 --height 720 --backend c --threads 0 --out c.bmp
./build/Release/soft-raster.exe --bench 60 --flat 50000  --width 1280 --height 720 --backend b --threads 0 --out b.bmp
./build/Release/soft-raster.exe --bench 60 --flat 50000  --width 1280 --height 720 --backend c --threads 0 --out c.bmp

# AVX2 构建（可选）
cmake -S . -B build-avx2 -DSR_SIMD_AVX2=ON && cmake --build build-avx2 --config Release --clean-first
./build-avx2/Release/soft_raster_tests.exe
```

## ⑧ 已知边界（记录，不做）

- **C 是 opt-in**；默认 A 与 B 的逐字节锚不变。C 不写 golden/资产入口（cmdline 拒绝：颜色
  契约是 ±1，不是参考图）。
- **AVX2 默认 OFF**，且本机更慢；不做运行期 CPU 分派。
- **8×8 微 tile** 的边界 micro tile 不满；SSE2 构建尾部 <4 列走标量，AVX2 构建尾部 <8 列走标量。
- **flat 近白背景的 HUD 可读性**：近层 0.85 线性（≈237 灰）覆盖全屏，字体默认的 1px 透明字距
  在它上面会变成白色竖缝；M10 收尾给 `drawText` 加了 `fillAdvanceGaps`，**只在 `--flat`**
  填实字距背景，形成连续暗底条。默认场景/A-B 锚/golden 像素不变。
- **flat 的“几何 < raster”不是 B/C 的普适判据**：A 的单线程 raster 墙钟通常大于几何；B/C
  并行后 raster 墙钟可能小于几何。夹具的判据是“像素/覆盖工作量主导”，性能结论仍按整帧与
  raster 段分别读，不能拿一条固定不等式当门。
- **静态块切分长尾、每 draw call 一个屏障**（M8 已知边界）在 C 上同样存在。
- **geometry 阶段仍是串行**；flat 的 C 整帧被它卡在 ~26 ms。要再快需要 SIMD 几何或不同夹具，
  归后续里程碑。
- **前向差分误差**在现有夹具上 ≤1；没有触发回退。若未来加入更极端的 UV/法线场景，按 spec D4
  的 normal→uv→color 顺序回退，不放宽门。

## ⑨ 文件与测试索引

| 内容 | 位置 |
|---|---|
| 后端公共段 | `src/render/tiled_backend.h`、`tiled_draw_range.h`、`tiled_pass.h` |
| Backend C | `src/render/backend_c.{h,cpp}` |
| SIMD 内核 | `src/render/simd_pixel.{h,cpp}`、`simd_lanes.h`、`micro_pixel.h` |
| flat 夹具 | `src/scene/flat_scene.{h,cpp}` |
| C parity | `tests/unit/test_backend_parity.cpp`（`backend_c_*`） |
| SIMD 单测 | `tests/unit/test_simd_pixel.cpp` |
| flat 单测 | `tests/unit/test_flat_scene.cpp` |
| AVX2 | `CMakeLists.txt` 的 `SR_SIMD_AVX2`（只作用于 `simd_pixel.cpp`） |

## ⑩ 验收状态（2026-12-12 机器项 / 2026-12-13 肉眼门）

- **机器项（2026-12-12）**：三侧 **598/597/598** 全绿；C 的 parity 覆盖
  cube/twomats/dense/lit/bigtri/flat × {C@1,C@2,C@all}，覆盖/深度/overdraw/12 个计数逐位相等，
  颜色每通道 ≤1；默认 A/B 锚与三张 golden 未变。详见
  [`M9 spec`](../superpowers/specs/2026-12-12-soft-raster-m9-simd-design.md) §5。
- **肉眼门（2026-12-13，产品方）**：`--backend c` 与 A/B 肉眼无可辨差异、`--flat` 下 C 更顺、
  HUD 显示 `BACKEND C`。
- 后续 M10 收尾把三侧用例数推到 620/619/620；M10 的验收与性能表见
  [`M10-SSAA与收尾.md`](M10-SSAA与收尾.md)。
