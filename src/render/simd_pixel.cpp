#include "render/simd_pixel.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "render/simd_lanes.h"   // SSE2 4-wide / AVX2 8-wide（source-specific TU flags）

#include "render/color.h"
#include "render/interpolate.h"   // kMinInvW 的语义参照；属性走前向差分，不再调 interpolateAt
#include "render/micro_pixel.h"   // kMicroTilePx
#include "render/pixel_pass.h"    // 标量尾/极小三角形回退
#include "render/plane_eq.h"
#include "render/stats.h"
#include "render/triangle_geom.h"

namespace sr {
namespace {

inline simd::Vec planeEqN(const PlaneEq& p, simd::Vec px, simd::Vec py) {
    return simd::add(simd::add(simd::mul(simd::set1(p.n0), px), simd::mul(simd::set1(p.n1), py)),
                     simd::set1(p.c));
}

// 一个 edge function 在 kLanes 个像素中心上的覆盖掩码。逐 lane 用与标量相同的
// n.x*p.x + n.y*p.y + c 公式（分离 mul/add，不做 FMA）；top-left 的 `>0` / `==0`
// 逐 lane 生成。返回低 kLanes 位有效。
inline unsigned edgeMaskN(const EdgeFunc& e, simd::Vec px, simd::Vec py) {
    const simd::Vec v = simd::add(simd::add(simd::mul(simd::set1(e.n.x), px),
                                            simd::mul(simd::set1(e.n.y), py)),
                                  simd::set1(e.c));
    const simd::Vec gt = simd::cmpgt(v, simd::zero());
    if (!e.edgeIsTopOrLeft()) return simd::movemask(gt);
    return simd::movemask(simd::or_(gt, simd::cmpeq(v, simd::zero())));
}

inline int countBits(unsigned x) {
    int n = 0;
    while (x != 0) { n += static_cast<int>(x & 1u); x >>= 1; }
    return n;
}

// 一个像素的后半段：深度测试 → FS → 写颜色/深度。属性由调用方给定（前向差分），
// 不再调用 interpolateAt；深度由 SIMD 给出。
inline void shadePixelForward(const TriangleSetup& setup, const PipelineState& state,
                              FrameStats* stats, ColorTarget& color, DepthTarget& depth,
                              OverdrawTarget& overdraw, int originX, int originY, int x, int y,
                              float d, const Varyings& v) {
    const int lx = x - originX, ly = y - originY;
    bump(stats, &FrameStats::fragmentsCovered);
    overdraw.add(lx, ly);

    if (state.depthTest) {
        const float stored = depth.read(lx, ly);
        if (!(d <= stored)) {
            bump(stats, &FrameStats::fragmentsDepthRejected);
            return;
        }
    }

    const float px = static_cast<float>(x) + 0.5f;
    const float py = static_cast<float>(y) + 0.5f;
    FragmentInput fi;
    fi.screen = Vec2{px, py};
    fi.depth = d;
    fi.v = v;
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
    const bool baseColorOnly = (state.fragmentShader == nullptr);
    const uint32_t basePacked = encodeSRGB(state.fu.baseColor);   // 无 FS 的 flat 路径：颜色恒定
    const TriangleGeom& g = setup.geom;
    const simd::Vec zero = simd::zero();
    const simd::Vec one = simd::set1(1.0f);
    const simd::Vec kMin = simd::set1(1e-8f);
    const simd::Vec signMask = simd::set1(-0.0f);
    constexpr float kMinInvW = 1e-8f;

    for (int my = job.tileY; my < job.tileY + job.tileH; my += kMicroTilePx) {
        const int my0 = std::max(my, y0);
        const int my1 = std::min(my + kMicroTilePx - 1, y1);
        if (my0 > my1) continue;
        for (int mx = job.tileX; mx < job.tileX + job.tileW; mx += kMicroTilePx) {
            const int mx0 = std::max(mx, x0);
            const int mx1 = std::min(mx + kMicroTilePx - 1, x1);
            if (mx0 > mx1) continue;
            bump(job.stats, &FrameStats::microTilesEntered);

            const int simdWidth = ((mx1 - mx0 + 1) / simd::kLanes) * simd::kLanes;
            const int simdX1 = mx0 + simdWidth - 1;
            if (simdWidth == 0) {
                // 宽 < kLanes：整个 micro rect 走标量（保持 top-left/深度序列与 A 相同）。
                pixelPass(setup, state, job.stats, color, depth, overdraw, job.tileX, job.tileY,
                          Rect{mx0, my0, mx1, my1});
                continue;
            }

            for (int y = my0; y <= my1; ++y) {
                const simd::Vec py = simd::set1(static_cast<float>(y) + 0.5f);
                // 行首：12 个 attr/w 在 x..x+kLanes-1 的精确值（SIMD plane equation），
                // 之后每个块加 kLanes*n0 递推（前向差分）。无 FS 的 flat 路径不需要 attrw。
                simd::Vec attrwv[kVaryingFloatCount];
                if (!baseColorOnly) {
                    const simd::Vec px = simd::px(mx0);
                    for (int f = 0; f < kVaryingFloatCount; ++f) {
                        attrwv[f] = planeEqN(setup.planeAttr[f], px, py);
                    }
                }
                for (int x = mx0; x <= simdX1; x += simd::kLanes) {
                    bump(job.stats, &FrameStats::simdBlocksExecuted);
                    const simd::Vec px = simd::px(x);
                    const unsigned mask = edgeMaskN(g.edges[0], px, py) &
                                          edgeMaskN(g.edges[1], px, py) &
                                          edgeMaskN(g.edges[2], px, py);
                    if (mask != 0) {
                        float dvals[simd::kLanes];
                        simd::storeu(dvals, planeEqN(setup.planeDepth, px, py));

                        // 1/w 逐 lane 精确（不递推），夹取与 interpolateAt 同语义。
                        simd::Vec invWv = planeEqN(setup.planeInvW, px, py);
                        const simd::Vec absv = simd::andnot(signMask, invWv);
                        const simd::Vec notGt =
                            simd::xor_(simd::cmpgt(absv, kMin), simd::allOnes());
                        const unsigned clampMask = simd::movemask(notGt) & mask;
                        if (clampMask != 0 && clampCounter != nullptr) {
                            *clampCounter += countBits(clampMask);
                        }

                        if (baseColorOnly) {
                            // flat 快路：没有 FS 调用/12 个 varying 的组装；只做覆盖、深度、
                            // 常量颜色与统计。这正是"shader 缺席时 SIMD 能赢"的对照。
                            const int lx0 = x - job.tileX;
                            const int ly = y - job.tileY;
                            for (int i = 0; i < simd::kLanes; ++i) {
                                if ((mask & (1u << i)) == 0) continue;
                                const int lx = lx0 + i;
                                bump(job.stats, &FrameStats::fragmentsCovered);
                                overdraw.add(lx, ly);
                                bool pass = true;
                                if (state.depthTest) {
                                    pass = dvals[i] <= depth.read(lx, ly);
                                }
                                if (!pass) {
                                    bump(job.stats, &FrameStats::fragmentsDepthRejected);
                                    continue;
                                }
                                color.writePacked(lx, ly, basePacked);
                                bump(job.stats, &FrameStats::fragmentsShaded);
                                bump(job.stats, &FrameStats::fragmentsWritten);
                                if (state.depthWrite) depth.write(lx, ly, dvals[i]);
                            }
                        } else {
                            const simd::Vec neg = simd::cmplt(invWv, zero);
                            const simd::Vec signedMin =
                                simd::or_(simd::and_(neg, simd::set1(-kMinInvW)),
                                          simd::andnot(neg, simd::set1(kMinInvW)));
                            invWv = simd::or_(simd::and_(notGt, signedMin),
                                              simd::andnot(notGt, invWv));
                            const simd::Vec rcp = simd::div(one, invWv);

                            // 12 个 varying 的 kLanes 个像素值，列存 [f][i] 便于组装 Varyings。
                            float attrs[kVaryingFloatCount][simd::kLanes];
                            for (int f = 0; f < kVaryingFloatCount; ++f) {
                                simd::storeu(attrs[f], simd::mul(attrwv[f], rcp));
                            }
                            for (int i = 0; i < simd::kLanes; ++i) {
                                if ((mask & (1u << i)) == 0) continue;
                                Varyings v;
                                float* dst = reinterpret_cast<float*>(&v);
                                for (int f = 0; f < kVaryingFloatCount; ++f) dst[f] = attrs[f][i];
                                shadePixelForward(setup, state, job.stats, color, depth, overdraw,
                                                  job.tileX, job.tileY, x + i, y, dvals[i], v);
                            }
                        }
                    }
                    if (!baseColorOnly) {
                        // 无论是否有覆盖，attrw 都必须前进到下一个块。
                        for (int f = 0; f < kVaryingFloatCount; ++f) {
                            attrwv[f] = simd::add(
                                attrwv[f], simd::set1(static_cast<float>(simd::kLanes) *
                                                      setup.planeAttr[f].n0));
                        }
                    }
                }
            }
            if (simdX1 < mx1) {
                // 尾部列（< kLanes）走标量，覆盖剩余行；不与上面的 SIMD 区域重叠。
                pixelPass(setup, state, job.stats, color, depth, overdraw, job.tileX, job.tileY,
                          Rect{simdX1 + 1, my0, mx1, my1});
            }
        }
    }
}

}  // namespace sr
