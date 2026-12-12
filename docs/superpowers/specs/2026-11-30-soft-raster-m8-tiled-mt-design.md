# M8 设计：tile 分箱 + 多线程 Backend B

- 日期：2026-11-30
- 上游：[`2026-11-21-soft-raster-design.md`](2026-11-21-soft-raster-design.md) §7.2（RenderTarget/tile/分箱）、§7.8（后端一致性）、§8（里程碑表 M8 行）、§9（builder's call）、§10.1（G3 验收数字）
- 交接账来源：[`docs/notes/M6-光照与休眠接口.md`](../../notes/M6-光照与休眠接口.md) §M8 交接（4 条）、[`docs/notes/M7-交互打磨与调试视图.md`](../../notes/M7-交互打磨与调试视图.md) ⑥（4 条）+「M8 开工前必须处理」（3 条）+「M8 顺带」（3 条）
- 决策人：产品方 2026-11-30 授权实施者拍板（"你来拍板直接开工"）；本文所有 D 编号都是**实施者的裁定**，不是产品方逐条批准的。

## 1. 现状（开工前的事实，逐条已核）

| 事实 | 位置 | 对 M8 的意义 |
|---|---|---|
| `kTileSizePx = 32`、`TileGrid::forTarget/rangeOf` 已存在 | `src/render/triangle_setup.h:13-44` | 分箱的网格算术已写好且有测试，M8 只需真的用它 |
| Backend A 传的是**空网格** `TileGrid{}` | `src/render/render_backend.cpp:65` | `setupTriangle` 只在 `grid.valid()` 时才调 `rangeOf`（`triangle_setup.cpp:87`），所以 `setup.tileRange` 今天停在 `Rect` 的默认值 `{0,0,-1,-1}` = **空矩形**（`math/rect.h:10`），M8 是它第一次有值 |
| `DepthTarget::view` 已实现，偏移指针 + 局部坐标 + 继承 stride | `src/render/render_target.cpp:64-83` | §7.2 的"tile 局部深度 view"这块地基已就位 |
| `ColorTarget` / `OverdrawTarget` **没有** `view()` | `src/render/render_target.h:16-77` | M7 ⑥.2 明写"tile 后端要按子矩形读计数时它就是必需品" |
| `--backend a\|b`、`--threads N` 已解析，`b` 只打一行提示 | `src/app/cmdline.h:19,23`；`src/app/main.cpp:416-417` | CLI 复现面已存在，M8 让它变成真的（不许再加旗标） |
| `FrameStats::merge` 已就位，注释写明"每线程一份 + merge，不用原子" | `src/render/stats.h:6-8,58` | 聚合方式已裁定，M8 只负责实现它 |
| `forEachCoveredPixel` 遍历 `g.extent`，无 scissor 参数 | `src/render/triangle_geom.h:80-95` | tile pass 需要"extent ∩ tile"，要么加参数要么复制 geom |
| `setupTriangle` 用 `color.width/height` 夹 extent，用 `Viewport::fromColorTarget` 投影 | `src/render/triangle_setup.cpp:37`；`src/render/viewport.h:24-29` | **传子矩形 view 进去会让投影与夹取都按 tile 尺寸算 ⇒ 屏幕坐标错** |
| 后端在 `renderFrame` 里是函数内 `static sr::BackendA` | `src/app/main.cpp:158` | 后端选择要在这里落地（含线程池的生命周期） |
| 线框边表 `g_wireBuf` 是 app 级共享 append | `src/app/main.cpp:79,184,252` | 并行 append 是数据竞争 |
| `Texture::outOfRangeTexelSamples` 是 `mutable` 非原子计数器（仅 `!NDEBUG`） | `src/render/texture.h:47`；`src/sampler.cpp:55` | M6 交接 #1：并行采样前必须先处理 |

**没有任何线程代码**：`grep -rn "thread\|Thread\|atomic\|mutex" src/` 只命中 `cmdline.cpp:212-216,373` 与 `cmdline.h:23`（全是 `--threads` 的解析与 help 文案）；`stats.h` 提到多线程的地方是中文注释，grep 不到。`CMakeLists.txt` 里没有 `Threads`，也没有任何 `find_package`（`:7` 的注释明写"本文件不出现 find_package / FetchContent"）。

**基线（2026-11-30 实测，HEAD `0cdef1d`）**：`./build/Debug/soft_raster_tests.exe` 打印 `[done] 514 个用例，失败 0 个`。M8 的用例数从 **514** 起算（口径 = 二进制打印的执行条数，不是 grep）。

