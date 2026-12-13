# 12 — tile 分箱与多线程

## 这一章要解决什么问题

第 11 章结束时，管线已经"对"了：A/B 逐字节相同、golden 有锚、每个变异都有一条会红的用例。
但 M8 的产品问题还没有被回答：**1280×720 的高密度场景，单线程逐像素能不能实时？**
实测答案是不能——A 在 `--dense 100000` 下整帧 **7.31 fps**（门是 15 fps，数字与完整表在
`docs/notes/M8-tile分箱与多线程.md` §④；本章不重抄那张表，只引用结论）。

这一章交付两件事：

1. 把"为什么 CPU 并行要从 tile 开始"从口号变成可算的账：几何阶段单线程、像素阶段按 tile
   无锁并行、统计每 tile 一份再按固定顺序 merge；
2. 一个能独立编译的玩具：4×2 个 tile、3 个线程、静态切分，最后证明
   **Σ 各 tile 的像素和 = 整帧像素和**——这就是 A/B 逐字节相同的玩具版不变式。

真正的生产实现比玩具多的东西，本章用 `file:line` 指出来；每个"为什么不能那样写"的坑都来自
M8 的一手账（`docs/notes/M8-tile分箱与多线程.md` ②/③）。

## tile 网格先算清楚

`kTileSizePx = 32`（`src/render/triangle_setup.h:13`），`TileGrid::forTarget(w, h)` 用
`ceil(w/32) × ceil(h/32)` 建网格（`triangle_setup.h:29-44`）。1280×720 是
`40 × 23 = 920` 个 tile；最后一行只有 16 像素高，所以**每个 tile 的宽高必须现算**，
不能假定 32×32：

```text
tileX = (t % tilesX) * 32
tileY = (t / tilesX) * 32
tw = min(32, width  - tileX)
th = min(32, height - tileY)
```

这条现算就是 `BackendB::drawRange` 的 tile pass 开头（`src/render/tiled_pass.h:49-52`）。
漏掉 `min` 的后果不是崩溃，而是最后一列/行读写越界被 `view()` 的夹取悄悄吃掉——
画面看着对，统计和 TILEBIN 会给出错误的 tile。

## 片段 1：tile 网格 + 静态分块 parallelFor

只用标准库。`100×60` 的目标建出 `4×2` 个 tile；3 个 worker 静态切分 `[0, 8)`，
调用者线程跑最后一块，`join` 就是屏障。每个 tile 独立算自己矩形内所有像素的
`y*width+x` 之和；最后断言 Σ 各 tile = 整帧。

```cpp
// 12 章片段 1：tile 网格 + 静态分块的 parallelFor。
// 只用标准库；tile 任务彼此不重叠，所以不需要锁。
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <thread>
#include <vector>

struct TileGrid {
    int width = 0, height = 0;
    int tilesX = 0, tilesY = 0;
    static constexpr int kTile = 32;
    static TileGrid forTarget(int w, int h) {
        return {w, h, (w + kTile - 1) / kTile, (h + kTile - 1) / kTile};
    }
    int tileCount() const { return tilesX * tilesY; }
};

// 每个 tile 独立算出自己矩形内所有像素 (y*W+x) 的和。真实后端在这里做的是
// "把 tile 覆盖的三角形按提交顺序光栅化"，形状同样是互不重叠的独立任务。
uint64_t tilePixelSum(const TileGrid& g, int t) {
    const int tx = (t % g.tilesX) * TileGrid::kTile;
    const int ty = (t / g.tilesX) * TileGrid::kTile;
    const int tw = std::min(TileGrid::kTile, g.width - tx);
    const int th = std::min(TileGrid::kTile, g.height - ty);
    uint64_t sum = 0;
    for (int y = ty; y < ty + th; ++y)
        for (int x = tx; x < tx + tw; ++x) sum += static_cast<uint64_t>(y) * g.width + x;
    return sum;
}

int main() {
    const TileGrid g = TileGrid::forTarget(100, 60);
    std::vector<uint64_t> perTile(static_cast<size_t>(g.tileCount()), 0);
    const int workers = 3;
    std::vector<std::thread> pool;
    // 静态切分：chunks = min(count, workers)，第 k 块 =
    // [floor(k*n/chunks), floor((k+1)*n/chunks))。块的余数分布见 thread_pool.h:40-47。
    const int chunks = std::min(g.tileCount(), workers);
    auto runChunk = [&](int k) {
        const int begin = k * g.tileCount() / chunks;
        const int end = (k + 1) * g.tileCount() / chunks;
        for (int t = begin; t < end; ++t) perTile[static_cast<size_t>(t)] = tilePixelSum(g, t);
    };
    for (int k = 0; k + 1 < chunks; ++k) pool.emplace_back(runChunk, k);
    runChunk(chunks - 1);                     // 调用者跑最后一块
    for (std::thread& th : pool) th.join();   // 屏障：返回时所有 tile 已完成
    uint64_t tiled = 0, full = 0;
    for (uint64_t v : perTile) tiled += v;
    for (int y = 0; y < g.height; ++y)
        for (int x = 0; x < g.width; ++x) full += static_cast<uint64_t>(y) * g.width + x;
    std::printf("grid=%dx%d (%d tiles) workers=%d chunks=%d\n", g.tilesX, g.tilesY,
                g.tileCount(), workers, chunks);
    std::printf("sum(tile sums)=%llu full-frame sum=%llu equal=%s\n",
                static_cast<unsigned long long>(tiled), static_cast<unsigned long long>(full),
                tiled == full ? "YES" : "NO");
    std::printf("per-tile: ");
    for (uint64_t v : perTile) std::printf("%llu ", static_cast<unsigned long long>(v));
    std::printf("\n");
}
```

