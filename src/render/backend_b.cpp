#include "render/backend_b.h"

#include <algorithm>
#include <cstddef>

#include "bench/timer.h"
#include "render/geometry_pass.h"   // geometryPass（与 A 共用唯一一份几何阶段）；bump 在 stats.h
#include "render/pixel_pass.h"      // pixelPass（与 A 共用唯一一份像素阶段，R-P31）
#include "render/triangle_setup.h"  // kTileSizePx / TileGrid

namespace sr {

void BackendB::setThreads(unsigned n) {
    requested_ = n;
    pool_.reset();   // 丢掉旧池（析构 join 全部 worker；parallelFor 是屏障，此刻没有活儿在跑）；
                     // 新池在下次 drawRange 懒建。n==0 ⇒ hardware_concurrency（池内归一化）
}

unsigned BackendB::threads() const {
    return pool_ ? pool_->workerCount() : requested_;
}

const std::vector<uint32_t>& BackendB::lastTileEntryCounts() const {
    // 早退的 draw call 没有分箱：给一份空数组，而不是 bin_ 里上一次 draw call 留下的那份。
    static const std::vector<uint32_t> kNoBins;
    return binned_ ? bin_.tileEntryCounts() : kNoBins;
}

int BackendB::lastBinEntryCount() const {
    return binned_ ? bin_.entryCount() : 0;
}

int BackendB::lastTileCount() const {
    return binned_ ? bin_.tileCount() : 0;
}

void BackendB::drawRange(const Mesh& mesh, const PipelineState& state,
                         uint32_t firstIndex, uint32_t indexCount) {
    FrameStats* stats = state.stats;
    // drawCalls 数的是提交，放在早退之前（与 A 原位一致）：空区间/无目标也是一次 draw call。
    bump(stats, &FrameStats::drawCalls);
    // 先把分箱快照置为"没有"：早退的这次 drawRange 也是"上一次 drawRange"（R-P34），
    // 走到 bin_.begin 之后才置回 true。
    binned_ = false;
    if (state.target == nullptr || mesh.indices.empty()) return;
    RenderTarget& target = *state.target;

    // 夹进索引数组实际范围（与 A 同一套夹钳）：坏区间只许少画，不许越界读。
    const size_t nIndices = mesh.indices.size();
    const size_t begin = std::min<size_t>(firstIndex, nIndices);
    const size_t count = std::min<size_t>(indexCount, nIndices - begin);
    const size_t end = begin + count;

    Timer total;
    Timer stage;   // V/C/S 三段 lap 用（geometryPass 内）；msRaster 另用 rasterWall 测墙钟
    if (!pool_) pool_ = std::make_unique<ThreadPool>(requested_);   // 懒建

    // ---- 几何阶段（单线程，调用者线程）：与 A 逐字共用 geometry_pass.h ----
    // setupTriangle 收**全帧** color + 有效 grid（spec D4）：投影/extent 夹取用全帧宽高，
    // grid 只写 setup.tileRange。tile pass 不重算任何 setup 数字，只用 extent∩tileRect 限循环。
    const TileGrid grid = TileGrid::forTarget(target.color.width, target.color.height);
    bin_.begin(grid, state);
    binned_ = true;   // 这一次 draw call 真的分箱了（哪怕区间里有 0 个三角形）
    geometryPass(mesh, state, begin, end, grid, stage,
                 [&](const TriangleSetup& setup, const PipelineState&) {
        bin_.push(setup);   // push 自己按 grid_.rangeOf(setup.extent) 分箱（R-P30，不读 tileRange）
        // trianglesRasterized 在**接受时**计一次：跨 k 个 tile 的三角形会在 k 个 tile 各光栅化
        // 一遍，若在 tile pass 逐 slot 计就会数成 k 次 ⇒ 必须在这里计（与 A"每个被接受三角形
        // 一次"完全相等）。被接受的三角形 extent 必与目标相交 ⇒ 必入 ≥1 个箱 ⇒ 必被光栅化。
        bump(stats, &FrameStats::trianglesRasterized);
    });

    // ---- tile pass ----
    const int tilesX = grid.tilesX;
    const int width = target.color.width;
    const int height = target.color.height;
    const int tileCount = bin_.tileCount();
    // R-P6：每 tile 一份 FrameStats，每格**只由它自己的 tile 任务写**（tile 互不重叠 ⇒ 无锁、
    // 无原子）。为什么不是原子：stats.h 里 FrameStats 注释那段"多线程下每线程一份 + 最后 merge、
    // 不用原子"的房风——原子计数在逐像素路径上是实打实的性能损失，而 tile 之间本来就不共享
    // 状态。为什么不是 per-chunk：parallelFor 给的是 **tile 索引**，chunk 边界随线程数变 ⇒
    // per-chunk 会让 merge 顺序随线程数漂；per-tile + 按索引顺序 merge 才能保证 msRasterCpu 的
    // 求和顺序恒定、跨线程数逐位相同。920 个 FrameStats × 144 B = 132 480 B ≈ 129 KiB，可接受。
    std::vector<FrameStats> perTile(static_cast<size_t>(tileCount));
    Timer rasterWall;   // msRaster = tile pass 墙钟（join 前后各读一次，主线程；不是 Σ 线程时间）
    pool_->parallelFor(tileCount, [&](int t) {
        const int tileX = (t % tilesX) * kTileSizePx;
        const int tileY = (t / tilesX) * kTileSizePx;
        const int tw = std::min(kTileSizePx, width - tileX);   // 边界 tile 不满（如 90=2×32+26）
        const int th = std::min(kTileSizePx, height - tileY);
        // 三个子矩形 view：偏移指针 + 局部坐标 + 继承父跨度（spec D6）。**state 里的 target
        // 指针不换成 view**：几何阶段已经用完它（全帧），tile pass 直接用这三个局部 view 变量。
        ColorTarget color = target.color.view(tileX, tileY, tw, th);
        DepthTarget depth = target.depth.view(tileX, tileY, tw, th);
        OverdrawTarget overdraw =
            target.overdraw.values ? target.overdraw.view(tileX, tileY, tw, th) : OverdrawTarget{};
        FrameStats& ts = perTile[static_cast<size_t>(t)];
        const Rect tileRect{tileX, tileY, tileX + tw - 1, tileY + th - 1};
        Timer tileTimer;   // 本 tile 的 raster 墙钟 → 汇入 msRasterCpu
        const std::vector<uint32_t>& slots = bin_.tile(t);
        for (uint32_t slot : slots) {   // 追加顺序 = 提交顺序，不许重排（tile_bin.h 文件头）
            const PreparedTriangle& p = bin_.triangle(slot);
            // 像素阶段唯一一份在 pixel_pass.h（R-P31）：传三个 tile view 与原点 (tileX,tileY)，
            // scissor = tileRect（forEachCoveredPixelIn 内部会再与 p.setup.extent 求交）。
            // 覆盖判定与插值仍用**全帧**像素中心（spec D4/D5）⇒ 同一像素在 A/B 下 covers() 的
            // 输入与插值坐标逐位相同；pixelPass 里 lx = x - originX / ly = y - originY 是全仓
            // 像素路径上唯一一处减法。
            pixelPass(p.setup, *p.state, &ts, color, depth, overdraw, tileX, tileY, tileRect);
        }
        ts.msRaster += tileTimer.elapsedMs();   // 本 tile raster 墙钟（主线程 join 后汇入 msRasterCpu）
    });

    if (stats != nullptr) {
        // 按 tile 索引顺序 merge（顺序固定 ⇒ msRasterCpu 求和顺序恒定、跨线程数逐位相同）。
        for (FrameStats& tile : perTile) {
            stats->msRasterCpu += tile.msRaster;   // Σ 各 tile raster 墙钟 = 聚合 CPU 时间（D9）
            // 置零再 merge：msRaster 字段留给"tile pass 墙钟"，各 tile 自己的墙钟已归 msRasterCpu，
            // 不能再经 merge 混进 msRaster（否则 msRaster 变成 Σ 线程时间，违反 D9 的墙钟口径）。
            tile.msRaster = 0.0;
            stats->merge(tile);
        }
        stats->msRaster += rasterWall.elapsedMs();   // tile pass 墙钟（join 前后各一次读）
        stats->msTotal += total.elapsedMs();         // drawRange 墙钟（含屏障等待）
    }
}

}  // namespace sr