## 2. 目标 / 非目标 / 反目标

### 目标

- G1：Backend B = tile 分箱 + 自建线程池，与 Backend A **逐字节相同**（颜色、深度、overdraw）且统计计数完全相等。
- G2：验收场景（高密度、程序生成、命令行可复现）下，A 达不到 15 fps、B 达到 ≥15 fps @1280×720（§10.1 的 G3），A/B × 线程数的表进 notes。
- G3：A/B 与线程数在窗口里可切换（§8 M8 行），HUD 说出当前后端与线程数。
- G4：tile 分箱**可见**（TILEBIN 视图，M7 ⑥.4 推后到此）。
- G5：M6/M7 点名交 M8 的 10 条账全部关闭或有明确裁定。

### 非目标（归后续里程碑）

- 8×8 微 tile 与任何 SIMD 内循环 → M9（见 D1）。
- SSAA → M10。
- 整帧延迟分箱（跨 draw call 的 bin）、tile 级 early-z / 层次深度、动态负载均衡、counting-sort 分箱 → 记录在 §6，M8 不做。

### 反目标

- A1：**为了并行把 FS 改成批量/SoA 接口**。§7.3 明令禁止，M8 的并行单位是 tile 不是 fragment batch。
- A2：**用原子计数替代"每线程一份 + merge"**（`stats.h:6-8` 已写明理由：逐像素路径上原子是实打实的损失）。
- A3：**A/B 一致性用 ±1 容差**。目标是逐字节相同；容差会把真 bug 变成"已知差异"，而本项目所有既有锚（三条 golden md5、离屏帧 md5）都是逐字节的。
- A4：**休眠旗标/休眠字段**。`--dense`、`--threads`、`msRasterCpu`、TILEBIN 每一项都必须有可见消费者 + 断言。
- A5：**把 fps 写成测试断言**。机器噪声 ±3%（M6 表已实测），断言会把回归变成抽奖；性能数字进 notes + 可复现命令，测试只断确定性的东西。
- A6：**重生成或新增参考图**（纪律 ④）。

## 3. 方案

### 3.1 范围裁定：M8 不做 SIMD（D1）

上游 §7.1 的管线图写 `[Rasterize 后端] A: 标量逐像素；B: 微 tile + SIMD + 分箱，含多线程`，而 §8 的里程碑表把 SIMD 明确划给 M9（"性能里程碑 2：SIMD 覆盖判定 + 插值前向差分 + 深度比较掩码"）。**按 §8 读**：M8 = 分箱 + 线程，tile 内仍是 `forEachCoveredPixel` 的标量逐像素；8×8 微 tile 归 M9。收尾任务把 §7.1 那行改成"A: 标量逐像素；B: 分箱 + 多线程（M8）+ 微 tile/SIMD（M9）"，让图与里程碑表不再互相矛盾。

理由：M8 的变量已经够多（并行正确性 + 计时口径 + 新夹具）；把 SIMD 叠进来，A/B 不一致时就分不清是分箱错了还是向量化错了。§7.8 的一致性测试是 M8 的立身之本，它要求"只有一个变量在动"。

### 3.2 两阶段 drawRange：分箱 → tile pass（D3）

```
BackendB::drawRange(mesh, state, firstIndex, indexCount)
  ├─ 几何阶段（**单线程**，调用者线程）
  │    for 每个三角形: VS → 六面裁剪 → 扇形重三角化 → project(全帧视口) → setupTriangle(全帧 color, 有效 grid)
  │                    → 追加进 arena（PreparedTriangle：TriangleSetup + FS/VS 状态引用）
  │                    → grid.rangeOf(setup.extent) 的每个 tile 的 bin 追加 slot id
  │                    → 线框边也在这里收集（单线程 ⇒ 无竞争，D7）
  │    计时：V / C / S 三段（墙钟，主线程）
  └─ tile pass（**并行**）
       pool.parallelFor(tilesX*tilesY, [&](int tileIdx){ ... })
         每个 tile：构造 color/depth/overdraw 的子矩形 view
                    for bin 里的每个 slot（**追加顺序 = 提交顺序**）
                       scissor = extent ∩ tileRect
                       forEachCoveredPixelIn(geom, scissor, 逐像素 lambda)   // 与 A 同一个 lambda 体
                    线程本地 FrameStats 累加
       join 后：主线程把 N 份 FrameStats merge 成一份
       计时：R = tile pass 墙钟（join 前后各一次读），另存 msRasterCpu = Σ 各线程 raster 时间
```

