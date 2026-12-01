#include "render/render_backend.h"

#include <algorithm>

#include "bench/timer.h"
#include "render/builtin_shaders.h"
#include "render/clipping.h"
#include "render/color.h"
#include "render/geometry_pass.h"   // bump + geometryPass（共享几何阶段，R-P2）
#include "render/interpolate.h"
#include "render/plane_eq.h"
#include "render/raster_scalar.h"
#include "render/triangle_setup.h"
#include "render/viewport.h"
#include "render/wireframe.h"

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

    // 几何阶段（VS/裁剪/线框/扇形/投影/Setup/拒绝计数/V-C-S lap）唯一一份在 geometry_pass.h。
    // A 的回调 = 原有逐像素循环（写整帧）+ trianglesRasterized + msRaster lap，像素循环体
    // 一个字符都没改（原 rasterOne 的 body 原样搬进来）。A 不需要 tile 信息 ⇒ 传 TileGrid{}。
    // 回调第二参（state）刻意不具名：body 里的 `state` 用 [&] 捕获的外层同一份对象，
    // 既保持 body 逐字不变，又避开 lambda 形参遮蔽外层形参的 /W4 噪声。
    geometryPass(mesh, state, begin, end, TileGrid{}, stage,
                 [&](const TriangleSetup& setup, const PipelineState&) {
        FragmentOutput fo;
        int64_t* clampCounter = (stats != nullptr) ? &stats->interpClampedCount : nullptr;
        forEachCoveredPixel(setup.geom, [&](int x, int y) {
            bump(stats, &FrameStats::fragmentsCovered);
            target.overdraw.add(x, y);   // 覆盖即计（含随后被深度拒掉的，设计 §4.2）；指针即开关，nullptr 时内含的 contains() 立刻返回
            const float px = static_cast<float>(x) + 0.5f;
            const float py = static_cast<float>(y) + 0.5f;
            const Interpolated ip = interpolateAt(setup, px, py, clampCounter);

            // 深度比较用 `<=`（设计文档 §7.1）：共面时后画者赢，这就是 Z-fighting 的取舍，
            // 由 coplanar_triangles_last_writer_wins 那条测试 pin 住而不是假装它不存在。
            // 读取与写入互相独立：depthWrite=false 时不遮挡也不污染（测试同名）。
            float d = 1.0f;
            if (state.depthTest) {
                d = target.depth.read(x, y);
                if (!(ip.depth <= d)) {
                    bump(stats, &FrameStats::fragmentsDepthRejected);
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
            // 每个标量场一个梯度向量（不是"沿 X / 沿 Y"），命名理由见 pipeline.h 的 FragmentInput。
            fi.gradU = Vec2{setup.dudx, setup.dudy};
            fi.gradV = Vec2{setup.dvdx, setup.dvdy};
            if (state.fragmentShader != nullptr) {
                if (!state.fragmentShader(fi, state.fu, fo)) return;   // discard
            } else {
                fo.color = state.fu.baseColor;
            }
            bump(stats, &FrameStats::fragmentsShaded);
            target.color.writePacked(x, y, encodeSRGB(fo.color));
            bump(stats, &FrameStats::fragmentsWritten);
            if (state.depthWrite) target.depth.write(x, y, ip.depth);
        });
        bump(stats, &FrameStats::trianglesRasterized);
        // raster 段 = 逐像素循环（含深度/FS/写回）。lap 放在 lambda 末尾：
        // 扇形重三角化的每个子三角形各归各的段。
        if (stats != nullptr) stats->msRaster += stage.lapMs();
    });

    if (stats != nullptr) stats->msTotal += total.elapsedMs();
}

}  // namespace sr