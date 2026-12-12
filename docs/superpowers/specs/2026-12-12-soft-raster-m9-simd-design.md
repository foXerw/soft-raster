# M9 设计：SIMD 覆盖判定、插值前向差分与深度掩码（Backend C）

- 日期：2026-12-12
- 上游：[`2026-11-21-soft-raster-design.md`](2026-11-21-soft-raster-design.md) §7.3（SIMD 边界）、§8（M9 行）、§10.1（G3 已由 M8 达成）
- 前序：[`2026-11-30-soft-raster-m8-tiled-mt-design.md`](2026-11-30-soft-raster-m8-tiled-mt-design.md)（D1 把 8×8 微 tile/SIMD 明确划给 M9；D4 警告过 tile 局部坐标的舍入）
- 产品方决定（2026-12-12）：① 新 **Backend C**，独立 `--backend c`；② C 与 A/B 的**颜色通道允许 ±1**，但覆盖判定、深度结果与全部 `FrameStats` 计数必须完全相等；默认 A/B 的逐字节锚不变。
- 决策人：实施者（按 M8 的"你来拍板直接开工"协作节奏）；凡产品方已选的，不再重开。

## 1. 现状（开工前事实）

| 事实 | 位置 | 对 M9 的意义 |
|---|---|---|
| A/B 逐字节相同，默认 A 的离屏帧 `4d988faa…`、三条 golden 未变 | M8 notes / 测试 | M9 **不许**改变默认 A/B 的任何像素；C 是 opt-in |
| M8 的 `pixelPass` 是标量逐像素，A/B 共用唯一一份 | `src/render/pixel_pass.h` | C 要另写一份 SIMD 微 tile 像素阶段；A/B 不动 |
| 分箱、几何阶段、线程池已就位 | `tile_bin.h`、`geometry_pass.h`、`thread_pool.h` | C 复用它们，只换"被接受三角形 → 像素"这一段 |
| 8×8 微 tile 与任何 SIMD 内循环是 M8 非目标 | M8 spec §2 | M9 第一次引入 8×8 微 tile 与 SIMD |
| `--bench 60 --dense 100000` Release：A 7.31 fps、B@auto 17.26 fps | M8 notes §④ | M9 的对照基线；G3 已达成，M9 不设新的硬 fps 门 |
| 标量 edge function 是 `n.x*p.x + n.y*p.y + c`，覆盖判据 `>0` / `==0` 走 top-left | `src/render/plane_eq.h` | SIMD 覆盖若按同一公式逐 lane 求值，可争取逐位相同 |
| 标量插值是 `PlaneEq::evaluate`（透视正确：`attr/w` 与 `1/w` 分别插值后相除） | `src/render/interpolate.h` | 前向差分作用于 `attr/w` 与 `1/w`，再逐像素相除 |

## 2. 目标 / 非目标 / 反目标

### 目标

- G1：新增 **Backend C**：分箱 + 线程池 + **8×8 微 tile SIMD 像素阶段**；CLI `--backend c`，默认仍是 A。
- G2：C 与 A/B 的**覆盖掩码、深度测试结果、全部三角形/片元计数完全相等**；颜色缓冲每通道差 **≤1**；默认 A/B 的逐字节锚与 golden 一个字节不动。
- G3：把 M8 的验收夹具（dense）与一个新的**像素/覆盖主导**夹具（`--flat`，见 D6）做 A/B/C 对比表，写进 `docs/notes/M9-SIMD与着色瓶颈.md`，并用实测回答"为什么 SIMD 只能吃掉一部分时间，shader 必须 SIMT 化"。
- G4：SSE2 是基线；AVX2 是**编译期可选开关**（不是运行期分派），两种构建都跑 parity。

### 非目标（归 M10 或以后）

- 不向量化 Blinn-Phong 本体、不向量化纹理双线性/三线性采样（上游 §7.3 明确划出）。
- 不做运行期 CPU 特性分派、不做 AVX-512、不做 16-bit 定点 edge function。
- 不做 SSAA、不做跨 draw call 的延迟分箱、不做动态负载均衡（M8 的已知边界）。
- 不把 A/B 改成 ±1；不重生成 golden。