**为什么每个 draw call 内部就完成分箱 + tile pass + 屏障，而不是整帧延迟分箱（D3）**：

- 现有场景的 draw call 数是 1（程序立方体/密集夹具）到 3（`twomats.obj` 三组）。每次调用一个屏障的成本在 60 ms 量级的帧里不可测。
- `drawRange` 保持自包含 ⇒ app 侧一行不改（不需要新的 `flush()`，也就不需要"忘了 flush"这个新故障类）。
- 结果与 A 逐字节相同：跨 draw call 的顺序由 app 的调用顺序保证（A 也是这样），同一 draw call 内每个像素只属于一个 tile、tile 内按提交顺序走 ⇒ 每个像素看到的深度测试序列与 A **完全一致**（含 `<=` 的"后画者赢"语义）。
- 代价与边界（写进 notes）：draw call 数很大时（比如 1000 组）每调用一个屏障会变成瓶颈，那时改整帧延迟分箱（bin 里存 `(slot, drawRecordId)`）。这是 M9+ 的选项，不是 M8 的债务——**记录为已知边界，不留 TODO 注释**（休眠注释比无注释危险）。

### 3.3 几何阶段跑一次、在全帧坐标里（D4，本设计最要紧的一条）

`setupTriangle` 收的是**全帧** `ColorTarget`（`Viewport::fromColorTarget` 用它的 width/height 做 NDC→像素映射，`buildTriangleGeometryChecked` 用它夹 extent）。tile pass 只用 `extent ∩ tileRect` 限制循环范围，**不重算任何 setup 数字**。

反面方案（记录为已否决）：给每个 tile 一个局部原点、在 tile 坐标系里重算 edge function 与平面方程——这是真 GPU 的做法（也是 M9 微 tile 会需要的），但 `f(x,y) = a·x + b·y + c` 在 x 平移后 c 变了，大坐标下浮点舍入不同 ⇒ 边缘像素的覆盖判定可能与 A 差一个像素 ⇒ **逐字节相同的锚当场作废**，而症状是"偶尔一个像素不对"，最难归因（`DepthTarget::view` 的注释里已经写过这个恐惧）。M9 要做这件事时，必须同时接受"A/B 一致性从逐字节放宽到 ±1"这个决定，那是 M9 的产品决定，不是 M8 的。

### 3.4 三个 target 的 tile view（D6）

新增 `ColorTarget::view(x0,y0,w,h)`（pitch 继承）与 `OverdrawTarget::view(x0,y0,w,h)`（stride 继承），语义**沿用 `DepthTarget::view` 的既有约定**：偏移指针 + 局部坐标 + 继承跨度 + Debug 断言 + Release 夹取。

BackendB 的逐像素 lambda 里只有**一处** `const int lx = x - tileX0, ly = y - tileY0;`，之后所有 `read/write/add` 都用 `(lx, ly)`。为什么不给 view 加 `originX/originY` 字段让调用方继续用全帧坐标：那要求 `view()` 的 `values` 不再偏移（否则双重偏移），会改掉 `DepthTarget::view` 已被测试钉住的语义；而减法只写在一处、配一条 round-trip 测试（经 tile view 写 → 经父缓冲在全帧坐标读 → 相等），比改三个类型的寻址约定便宜得多。M5 的"三次翻转"教训是**同一个转换在多处各写一遍**才会互相抵消，一处 + 一条锚不属于那一族。

`view()` 的**越界必须夹取而不是断言了事**（`render_target.cpp:68-76` 的先例：复审 I2 发现只有 assert 等于没做）——NDEBUG 下断言消失，越界 view 会算出越界基址 + 未检查宽高 ⇒ 静默写坏邻居 tile。

### 3.5 scissor 循环（D5）

`triangle_geom.h` 新增：

```cpp
template <class Fn> inline int forEachCoveredPixelIn(const TriangleGeom& g, const Rect& scissor, Fn&& paint);
template <class Fn> inline int forEachCoveredPixel(const TriangleGeom& g, Fn&& paint) {
    return forEachCoveredPixelIn(g, g.extent, paint);   // A 的调用点与代码生成不变
}
```

覆盖判定仍用**全帧**像素中心 `(x+0.5, y+0.5)`（D4 的直接后果）。scissor 只改循环边界，不改判定 ⇒ 同一像素在 A 与 B 下 `covers()` 的输入逐位相同。

### 3.6 线程池（D10）

