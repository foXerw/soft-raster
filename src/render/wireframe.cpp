#include "render/wireframe.h"

#include <algorithm>  // std::max
#include <cmath>      // std::lroundf
#include <cstdlib>    // std::abs(int)
#include <utility>    // std::swap

#include "render/clipping.h"  // kMaxClippedVerts：collectPolygonEdges 输入数组的容量上界

namespace sr {
namespace {

// 整条边是否躺在画布某一侧之外：左右同判（两端都严格 <0，或都严格 >width），上下同理
// ⇒ 一共 4 个半平面。
// 判据取严格比较——两端都严格越过 0 或 width 时，线段上每个坐标取整后仍落在合法列/行
// 之外，剔掉绝不误伤穿入画布的边；端点恰在线上（=0、=width）一律保留，宁松勿紧。
inline bool whollyOutside(float a, float b, int hi) {
    const float limit = static_cast<float>(hi);
    return (a < 0.0f && b < 0.0f) || (a > limit && b > limit);
}

}  // namespace

void collectPolygonEdges(const ClipVertex* clipped, int n, const Viewport& vp, WireframeBuffer& out) {
    // 防御（契约在 wireframe.h）：裁剪输出只可能是 0 或 3..kMaxClippedVerts。
    if (n < 3 || n > kMaxClippedVerts) return;
    // 每个顶点只投影一次（不是每条边两次）：描边的端点坐标与深度必须来自同一个
    // ScreenVertex，两次 project 出两个略有浮点差的副本是最不要的"优化"。
    ScreenVertex sv[kMaxClippedVerts];
    for (int k = 0; k < n; ++k) sv[k] = vp.project(clipped[k]);
    for (int k = 0; k < n; ++k) {
        const ScreenVertex& a = sv[k];
        // k+1 mod n：轮廓自然闭合，闭合边 (n-1,0) 与其余边同等对待——扇形辐条
        // (0,k),(0,k+1) 长不出这条边，也少掉轮廓，n>3 的多边形上二者可分辨。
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
