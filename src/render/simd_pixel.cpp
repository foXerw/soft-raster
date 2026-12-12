#include "render/simd_pixel.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include <emmintrin.h>   // SSE2（x64 基线）

#include "render/color.h"
#include "render/interpolate.h"
#include "render/micro_pixel.h"   // kMicroTilePx
#include "render/pixel_pass.h"    // 标量尾/极小三角形回退
#include "render/plane_eq.h"
#include "render/stats.h"
#include "render/triangle_geom.h"

namespace sr {
namespace {

inline __m128 px4(int x0) {
    return _mm_setr_ps(static_cast<float>(x0) + 0.5f, static_cast<float>(x0) + 1.5f,
                       static_cast<float>(x0) + 2.5f, static_cast<float>(x0) + 3.5f);
}

// 一个 edge function 在 4 个像素中心上的覆盖掩码（SSE2 4-wide；8×8 微 tile 每行用
// 两个 4-wide 块）。逐 lane 用与标量相同的 n.x*p.x + n.y*p.y + c 公式（分离 mul/add，
// 不做 FMA）；top-left 的 `>0` / `==0` 逐 lane 生成。返回低 4 位有效。
inline unsigned edgeMask4(const EdgeFunc& e, int x0, int y) {
    const __m128 nx = _mm_set1_ps(e.n.x);
    const __m128 ny = _mm_set1_ps(e.n.y);
    const __m128 c = _mm_set1_ps(e.c);
    const __m128 py = _mm_set1_ps(static_cast<float>(y) + 0.5f);
    const __m128 v = _mm_add_ps(_mm_add_ps(_mm_mul_ps(nx, px4(x0)), _mm_mul_ps(ny, py)), c);
    const __m128 zero = _mm_setzero_ps();
    const __m128 gt = _mm_cmpgt_ps(v, zero);
    if (!e.edgeIsTopOrLeft()) return static_cast<unsigned>(_mm_movemask_ps(gt));
    const __m128 eq = _mm_cmpeq_ps(v, zero);
    return static_cast<unsigned>(_mm_movemask_ps(_mm_or_ps(gt, eq)));
}

// 4 个像素中心的深度（planeDepth.sample 的逐 lane 版本）。
inline void depth4(const PlaneEq& p, int x0, int y, float* out) {
    const __m128 n0 = _mm_set1_ps(p.n0);
    const __m128 n1 = _mm_set1_ps(p.n1);
    const __m128 c = _mm_set1_ps(p.c);
    const __m128 py = _mm_set1_ps(static_cast<float>(y) + 0.5f);
    const __m128 v = _mm_add_ps(_mm_add_ps(_mm_mul_ps(n0, px4(x0)), _mm_mul_ps(n1, py)), c);
    _mm_storeu_ps(out, v);
}

// 一个像素的标量后半段：深度测试 → FS → 写颜色/深度。depth 由 SIMD 给出（Task 4 仍要求
// 与 interpolateAt 的 depth 逐位相同；若不同，parity/深度缓冲会红）。
inline void shadePixel(const TriangleSetup& setup, const PipelineState& state, FrameStats* stats,
                       ColorTarget& color, DepthTarget& depth, OverdrawTarget& overdraw,
                       int originX, int originY, int x, int y, float d,
                       int64_t* clampCounter) {
    const int lx = x - originX, ly = y - originY;
    bump(stats, &FrameStats::fragmentsCovered);
    overdraw.add(lx, ly);

    const float px = static_cast<float>(x) + 0.5f;
    const float py = static_cast<float>(y) + 0.5f;
    const Interpolated ip = interpolateAt(setup, px, py, clampCounter);

    if (state.depthTest) {
        const float stored = depth.read(lx, ly);
        if (!(d <= stored)) {
            bump(stats, &FrameStats::fragmentsDepthRejected);
            return;
        }
    }

    FragmentInput fi;
    fi.screen = Vec2{px, py};
    fi.depth = d;
    fi.v = ip.v;
    fi.gradU = Vec2{setup.dudx, setup.dudy};
    fi.gradV = Vec2{setup.dvdx, setup.dvdy};
    FragmentOutput fo;
    if (state.fragmentShader != nullptr) {
        if (!state.fragmentShader(fi, state.fu, fo)) return;   // discard
    } else {
        fo.color = state.fu.baseColor;
    }
    bump(stats, &FrameStats::fragmentsShaded);
    color.writePacked(lx, ly, encodeSRGB(fo.color));
    bump(stats, &FrameStats::fragmentsWritten);
    if (state.depthWrite) depth.write(lx, ly, d);
}

}  // namespace

void simdPixelPassTile(const TileJob& job, const TriangleSetup& setup,
                       const PipelineState& state, ColorTarget& color, DepthTarget& depth,
                       OverdrawTarget& overdraw) {
    const Rect& ext = setup.geom.extent;
    const int x0 = std::max(job.rect.x0, ext.x0);
    const int y0 = std::max(job.rect.y0, ext.y0);
    const int x1 = std::min(job.rect.x1, ext.x1);
    const int y1 = std::min(job.rect.y1, ext.y1);
    if (x0 > x1 || y0 > y1) return;

    int64_t* clampCounter = (job.stats != nullptr) ? &job.stats->interpClampedCount : nullptr;
    const TriangleGeom& g = setup.geom;

    for (int my = job.tileY; my < job.tileY + job.tileH; my += kMicroTilePx) {
        const int my0 = std::max(my, y0);
        const int my1 = std::min(my + kMicroTilePx - 1, y1);
        if (my0 > my1) continue;
        for (int mx = job.tileX; mx < job.tileX + job.tileW; mx += kMicroTilePx) {
            const int mx0 = std::max(mx, x0);
            const int mx1 = std::min(mx + kMicroTilePx - 1, x1);
            if (mx0 > mx1) continue;

            const int simdWidth = ((mx1 - mx0 + 1) / 4) * 4;
            const int simdX1 = mx0 + simdWidth - 1;
            if (simdWidth == 0) {
                // 宽 < 4：整个 micro rect 走标量（保持 top-left/深度序列与 A 相同）。
                pixelPass(setup, state, job.stats, color, depth, overdraw, job.tileX, job.tileY,
                          Rect{mx0, my0, mx1, my1});
                continue;
            }

            for (int y = my0; y <= my1; ++y) {
                for (int x = mx0; x <= simdX1; x += 4) {
                    const unsigned m0 = edgeMask4(g.edges[0], x, y);
                    const unsigned m1 = edgeMask4(g.edges[1], x, y);
                    const unsigned m2 = edgeMask4(g.edges[2], x, y);
                    const unsigned mask = m0 & m1 & m2;
                    if (mask == 0) continue;
                    float dvals[4];
                    depth4(setup.planeDepth, x, y, dvals);
                    for (int i = 0; i < 4; ++i) {
                        if ((mask & (1u << i)) == 0) continue;
                        shadePixel(setup, state, job.stats, color, depth, overdraw, job.tileX,
                                   job.tileY, x + i, y, dvals[i], clampCounter);
                    }
                }
            }
            if (simdX1 < mx1) {
                // 尾部列（<4）走标量，覆盖剩余行；不与上面的 SIMD 区域重叠。
                pixelPass(setup, state, job.stats, color, depth, overdraw, job.tileX, job.tileY,
                          Rect{simdX1 + 1, my0, mx1, my1});
            }
        }
    }
}

}  // namespace sr