自建固定大小池（§9 已授权，约 150 行，属学习目标）：

- `ThreadPool(unsigned n)`：n 个 worker **跨帧存活**（每帧起 24 个线程的代价与帧预算同量级）。`n == 0` ⇒ `std::thread::hardware_concurrency()`；`n == 1` ⇒ **调用线程内联执行**，一次都不 hop（B@1 因此与 A 的差别只在分箱，不在调度）。
- `parallelFor(int count, const Fn& fn)`：把 `[0,count)` 切成连续块投给 worker，调用者线程也干活，全部完成才返回（一次屏障）。块切分是**静态**的：920 个 tile 对 ≤24 个线程，每线程 ~38 个连续 tile，负载均衡靠 tile 数远大于线程数；动态窃取归 §6 的已知边界。
- 不用 `std::async`（每次调用可能起线程，且 `launch::async` 的 future 析构会阻塞 ⇒ 行为不可预测）。
- 析构：置停止标志 + notify_all + join（worker 停在条件变量上，不许 detach）。
- CMake：`find_package(Threads REQUIRED)` + `target_link_libraries(... Threads::Threads)`。`CMakeLists.txt:9` 的注释"构建期不联网：本文件不出现 find_package / FetchContent"要**就地改正**为"不出现 FetchContent；Threads 是本机查找、不联网"——注释撒谎比没有注释危险。

### 3.7 计时口径（D9）

| 字段 | Backend A | Backend B |
|---|---|---|
| `msVertex` / `msClip` / `msSetup` | 逐三角形 lap 累加（现状不动） | 几何阶段的 lap 累加（同一套代码，单线程） |
| `msRaster` | 逐三角形 lap 累加 | **tile pass 的墙钟**（join 前后各读一次），不是 Σ 线程时间 |
| `msTotal` | drawRange 墙钟 | drawRange 墙钟（含屏障等待） |
| `msRasterCpu`（新） | 等于 `msRaster` | Σ 各线程 raster 墙钟（**聚合 CPU 时间**，N 线程下 ≈ N×`msRaster`） |

这样 `stage_timers_partition_the_total`（sum(ms*) ∈ [0.5,1.05]×msTotal）对两个后端**同时成立**：B 的四段仍是同一条时间轴上的划分，而不是 N 条时间轴的和。`msRasterCpu` 只由 `--bench` 打印（`rasterCpu` 列）与 HUD 第 4 行末尾追加，它是"并行度是否被吃到"的唯一直接证据（`msRasterCpu / msRaster ≈ 有效并行度`）。

**观察者效应必须重测**（M6 交接 #4）：几何阶段的 lap 次数随三角形数线性涨，10 万三角形 ⇒ 40 万次读时钟 ≈ 10 ms 量级，M6 的"可忽略"结论在这个夹具上不成立。M8 的表里必须有一行"计时编译出去"的对照（沿用 M6.7 的做法），并把结论写进 notes。

### 3.8 验收夹具：同心壳（D12）

**为什么需要它**：M6 表①（`docs/notes/M6-光照与休眠接口.md` §⑤，Release/MSVC 实测）给出 phong 10.65 ms/帧 ÷ 60024 片元 ≈ **177 ns/片元**。1280×720 是 921600 像素，"一层铺满屏" ≈ 30–40 万着色片元 ⇒ 单线程 ≈ 55–70 ms ≈ **14–18 fps**。也就是说：一个天真的"高细分球铺满屏"夹具，Backend A 自己就能过 15 fps 门，那张 A/B 表只能证明"B 快一点"，证明不了 M8 的工作有价值。夹具必须让 A **明显过不去**。

**形状**：`kDenseShells = 8` 层同心球壳，半径在一个窄带里（`r_i = rOuter · (1 - 0.02·i)`，i = 0..7 ⇒ 最内层是最外层的 86%）。

- **R-P18（Task 1.2 评审证伪了原稿的"铺满屏"与"99.x% 均匀"，控制器复核后采纳）**：原稿写"每层都铺满屏 ⇒ 每个屏幕像素被 8 个正面覆盖"、以及下面那条锚写作"覆盖像素中 ≥99.x% 恰好等于 8"——**两句都错**。同心壳的轮廓**半径不同**（投影面积 ≈ `(r_i/d)²`），所以只有**最内层盘**内的像素才被 8 层同时覆盖；壳之间的环带覆盖数从 8 递减到 1。按 `Σ(r_i/r_max)²` 加权，`at8 / covered ≈ (0.86)² ≈ 0.74`，实测 **71.9%**（`budget=1600`、`160×120`；差值来自透视与轮廓取整）。⇒ 正确的锚形式是"**占比 ≥ 阈值**"（阈值取 66%，低于真值 0.72 约 6pp 而保守有牙：`kDenseShells→16` 时占比降到 ≈0.47 ⇒ 红），**不是**"整片等于 8"。
- 极冠孔（下一条）对这个占比的贡献 **< 0.5 个百分点**，不是主导项——原稿把 28% 的缺口归因于孔，是错的。

