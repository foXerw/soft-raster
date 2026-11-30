#pragma once

#include <cstddef>  // size_t：WireframeBuffer::size()（本头不再靠传递包含拿到它）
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

// 每帧的线段收集缓冲（设计 §4.1 的"延迟描边"落在类型上）。调用方拥有本对象并
// 每帧 clear()；RenderTarget 只存指针，nullptr = 本帧根本不收集（关时零遍历，反目标 #4）。
struct WireframeBuffer {
    std::vector<WireSegment> segs;
    void clear() { segs.clear(); }                 // 保留容量：稳态下每帧零分配
    bool empty() const { return segs.empty(); }
    size_t size() const { return segs.size(); }
};

// 收集一个裁剪后凸多边形的**轮廓**边：相邻顶点对 + 闭合边 (n-1,0)，共 n 条。
// 刻意**不是** rasterOne 扇形分解的辐条 (0,k),(0,k+1)：纯辐条少描轮廓——n=3 就已漏
// (1,2)；内部对角线要 n>3（近平面切出的四边形）才存在，"才可分辨"说的是扇形**全边集**。
// **不去重**是已裁定的设计：mesh 共享边被相邻三角形各交一次，两次描边因 strokeLine
// 的 (y,x) 规范化落在完全相同的像素上（M7.1），去重只是把约定推给未来每个后端。
// 平凡剔除：两端点都在同一侧之外 ⇒ 不入缓冲。为什么要剔：步进器逐像素走整条线段且
// **不夹坐标**（越界交给 writePacked 静默丢弃），一条 x=-1e7 的巨型边会白白步进几十万次；
// 只剔"整条都在一侧外"的，跨边界的必须保留——画布内的部分是看得见的。
// n<3 直接返回（防御：clipPolygonToFrustum 只会给 0 或 ≥3）；n 超过 kMaxClippedVerts
// 同样直接返回——按下标投影与配对要读固定容量数组，越界读会当场踩内存，宁可整条不收集。
//
// 视口偏移的适用范围要说清（否则本函数的"局部剔除"会给人一种假的安全感）：vp.x/vp.y 目前只在
// Viewport::project 与这里的剔除判据里生效；光栅范围的 extent 夹取走的是绝对 target 宽高
// （triangle_setup.cpp:37 把 color.width/height 传给 buildTriangleGeometryChecked，不认 vp 偏移），
// 所以一个带偏移的视口仍会把像素画到视口矩形之外。M8 分箱**故意不给视口设偏移**（几何阶段永远用
// 全帧视口，tile 的边界由 tile pass 的 scissor=extent∩tileRect 提供，见 spec D4/D5），故这条不对称
// 在 M8 内无人踩到；将来真要支持"视口内渲染"，必须连 extent 夹取一起改，否则症状是像素漏到视口外。
void collectPolygonEdges(const ClipVertex* clipped, int n, const Viewport& vp, WireframeBuffer& out);

// 帧末统一描边（必须在 sink 之后、HUD 之前调用，见 §4.1 Q1 与计划 Review Focus 1：
// 描边提到 present() 之前会在 DEPTH/GRAY 视图下被整屏覆写掉）。hidden-line 恒开：
// 背面网格边不该透过来糊在表面上，遮挡判定读的是**真实**深度缓冲。
inline void strokeWireframe(RenderTarget& target, const WireframeBuffer& buf, uint32_t packed) {
    for (const WireSegment& s : buf.segs) strokeLine(target.color, target.depth, s, packed, true);
}

}  // namespace sr
