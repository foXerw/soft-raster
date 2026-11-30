#include "render/wireframe.h"

#include <algorithm>  // std::max
#include <cmath>      // std::lroundf
#include <cstdlib>    // std::abs(int)
#include <utility>    // std::swap

#include "render/clipping.h"  // kMaxClippedVerts：collectPolygonEdges 输入数组的容量上界

namespace sr {
namespace {

// 整条边是否躺在**视口矩形**某一侧之外：下界同判（两端都严格 <lo，或都严格 >hi）⇒ 4 个半平面，
// 几何的"同一侧"判据；穿入矩形的边必有一端在界内，不会被误剔。
//
// 为什么是视口局部 (lo,hi) 而不是绝对 [0,width]（M7 交接账⑥.3）：屏幕坐标出自 Viewport::project、
// 已含 vp.x/vp.y 偏移，而旧判据拿这些绝对坐标去比 0 与 width，一旦偏移非零就在两侧同时错位：
// 落在 [0,vp.x) 的边（视口左缘之外，本该剔）因不小于绝对 0 被留下；屏幕坐标在 [vp.width, vp.x+vp.width)
// 的边（视口内该画的右半）反被偏小的绝对上界 width 误剔。偏移越大、错位越宽。tile 后端将开始构造带偏移
// 的视口，故在源头把判据挪进视口局部。今天所有调用点偏移恒为 0（fromColorTarget 只填 width/height），
// lo=0/hi=width 下与旧判据**逐位同判定**，改动对现有全部画面零影响（这条等价性由离屏帧 md5 锚钉）。
//
// 边界方向不许动：严格 "<lo" / ">hi"，即恰好落在 lo 或 hi 那条边**不**剔（与旧代码 "严格 <0/ >width"
// 同向）。"x==hi 不剔"是既有画面依赖的方向，别顺手改成 "<=/ >="——那会改变现有像素并让 md5 锚响。
//
// 欠账要说清：负侧两端都落在 (lo-0.5, lo) 这条半像素带里时，strokeLine 的 lroundf 仍可能把它们归到
// 合法列、本可着墨，却也一起被剔——判据按严格 "<lo"，且光栅路径根本走不到这条带（裁剪后顶点投影落在
// 视口矩形内），缝隙只可能是理论上的。（正侧无此问题：严格 >hi 的端点取整后 ≥hi，而 hi 本身就落在
// 视口矩形 [lo,hi) 之外 ⇒ 剔掉两端都 >hi 的边不会丢掉任何视口内的像素——这条纯几何成立，与零偏移下
// hi==width 即非法列是同一回事。）
inline bool whollyOutside(float a, float b, float lo, float hi) {
    return (a < lo && b < lo) || (a > hi && b > hi);
}

}  // namespace

void collectPolygonEdges(const ClipVertex* clipped, int n, const Viewport& vp, WireframeBuffer& out) {
    // 防御（契约在 wireframe.h）：裁剪输出只可能是 0 或 3..kMaxClippedVerts。
    if (n < 3 || n > kMaxClippedVerts) return;
    // 每个顶点投影一次（n 次，不是按边 2n 次）：project 是纯函数，两条编译路径都不做
    // FMA 收缩（gcc 显式 -ffp-contract=off；MSVC 靠默认 /fp:precise、CMakeLists 未设），
    // 同一输入两次算**逐位相同**——这里的讲究不是防浮点漂移，而是开销与单源：坐标与深度
    // 永远出自同一次投影，将来谁要"顺手"另算深度，必须先明着破坏这个不变式。
    //
    // 多留一格哨兵（kMaxClippedVerts + 1，**不是**"以防万一"）：上面的上界守卫若被删/放宽，
    // n = kMaxClippedVerts+1 的投影写会落在 sv[kMaxClippedVerts] 这一格。让它**已分配**，测试才能
    // 拿到确定性断言红（多收边），而不是越界 UB——Debug 的 /RTC1 报"栈被腐蚀"后是否 abort 因环境
    // 而异、Release 无 /RTC1 且 /GS 未必触发、ASan 则 stack-buffer-overflow 直接 abort，这些都是
    // "崩溃不算证据"的退化路径。哨兵把上界变异做成**跨构建配置都干净的红**。守卫本身不许删、不许放宽
    // （n>kMaxClippedVerts 是上游违约，见 wireframe.h 契约）；这一格只为让违约可被断言证伪而存在。
    ScreenVertex sv[kMaxClippedVerts + 1];
    for (int k = 0; k < n; ++k) sv[k] = vp.project(clipped[k]);
    // 视口矩形的四条界（投影后坐标已含 vp.x/vp.y）：一次算好，别在每个顶点对里重复。
    const float loX = static_cast<float>(vp.x);
    const float hiX = static_cast<float>(vp.x + vp.width);
    const float loY = static_cast<float>(vp.y);
    const float hiY = static_cast<float>(vp.y + vp.height);
    for (int k = 0; k < n; ++k) {
        const ScreenVertex& a = sv[k];
        // k+1 mod n：轮廓就是 (0,1)..(n-2,n-1),(n-1,0) 这 n 个相邻对。它刻意不是按扇形
        // 分解 (0,t,t+1) 的边集描——那个边集 = 轮廓 ∪ 内部对角线 (0,2)..(0,n-2)：闭合边
        // (n-1,0) 恰是最后一个子三角形 (0,n-2,n-1) 的 (0,n-1) 边，**根本不缺**，缺的是
        // "多出的对角线穿过内部"。n=3 时扇形就是单片子三角形、两者重合 ⇒ 只有四边形
        // 夹具分得开。契约措辞以 wireframe.h 为准。
        const ScreenVertex& b = sv[(k + 1) % n];
        // 平凡剔除的理由见 wireframe.h：步进器不夹坐标，巨型线段要靠这里挡住。
        if (whollyOutside(a.pos.x, b.pos.x, loX, hiX)) continue;
        if (whollyOutside(a.pos.y, b.pos.y, loY, hiY)) continue;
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
