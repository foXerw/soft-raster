#include "render/wireframe.h"

#include <algorithm>  // std::max
#include <cmath>      // std::lroundf
#include <cstdlib>    // std::abs(int)

namespace sr {

void strokeLine(ColorTarget& color, const DepthTarget& depth, const WireSegment& s,
                uint32_t packed, bool hiddenLine) {
    // 取整用 lroundf（四舍五入）而不是 (int) 截断：屏幕坐标是投影算出来的，截断会让整条
    // 线框沿原点方向系统性偏掉半格（(int) 5.6 == 5，而它本该落在第 6 列）。
    int x = static_cast<int>(std::lroundf(s.x0));
    int y = static_cast<int>(std::lroundf(s.y0));
    const int x1 = static_cast<int>(std::lroundf(s.x1));
    const int y1 = static_cast<int>(std::lroundf(s.y1));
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
            const float d = s.d0 + (s.d1 - s.d0) * t;
            // depth 越界返回 +inf（render_target.h:47）⇒ 盒外像素必然通过比较，
            // 丢弃交给 writePacked 的静默边界，步进器自己不复制一套夹取逻辑。
            visible = d <= depth.read(x, y) + kWireDepthBias;
        }
        if (visible) color.writePacked(x, y, packed);
        if (i == steps) break;
        // tie（e2 恰等于 dy 或 dx，只在某个增量是偶数时出现）在这里两支都走 ⇒ 走对角。
        // 后果：**端点顺序会影响落点**——(0,0)->(4,2) 走 (1,1),(3,2)，反过来走 (1,0),(3,1)，
        // 两条都是合法 Bresenham 但错开一行。转置与沿轴镜像不受影响（err 序列只由
        // |dx|、|dy| 与起点决定）。M7.2 按 (k, k+1 mod n) 收集轮廓边、不去重，
        // 于是共享边可能被两个三角形各交一次、方向相反：上面那种错开会画成 2px 边。
        const int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x += sx; }
        if (e2 <= dx) { err += dx; y += sy; }
    }
}

}  // namespace sr