### 反目标

- A1：为了 SIMD 把 `FragmentShader` 改成批量/SoA 接口（上游 §7.3 明令禁止）。
- A2：让 C 的像素差超过 ±1 后**放宽门**或悄悄跳过某些夹具；宁可 C 不合并，也不做"已知差异"。
- A3：把 C 做成默认路径；默认必须仍是 A，B/C 都是显式选择。
- A4：休眠旗标/字段：`--backend c`、AVX2 开关、8×8 微 tile、`--flat` 夹具都必须有可见消费者 + 断言。
- A5：用 fps 断言当测试门；性能数字进 notes，测试只断确定性性质。

## 3. 方案

### 3.1 后端形状（D1，产品方已选）

新增 `BackendC`（`src/render/backend_c.{h,cpp}`）：

- 复用 `BackendB` 的 `TileBin`、`ThreadPool`、共享 `geometryPass`；
- `drawRange` 的 tile pass 内，把 32×32 tile 再切成 **8×8 微 tile**，每个微 tile 调 SIMD 像素阶段；
- `BackendA` 与 `BackendB` 一行不改；`--backend c` 解析与 `BackendC` 实例在 app 层新增一支。
- HUD/终端显示 `BACKEND C`；`N` 键梯子保持 M8 的 A/B 循环不动（C 只从 CLI 选；窗口里不新增第七档）。

否决的方案：
- **B + `--simd` 开关**：B 的语义分裂，parity 矩阵多一维，HUD 要多解释一种模式。
- **替换 B 的像素阶段**：默认路径变成 SIMD，A/B 逐字节锚与既有 parity 全部要重定义，风险最大。

### 3.2 一致性契约（D2，产品方已选）

| 量 | C vs A/B 的要求 |
|---|---|
| 覆盖掩码（哪些像素进入像素阶段） | **完全相等**（逐像素） |
| 深度测试的接受/拒绝序列与 `fragmentsDepthRejected` | **完全相等** |
| 7 个三角形计数 + 4 个片元计数 + `interpClampedCount` | **完全相等** |
| 深度缓冲 | **逐位相等**（C 的深度不走前向差分，见 D4） |
| 颜色缓冲 | 每通道绝对差 **≤1** |
| overdraw 缓冲 | **完全相等**（覆盖口径；若深度拒绝序列相等，它必相等） |

默认 A/B 的逐字节锚与三张 golden 不变。C 的 ±1 只存在于 C 的 parity 测试与 notes，不污染 A/B 的锚。

**为什么深度不走前向差分**：深度决定后续测试与深度缓冲；若深度也差分，±1 的容差会沿着深度测试传播成不同的接受/拒绝序列，G2 的"计数完全相等"就无法成立。C 用 SIMD **逐 lane** 求 `PlaneEq::evaluate` 的同一公式，争取与标量逐位相同；若做不到，C 的 parity 门直接红，不放宽。

**颜色为什么允许 ±1**：`attr/w` 与 `1/w` 的前向差分是线性递推，跨 8 像素的舍入与标量逐像素求值不同；这是上游点名要学的"前向差分的代价"。±1 只覆盖 8-bit 颜色通道，不覆盖覆盖/深度/计数。

### 3.3 8×8 微 tile 与 SIMD 范围（D3）

- 32×32 tile 内按 8×8 微 tile 迭代（16 个/ tile）。**只迭代与 `setup.extent` 相交的 micro tile**：
  不相交的直接跳过；相交的把行/列裁到 `extent ∩ microTile` 的真实范围。满 8 列走 SSE2
  （两个 4-wide 向量），尾部或极小三角形（宽 < 4）走标量尾处理——不跑 64 lane 掩码空转。
  这条让"8×8"既有可见消费者（`--flat` 的性能表与 micro tile 计数断言），又不会让
  2–4 像素的三角形付 64 lane 的代价。
