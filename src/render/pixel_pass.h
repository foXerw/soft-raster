#pragma once
// M8.4（R-P31）：一个三角形在 scissor 内的**像素阶段**——唯一一份，A 与 B 都调它。
//
// 为什么必须唯一一份：与 geometry_pass.h 同一条判例（M5 lex.h：逐字重复的逻辑块会各自悄悄
// 漂移）。R-P2 把几何阶段抽成唯一一份时，逐像素 body 仍留在 A 与 B 各一份；Task 4.3 的评审
// 指出那两份副本里 depthTest=false / depthWrite=false / fragmentShader==nullptr / discard /
// stats==nullptr / overdraw==nullptr 六条分支在 parity 夹具里一条都没跑到（夹具固定
// depthTest/depthWrite=true + vertexColorFS），两份副本在这些分支上各自漂移不会被任何用例
// 抓到 ⇒ 抽成这一个函数，两个后端都调它。
//
// 两个后端的差别**只在参数**，body 一行都不各写：
//   - A：整帧三个 target（target.color / depth / overdraw）+ 原点 (0,0) + scissor =
//     setup.geom.extent —— 与 forEachCoveredPixel 包装逐位同界（triangle_geom.h 的 forEachCoveredPixel
//     就是 forEachCoveredPixelIn(g, g.extent, …)）⇒ 循环界/判定/坐标语义与抽取前同一序列。
//   - B：三个 tile view + 原点 (tileX,tileY) + scissor = tileRect（forEachCoveredPixelIn
//     内部会再与 extent 求交）。
// 全帧 → 局部坐标的换算 `lx = x - originX, ly = y - originY` 是全仓像素路径上唯一一处减法；
// 覆盖判定与插值仍用**全帧**像素中心（spec D4/D5），换算只作用于三个 target 的读写坐标。
//
// 为什么 header-only inline：逐像素路径必须能内联（设计文档 C5：内层不许间接派发）。
// 三个 target 的类型 A/B 相同（view() 返回的就是 ColorTarget / DepthTarget / OverdrawTarget），
// 所以不需要模板参数——一个 inline 函数即可，内层的逐像素 lambda 仍交给
// forEachCoveredPixelIn 模板，内联后与抽取前同形。

#include <cstdint>

#include "math/rect.h"
#include "render/color.h"           // encodeSRGB
#include "render/interpolate.h"     // interpolateAt / Interpolated
#include "render/pipeline.h"        // PipelineState / FragmentInput / FragmentOutput
#include "render/render_target.h"   // ColorTarget / DepthTarget / OverdrawTarget
#include "render/stats.h"           // FrameStats + bump（唯一一份计数自增）
#include "render/triangle_geom.h"   // forEachCoveredPixelIn
#include "render/triangle_setup.h"  // TriangleSetup

namespace sr {

// 一个三角形的像素阶段：覆盖循环 → overdraw → 插值 → 深度测试 → FS → 写回。
// stats 是本函数的计数落点（A：帧统计；B：该 tile 自己的 FrameStats），nullptr ⇒ 一个数都不计。
// color/depth/overdraw 是**局部坐标**的 target（A 传整帧、原点 (0,0)；B 传 tile view）。
inline void pixelPass(const TriangleSetup& setup, const PipelineState& state, FrameStats* stats,
                      ColorTarget& color, DepthTarget& depth, OverdrawTarget& overdraw,
                      int originX, int originY, const Rect& scissor) {
    FragmentOutput fo;   // 每三角形一份、跨像素复用（与抽取前两个后端各自的写法一致）
    int64_t* clampCounter = (stats != nullptr) ? &stats->interpClampedCount : nullptr;
    forEachCoveredPixelIn(setup.geom, scissor, [&](int x, int y) {
        // **全仓像素路径上唯一一处减法**（Review Focus 3）：全帧 (x,y) → target 局部 (lx,ly)。
        // A 的原点是 (0,0) ⇒ lx==x、ly==y（逐位不变）；B 之后所有 read/write/add 都用局部坐标。
        const int lx = x - originX, ly = y - originY;
        bump(stats, &FrameStats::fragmentsCovered);
        overdraw.add(lx, ly);   // 覆盖即计（含随后被深度拒掉的，设计 §4.2）；指针即开关，nullptr 时内含的 contains() 立刻返回
        // interpolateAt 用**全帧** x,y（Review Focus 1 / spec D4）：边函数与平面方程建在全帧
        // 坐标里，换成 tile 局部会改变 c、大坐标下舍入不同 ⇒ 边缘像素与 A 差一个。
        const float px = static_cast<float>(x) + 0.5f;
        const float py = static_cast<float>(y) + 0.5f;
        const Interpolated ip = interpolateAt(setup, px, py, clampCounter);

        // 深度比较用 `<=`（设计文档 §7.1）：共面时后画者赢，这就是 Z-fighting 的取舍，
        // 由 coplanar_triangles_last_writer_wins 那条测试 pin 住而不是假装它不存在。
        // 读取与写入互相独立：depthWrite=false 时不遮挡也不污染（测试同名）。
        float d = 1.0f;
        if (state.depthTest) {
            d = depth.read(lx, ly);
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
        color.writePacked(lx, ly, encodeSRGB(fo.color));
        bump(stats, &FrameStats::fragmentsWritten);
        if (state.depthWrite) depth.write(lx, ly, ip.depth);
    });
}

}  // namespace sr
