#include "render/render_backend.h"

#include <algorithm>

#include "bench/timer.h"
#include "render/geometry_pass.h"   // geometryPass（共享几何阶段，R-P2）；bump 在 stats.h
#include "render/pixel_pass.h"      // pixelPass（共享像素阶段，R-P31）
#include "render/triangle_setup.h"  // TriangleSetup / TileGrid

namespace sr {

void BackendA::drawRange(const Mesh& mesh, const PipelineState& state,
                         uint32_t firstIndex, uint32_t indexCount) {
    FrameStats* stats = state.stats;
    // C5：drawCalls 数的是**提交**，每次入口一次，绝不进三角形循环。
    // 放在早退之前：空区间/无目标的提交也是一次 draw call。
    bump(stats, &FrameStats::drawCalls);
    if (state.target == nullptr || mesh.indices.empty()) return;
    RenderTarget& target = *state.target;

    // firstIndex/indexCount 都是**索引数组**的下标/个数，不是顶点的。
    // 夹进数组实际范围：坏区间只许少画，不许越界读。
    const size_t nIndices = mesh.indices.size();
    const size_t begin = std::min<size_t>(firstIndex, nIndices);
    const size_t count = std::min<size_t>(indexCount, nIndices - begin);
    const size_t end = begin + count;

    Timer total;
    // D21（M6.7）：四个阶段共用一只秒表。lapMs() 读一次时钟并把它重启在当下 ⇒
    // 相邻 lap 首尾相接，求和 telescoping 成"最后一次 lap − 起点" ⇒ 四段**划分**
    // drawRange 的时间（stage_timers_partition_the_total）。绝不逐像素（C5）。
    // 读时钟次数（P107 修正，原话"每个三角形至多 4 次"只对未裁剪的三角形成立）：
    // 未裁剪 = 恰好 4 次 lap（VS/clip/setup/raster）；裁剪成 n 顶点的多边形 =
    // 2 + (n−2) 次 setup lap + 每个**被接受**子三角形一次 raster lap，
    // n ≤ kMaxClippedVerts = 10 ⇒ 每个输入三角形至多 2 + 2×8 = 18 次（2 次 VS/clip + 8 子三角形）。
    // stats == nullptr（P106 修正，原话"一次时钟都不读"是假的）：所有 lap 都被守卫
    // 不再读时钟，但 `Timer total/stage` 的构造各**无条件**读一次（timer.h:17）⇒
    // 每次 draw call 固定 2 次读。被守卫的是 lap，不是构造。
    Timer stage;

    // 几何阶段（VS/裁剪/线框/扇形/投影/Setup/拒绝计数/V-C-S lap）唯一一份在 geometry_pass.h，
    // 像素阶段（覆盖循环→深度→FS→写回）唯一一份在 pixel_pass.h（R-P31）。A 的回调因此只剩
    // "调像素阶段（写整帧）+ trianglesRasterized + raster 段 lap"；A 不需要 tile 信息 ⇒ 传 TileGrid{}。
    // 回调第二参（state）刻意不具名：像素阶段用 [&] 捕获的外层同一份 state，
    // 避开 lambda 形参遮蔽外层形参的 /W4 噪声。
    geometryPass(mesh, state, begin, end, TileGrid{}, stage,
                 [&](const TriangleSetup& setup, const PipelineState&) {
        // 整帧三个 target + 原点 (0,0) + scissor = setup.geom.extent：与 forEachCoveredPixel
        // 包装逐位同界（它就是 forEachCoveredPixelIn(g, g.extent, …)）⇒ 抽取前后循环界、
        // 覆盖判定、插值坐标完全同一序列；原点 (0,0) ⇒ 局部坐标 lx==x、ly==y。
        pixelPass(setup, state, stats, target.color, target.depth, target.overdraw, 0, 0,
                  setup.geom.extent);
        bump(stats, &FrameStats::trianglesRasterized);
        // raster 段 = 像素阶段（含深度/FS/写回）。lap 放在回调末尾：扇形重三角化的每个
        // 子三角形各归各的段。
        // spec D9 的 A 列：msRasterCpu **等于** msRaster ⇒ 同一次 lap 的同一个 double 同时加进
        // 两个字段（不是再读一次时钟，也不是约等于）。lap 仍被 stats 守卫（P106）。
        if (stats != nullptr) {
            const double lap = stage.lapMs();
            stats->msRaster += lap;
            stats->msRasterCpu += lap;
        }
    });

    if (stats != nullptr) stats->msTotal += total.elapsedMs();
}

}  // namespace sr