- SSE2 基线：4 个 float/向量；8 列用两个 SSE 向量（`_mm_*`）。AVX2 构建用 8 个 float/向量。
- SIMD 只做：
  1. **edge function / 覆盖判定**：逐 lane 求 `n.x*p.x+n.y*p.y+c`，与标量同公式；top-left 的 `>0`/`==0` 逻辑逐 lane 生成掩码。
  2. **深度**：逐 lane 求 depth plane equation（同一公式），逐 lane 深度比较，生成写掩码。
  3. **属性插值**：`1/w` **逐 lane 精确求值**（保证 `interpClampedCount` 与标量完全相等）；
     `attr/w` 做**前向差分**（每行起点精确求值，行内递推）；再逐像素相除得到透视正确属性。
  4. **颜色写入**：按掩码写颜色缓冲。有 FS 时 shader 仍是逐像素标量调用，不向量化；
     **无 FS 的 baseColor 路径**（`--flat`）走 SIMD 快路：覆盖/深度/常量色写，不组装
     Varyings、不调 FS——这是"shader 缺席时 SIMD 能赢"的对照，dense/lit 保留完整 FS 用来
     展示 shader 主导时收益有限。
- 不向量化：`FragmentShaderFn`、纹理采样、`pow`、normalize、Blinn-Phong。
- 微 tile 内顺序：先覆盖，再深度，再着色/写颜色；与标量 `pixelPass` 的逐像素顺序**不要求**相同，但同一像素的深度测试序列必须相同（每个像素只属于一个 micro tile；micro tile 之间不重叠）。
- **编译器控制**：SIMD 算术只用分离的 `_mm_mul_ps`/`_mm_add_ps`（AVX2 同理），**不用**
  `_mm_fmadd_ps`；SIMD TU 在 MSVC 下用 `/fp:precise`、g++ 下用 `-ffp-contract=off`。
  这是"逐 lane 同一公式 ⇒ 覆盖/深度逐位相同"的前提；parity 测试会证明它，不靠声明。

### 3.4 前向差分的形状与回退规则（D4）

每个 micro tile 的每一行：
- 行首用标量 `PlaneEq::evaluate` 求 `attr/w` 的精确值；`1/w` 每个像素都按 `n0*x+n1*y+c`
  逐 lane 精确求值（不做递推，保证 clamp 计数与标量一致）；
- 行内按 `value(x+1) = value(x) + n0` 递推 `attr/w`（`n0` 是 plane 的 x 梯度）；
- 逐像素 `attr = (attr/w) / (1/w)`。

**回退规则（builder's call，写进代码注释）**：parity 矩阵上若某个 varying 的前向差分导致颜色差 >1，先把该 varying 改成逐 lane 精确求值（仍 SIMD，只是不做递推）；若仍 >1，C 的 parity 门失败，**不放宽 ±1**。优先回退顺序：normal → uv → color（normal 的非线性最强）。这条规则让"±1"成为可验证的契约而不是口号。

### 3.5 app 接线与共享 tile pass（D5）

- **共享 tile pass**：B 与 C 的 32×32 tile 循环、线程池、per-tile `FrameStats`、按索引 merge
  是同一份逻辑。抽成 header-only 的 `tiledPass`（类似 M8 的 `geometryPass`/`pixelPass`），
  B 传"32×32 标量像素阶段"回调、C 传"8×8 SIMD 微 tile"回调；B 的字节输出必须不变
  （由 A/B 锚与既有 parity 守）。**不许**复制两份 tile 循环（M5 `lex.h` 判例）。
- **后端选择**：`BackendKind { A, B, C }`；`--backend c` 解析；HUD/终端显示 `BACKEND C THR n`。
  `N` 键梯子仍只走 A/B/C 的可达域：A→B@1→B@2→B@4→B@auto→A；若当前是 C（CLI 选的），
  按 `N` 回 A，再按梯子前进。C 不新增窗口档位（spec 的产品选择：C 是 CLI/性能入口）。
- **TILEBIN**：`BackendC` 暴露与 B 同形的 `lastTileEntryCounts()`；app 取"当前后端"的快照
  （A 下无数据、B/C 下各自的分箱）。`viewHudLabel` 的 `NO BINS` 条件改成"当前后端不是
  B 或 C / 无数据"，不再硬编码 `!backendB`。