- **提交顺序 = 半径升序（内层先画）**。深度测试是 `<=`，内层先画 ⇒ 外层的每个片元都通过深度测试 ⇒ 8 层**都着色**（shading-dominated，与 §7.3/M6 §⑤ 的结论同区间）。反过来（外层先画）会让 7 层全被深度拒掉，`fragmentsShaded` ≈ 1×，夹具就退化成"覆盖多但着色少"，测的不是 §10.1 要的东西。
- **overdraw 层级是机器可验证的**（形式见上一条 R-P18：占比阈值，不是"整片等于 8"）：`fragmentsCovered ≈ kDenseShells × 外层轮廓面积`（外层轮廓 ≈ 屏的 12%，R-P17）。
  - **极冠孔是真实存在的次要项**（R-P14，Task 1.1 评审 + 控制器在 `assets/golden/m6_lit_sphere.bmp` 上实测）：`makeUVSphere` 顶/底扇形的三角形两条边重合 ⇒ 极冠（`phi ∈ [0, π/stacks)`）没有有效三角形覆盖；8 层共用同一套 tessellation ⇒ 孔位重合 ⇒ **孔内像素 overdraw = 0（露背景）**。它对"at8 占比"的影响 **< 0.5pp**（主导项是壳间环带，R-P18），且在 `eye@+Z` 的姿态下北极投影在**轮廓上缘**、与外部背景连通 ⇒ 不是盘中央的封闭洞，OVERDRW 视图里表现为轮廓顶一小条黑。
  - 这条同时是 `makeUVSphere` 的**既有缺陷**记录：正确对角线应是顶 `{a,c,d}`、底 `{a,b,c}`。修它会改变已提交的 M6 lit golden 的像素 ⇒ 需产品方肉眼验收后才能重生成（纪律 ④），**不在 M8 范围**，M8 的断言按上面的容差形式绕开它。
- 三角形预算 → 每层 tessellation：`--dense <N>` 给**总**预算，每层 ≈ N/8；`makeUVSphere` 的三角形数是 `2·stacks·slices − 2·slices`，反解出 `(stacks, slices)` 后**实测数写进 notes**（不承诺精确等于 N）。
  - **R-P15（修正"±5% 是全局契约"这句假陈述）**：偏差是预算的锯齿函数（`lround` 半 tie 所致），不单调收敛。实测（控制器复算，与实施者全量扫描一致）：验收段 `[47500,105000]` 内 ≤1.3%（50000→50560 +1.1%、100000→100352 +0.35%）；常用小预算 1600→1568 −2.0%、4000→3872 −3.2%、40000→39760 −0.6%；**但 1680→1792 = +6.67%**（`per=210 → slices=14 → stacks=round(7.5)+1=9`）。所以"在 ±5% 内"只对该预算成立，**断言与 notes 一律写实测数**；±5% 仅是 Task 1.1 那条用例在 `budget=8000`（+2.4%）上的局部容差。
- 视觉后果要如实写进 notes：8 层同心壳在 COLOR 视图下看起来**就是一个球**（最外层赢）。overdraw 是看不见的——这正是 OVERDRW 视图存在的理由，也是"该看到什么必须在画面上"这条规矩的例外说明。

**每层是一个独立的 `Mesh`、一次 draw call**（`--dense 100000` ⇒ DC/帧 = 8）。不合成一个大 mesh 的理由：8 次 draw call = 8 次分箱 + 8 次屏障，D3 那个"每 draw call 一个屏障"的边界因此是**被测出来的**而不是被假设的；`--bench` 的 DC 列也如实显示 8。

**代码位置**：`src/scene/dense_scene.{h,cpp}`（core，不含 Win32），`makeDenseShells(int triangleBudget, std::vector<Mesh>& out)` + `renderDenseScene(RenderTarget&, FrameStats*, RenderBackend&)`——**测试与 CLI 调同一个生产函数**（`golden_scene.cpp` 的先例：参考图必须由同一个函数生成）。材质/光照/采样沿用 `goldenCheckerTexture()` + `goldenLitRig()` + `goldenSampler()` 的三线性（§10.1 要求 Blinn-Phong + 三线性）。相机用 `fitCameraTo`（对外层壳的包围盒）⇒ 确定性与 `--obj` 路径同源。

