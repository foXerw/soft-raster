#pragma once
// M9：B/C 共用的 tiled drawRange 公共段（唯一一份，M5 lex.h 判例）。
//
// 负责：drawCalls 计数、早退、索引夹钳、线程池懒建、TileGrid、TileBin::begin、
// 共享 geometryPass（VS/裁剪/线框/扇形/投影/Setup/拒绝计数/V-C-S lap）、tiledPass
//（32×32 tile + per-tile stats + merge + msRaster）、msTotal。
// 两个后端只差 pixelStage：B 传 32×32 标量像素阶段，C 传 8×8 微 tile SIMD 阶段。

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>

#include "bench/timer.h"
#include "render/geometry_pass.h"
#include "render/render_target.h"
#include "render/stats.h"
#include "render/thread_pool.h"
#include "render/tile_bin.h"
#include "render/tiled_pass.h"
#include "render/triangle_setup.h"
#include "scene/mesh.h"

namespace sr {

// pixelStage(job, target) 在某个 32×32 tile 内被调用；它只能写 job.rect 内的像素。
template <class PixelStage>
void tiledDrawRange(const Mesh& mesh, const PipelineState& state, uint32_t firstIndex,
                    uint32_t indexCount, TileBin& bin, std::unique_ptr<ThreadPool>& pool,
                    unsigned requestedThreads, bool& binned, PixelStage&& pixelStage) {
    FrameStats* stats = state.stats;
    // drawCalls 数的是提交，放在早退之前（与 A 原位一致）：空区间/无目标也是一次 draw call。
    bump(stats, &FrameStats::drawCalls);
    // 先把分箱快照置为"没有"：早退的这次 drawRange 也是"上一次 drawRange"（R-P34），
    // 走到 bin.begin 之后才置回 true。
    binned = false;
    if (state.target == nullptr || mesh.indices.empty()) return;
    RenderTarget& target = *state.target;

    // 夹进索引数组实际范围（与 A 同一套夹钳）：坏区间只许少画，不许越界读。
    const size_t nIndices = mesh.indices.size();
    const size_t begin = std::min<size_t>(firstIndex, nIndices);
    const size_t count = std::min<size_t>(indexCount, nIndices - begin);
    const size_t end = begin + count;

    Timer total;
    Timer stage;   // V/C/S 三段 lap 用（geometryPass 内）
    if (!pool) pool = std::make_unique<ThreadPool>(requestedThreads);   // 懒建

    // 几何阶段收**全帧** color + 有效 grid（spec D4）：投影/extent 夹取用全帧宽高，
    // grid 只写 setup.tileRange。tile pass 不重算任何 setup 数字，只用 extent∩tileRect 限循环。
    const TileGrid grid = TileGrid::forTarget(target.color.width, target.color.height);
    bin.begin(grid, state);
    binned = true;   // 这一次 draw call 真的分箱了（哪怕区间里有 0 个三角形）
    geometryPass(mesh, state, begin, end, grid, stage,
                 [&](const TriangleSetup& setup, const PipelineState&) {
        bin.push(setup);   // push 自己按 grid_.rangeOf(setup.extent) 分箱（R-P30，不读 tileRange）
        // trianglesRasterized 在**接受时**计一次：跨 k 个 tile 的三角形会在 k 个 tile 各光栅化
        // 一遍，若在 tile pass 逐 slot 计就会数成 k 次 ⇒ 必须在这里计。
        bump(stats, &FrameStats::trianglesRasterized);
    });

    // tile pass：B/C 的像素阶段是唯一变量。
    tiledPass(grid, target.color.width, target.color.height, bin, *pool, stats,
              [&](const TileJob& job) { pixelStage(job, target); });

    if (stats != nullptr) stats->msTotal += total.elapsedMs();   // drawRange 墙钟（含屏障等待）
}

}  // namespace sr