- **golden/资产入口**：`--backend c` 与 `--golden-write*`/`--emit-checker-tga` **互斥并报错**。
  理由：golden 是逐字节锚，C 的契约是 ±1；让 C 写 golden 会把"参考图"变成"接近的图"，
  与 M8 的 Ruling 38 同因。C 与 `--view/--wireframe/--timing/--dense/--flat/--threads`
  可组合（这些正是它要测的路径）。
- **`--flat` CLI**：与 `--dense`/`--obj`/golden/资产入口互斥；与 `--backend/--threads/
  --view/--wireframe/--timing` 可组合。`--flat 0` = 关。场景固定 unlit + 无贴图 + 单位
  视图/投影（屏幕空间分层四边形），相机参数不参与；会改变它的旗标按 `--dense` 的同形规则拒绝。

### 3.6 夹具与验收（D6）

**既有 parity 矩阵**（`test_backend_parity.cpp`）扩一维后端 `C`。实际覆盖是
cube@320×180/160×90、bigtri@160×90/100×70、coplanar@160×90、twomats.obj@160×90、
dense（小预算）@160×90、lit sphere@320×180、flat@320×180——**不是每个夹具都跑两个分辨率**；
边界 tile 与两轴不满形状由 160×90/100×70 那组守住。断言按 D2 的表。

**新夹具 `--flat <N>`**（`src/scene/flat_scene.{h,cpp}`，core，test 与 CLI 共用）：
- **不是"大量几像素小三角形"**：那种夹具会被串行几何阶段（VS/clip/setup）主导，SIMD 只能
  加速较小的 raster 部分，测不出 M9 的收益。`--flat` 用**分层四边形**：屏幕空间单位变换
  （identity model/view/proj，顶点直接给 NDC），每层是一张 16×16 px 的 quad 网格，共
  `kFlatLayers = 4` 层叠在同一屏幕上、unlit/flat color；总三角形预算 N 由 CLI 给。
  - 目标量级：几何阶段 ≈ 数万三角形（几 ms），像素阶段 ≈ `4 × 屏幕像素` 的覆盖/插值
    （数十 ms）——像素主导，C 的覆盖/插值 SIMD 才有可测量的空间。
  - 若 A 在该夹具上仍太快（>60 fps），加层数/四边形数直到 raster 明显大于几何；**不许改门**。
  - 实测量级在 Task 0 的 spike 里定；spec 只钉"像素阶段必须主导"这个性质。
- 固定状态：unlit、无贴图、无光照、identity 变换；`fragmentShader = nullptr`（管线 baseColor
  路径），用来隔离覆盖/插值、不把逐像素 FS 调用混进 SIMD 的归因。dense/lit 保留完整 FS，
  两张表形成对照。与 `--obj`/`--dense`/golden/资产入口/会改变夹具状态的旗标互斥。
  窗口与离屏共用 `renderFlatScene`。
- 验收：`--bench 60 --flat 50000` 的 A/B/C 表；**C 的 raster 段应明显快于 B**（覆盖/插值主导），
  但整帧会被串行几何阶段限制；dense（shading 主导）上 C ≈ B——这正是 notes 要讲的结论。

**性能表**：Release MSVC，1280×720，`--bench 60`；A、B@auto、C@auto 各 3 次；列 ms/帧、fps、`raster`、`rasterCpu`、三角形/秒、片元/秒。不设硬 fps 门；G3 仍由 M8 的 dense 15 fps 门守。

### 3.7 AVX2 开关（D7）

- CMake option `SR_SIMD_AVX2`（默认 OFF）；OFF ⇒ SSE2 路径；ON ⇒ AVX2 intrinsics。
- **AVX2 只作用于 SIMD 内核 TU**（`simd_pixel.cpp` 或等价文件）：用 `set_source_files_properties`
  给该文件单独加 `/arch:AVX2`（MSVC）或 `-mavx2`（g++），**不给全局编译选项**。A/B 的标量 TU
  代码生成不变，因此 AVX2 构建也必须通过 A/B 锚与三张 golden；parity 用 AVX2 构建再跑一遍。
