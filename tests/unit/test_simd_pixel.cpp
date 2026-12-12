// M9 Task 4：SSE2 覆盖/深度必须与标量 pixelPass 逐位相同。
//
// 直接对同一个 TriangleSetup 调两条像素阶段（不经过 app/CLI），这样测试的是 SIMD 核
// 本身，而不是 BackendC 的接线（接线由 test_backend_parity 的 C 用例覆盖）。
// 夹具刻意包含：3×3 像素的小三角形（micro tile 的标量尾）、斜边穿过像素中心的大三角形
//（top-left 边界）、19×11 的部分 micro tile（最后一列/行不满）。

#include "render/simd_pixel.h"

#include <cstdint>
#include <vector>

#include "harness.h"
#include "render/builtin_shaders.h"
#include "render/micro_pixel.h"
#include "render/pixel_pass.h"
#include "render/triangle_setup.h"
#include "render/viewport.h"
#include "test_util.h"

namespace {

sr::ScreenVertex screenVertex(float x, float y, float depth, sr::Vec4 color) {
    sr::ScreenVertex v;
    v.pos = sr::Vec2{x, y};
    v.depth = depth;
    v.w = 1.0f;
    v.invW = 1.0f;
    v.v.color = color;
    v.v.worldNormal = sr::Vec3{0, 0, 1};
    v.v.uv = sr::Vec2{0, 0};
    v.v.worldPos = sr::Vec3{0, 0, 0};
    return v;
}

// 用屏幕空间的三个点建 TriangleSetup。Canvas 提供 ColorTarget 供 setupTriangle 夹 extent。
sr::TriangleSetup makeSetup(int w, int h, sr::ScreenVertex a, sr::ScreenVertex b,
                            sr::ScreenVertex c) {
    Canvas canvas{w, h};
    const sr::ScreenVertex sv[3] = {a, b, c};
    sr::CullState cull;   // 测试只看覆盖，显式关剔除
    cull.backfaceCull = false;
    sr::TriangleSetup setup;
    sr::SetupResult res;
    SR_ASSERT(sr::setupTriangle(sv, canvas.rt.color, cull, sr::TileGrid::forTarget(w, h), setup,
                                res));
    SR_ASSERT(!res.rejected());
    return setup;
}

struct RenderResult {
    Canvas canvas;
    std::vector<uint8_t> overdraw;
    sr::FrameStats stats;
    explicit RenderResult(int w, int h)
        : canvas(w, h), overdraw(static_cast<size_t>(w) * h, 0) {
        canvas.rt.overdraw = sr::OverdrawTarget{overdraw.data(), w, h};
        canvas.rt.color.clear(0xFF000000u);
        canvas.rt.depth.clear();
    }
};

sr::PipelineState makeState(sr::RenderTarget& rt, sr::FrameStats& s) {
    sr::PipelineState st;
    st.target = &rt;
    st.stats = &s;
    st.fragmentShader = sr::vertexColorFS;
    st.depthTest = true;
    st.depthWrite = true;
    st.cull.backfaceCull = false;
    return st;
}

void renderScalar(const sr::TriangleSetup& setup, int w, int h, RenderResult& out) {
    sr::PipelineState st = makeState(out.canvas.rt, out.stats);
    sr::pixelPass(setup, st, &out.stats, out.canvas.rt.color, out.canvas.rt.depth,
                  out.canvas.rt.overdraw, 0, 0, sr::Rect{0, 0, w - 1, h - 1});
}

void renderSimd(const sr::TriangleSetup& setup, int w, int h, RenderResult& out) {
    sr::PipelineState st = makeState(out.canvas.rt, out.stats);
    const sr::TileJob job{0, 0, w, h, sr::Rect{0, 0, w - 1, h - 1}, nullptr, nullptr, &out.stats};
    sr::simdPixelPassTile(job, setup, st, out.canvas.rt.color, out.canvas.rt.depth,
                          out.canvas.rt.overdraw);
}

void expectSameAsScalar(const sr::TriangleSetup& setup, int w, int h, const char* label) {
    RenderResult a{w, h}, b{w, h};
    renderScalar(setup, w, h, a);
    renderSimd(setup, w, h, b);
    // Task 5：属性前向差分 ⇒ 颜色每通道 ≤1；depth/overdraw/计数仍逐位。
    compareColorTolerance(a.canvas.colorMem.data(), b.canvas.colorMem.data(),
                          a.canvas.colorMem.size(), 4, w, 1, "color", label);
    compareBytes(a.canvas.depthMem.data(), b.canvas.depthMem.data(),
                 a.canvas.depthMem.size() * sizeof(float), sizeof(float), w, "depth", label);
    compareBytes(a.overdraw.data(), b.overdraw.data(), a.overdraw.size(), 1, w, "overdraw", label);
    SR_ASSERT(a.stats.fragmentsWritten > 0);   // 两边都真的画了东西（防零覆盖空转）
    SR_ASSERT(b.stats.fragmentsWritten > 0);
    SR_ASSERT(a.stats.fragmentsWritten > 0);   // 两边都真的画了东西
    SR_ASSERT(b.stats.fragmentsWritten > 0);
    SR_ASSERT_EQ(a.stats.fragmentsCovered, b.stats.fragmentsCovered);
    SR_ASSERT_EQ(a.stats.fragmentsWritten, b.stats.fragmentsWritten);
    SR_ASSERT_EQ(a.stats.fragmentsDepthRejected, b.stats.fragmentsDepthRejected);
    SR_ASSERT_EQ(a.stats.fragmentsShaded, b.stats.fragmentsShaded);
    SR_ASSERT_EQ(a.stats.interpClampedCount, b.stats.interpClampedCount);
}

}  // namespace