**量级预估（估算，Task 1.3 实测后以实测为准）**：8 层同心壳、`fragmentsCovered ≈ 8 × 轮廓面积`（内层先画 ⇒ 都过深度测试，`shaded ≈ covered`）。按 177 ns/片元换算 fps。

- **R-P17（Task 1.2 评审证伪了原预估的几何，控制器自己复核两处公式后采纳）**：原稿写"fit 到高度 ⇒ 轮廓内切于 720 ⇒ π·360² ≈ 407k 像素（44%）⇒ A ≈ 2 fps"。错在**fit 不是按球的半径、而是按包围盒的半对角线**：`BBox::radius() = length(max − center())`（`src/math/bbox.h:28`）对球是 `r√3`，`fitCamera` 的 `distance = r/sin(halfFov)`（`src/scene/fit.h:61`，60° fov 下 `halfFov = min(fovX,fovY)/2 = 30°`）⇒ **`d = 3.464r`**，轮廓角半径 `asin(1/3.464) = 16.8°` ⇒ 投影半径 ≈ `tan(16.8°)/tan(30°) × 360 ≈ 188 px` ⇒ 外层轮廓面积 ≈ 111k 像素 = **屏的 12%，不是 44%**。8 层按 `Σ(1−0.02k)² ≈ 6.94` 加权 ⇒ `fragmentsCovered ≈ 7.7×10⁵` ⇒ **A 单线程 ≈ 136 ms ≈ 7.4 fps**（原预估 2 fps 偏了 3.7 倍）。
  - **结论不变但余量小得多**：7.4 fps 仍 < 15 fps 门 ⇒ 夹具仍然合格；`B@8` 预估 ≈ 17 ms ≈ 59 fps。**Task 1.3 的实测必须重新确认 A 过不了门**——若实测 A 落在 15 fps 附近（±3% 抖动就可能跨过去），按 §5.6 加壳数/预算，而不是改门。
  - 这条同时是"预估语句的代价"教材：预估写在 spec 里就必须标注它是预估，且下游不许把它当事实继承（Task 1.2 的一条新注释就照抄了"44%"，已随修复轮改正）。

**CLI**：`--dense <triangles>`（0 = 关，默认 0）。与 `--obj` 互斥（两个模型来源不能同时生效，静默忽略比报错危险）；与 `--golden-write*` 互斥（golden 有自己的场景）；与 `--view/--wireframe/--timing/--backend/--threads` **可组合**（那才是它的用途）。

### 3.9 后端选择与可见性（D11、D14）

- **默认仍是 A**：三条 golden md5、离屏帧 md5、README 里所有锚一个字节不动。B 由 `--backend b [--threads N]` 或窗口里 `N` 键开启。
- `N` 键走一个**固定梯子**：`A → B@1 → B@2 → B@4 → B@all → A`（`B@all` = `hardware_concurrency`）。一个键走完 §8 要求的"A/B 与线程数按键切换"，不新增第二个键（键位表已经很挤）。`B` 键已被背面演示占用，`A` 键已被衰减占用 ⇒ 取 `N`（threads 的 N）。
- HUD 第一行追加 `BACKEND A|B THR n`；第二行的 `VIEW <名>` 不变。
- **TILEBIN 视图（第 6 档）**：`ViewMode::TileBin`，HUD/CLI 名 `TILEBIN`（7 字符，与 `OVERDRW` 同预算）。数据 = BackendB 的 per-tile bin 条目数快照，经 app 级缓冲（`g_tileCounts`，与 `g_overdraw` 同层级）交给 sink 上色（复用 overdraw 的色阶函数）。
  - **Backend A 下这个视图没有数据**：不许画一张假的图。A 下 TILEBIN 画正常 COLOR 帧 + 第二行显示 `TILEBIN (BACKEND A: NO BINS)`——标签不许撒谎（M7 的 `BACK` 位同规矩）。
  - `%5` 魔数（M7 顺带 #5）在这里变成**载荷性 bug**：加第 6 档而不改 `main.cpp:487` 的裸 5，`V` 键循环会静默少一档。改成 `kViewModeCount` 哨兵（`view_mode.h` 的枚举尾），并把 `parseViewMode` 的取值域、`planView` 的路由表、`V` 键的模数三处都绑到它。

