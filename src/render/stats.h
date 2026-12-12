#pragma once

#include <cstdint>

namespace sr {

// 一帧的计数与分阶段耗时。字段名在计划 Task 2.1 定死，测试按这些名字断言。
//
// 多线程（M8）下的聚合方式是"每线程一份 + 最后 merge"，不用原子：
// 原子计数在逐像素路径上是实打实的性能损失，而 tile 之间本来就不共享状态。
struct FrameStats {
    // draw call 提交次数（M5.0）：每次进入 drawRange 记一次，与三角形数无关。
    // 一帧多个 index range（M5 的 OBJ group）时，它是"提交了几次"的唯一计数。
    int64_t drawCalls = 0;
    int64_t trianglesSubmitted = 0;
    int64_t trianglesClippedOut = 0;
    int64_t trianglesDegenerate = 0;
    int64_t trianglesBackfaceCulled = 0;
    int64_t trianglesRasterized = 0;
    int64_t trianglesOffscreen = 0;

    // fragmentsCovered = 通过覆盖判定的像素数；fragmentsWritten = 实际落到颜色的像素数。
    // 两者之差 = 被深度测试拒掉的像素。M8 的后端一致性测试就靠这四个计数完全相等。
    int64_t fragmentsCovered = 0;
    int64_t fragmentsWritten = 0;
    int64_t fragmentsDepthRejected = 0;
    int64_t fragmentsShaded = 0;

    int64_t interpClampedCount = 0;

    // M9 诊断（仅 Backend C 写；**不参与** A/B/C 的 12 个 parity 计数，类似 ms 字段）：
    // 实际进入的 8×8 micro tile 数与执行的 4-wide/8-wide SIMD 块数。消费者：`--bench` 的
    // C 行与 test_simd_pixel/test_backend_parity；用来证明 SIMD 路径真的被执行，防止
    // "把 simdWidth 恒置 0 / C 退回标量" 时全套测试仍绿。
    int64_t microTilesEntered = 0;
    int64_t simdBlocksExecuted = 0;

    // 分阶段耗时（M6.7/D21 起由 BackendA::drawRange 写入；此前是"声明了但没人写"的
    // 休眠接口）。msTotal 只覆盖 drawRange；整帧时间（clear/HUD/sink）在 app 层另测。
    // 绝不逐像素（C5）。
    //   - A：四段来自**同一只**秒表的相邻 lapMs()，**划分**一次 draw 的时间：
    //     sum(ms*) ≈ msTotal（略小：循环/尾巴开销未归段），stage_timers_partition_the_total
    //     钉住这个关系。
    //   - B（M8.4）：msVertex/msClip/msSetup 仍是几何阶段同一只秒表的 lap；msRaster 改测
    //     **tile pass 的墙钟**（另起一只秒表，join 前后各读一次）⇒ B 的四段仍落在同一条
    //     时间轴上，不是 N 条时间轴的和（spec D9）。
    // 读时钟次数（P107）：stats != nullptr 时，A 的未裁剪三角形恰好 4 次 lap（VS/clip/setup/
    // raster）；裁剪成 n 顶点的多边形 = 2+(n−2) 次 setup lap + 每个**被接受**子三角形一次
    // raster lap（n ≤ kMaxClippedVerts = 10 ⇒ 至多 2 + 2×8 = 18）。B 的三角形只走几何三段
    // （未裁剪 = 3 次 lap），raster 段是每 draw call 一次的墙钟读数。
    // stats == nullptr（P106）：被守卫的是 lap，不是构造——A 每次 draw call 仍**无条件**
    // 构造 2 只 Timer（total/stage，各读一次时钟，timer.h）；B 无条件构造 3 只
    // （total/stage/rasterWall），且**每个 tile** 任务再读 2 次时钟（tile 自己的 Timer
    // 构造 + 一次 elapsedMs）——这两处都不看 stats 是否为空。
    double msVertex = 0;
    double msClip = 0;
    double msSetup = 0;
    double msRaster = 0;
    // M8.4（spec D9）：Σ 各 tile（N 线程下即各线程）的 raster 墙钟——**聚合 CPU 时间，不是
    // 墙钟**。msRaster 是 tile pass 的墙钟（join 前后各读一次）；msRasterCpu 把每个 tile 任务
    // 内部各自 lap 的时间加起来，N 线程下 ≈ N×msRaster。它是"并行度是否被吃到"的唯一直接证据
    // （msRasterCpu / msRaster ≈ 有效并行度）。线程数=1 时两者≈相等（tile 任务内联占满墙钟窗口）。
    //   - A（spec D9 的 A 列）：**等于 msRaster**——raster 段的同一次 lap 得到的同一个 double
    //     同时加进 msRaster 与 msRasterCpu ⇒ 两者逐位相同（parity 用例用 == 钉住，不给容差）。
    //   - B：由 tiled 后端按 tile 累加（每 tile 一份 FrameStats，parallelFor 返回后按 tile
    //     索引顺序 merge ⇒ 求和顺序恒定、跨线程数逐位相同）。
    double msRasterCpu = 0;
    double msTotal = 0;

    void reset() { *this = FrameStats{}; }

    void merge(const FrameStats& o) {
        drawCalls += o.drawCalls;
        trianglesSubmitted += o.trianglesSubmitted;
        trianglesClippedOut += o.trianglesClippedOut;
        trianglesDegenerate += o.trianglesDegenerate;
        trianglesBackfaceCulled += o.trianglesBackfaceCulled;
        trianglesRasterized += o.trianglesRasterized;
        trianglesOffscreen += o.trianglesOffscreen;
        fragmentsCovered += o.fragmentsCovered;
        fragmentsWritten += o.fragmentsWritten;
        fragmentsDepthRejected += o.fragmentsDepthRejected;
        fragmentsShaded += o.fragmentsShaded;
        interpClampedCount += o.interpClampedCount;
        microTilesEntered += o.microTilesEntered;
        simdBlocksExecuted += o.simdBlocksExecuted;
        msVertex += o.msVertex;
        msClip += o.msClip;
        msSetup += o.msSetup;
        msRaster += o.msRaster;
        msRasterCpu += o.msRasterCpu;
        msTotal += o.msTotal;
    }
};

// 计数自增（nullptr 安全）。**唯一一份**：几何阶段（geometry_pass.h）、像素阶段
// （pixel_pass.h）与两个后端的 drawRange 入口都要用它。原住 render_backend.cpp 的匿名
// namespace，M8.4 的 R-P2 提到 geometry_pass.h，R-P31 把像素阶段也抽成唯一一份后落到这里——
// 它是 FrameStats 自己的助手，两个阶段头因此不必为了它互相 include。
inline void bump(FrameStats* s, int64_t FrameStats::*field, int64_t n = 1) {
    if (s != nullptr) s->*field += n;
}

}  // namespace sr
