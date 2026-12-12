#pragma once
// M9：8×8 微 tile 的标量形态（Task 2）与 C 的像素阶段入口。
//
// 为什么先有标量微 tile：Task 2 要在不引入 SIMD 的情况下证明"32×32 tile 再切成 8×8 微 tile"
// 本身不改变像素/统计——C 先与 A 逐字节相同，Task 4 才把 micro tile 内部换成 SIMD。
// Task 4 会用 simdPixelPassTile 替换本文件的调用点；本文件保留为标量回退/测试对照。

#include <algorithm>

#include "render/pixel_pass.h"   // pixelPass（唯一一份标量像素阶段）
#include "render/tiled_pass.h"   // TileJob

namespace sr {

inline constexpr int kMicroTilePx = 8;

// 在一个 32×32 tile 内按 8×8 微 tile 处理一个三角形：只迭代与 setup.extent ∩ job.rect
// 相交的 micro tile；每个 micro tile 用一个 scissor 调 pixelPass。micro tile 互不重叠，
// 且每像素的 slot 顺序仍由调用方按提交顺序保证 ⇒ 与 A 的逐像素结果逐字节相同。
inline void microPixelPassTile(const TileJob& job, const TriangleSetup& setup,
                               const PipelineState& state, ColorTarget& color,
                               DepthTarget& depth, OverdrawTarget& overdraw) {
    const Rect& ext = setup.geom.extent;
    const int x0 = std::max(job.rect.x0, ext.x0);
    const int y0 = std::max(job.rect.y0, ext.y0);
    const int x1 = std::min(job.rect.x1, ext.x1);
    const int y1 = std::min(job.rect.y1, ext.y1);
    if (x0 > x1 || y0 > y1) return;

    // micro tile 网格锚在 32×32 tile 的左上角；tile 原点是 32 的倍数 ⇒ 也是 8 的倍数。
    for (int my = job.tileY; my < job.tileY + job.tileH; my += kMicroTilePx) {
        const int my0 = std::max(my, y0);
        const int my1 = std::min(my + kMicroTilePx - 1, y1);
        if (my0 > my1) continue;
        for (int mx = job.tileX; mx < job.tileX + job.tileW; mx += kMicroTilePx) {
            const int mx0 = std::max(mx, x0);
            const int mx1 = std::min(mx + kMicroTilePx - 1, x1);
            if (mx0 > mx1) continue;
            pixelPass(setup, state, job.stats, color, depth, overdraw, job.tileX, job.tileY,
                      Rect{mx0, my0, mx1, my1});
        }
    }
}

}  // namespace sr
