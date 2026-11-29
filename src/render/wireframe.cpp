#include "render/wireframe.h"

#include <algorithm>  // std::max
#include <cmath>      // std::lroundf
#include <cstdlib>    // std::abs(int)
#include <utility>    // std::swap

#include "render/clipping.h"  // kMaxClippedVerts：collectPolygonEdges 输入数组的容量上界

namespace sr {
namespace {

// 整条边是否躺在画布某一侧之外：左右同判（两端都严格 <0，或都严格 >width），上下同理
// ⇒ 一共 4 个半平面，几何的"同一侧"判据；穿入画布的边必有一端在界内，不会被误剔。
// 欠账要说清：负侧两端都落在 (−0.5, 0) 这条半像素带里时，strokeLine 的 lroundf 仍能
// 把它们归到合法的第 0 列（或第 0 行）、本可着墨，却也一起被剔——判据按简报的严格
// x<0，且 drawRange 根本走不到这条带（裁剪后顶点投影落在 [0,width] 内），缝隙只可能是
// 理论上的。（正侧无此问题：严格 >width 取整后必然 ≥width，即非法列。）
inline bool whollyOutside(float a, float b, int hi) {
    const float limit = static_cast<float>(hi);
    return (a < 0.0f && b < 0.0f) || (a > limit && b > limit);
}

}  // namespace

void collectPolygonEdges(const ClipVertex* clipped, int n, const Viewport& vp, WireframeBuffer& out) {
    // 防御（契约在 wireframe.h）：裁剪输出只可能是 0 或 3..kMaxClippedVerts。
    if (n < 3 || n > kMaxClippedVerts) return;
    // 每个顶点投影一次（n 次，不是按边 2n 次）：project 是纯函数，两条编译路径都不做
    // FMA 收缩（gcc 显式 -ffp-contract=off；MSVC 靠默认 /fp:precise、CMakeLists 未设），
    // 同一输入两次算**逐位相同**——这里的讲究不是防浮点漂移，而是开销与单源：坐标与深度
    // 永远出自同一次投影，将来谁要"顺手"另算深度，必须先明着破坏这个不变式。
    ScreenVertex sv[kMaxClippedVerts];
    for (int k = 0; k < n; ++k) sv[k] = vp.project(clipped[k]);
    for (int k = 0; k < n; ++k) {
        const ScreenVertex& a = sv[k];
        // k+1 mod n：轮廓就是 (0,1)..(n-2,n-1),(n-1,0) 这 n 个相邻对。它刻意不是按扇形
        // 分解 (0,t,t+1) 的边集描——那个边集 = 轮廓 ∪ 内部对角线 (0,2)..(0,n-2)：闭合边
        // (n-1,0) 恰是最后一个子三角形 (0,n-2,n-1) 的 (0,n-1) 边，**根本不缺**，缺的是
        // "多出的对角线穿过内部"。n=3 时扇形就是单片子三角形、两者重合 ⇒ 只有四边形
        // 夹具分得开。契约措辞以 wireframe.h 为准。
        const ScreenVertex& b = sv[(k + 1) % n];
        // 平凡剔除的理由见 wireframe.h：步进器不夹坐标，巨型线段要靠这里挡住。
        if (whollyOutside(a.pos.x, b.pos.x, vp.width)) continue;
        if (whollyOutside(a.pos.y, b.pos.y, vp.height)) continue;
        out.segs.push_back(WireSegment{a.pos.x, a.pos.y, a.depth, b.pos.x, b.pos.y, b.depth});
    }
}

void strokeLine(ColorTarget& color, const DepthTarget& depth, const WireSegment& s,
                uint32_t packed, bool hiddenLine) {
    // 取整用 lroundf（四舍五入）而不是 (int) 截断：屏幕坐标是投影算出来的，截断会让整条
    // 线框沿原点方向系统性偏掉半格（(int) 5.6 == 5，而它本该落在第 6 列）。
    int x = static_cast<int>(std::lroundf(s.x0));
    int y = static_cast<int>(std::lroundf(s.y0));
    int x1 = static_cast<int>(std::lroundf(s.x1));
    int y1 = static_cast<int>(std::lroundf(s.y1));
    float d0 = s.d0;
    float d1 = s.d1;
    // 端点按 (y, x) 字典序规范化，**深度跟着一起换**。为什么必须在步进器里做：
    // 这份 Bresenham 在 tie（e2 恰等于 dx 或 dy，只在某个增量是偶数时出现）时两支都走，
    // 于是走对角的几步会堆在**起点**那一侧——(0,0)->(4,2) 走 (1,1),(3,2)，反过来走
    // (1,0),(3,1)。mesh 每条内部边都被相邻三角形按相反绕向各交一次，不规范化就会把同一条
    // 边描成两排错开 1px 的线（撞 §7.2 的完整线框）；在收集侧去重只是把约定推给未来每个
    // 后端。选 y 为主键：core 自上而下（C8），水平边再由 x 决定自左向右，两条轴各有一种
    // 天然读序，且退化边（两点取整后重合）不会被无谓翻转。
    if ((y > y1) || (y == y1 && x > x1)) {
        std::swap(x, x1);
        std::swap(y, y1);
        std::swap(d0, d1);
    }
    // dy 存成负数（而不是取绝对值后另判方向）是这份 Bresenham 的写法约定：两支的 err 更新
    // 分别是 dy ≤ 0 与 dx ≥ 0，于是 `e2 >= dy` 与 `e2 <= dx` 两个条件能把八个八角放进同一套比较。
    const int dx = std::abs(x1 - x);
    const int sx = (x < x1) ? 1 : -1;
    const int dy = -std::abs(y1 - y);
    const int sy = (y < y1) ? 1 : -1;
    const int steps = std::max(dx, -dy);   // 0 ⇒ 退化边，循环体正好走一次
    int err = dx + dy;
    // 深度参数 t = i/steps 的除法提到循环外，整条线段只除一次：循环体内因此既无除法，
    // 也无浮点累加（t 由整数 i 直接乘出来，误差不沿像素往后爬）。
    const float invSteps = (steps > 0) ? 1.0f / static_cast<float>(steps) : 0.0f;

    for (int i = 0; i <= steps; ++i) {
        bool visible = true;
        if (hiddenLine) {
            const float t = static_cast<float>(i) * invSteps;
            const float d = d0 + (d1 - d0) * t;
            // depth 越界返回 +inf（render_target.h:47）⇒ 盒外像素必然通过比较，
            // 丢弃交给 writePacked 的静默边界，步进器自己不复制一套夹取逻辑。
            visible = d <= depth.read(x, y) + kWireDepthBias;
        }
        if (visible) color.writePacked(x, y, packed);
        if (i == steps) break;
        const int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x += sx; }
        if (e2 <= dx) { err += dx; y += sy; }
    }
}

}  // namespace sr
