#pragma once

#include <cstdint>
#include <vector>

#include "math/vec.h"
#include "render/render_target.h"
#include "render/vertex.h"     // ClipVertex（M7.2 的收集入口用）
#include "render/viewport.h"   // Viewport（同上）

namespace sr {

// 一条**屏幕空间**线段。坐标与 ScreenVertex::pos 同一系（像素、top-down，C8）。
// 带两端点的深度：hidden-line 要把线段的深度沿参数线性内插后与深度缓冲比。
struct WireSegment {
    float x0 = 0.0f, y0 = 0.0f, d0 = 0.0f;
    float x1 = 0.0f, y1 = 0.0f, d1 = 0.0f;
};

// 端点与表面**重合**的边必须画得出来，但两条路径算出的深度不会逐位相等
// （填充走平面方程在像素中心的值，描边走两端点深度沿屏幕直线的内插值——
// 同一平面上两者数学相同、浮点不同）。偏差取 1e-4：深度域是 [0,1]（非 reverse-Z），
// 1e-4 远大于 float 在这量级的累计误差，又远小于"藏在另一个面后面"的间距
// （M7.2 的 hidden-line 用例用一个被推后 0.01 的边来证明上界仍然拒得了）。
inline constexpr float kWireDepthBias = 1e-4f;

// 整数 Bresenham（循环内无除法——深度内插的 `1/steps` 提到循环外算一次，循环体里只有乘法与
// 加法）：把线段以 1px 写进颜色目标。**八角对称只在非 tie 处严格成立**：端点按 (y,x) 规范化
// 之后，偶数增量的 tie 一律堆向规范化后的起点，所以"镜像/转置后像素集合互逆"在 tie 处不再
// 成立——这是刻意换来绕向无关性（mesh 共享边必被相邻三角形反向各生成一次），不是漏改。
// **端点顺序无关**（tie 处也无关）：同一条几何边无论哪个绕向进来，描出的像素集合都相同。
// 契约补一条：退化边（两端取整后同格，屏幕三角形极小才会出现）不触发规范化交换，其
// hidden-line 深度一律取**入参的 d0**，即调用方先写那一端——绕向在这种边上仍然有效。
// 只写契约不加代码：真要让它对这种边也绕向无关，得先定义"重合两端该用谁的深度"。
// hiddenLine == true ⇒ 逐点比较内插深度与 depth，只画可见的一段。
// **只写 color，绝不写 depth**：描边发生在帧末 sink 之后，污染深度就会让后画的线
// 遮住先画的线（以及 HUD 之后任何一次深度读）。
void strokeLine(ColorTarget& color, const DepthTarget& depth, const WireSegment& seg,
                uint32_t packed, bool hiddenLine);

}  // namespace sr