### 3.10 一致性测试的形状（D17）

新 TU `tests/unit/test_backend_parity.cpp`：

- 夹具矩阵 = {程序立方体、`twomats.obj`（三组多材质）、密集壳（小预算，比如 4000 三角形）、M6 lit 球（`makeUVSphere(12,15)` + lit 状态）} × 后端 {A, B@1, B@2, B@all} × 分辨率 {320×180, 160×90（tile 网格 5×3，边界 tile 不满）}。
- 断言：颜色缓冲 **memcmp == 0**、深度缓冲 **逐位相等**、overdraw 缓冲 **memcmp == 0**、`FrameStats` 的 7 个三角形计数 + 4 个片元计数 + `interpClampedCount` **完全相等**（`stats.h:26-27` 自己写着"M8 的后端一致性测试就靠这四个计数完全相等"）。计时字段**不参与**比较。
- **两侧编译器都跑**：同一进程内比较，不涉及跨编译器的 `pow` 差异（那是 golden 只判 MSVC 的理由，见 C1′），所以 g++ 侧也必须全绿。
- golden-under-B：三个 `renderGoldenScene*` 加一个默认 `nullptr` 的 `RenderBackend*` 尾参（`nullptr` ⇒ 内部 `static BackendA`，既有调用点与字节输出不变），测试断言 B 渲染的 golden 与 A **逐字节相同**。既有 md5 不重生成。

## 4. 交接账的处理（G5，10 条逐条裁定）

| # | 来源 | 内容 | 裁定 |
|---|---|---|---|
| 1 | M6 #1 | `Texture::outOfRangeTexelSamples` 非原子 `mutable` | **M8.0 修**：改 `std::atomic<uint64_t>`（仅 `!NDEBUG` 存在，不影响 Release 热路径）。并行采样的前置条件 |
| 2 | M6 #2 | 逐三角形 `FrameStats` 写入 | D8/D9：每线程一份 + `merge()`，M8.4 实现 |
| 3 | M6 #3 | `goldenLitRig`/`litDefaultMaterialShade` 可直接共享 | 无需改动；密集夹具复用它们（D12） |
| 4 | M6 #4 | 观察者效应结论随三角形数失效 | D9：M8 的表必须含"计时编译出去"的对照行 |
| 5 | M7 ⑥.1 | `g_overdraw`/`g_wireBuf` 单线程应用状态 | D7：overdraw 按 tile 子矩形写（不重叠 ⇒ 无竞争，false sharing 记为已知性能项）；wireframe 留在单线程几何阶段 |
| 6 | M7 ⑥.2 | `OverdrawTarget` 没有 `view()` | D6：M8.2 加 |
| 7 | M7 ⑥.3 | `whollyOutside` 忽略 `Viewport::x/y` 偏移 | **M8.0 修**（连同「开工前 #2」的四侧用例一起做，否则是给只测一半的层改判据） |
| 8 | M7 ⑥.4 | tile bin 可视化推后 | D14：M8.6 做 TILEBIN 视图 |
| 9 | M7 开工前 #1 | `overdraw_target_addresses_by_stride_not_width` 写死 `i < 24` 与两处裸 `2*6+2` | **M8.0 修**：界取 `mem.size()`，下标提成具名常量 |
| 10 | M7 开工前 #2 | `whollyOutside` 只测两侧 + 防御分支无用例 | 与 #7 同一任务 |
| 11 | M7 开工前 #3 | overdraw 色阶用例画布写死 16、与 `kOverdrawRampTop` 潜在耦合 | **M8.0 修**：画布宽取 `max(16, kOverdrawRampTop + 8)`，并加一条 `static_assert` 说明耦合方向 |
| 12 | M7 顺带 #4 | `pan` 的退化守卫不挡 `+inf` | **M8.6 修**：`camera.h`/`fit.h`/`transform.h` 三处一起换成 `isfinite` 形状（房风一致，不独改一处） |
| 13 | M7 顺带 #5 | `%5` 魔数 | D14：M8.6（与第 6 档视图同一任务） |
| 14 | M7 顺带 #6 | 左右键共用单条 `SetCapture` | **M8.6 修**：`ReleaseCapture` 前查 `GetCapture()`，或按键各持捕获；肉眼门复现步骤已在 M7 notes ⑤ |

（#3 无需改动，所以"10 条账"里真正要动代码的是 13 条中的 12 条。）

## 5. 验收