SR_TEST(simd_coverage_and_depth_match_scalar_on_edge_triangles) {
    // 3×3 像素的小三角形：micro tile 宽度 < 4 ⇒ 标量尾路径。
    const sr::TriangleSetup tiny = makeSetup(
        32, 32, screenVertex(2, 2, 0.25f, {1, 0, 0, 1}),
        screenVertex(5, 2, 0.5f, {0, 1, 0, 1}), screenVertex(2, 5, 0.75f, {0, 0, 1, 1}));
    expectSameAsScalar(tiny, 32, 32, "tiny3x3");

    // 斜边穿过像素中心的大三角形：top-left 判据与 8-wide 覆盖掩码。
    const sr::TriangleSetup diag = makeSetup(
        32, 32, screenVertex(0, 0, 0.2f, {1, 0, 0, 1}),
        screenVertex(31, 0, 0.4f, {0, 1, 0, 1}), screenVertex(0, 31, 0.6f, {0, 0, 1, 1}));
    expectSameAsScalar(diag, 32, 32, "diag");
}

SR_TEST(simd_basecolor_path_matches_scalar_without_fs) {
    // flat 夹具走 state.fragmentShader == nullptr 的 baseColor 路径。SIMD 快路不组装
    // Varyings、不调 FS；覆盖/深度/颜色/计数仍必须与标量逐字节相同。
    const sr::TriangleSetup diag = makeSetup(
        32, 32, screenVertex(0, 0, 0.2f, {1, 0, 0, 1}),
        screenVertex(31, 0, 0.4f, {0, 1, 0, 1}), screenVertex(0, 31, 0.6f, {0, 0, 1, 1}));
    RenderResult a{32, 32}, b{32, 32};
    sr::PipelineState st = makeState(a.canvas.rt, a.stats);
    st.fragmentShader = nullptr;
    st.fu.baseColor = sr::LinearColor{0.2f, 0.4f, 0.6f};
    sr::pixelPass(diag, st, &a.stats, a.canvas.rt.color, a.canvas.rt.depth, a.canvas.rt.overdraw,
                  0, 0, sr::Rect{0, 0, 31, 31});

    sr::PipelineState st2 = makeState(b.canvas.rt, b.stats);
    st2.fragmentShader = nullptr;
    st2.fu.baseColor = sr::LinearColor{0.2f, 0.4f, 0.6f};
    const sr::TileJob job{0, 0, 32, 32, sr::Rect{0, 0, 31, 31}, nullptr, nullptr, &b.stats};
    sr::simdPixelPassTile(job, diag, st2, b.canvas.rt.color, b.canvas.rt.depth,
                          b.canvas.rt.overdraw);

    compareBytes(a.canvas.colorMem.data(), b.canvas.colorMem.data(), a.canvas.colorMem.size(), 4, 32,
                 "color", "basecolor");
    compareBytes(a.canvas.depthMem.data(), b.canvas.depthMem.data(),
                 a.canvas.depthMem.size() * sizeof(float), sizeof(float), 32, "depth", "basecolor");
    compareBytes(a.overdraw.data(), b.overdraw.data(), a.overdraw.size(), 1, 32, "overdraw",
                 "basecolor");
    SR_ASSERT_EQ(a.stats.fragmentsCovered, b.stats.fragmentsCovered);
    SR_ASSERT_EQ(a.stats.fragmentsWritten, b.stats.fragmentsWritten);
    SR_ASSERT_EQ(a.stats.fragmentsDepthRejected, b.stats.fragmentsDepthRejected);
    SR_ASSERT_EQ(a.stats.fragmentsShaded, b.stats.fragmentsShaded);
    SR_ASSERT_EQ(a.stats.interpClampedCount, b.stats.interpClampedCount);
}

