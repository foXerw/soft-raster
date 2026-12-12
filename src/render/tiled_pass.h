#pragma once
// M9：32×32 tile 的公共循环（B 与 C 共用唯一一份）。
//
// 语义从 M8 的 BackendB::drawRange 原样搬出：
//   - 网格算术与边界 tile（tw/th = min(32, width/height - tile 原点)）；
//   - 每个 tile 一份 FrameStats（tile 互不重叠 ⇒ 无锁），parallelFor 返回后按 tile 索引
//     顺序 merge；每格 msRaster 先汇入 msRasterCpu、置零再 merge；
//   - msRaster = tile pass 墙钟（parallelFor 前后各读一次，主线程）。
// B 的字节输出必须与抽取前完全一致（M8 parity 与离屏锚是证据）。

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "bench/timer.h"
#include "render/stats.h"
#include "render/thread_pool.h"
#include "render/tile_bin.h"
#include "render/triangle_setup.h"

namespace sr {

// 一个 32×32 tile 的只读视图 + 该 tile 自己的统计落点。bin 指针用于按 slot 取
// PreparedTriangle；slots 指向 bin 内部的 vector，生命周期覆盖本回调。
struct TileJob {
    int tileX = 0;
    int tileY = 0;
    int tileW = 0;
    int tileH = 0;
    Rect rect;                              // inclusive，全帧坐标
    const std::vector<uint32_t>* slots = nullptr;
    const TileBin* bin = nullptr;
    FrameStats* stats = nullptr;            // 本 tile 的 per-tile stats
};

// 对每个 32×32 tile 调一次 onTile(TileJob)。onTile 只允许写自己的 tile 子矩形；
// 不得跨 tile 写（tile 无锁的前提）。
template <class OnTile>
void tiledPass(const TileGrid& grid, int width, int height, TileBin& bin, ThreadPool& pool,
               FrameStats* stats, OnTile&& onTile) {
    const int tilesX = grid.tilesX;
    const int widthPx = width;
    const int heightPx = height;
    const int tileCount = bin.tileCount();
    std::vector<FrameStats> perTile(static_cast<size_t>(tileCount));
    Timer rasterWall;   // msRaster = tile pass 墙钟（join 前后各读一次，主线程）
    pool.parallelFor(tileCount, [&](int t) {
        const int tileX = (t % tilesX) * kTileSizePx;
        const int tileY = (t / tilesX) * kTileSizePx;
        const int tw = std::min(kTileSizePx, widthPx - tileX);   // 边界 tile 不满
        const int th = std::min(kTileSizePx, heightPx - tileY);
        FrameStats& ts = perTile[static_cast<size_t>(t)];
        Timer tileTimer;   // 本 tile 的 raster 墙钟 → 汇入 msRasterCpu
        const TileJob job{tileX, tileY, tw, th,
                          Rect{tileX, tileY, tileX + tw - 1, tileY + th - 1},
                          &bin.tile(t), &bin, &ts};
        onTile(job);
        ts.msRaster += tileTimer.elapsedMs();
    });

    if (stats != nullptr) {
        // 按 tile 索引顺序 merge（顺序固定 ⇒ msRasterCpu 求和顺序恒定、跨线程数逐位相同）。
        for (FrameStats& tile : perTile) {
            stats->msRasterCpu += tile.msRaster;
            // 置零再 merge：各 tile 自己的墙钟已归 msRasterCpu，不能再经 merge 混进 msRaster
            //（否则 msRaster 变成 Σ 线程时间，违反 D9 的墙钟口径）。
            tile.msRaster = 0.0;
            stats->merge(tile);
        }
        stats->msRaster += rasterWall.elapsedMs();   // tile pass 墙钟（join 前后各一次读）
    }
}

}  // namespace sr
