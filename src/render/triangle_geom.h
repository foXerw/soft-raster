#pragma once

#include <cmath>
#include <cstdint>

#include "math/rect.h"
#include "math/vec.h"
#include "render/plane_eq.h"

namespace sr {

// 屏幕空间三角形的"可光栅化"形态：三条边函数 + 有向面积 + 已夹好的像素包围盒。
//
// 这一层与 TriangleSetup（M2 的平面方程）分开，是因为逐像素循环只依赖这三样东西：
// Backend A 用它，Backend B 的微 tile 覆盖判定也用它，两者因此共享同一套 fill rule
// —— 这是 spec §7.8 "正确性不因优化而改变" 那条硬约束在代码结构上的落点。
struct TriangleGeom {
    Vec2 v[3];
    EdgeFunc edges[3];
    Rect extent;
    float area2 = 0.0f;
};

// 拒绝原因分开报告，而不是一个 bool：
// "完全在屏幕外"是正常事件，"退化"是上游有问题的信号，混成一个计数会掩盖 bug
// （Task 2.4 的 setup_offscreen_triangle_is_reported_offscreen_not_degenerate 守住这条）。
enum class GeomReject : uint8_t { None = 0, NonFinite, Degenerate, Offscreen };

// 判定顺序是刻意的：先查非有限（NaN 会让后面的比较全都为假，症状是"整屏不画"），
// 再查面积（共线/重合顶点会让 PlaneEq 无解），最后才查是否完全在目标外。
inline GeomReject buildTriangleGeometryChecked(const Vec2 in[3], int targetWidth, int targetHeight,
                                               TriangleGeom& out) {
    for (int i = 0; i < 3; ++i) {
        if (!std::isfinite(in[i].x) || !std::isfinite(in[i].y)) return GeomReject::NonFinite;
    }

    out.v[0] = in[0];
    out.v[1] = in[1];
    out.v[2] = in[2];

    const float area2 = cross(in[1] - in[0], in[2] - in[0]);
    if (!(std::fabs(area2) > 1e-6f)) return GeomReject::Degenerate;   // 退化：共线或重合
    out.area2 = area2;

    // 内侧统一为正：绕向用 sign 吸收掉，而不是把顶点顺序改写
    // （改顶点顺序会让"第一个顶点的 varying"这种 flat 取值悄悄换掉一个顶点）。
    const float sign = (area2 > 0.0f) ? 1.0f : -1.0f;
    out.edges[0] = EdgeFunc::fromEdge(in[0], in[1], sign);
    out.edges[1] = EdgeFunc::fromEdge(in[1], in[2], sign);
    out.edges[2] = EdgeFunc::fromEdge(in[2], in[0], sign);

    // 包围盒取像素中心的整数范围：min 向上取整、max 向下取整，
    // 这样盒子里的像素中心一定落在 [floor(min), ceil(max)] 之内。
    const float minX = std::min({in[0].x, in[1].x, in[2].x});
    const float maxX = std::max({in[0].x, in[1].x, in[2].x});
    const float minY = std::min({in[0].y, in[1].y, in[2].y});
    const float maxY = std::max({in[0].y, in[1].y, in[2].y});

    // 像素中心是 (x + 0.5)，所以"包含 min/max"的整数行是 floor(min-0.5) .. ceil(max-0.5)。
    // 这是保守的超集：宁可多算几列，也不能漏列。
    Rect r;
    r.x0 = static_cast<int>(std::floor(minX - 0.5f));
    r.x1 = static_cast<int>(std::ceil(maxX - 0.5f));
    r.y0 = static_cast<int>(std::floor(minY - 0.5f));
    r.y1 = static_cast<int>(std::ceil(maxY - 0.5f));
    out.extent = r.clampedTo(targetWidth, targetHeight);
    return out.extent.empty() ? GeomReject::Offscreen : GeomReject::None;
}

inline bool buildTriangleGeometry(const Vec2 in[3], int targetWidth, int targetHeight,
                                  TriangleGeom& out) {
    return buildTriangleGeometryChecked(in, targetWidth, targetHeight, out) == GeomReject::None;
}

// scissor 版逐像素循环（M8 tile pass 的地基）。模板 + inline 的理由与下方
// forEachCoveredPixel 相同（设计文档 C5：逐像素回调必须能内联）。
//
// 契约（spec D4/D5，逐字节一致性的关键）：
//   1. scissor 是**闭区间**像素矩形（与 Rect 房风一致），只与 g.extent 求交后
//      **收窄循环范围**。覆盖判定完全不变：covers() 的输入仍是**全帧**像素中心
//      (x + 0.5, y + 0.5)，paint 收到的也是全帧坐标，不是 scissor 局部坐标。
//      一旦 scissor 动了判定坐标，tile 边缘像素就会在 A/B 之间差一个，
//      而那种症状（"偶尔一个像素不对"）几乎不可定位 —— 这正是 D4/D5 点名要避免的。
//   2. 交集为空（scissor 与 extent 无重叠，或 scissor 本身是反区间）⇒ 返回 0，
//      一次 paint 都不调。判空用 x0>x1 || y0>y1，不用 width()/height()：
//      空矩形的 width() 是负数而不是 0（rect.h 的 empty() 同理）。
//   3. 不需要再夹 target：extent 已在 buildTriangleGeometryChecked 里
//      clampedTo(target)（本文件第 66 行），与它求交的结果天然在目标内。
//   4. 若干 scissor 矩形拼成 extent 的完整划分时，各自的 paint 集合之并
//      == 不切时的集合且两两不交 —— 这是 Backend B 分箱不漏不重的最小模型
//      （测试 scissored_and_unscissored_visits_partition_the_full_coverage）。
template <class Fn>
inline int forEachCoveredPixelIn(const TriangleGeom& g, const Rect& scissor, Fn&& paint) {
    const int x0 = (g.extent.x0 > scissor.x0) ? g.extent.x0 : scissor.x0;
    const int x1 = (g.extent.x1 < scissor.x1) ? g.extent.x1 : scissor.x1;
    const int y0 = (g.extent.y0 > scissor.y0) ? g.extent.y0 : scissor.y0;
    const int y1 = (g.extent.y1 < scissor.y1) ? g.extent.y1 : scissor.y1;
    if (x0 > x1 || y0 > y1) return 0;   // 交集为空：一次 paint 都不调

    int covered = 0;
    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            // 像素中心：整数像素 (x, y) 的中心是 (x + 0.5, y + 0.5)——全帧坐标，
            // 与 scissor 无关（契约 1）。
            const Vec2 p{static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f};
            if (!g.edges[0].covers(p)) continue;
            if (!g.edges[1].covers(p)) continue;
            if (!g.edges[2].covers(p)) continue;
            ++covered;
            paint(x, y);
        }
    }
    return covered;
}

// 逐像素回调。模板而不是 std::function：内层每个像素都要调用一次，
// 任何间接派发都会让编译器无法内联（设计文档 C5），而这里正是 M9 要 SIMD 的那一段。
// 返回值 = 通过覆盖判定的像素数，也就是 paint 被调用的次数：
// extent 在第 66 行已经 clampedTo(target) 过，循环里不会再有"越界被丢"的像素。
// （旧版本这里写着"含被目标边界丢弃的那些"——那要求循环内还有一次边界判定，代码里没有。）
// 包装成 forEachCoveredPixelIn(g, g.extent, …) 后，循环界/判定/坐标语义与逐格手写
// 完全同一序列（max/min 在两边相等时取原值），A 的行为逐位不变——离屏锚守住这条。
template <class Fn>
inline int forEachCoveredPixel(const TriangleGeom& g, Fn&& paint) {
    return forEachCoveredPixelIn(g, g.extent, paint);
}

}  // namespace sr