编译运行（MSYS2 g++；MSVC 用 `cl /EHsc /std:c++20 /W4 snippet1.cpp`）：

```bash
g++ -std=c++20 -Wall -Wextra -ffp-contract=off snippet1.cpp -o snippet1 -pthread && ./snippet1
```

本机实测（g++ 16.2.0 MSYS2 UCRT64）：

```text
grid=4x2 (8 tiles) workers=3 chunks=3
sum(tile sums)=17997000 full-frame sum=17997000 equal=YES
per-tile: 1603072 1635840 1668608 210880 4090688 4119360 4148032 520520
```

**你应该看到 `equal=YES`**。如果看到 `NO`，最先怀疑的通常不是线程，而是 tile 的边界：
`tilePixelSum` 里少写一次 `min`、或 `tilesX` 用了 `width/32`（向下取整）⇒ 边缘像素没人算，
Σ 会小一截。玩具里每块只读自己的像素，所以不需要锁；真实后端的 tile 写自己的颜色/深度
子矩形，也**不需要锁**——这就是 tile 化的全部意义。

## 指回本仓库：生产版本多了什么

| 概念 | 玩具 | 生产 | 关键位置 |
|---|---|---|---|
| 网格 | `TileGrid::forTarget` | 同一份 | `src/render/triangle_setup.h:13,22-44` |
| 几何阶段 | 没有 | 只跑一次、**全帧坐标**；A/B 共用唯一一份 | `src/render/geometry_pass.h:43-114` |
| 分箱 | 没有 | `TileBin::push` 把 setup 追加到每个覆盖 tile，**保序** | `src/render/tile_bin.h:32-86`；`tile_bin.cpp:38-70` |
| 像素阶段 | `tilePixelSum` | `pixelPass` 按 tile view + 原点 + scissor 写 | `src/render/pixel_pass.h:41-90` |
| 线程池 | `std::thread` + join | 固定池、调用者也干活、静态切分、析构 join | `src/render/thread_pool.h:91-126`（析构 join 在 :38-40） |
| 屏障 | `join` | `parallelFor` 末尾 `waitDone()`（返回 = 全部完成） | `thread_pool.h:22-25,126` |
| 统计 | 一个和 | 每 tile 一份 `FrameStats`，按 **tile 索引顺序** merge | `src/render/tiled_pass.h:46-69` |
| 视图 | 无 | TILEBIN：`lastTileEntryCounts()` → `g_tileCounts` → sink 按 tile 上色 | `tiled_backend.h:37-42`；`main.cpp:107,291-299`；`sink.cpp:76-102` |

**几何阶段为什么只跑一次**（spec D4，本设计最要紧的一条）：`setupTriangle` 收的是**全帧**
`ColorTarget`——投影用 `Viewport::fromColorTarget`、extent 用全帧宽高夹取
（`geometry_pass.h:48,61`）。tile pass 不重算任何 setup 数字，只用
`extent ∩ tileRect` 收窄循环界（`triangle_geom.h:93-97`（scissor = `job.rect`，`backend_b.cpp:24-26`））。如果给每个 tile 一个局部原点、
在 tile 坐标系里重算 edge function 与平面方程，`f(x,y)=ax+by+c` 的 `c` 会随平移改变，
大坐标下浮点舍入不同 ⇒ 边缘像素的覆盖判定可能与 A 差一个像素 ⇒ **A/B 逐字节相同的锚当场作废**。
这个方案不是"没想到"，是被明确否决的（spec §3.3；notes ② 的"D4 否决方案"）。

**唯一一处减法**：`pixelPass` 里 `const int lx = x - originX, ly = y - originY;`
（`pixel_pass.h:49`）。A 的原点是 (0,0)，减 0 逐位不变；B 的 tile 原点来自 tile 左上角。
覆盖判定与插值仍用全帧 `(x+0.5, y+0.5)`（`pixel_pass.h:54-56`）——**别把插值坐标也换成局部**，
那是 D4 否决方案的近亲，M8 的变异实测会让 parity 红 14 处（notes ③ 变异①）。