**状态（2026-12-12，计划（二）收口）**：机器项 1–7 已通过——三侧 583/582/583（Debug/Release/g++）
全绿零警告；A/B 逐字节相同；`--dense 100000` Release 实测 A **7.31 fps**、B@auto **17.26 fps**
（A/B × {1,2,4,auto} 表与观察者效应重测见 `docs/notes/M8-tile分箱与多线程.md` §④）。肉眼门第 8 项已由产品方 **2026-12-12 确认通过**（N 键梯子、TILEBIN 的 A 下 `NO BINS`、dense 下 B 键文案、右键捕获）。

- **机器（每条都必须能整行粘贴复现）**
  1. `ctest --test-dir build -C Debug --timeout 60` 全绿，用例数从 **514**（2026-11-30 实测基线）增长（增长量写进 notes，口径 = 测试二进制打印的执行条数，不是 grep）。
  2. `test_backend_parity` 的夹具矩阵全过；**变异验证**：把 BackendB 的一个 tile 的深度写去掉 / 把 bin 顺序反转 / 把 scissor 换成 extent，parity 必须变红（三个变异各记一条，abort 不算证据）。
  3. 三条 golden md5 与离屏帧 md5 **一个字节不变**（`--backend a` 默认路径）；`--backend b --golden-write-textured` 写出的图与 A 逐字节相同。
  4. g++ 侧（`build-gcc`，`-DSR_BUILD_APP=OFF`）编译零警告 + `ctest` 全绿。
- **测量（进 notes，命令可复现，数字是快照）**
  5. `./build/Release/soft-raster.exe --bench 60 --dense 100000` 的 A/B × {1,2,4,all} 线程表：ms/帧、fps、三角形/秒、片元/秒、`rasterCpu`、overdraw 比。
  6. **A 必须 < 15 fps，B@all 必须 ≥ 15 fps**（§10.1 的 G3）。若 A 也 ≥15 fps，夹具不合格 ⇒ 加壳数或加预算后重测，**不许改门**。
  7. 计时开销对照行（D9 的观察者效应重测）。
- **肉眼门**（Release 构建，`--clean-first`）
  8. 窗口里 `--dense 100000`：`N` 键走梯子时画面不闪不断、HUD 的 `BACKEND/THR` 跟着变、帧率肉眼可见地变顺；`V` 键走到 `TILEBIN` 看见 40×23 的格子按 bin 密度上色；切回 A 时 TILEBIN 显示 `BACKEND A: NO BINS` 而不是假图。

## 6. 已知边界（记录，不做）

- 静态块切分在 tile 工作量极不均匀时（一个巨大三角形 + 大量空 tile）会有长尾；920 tile / ≤24 线程下实测足够，动态窃取归 M9+。
- 每 draw call 一个屏障：DC 很大时退化（D3 已记边界）。
- 相邻 tile 的 overdraw 计数共享 cache line（32 px 的 uint8 行 = 32 字节 < 64 字节 cache line）⇒ false sharing。形式上无竞争（不同字节 = 不同内存位置），性能上 OVERDRW 是调试路径、不进验收数字。
- 分箱容器是 `vector<vector<uint32_t>>`（920 个小 vector，跨 draw call 保留 capacity）。counting sort（一遍计数 + 前缀和 + 一遍填充）在 40 万条目下更快，归 M9。
- `--threads` 不按物理核数夹取（`hardware_concurrency` 已经含超线程，超订是刻意保留的测量项），但有 **256** 的硬上限：线程创建失败会让只构造了一半的线程池在析构时 `std::terminate`，而 `--threads 100000` 是一个可达的 CLI 输入 ⇒ 在解析边界拒绝；超订的后果仍由表里的数字说话。

## 7. 文档交付

- `docs/notes/M8-tile分箱与多线程.md`（验收条件，§10.4）：为什么 tile 化是并行安全的前提、D4 的否决方案、A/B 表与三个变异验证、观察者效应重测、10 条交接账的关闭情况。
- `docs/guide/12-tile 分箱与多线程.md`（教学章，最小片段 + file:line 对照）；`docs/guide/10-调试视图与计时.md` 补 TILEBIN 与新计时口径；受影响的既有章节重锚。
- `README.md`：M8 行置 ✅、运行块补 `--dense`/`--backend b`/`--threads`、键位表补 `N`、计时口径段补 `rasterCpu`。
- 上游 spec §7.1 那行管线图按 D1 改正；§8 的 M8 行在验收通过后置 ✅（README 与 spec 同步）。
