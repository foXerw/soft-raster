#include "render/backend_b.h"

#include <algorithm>
#include <cstddef>

#include "bench/timer.h"
#include "render/color.h"
#include "render/geometry_pass.h"   // bump + geometryPass（与 A 共用唯一一份几何阶段）
#include "render/interpolate.h"
#include "render/triangle_setup.h"  // kTileSizePx / TileGrid

namespace sr {

void BackendB::setThreads(unsigned n) {
    requested_ = n;
    pool_ = std::make_unique<ThreadPool>(n);   // n==0 ⇒ hardware_concurrency（池内归一化）
}

unsigned BackendB::threads() const {
    return pool_ ? pool_->workerCount() : requested_;
}

const std::vector<uint32_t>& BackendB::lastTileEntryCounts() const {
    return bin_.tileEntryCounts();
}

void BackendB::drawRange(const Mesh& mesh, const PipelineState& state,
                         uint32_t firstIndex, uint32_t indexCount) {
    FrameStats* stats = state.stats;
    // drawCalls 数的是提交，放在早退之前（与 A 原位一致）：空区间/无目标也是一次 draw call。
    bump(stats, &FrameStats::drawCalls);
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
    // 无原子）。为什么不是原子：stats.h:6-8 的房风——原子计数在逐像素路径上是实打实的性能损失，
    // 而 tile 之间本来就不共享状态。为什么不是 per-chunk：parallelFor 给的是 **tile 索引**，
    // chunk 边界随线程数变 ⇒ per-chunk 会让 merge 顺序随线程数漂；per-tile + 按索引顺序 merge
    // 才能保证 msRasterCpu 的求和顺序恒定、跨线程数逐位相同。920 个 FrameStats ≈ 138 KB，可接受。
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
        int64_t* clampCounter = (stats != nullptr) ? &ts.interpClampedCount : nullptr;
        const Rect tileRect{tileX, tileY, tileX + tw - 1, tileY + th - 1};
        Timer tileTimer;   // 本 tile 的 raster 墙钟 → 汇入 msRasterCpu
        const std::vector<uint32_t>& slots = bin_.tile(t);
        for (uint32_t slot : slots) {   // 追加顺序 = 提交顺序，不许重排（tile_bin.h 文件头）
            const PreparedTriangle& p = bin_.triangle(slot);
            const TriangleSetup& setup = p.setup;
            const PipelineState& st = *p.state;
            FragmentOutput fo;
            // scissor = extent ∩ tileRect：forEachCoveredPixelIn 内部会夹，直接传 tile 矩形即可。
            // 覆盖判定仍用全帧像素中心（spec D5）⇒ 同一像素在 A/B 下 covers() 输入逐位相同。
            forEachCoveredPixelIn(setup.geom, tileRect, [&](int x, int y) {
                // **唯一一处减法**（Review Focus 3）：全帧 (x,y) → tile 局部 (lx,ly)。之后所有
                // read/write/add 都用局部坐标；减法只写在这一处，配整帧 parity 锚守住。
                const int lx = x - tileX, ly = y - tileY;
                bump(&ts, &FrameStats::fragmentsCovered);
                overdraw.add(lx, ly);   // 覆盖即计（含随后被深度拒掉的）；nullptr 时 contains 立刻返回
                // interpolateAt 用**全帧** x,y（Review Focus 1 / spec D4）：边函数与平面方程建在
                // 全帧坐标里，换成 tile 局部会改变 c、大坐标下舍入不同 ⇒ 边缘像素与 A 差一个。
                const float px = static_cast<float>(x) + 0.5f;
                const float py = static_cast<float>(y) + 0.5f;
                const Interpolated ip = interpolateAt(setup, px, py, clampCounter);

                // 深度比较 `<=`（与 A 同体）：共面后画者赢。读写独立：depthWrite=false 不遮挡不污染。
                float d = 1.0f;
                if (st.depthTest) {
                    d = depth.read(lx, ly);
                    if (!(ip.depth <= d)) {
                        bump(&ts, &FrameStats::fragmentsDepthRejected);
                        return;
                    }
                    d = ip.depth;
                } else {
                    d = ip.depth;
                }

                FragmentInput fi;
                fi.screen = Vec2{px, py};
                fi.depth = ip.depth;
                fi.v = ip.v;
                fi.gradU = Vec2{setup.dudx, setup.dudy};
                fi.gradV = Vec2{setup.dvdx, setup.dvdy};
                if (st.fragmentShader != nullptr) {
                    if (!st.fragmentShader(fi, st.fu, fo)) return;   // discard
                } else {
                    fo.color = st.fu.baseColor;
                }
                bump(&ts, &FrameStats::fragmentsShaded);
                color.writePacked(lx, ly, encodeSRGB(fo.color));
                bump(&ts, &FrameStats::fragmentsWritten);
                if (st.depthWrite) depth.write(lx, ly, ip.depth);
            });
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