SR_TEST(simd_micro_tile_count_matches_extent) {
    // M9 Review Focus：8×8 micro tile 必须有可见消费者 + 断言。19×11 的 extent ⇒
    // 3×2 个 micro tile；计数器必须等于实际相交网格，SIMD 块数必须 >0（把 simdWidth
    // 恒置 0 或退回标量会让 simdBlocksExecuted=0，本用例红）。
    const sr::TriangleSetup wide = makeSetup(
        32, 32, screenVertex(0, 0, 0.3f, {1, 0, 0, 1}),
        screenVertex(18, 0, 0.5f, {0, 1, 0, 1}), screenVertex(0, 10, 0.7f, {0, 0, 1, 1}));
    RenderResult out{32, 32};
    sr::PipelineState st = makeState(out.canvas.rt, out.stats);
    const sr::TileJob job{0, 0, 32, 32, sr::Rect{0, 0, 31, 31}, nullptr, nullptr, &out.stats};
    sr::simdPixelPassTile(job, wide, st, out.canvas.rt.color, out.canvas.rt.depth,
                          out.canvas.rt.overdraw);

    const sr::Rect& e = wide.geom.extent;
    SR_ASSERT_EQ(e.width(), 19);
    SR_ASSERT_EQ(e.height(), 11);
    int expected = 0;
    for (int my = 0; my < 32; my += sr::kMicroTilePx) {
        for (int mx = 0; mx < 32; mx += sr::kMicroTilePx) {
            const int x0 = std::max(mx, e.x0), x1 = std::min(mx + sr::kMicroTilePx - 1, e.x1);
            const int y0 = std::max(my, e.y0), y1 = std::min(my + sr::kMicroTilePx - 1, e.y1);
            if (x0 <= x1 && y0 <= y1) ++expected;
        }
    }
    SR_ASSERT(expected >= 6);   // 3×2 或更大；夹具真的跨多个 micro tile
    SR_ASSERT_EQ(out.stats.microTilesEntered, static_cast<int64_t>(expected));
    SR_ASSERT(out.stats.simdBlocksExecuted > 0);
    SR_ASSERT(out.stats.fragmentsWritten > 0);
}

SR_TEST(simd_handles_partial_micro_tiles_and_scalar_tails) {
    // 19×11 的 extent：3×2 个 micro tile，最后一列/行不满；覆盖/深度/overdraw 必须与标量
    // 逐字节相同（丢一个像素或重复一次都会被 overdraw/计数抓到）。
    const sr::TriangleSetup wide = makeSetup(
        32, 32, screenVertex(0, 0, 0.3f, {1, 0, 0, 1}),
        screenVertex(18, 0, 0.5f, {0, 1, 0, 1}), screenVertex(0, 10, 0.7f, {0, 0, 1, 1}));
    expectSameAsScalar(wide, 32, 32, "19x11");
    SR_ASSERT_EQ(wide.geom.extent.width(), 19);
    SR_ASSERT_EQ(wide.geom.extent.height(), 11);
}

SR_TEST(simd_handles_a_full_8x8_micro_tile_at_the_target_edge) {
    // 目标 20×12，tile 从 (12,0) 开始只有 8 列/12 行：micro tile 的边界裁剪不能越界。
    const sr::TriangleSetup edge = makeSetup(
        20, 12, screenVertex(10, 0, 0.2f, {1, 0, 0, 1}),
        screenVertex(19, 0, 0.4f, {0, 1, 0, 1}), screenVertex(10, 11, 0.6f, {0, 0, 1, 1}));
    expectSameAsScalar(edge, 20, 12, "edge20x12");
}