- 不做运行期分派；AVX2 构建在没有 AVX2 的机器上不承诺可运行（记录为构建选项的已知边界）。
- 代码组织：`simd_lanes.h` 里用 `#ifdef SR_SIMD_AVX2` 提供 8-wide/4-wide 两个版本的原子操作；`simd_pixel.cpp` 共用同一份像素逻辑，避免两份实现各自漂移。

### 3.8 失败时的处置（D8）

- C 的 parity 失败 ⇒ 不放宽 ±1、不跳过夹具；先按 D4 回退 varying；仍失败则本里程碑不交付 C，notes 记录失败与原因（这比"已知差异"诚实）。
- C 在 AVX2 上失败而 SSE2 通过 ⇒ AVX2 开关默认 OFF，记录为已知边界，不阻塞 SSE2 交付。
- C 的性能不升反降 ⇒ 仍交付（教学结论就是"shading 主导时 SIMD 无用"），但要在 notes 里如实写，不许删表。

## 4. 交接账与文档

- `docs/notes/M9-SIMD与着色瓶颈.md`：SIMD 范围、8×8 微 tile、前向差分的代价（±1 的实测分布）、A/B/C 表、SSE2/AVX2、为什么 shader 必须 SIMT 化、失败与回退记录。
- `docs/guide/13-SIMD 与着色瓶颈.md`（教学章）：最小片段（一个 4-wide edge function + mask）、file:line、坑、验收判据。
- README：M9 行 ✅、运行块补 `--backend c`/`--flat`、HUD 后端说明。
- 上游 spec §7.3/§8 的 M9 行在验收后标 ✅；M8 的 D1 管线图已经把 SIMD 划给 M9，保持一致。

## 5. 验收

**状态（2026-12-12 机器项 / 2026-12-13 肉眼门）**：机器项 1–4 与第 5 项肉眼门均通过——三侧 **598/597/598** 全绿；C 的 parity 覆盖
cube/twomats/dense/lit/bigtri/flat × {C@1,C@2,C@all}：覆盖/深度/overdraw/12 个计数逐位相等，
颜色最大通道差 1（差异像素 1–2 个/帧）；flat C@auto 整帧 27.83 ms vs B 34.69 ms（raster
6.09 vs 11.41）；dense C@auto 59.24 ms vs B 56.82 ms（shader 主导，C≈B）。AVX2 构建正确
但本机更慢（默认 OFF）。肉眼门已于 2026-12-13 由产品方确认通过。

1. 三侧构建（MSVC Debug/Release、g++）零警告，全套测试全绿；A/B 默认锚与三张 golden 不变。
2. `test_backend_parity` 的 C 矩阵全过：覆盖/深度/计数完全相等，颜色每通道 ≤1。
3. AVX2 构建（若启用）同样全过；SSE2 是默认交付。
4. Release A/B/C 在 dense 与 flat 两个夹具上的表进 notes；命令可整行粘贴。
5. ✅ 肉眼门（产品方，2026-12-13）：`--backend c` 窗口里画面与 A/B 肉眼无可辨差异；`--flat` 下 C 明显更顺；HUD 显示 `BACKEND C`。
6. 反目标逐条核对：FS 未批量接口、未改默认、未放宽 ±1、无休眠旗标。

## 6. 已知边界（记录，不做）

- 8×8 微 tile 的边界 micro tile 不满；SIMD 对尾部像素用标量/掩码尾处理。
- 前向差分的误差随微 tile 宽度增长；8 像素是选定的折中，不做 16 像素。
- AVX2 构建不可移植到无 AVX2 的机器；不做运行期分派。
- `--flat` 夹具是像素/覆盖主导的诊断夹具，不代表真实场景的混合比例；真实结论看 dense + flat 两张表。
- **AVX2 在本机正确但更慢**（flat C@1 raster 41.7 → 55.8 ms），默认 OFF；不做运行期分派。
- **几何阶段仍是串行**：flat 的 C 整帧被 VS+clip+setup ≈ 19.9 ms 卡住；要再快需要 SIMD 几何或
  不同夹具，归后续里程碑。
- 每 draw call 一个屏障、静态块切分长尾（M8 已知边界）在 C 上同样存在。