## 四个坑（都有一手账）

1. **`view()` 的 stride 继承，不是 width**。`DepthTarget::view` / `OverdrawTarget::view` 的
   `stride` 是**父缓冲**的行跨度；`ColorTarget::view` 的 `pitch` 单位是**字节**。子矩形
   寻址错了，y>0 的行会落到错误像素；tile 之间不重叠的前提被破坏，无锁就变成数据竞争
   （`render_target.h:33-47`；`render_target.cpp:43-63,86-105,118-141`）。玩具里每个 tile
   只写自己的 vector 元素，所以没有这个问题；生产里 tile 共享整张缓冲，靠 view 的偏移正确。
2. **per-tile stats，按索引 merge**。`BackendB` 给每个 tile 一份 `FrameStats`
   （`tiled_pass.h:46-60`），`parallelFor` 返回后按 tile 索引顺序 merge
   （`:113-124`）。用原子计数是反目标 A2；用 per-chunk 则 merge 顺序随线程数变，
   `msRasterCpu` 的求和顺序不固定，跨线程数的 parity 会红。
3. **静态切分有长尾**。本章玩具的块按 tile 索引连续切；真实数据里 `--dense` 的壳集中在
   屏幕中间，上下两段大量空 tile、中间两段扛主要工作。实测 B@4 反而**不如** B@2
   （10.81 vs 10.92 fps），B@auto 才到 17.26 fps（notes ④ 的表）。动态窃取归 M9+，
   M8 不改——这条性能边界是**被测出来的**，不是猜的。
4. **TILEBIN 只显示最后一次 draw call**。`BackendB::lastTileEntryCounts()` 的口径是
   "最后一次 `drawRange`"（`tiled_backend.h:37-42`），`--dense` 有 8 次 DC，所以 TILEBIN 显示的是
   最外层壳的分箱，不是整帧累计。Backend A 下没有数据：sink 保持正常 COLOR 帧，
   HUD 第二行写 `TILEBIN (BACKEND A: NO BINS)`（`view_mode.cpp:49-52`）——不许画一张按 0
   上色的假图。

## 你应该看到 X；如果你看到 Y，说明 Z 错了

1. **B@1 与 A 逐字节相同**：
   `./build/Debug/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --out a.bmp`
   与 `--backend b --threads 1 --out b.bmp` 的 md5 都应是
   `4d988faaa4e2541e85ed5e6a2f7ee214`。不同 ⇒ 分箱/保序/tile 寻址至少一处错了；
   先看 `test_backend_parity` 的夹具矩阵红在哪一块。
2. **B@auto 的 `rasterCpu / raster > 1`，B@1 ≈ 1**：
   `--bench 60 --dense 100000 --backend b --threads 0` 的 `[bench]` 行里
   `rasterCpu / raster ≈ 4.9`；`--threads 1` 时两者几乎相等。比值没有变大 ⇒
   像素阶段没真的并行（池没建、chunks=1、或 tile 任务串行化了）。
3. **TILEBIN 的标签不撒谎**：B 下 `V` 走到 TILEBIN 看见 40×23 个格子按 bin 密度上色；
   切回 A 后同一视图是**正常 COLOR 帧**，第二行是 `TILEBIN (BACKEND A: NO BINS)`。
   如果 A 下看见一张黑/彩色格子图，说明 sink 在没有数据时没有早退。
4. **`--dense` 下按 `B` 画面不动、终端说真话**：dense 夹具硬编 `backfaceCull=true`，
   `B` 键的背面演示不作用于它；终端文案由 `backfacesToggleMessage` 在 dense 下追加
   "夹具不受影响"（`scene.cpp:318-321`）。画面变了 ⇒ 夹具状态被按键污染了。

## 复跑这一章

```bash
# 片段（私有目录，不进构建树）
g++ -std=c++20 -Wall -Wextra -ffp-contract=off snippet1.cpp -o snippet1 -pthread && ./snippet1

# 生产验收（Release；A < 15 fps、B@auto >= 15 fps）
./build/Release/soft-raster.exe --bench 60 --dense 100000 --width 1280 --height 720 --out sr_tmp_bmp/a.bmp
./build/Release/soft-raster.exe --bench 60 --dense 100000 --width 1280 --height 720 --backend b --threads 0 --out sr_tmp_bmp/b.bmp

# 看一眼分箱
./build/Debug/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --backend b --threads 4 --view tilebin --out tilebin.bmp
```

数字随机器/构建/运行变，**结构**不变；完整表与观察者效应重测见
`docs/notes/M8-tile分箱与多线程.md` §④。
