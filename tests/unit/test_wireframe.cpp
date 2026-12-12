#include "render/wireframe.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

#include "harness.h"
#include "math/vec.h"
#include "render/builtin_shaders.h"
#include "render/clipping.h"  // kMaxClippedVerts：防御分支用例的容量上界
#include "render/color.h"
#include "render/render_backend.h"
#include "render/sink.h"
#include "render/viewport.h"
#include "scene/mesh.h"
#include "test_util.h"

namespace {

constexpr int kN = 16;
constexpr int kBig = 32;  // M7.2 的帧序/接线用例用的画布边长
const uint32_t kInk = 0xFF123456u;

// 把画布上所有等于 want 的像素坐标收集出来。断言写成"像素集合"而不是"第几个像素"，
// 因为步进顺序不是接口的一部分（断顺序会让一个正确的镜像实现假红）。
// w/h 默认 kN：M7.1 的用例都在 16×16 上；M7.2 的 32×32 用例显式传尺寸。
std::vector<std::pair<int, int>> inked(const sr::ColorTarget& c, uint32_t want,
                                       int w = kN, int h = kN) {
    std::vector<std::pair<int, int>> out;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            if (c.readPacked(x, y) == want) out.emplace_back(x, y);
        }
    }
    return out;
}

// 期望集合排序后逐格比：数量与坐标都必须是**恰好**这些（多画一格与少画一格同样红）。
void expectInk(const sr::ColorTarget& c, std::vector<std::pair<int, int>> want) {
    std::vector<std::pair<int, int>> got = inked(c, kInk);
    std::sort(got.begin(), got.end());
    std::sort(want.begin(), want.end());
    SR_ASSERT_EQ(static_cast<long long>(got.size()), static_cast<long long>(want.size()));
    const size_t n = got.size() < want.size() ? got.size() : want.size();
    for (size_t i = 0; i < n; ++i) {
        SR_ASSERT_EQ(got[i].first, want[i].first);
        SR_ASSERT_EQ(got[i].second, want[i].second);
    }
}

sr::WireSegment seg(float x0, float y0, float x1, float y1, float d0 = 0.5f, float d1 = 0.5f) {
    return sr::WireSegment{x0, y0, d0, x1, y1, d1};
}

// ---- M7.2 夹具 ----
// 与 test_draw_range.cpp:29-42 同一写法：uniforms 全单位阵、w=1，positions 直接写在 clip 空间。
// 下面的像素落点都是按 project 公式算出来的（px=(ndcX/2+0.5)*W，py=(1-(ndcY/2+0.5))*H，
// depth=ndcZ/2+0.5），再以 buf 内容与像素断言实跑核对过一次（数字纪律）。
const uint32_t kRed = sr::encodeSRGB(sr::LinearColor{1, 0, 0});
const uint32_t kGreen = sr::encodeSRGB(sr::LinearColor{0, 1, 0});

sr::Mesh clipMesh(std::initializer_list<sr::Vec3> ndcPositions, const sr::Vec4& color) {
    sr::Mesh m;
    for (const sr::Vec3& p : ndcPositions) {
        m.indices.push_back(static_cast<uint32_t>(m.positions.size()));
        m.positions.push_back(p);
        m.colors.push_back(color);
    }
    return m;
}

// 32×32 的红色三角形：屏幕像素 (8,4)、(16,28)、(24,4)，NDC CCW ⇒ 正面（y 翻转后 area2<0）。
// 上边 (24,4)->(8,4) 是水平边 ⇒ 描边落点可逐格枚举，不用猜对角 Bresenham 的像素集。
sr::Mesh redTriangle32() {
    return clipMesh({{-0.5f, 0.75f, 0.5f}, {0.0f, -0.75f, 0.5f}, {0.5f, 0.75f, 0.5f}}, {1, 0, 0, 1});
}

sr::PipelineState wireState(Canvas& c) {
    sr::PipelineState st;
    st.target = &c.rt;
    st.vertexShader = sr::transformVS;
    st.fragmentShader = sr::vertexColorFS;
    st.vu.model = sr::Mat4::identity();
    st.vu.view = sr::Mat4::identity();
    st.vu.proj = sr::Mat4::identity();
    st.vu.normalMatrix = sr::Mat4::identity();
    return st;
}

void expectSeg(const sr::WireSegment& s, double x0, double y0, double d0,
               double x1, double y1, double d1) {
    SR_ASSERT_NEAR(s.x0, x0, 1e-5);
    SR_ASSERT_NEAR(s.y0, y0, 1e-5);
    SR_ASSERT_NEAR(s.d0, d0, 1e-5);
    SR_ASSERT_NEAR(s.x1, x1, 1e-5);
    SR_ASSERT_NEAR(s.y1, y1, 1e-5);
    SR_ASSERT_NEAR(s.d1, d1, 1e-5);
}

}  // namespace

SR_TEST(wire_line_horizontal_writes_every_pixel_from_x0_to_x1_inclusive) {
    Canvas c{kN, kN};
    c.rt.color.clear(0u);
    sr::strokeLine(c.rt.color, c.rt.depth, seg(3, 7, 8, 7), kInk, false);
    expectInk(c.rt.color, {{3, 7}, {4, 7}, {5, 7}, {6, 7}, {7, 7}, {8, 7}});
    // 端点闭区间是接口：写 dx 次而不是 dx+1 次是最常见的少一格，
    // 上面那条已经抓得到，这两条把"差的那一格就在端点外侧"写成人眼可读的形式。
    SR_ASSERT_EQ(c.rt.color.readPacked(2, 7), 0u);
    SR_ASSERT_EQ(c.rt.color.readPacked(9, 7), 0u);
}

SR_TEST(wire_line_uses_all_eight_octant_symmetry) {
    // 夹具刻意 dx != dy（正斜率、非 45°）：方形或 45° 线段在转置下不变，抓不到轴对调
    // ——M4 的"纯棋盘在转置下恒等"是同一族坑。
    Canvas a{kN, kN};
    Canvas b{kN, kN};
    sr::strokeLine(a.rt.color, a.rt.depth, seg(2, 1, 9, 4), kInk, false);
    sr::strokeLine(b.rt.color, b.rt.depth, seg(1, 2, 4, 9), kInk, false);

    // 先钉住 A 的**实际**落点：8 个像素，x 每步都走，y 只在第 1、3、5 步（0 基）之后抬一格。
    // 只有下面那条转置关系不够：把两支 Bresenham 里的 dx/dy **成对**互换后，算法退化
    // 但依然自洽地保持转置对称（A 变水平线、B 变竖线，B == transpose(A) 照旧成立），
    // 那条断言对这个变异永远不红——必须有一个绝对落点当基准。坐标是跑出来的，不是推的。
    expectInk(a.rt.color, {{2, 1}, {3, 1}, {4, 2}, {5, 2}, {6, 3}, {7, 3}, {8, 4}, {9, 4}});

    std::vector<std::pair<int, int>> mirrored;
    for (const auto& p : inked(a.rt.color, kInk)) mirrored.emplace_back(p.second, p.first);
    expectInk(b.rt.color, mirrored);
    // 夹具前提：转置后的集合若与原集合恒等，上面那条断言就是空断言。
    SR_ASSERT(inked(a.rt.color, kInk) != inked(b.rt.color, kInk));

    // A 沿竖轴的镜像：`sx = -1` 那一侧的象限证据（上面几条断言只在 sx=+1 下成立，
    // 把 sx 写死成恒 +1 只有这里抓得到，M6b 变异验过）。第二个画布**不是**又一个象限：
    // (y,x) 规范化会把 (2,4)->(9,1) 翻回 (9,1)->(2,4)，两个绕向走的是同一条遍历，所以这一对
    // 读作"反向绕两遍逐格相同"。注意它在本用例里**不是**规范化的杀手——奇数增量无 tie，
    // 删掉规范化两遍仍然重合（实测如此）；规范化的红点全部来自下一条用例的偶数增量夹具。
    // sy=-1 这一侧规范化后**不可达**：规范化保证 y <= y1，只有 y==y1（水平边/退化边）才取 -1，
    // 而水平边的 err 恒为 dx、e2=2*dx>dx 使 y 支从不触发，退化边则在 i==steps 处先 break。
    // 于是"把 sy 写死成 +1"是等价变异（本来就杀不掉），这里不为它假装覆盖。
    // 夹具仍是奇数 dx/dy（tie 不参与，tie 与绕向的账在 wire_line_is_direction_independent 里）。
    const std::vector<std::pair<int, int>> wantRev = {
        {9, 1}, {8, 1}, {7, 2}, {6, 2}, {5, 3}, {4, 3}, {3, 4}, {2, 4}};
    Canvas sxNeg{kN, kN};
    sr::strokeLine(sxNeg.rt.color, sxNeg.rt.depth, seg(9, 1, 2, 4), kInk, false);
    expectInk(sxNeg.rt.color, wantRev);
    Canvas sxNegRev{kN, kN};
    sr::strokeLine(sxNegRev.rt.color, sxNegRev.rt.depth, seg(2, 4, 9, 1), kInk, false);
    expectInk(sxNegRev.rt.color, inked(sxNeg.rt.color, kInk));
}

SR_TEST(wire_line_is_direction_independent) {
    // 偶数增量才踩得到 tie：(0,0)->(4,2) 与反向若不规范化会错开一整行。
    Canvas fwd{kN, kN};
    sr::strokeLine(fwd.rt.color, fwd.rt.depth, seg(0, 0, 4, 2), kInk, false);
    Canvas rev{kN, kN};
    sr::strokeLine(rev.rt.color, rev.rt.depth, seg(4, 2, 0, 0), kInk, false);
    expectInk(rev.rt.color, inked(fwd.rt.color, kInk));
    // 绝对基准：规范化后走的是"起点在上"的那一支（不是被翻到下面那一支）。
    expectInk(fwd.rt.color, {{0, 0}, {1, 1}, {2, 1}, {3, 2}, {4, 2}});

    // 深度也必须跟着端点一起换：只规范像素顺序而漏掉 d0/d1，两个绕向会画出**互补的两半**
    // （这条断言是"漏换深度"变异的杀手）。缓冲清到 0.5，线深从 0.9 单调降到 0.3。
    Canvas df{kN, kN};
    Canvas dr{kN, kN};
    df.rt.depth.clear(0.5f);
    dr.rt.depth.clear(0.5f);
    sr::strokeLine(df.rt.color, df.rt.depth, seg(0, 0, 4, 2, 0.9f, 0.3f), kInk, true);
    sr::strokeLine(dr.rt.color, dr.rt.depth, seg(4, 2, 0, 0, 0.3f, 0.9f), kInk, true);
    expectInk(dr.rt.color, inked(df.rt.color, kInk));
    expectInk(df.rt.color, {{3, 2}, {4, 2}});

    // 奇数增量对照：tie 本来就不分叉，规范化之后仍逐格相同、落点也没被挪走
    // ——证明规范化不是只在退化情形里"碰巧对"。
    Canvas ofwd{kN, kN};
    Canvas orev{kN, kN};
    sr::strokeLine(ofwd.rt.color, ofwd.rt.depth, seg(0, 0, 5, 3), kInk, false);
    sr::strokeLine(orev.rt.color, orev.rt.depth, seg(5, 3, 0, 0), kInk, false);
    expectInk(orev.rt.color, inked(ofwd.rt.color, kInk));
    expectInk(ofwd.rt.color, {{0, 0}, {1, 1}, {2, 1}, {3, 2}, {4, 2}, {5, 3}});
}

SR_TEST(wire_line_degenerate_segment_writes_exactly_one_pixel) {
    Canvas c{kN, kN};
    sr::strokeLine(c.rt.color, c.rt.depth, seg(5, 5, 5, 5), kInk, false);
    expectInk(c.rt.color, {{5, 5}});

    // 整数坐标已经相等，再加一组带小数的：证明"退化"是**取整后**重合，而不是浮点相等。
    Canvas d{kN, kN};
    sr::strokeLine(d.rt.color, d.rt.depth, seg(5.4f, 5.4f, 5.4f, 5.4f), kInk, false);
    expectInk(d.rt.color, {{5, 5}});

    // 取整方式必须是四舍五入而不是截断：(int) 会把 5.6 拽回第 5 列。
    // 落点 6 是跑出来的（截断变异在此断言上报 actual==5），不是猜的。
    Canvas e{kN, kN};
    sr::strokeLine(e.rt.color, e.rt.depth, seg(5.6f, 5.6f, 5.6f, 5.6f), kInk, false);
    expectInk(e.rt.color, {{6, 6}});
}

SR_TEST(wire_line_clips_out_of_range_without_writing_neighbours) {
    Canvas c{kN, kN};
    sr::strokeLine(c.rt.color, c.rt.depth, seg(-10, 3, 20, 3), kInk, false);
    // 两端都在盒外、中间穿过：只有 x ∈ [0,15] 的第 3 行该上墨，越界点由 writePacked 静默丢弃。
    std::vector<std::pair<int, int>> want;
    for (int x = 0; x < kN; ++x) want.emplace_back(x, 3);
    expectInk(c.rt.color, want);
    // 手算过落点再写断言（M7.0 的教训）：丢了边界检查时 -10 与 20 两个点按
    // y*pitch/4 + x = 3*16-10 = 38、3*16+20 = 68 求值，**仍在已分配的 256 个像素里**，
    // 分别落到 (6,2) 与 (4,4)。于是下面这两行全 0 是断言级证据，不是 UB 崩溃。
    for (int x = 0; x < kN; ++x) {
        SR_ASSERT_EQ(c.rt.color.readPacked(x, 2), 0u);
        SR_ASSERT_EQ(c.rt.color.readPacked(x, 4), 0u);
    }
}

SR_TEST(wire_line_never_writes_depth_and_honours_the_hidden_line_test) {
    Canvas c{kN, kN};
    // 第 3 行第 2 列比线深（0.5）更**近** ⇒ hidden-line 必须拒掉这一格；其余留 1.0（最远）。
    c.rt.depth.write(2, 3, 0.2f);
    sr::strokeLine(c.rt.color, c.rt.depth, seg(0, 3, 4, 3), kInk, true);
    expectInk(c.rt.color, {{0, 3}, {1, 3}, {3, 3}, {4, 3}});

    // bias 的两个锚，各写一格，把 bias 的**下界与上界**都钉住：
    //   (1,3) 表面比线深近半个 bias（数学上"同一平面、浮点算歪了一点"）⇒ 必须画得出，
    //          这一格是去掉 `+ kWireDepthBias` 变异的杀手；
    //   (3,3) 表面比线深近 10 个 bias（真的挡在前面）⇒ 必须仍然拒，
    //          这一格是 bias 被放大（1e-4 → 1e-2）变异的杀手。
    // 不能拿"深度正好相等"当锚——比较用的是非严格 <=，去掉 bias 后相等照样通过，
    // 那条断言永远杀不掉这个变异。
    // 方向别搞反：判定是 `线深 <= 缓冲深度 + bias`，缓冲值**更大**意味着表面在线的后面
    // ⇒ 线可见 ⇒ 画得出；所以"必须拒"的那一格里缓冲值必须比线深**小**。
    c.rt.color.clear(0u);
    c.rt.depth.write(1, 3, 0.5f - 5e-5f);
    c.rt.depth.write(3, 3, 0.5f - 1e-3f);
    sr::strokeLine(c.rt.color, c.rt.depth, seg(0, 3, 4, 3), kInk, true);
    expectInk(c.rt.color, {{0, 3}, {1, 3}, {4, 3}});

    // 同一份深度、同一条线，只是不比深度 ⇒ 五点全上。
    // 与上面两半各自独立，"忘了读深度"与"读了但方向反"才分得开。
    c.rt.color.clear(0u);
    sr::strokeLine(c.rt.color, c.rt.depth, seg(0, 3, 4, 3), kInk, false);
    expectInk(c.rt.color, {{0, 3}, {1, 3}, {2, 3}, {3, 3}, {4, 3}});

    // **只写 color，绝不写 depth**：描边发生在帧末 sink 之后，写深度会让后画的线遮住先画的线。
    SR_ASSERT_NEAR(c.rt.depth.read(0, 3), 1.0f, 1e-6f);
    SR_ASSERT_NEAR(c.rt.depth.read(2, 3), 0.2f, 1e-6f);
    SR_ASSERT_NEAR(c.rt.depth.read(3, 3), 0.5f - 1e-3f, 1e-6f);
}

// ===================== M7.2：延迟描边（收集 + 帧末 strokeWireframe） =====================

SR_TEST(collecting_edges_changes_no_pixel_at_all) {
    // 反目标 #4 在 core 侧的锚：收集这件事本身对画面**零影响**——线的成本只在帧末描边
    // 那一次遍历里；W1 的正确性理由（共边被啃、sink 覆写）由下面两条 survive 用例钉。
    // 只断"指针没被改"证明不了任何东西，所以两遍跑完之后逐像素比颜色缓冲。
    Canvas c{kBig, kBig};
    const sr::Mesh m = redTriangle32();
    sr::BackendA backend;

    auto st = wireState(c);
    SR_ASSERT(c.rt.wireframe == nullptr);   // 第一遍：关闭形态（指针本身就是开关）
    backend.drawRange(m, st, 0, 3);
    std::vector<uint32_t> baseline;
    baseline.reserve(static_cast<size_t>(kBig) * kBig);
    for (int y = 0; y < kBig; ++y) {
        for (int x = 0; x < kBig; ++x) baseline.push_back(c.rt.color.readPacked(x, y));
    }
    // 基线自身有内容，否则"两遍相等"可能是"整张画布全空"的空洞。
    SR_ASSERT_EQ(c.rt.color.readPacked(16, 20), kRed);

    c.rt.color.clear(0u);
    c.rt.depth.clear(1.0f);
    sr::WireframeBuffer buf;
    c.rt.wireframe = &buf;
    backend.drawRange(m, st, 0, 3);   // 同一个 st、同一条 drawRange，只多接了缓冲
    for (int y = 0; y < kBig; ++y) {
        for (int x = 0; x < kBig; ++x) {
            SR_ASSERT_EQ(baseline[static_cast<size_t>(y) * kBig + x],
                         c.rt.color.readPacked(x, y));
        }
    }
    SR_ASSERT_EQ(static_cast<long long>(buf.size()), 3);   // 收集确实发生了，却一个像素没动
}

SR_TEST(collect_polygon_edges_returns_the_outline_not_the_fan_spokes) {
    // 四边形（模拟被裁出近平面的三角形，n=4）：轮廓与扇形辐条只在 n>3 时可测
    // ——三角形上两者恰好重合，别用三角形凑数。顶点按裁剪输出的约定给齐 4 个。
    const sr::ClipVertex q[4] = {
        {{-0.25f, 0.50f, 0.5f, 1.0f}, {}},
        {{ 0.50f, 0.50f, 0.4f, 1.0f}, {}},
        {{ 0.75f, -0.75f, 0.3f, 1.0f}, {}},
        {{-0.75f, -0.50f, 0.6f, 1.0f}, {}},
    };
    sr::Viewport vp;
    vp.width = 16;
    vp.height = 16;
    sr::WireframeBuffer buf;
    sr::collectPolygonEdges(q, 4, vp, buf);
    SR_ASSERT_EQ(static_cast<long long>(buf.size()), 4);
    // harness 的断言非致命；size 不符时不得继续下标 segs[3]（调试迭代器会 abort，
    // 把同一次运行后面的用例全吞掉——M7.2 评审 Minor #5）。
    if (buf.size() != 4) return;
    // 投影落点：v0(6,4) v1(12,4) v2(14,14) v3(2,12)。四条边必须恰是轮廓 (0,1)(1,2)(2,3)(3,0)，
    // 顺序也钉住：闭合边 (3,0) 缺席（变异"去掉闭合边"）与辐条冒充轮廓都在此变红。
    expectSeg(buf.segs[0], 6, 4, 0.75, 12, 4, 0.70);
    expectSeg(buf.segs[1], 12, 4, 0.70, 14, 14, 0.65);
    expectSeg(buf.segs[2], 14, 14, 0.65, 2, 12, 0.80);
    expectSeg(buf.segs[3], 2, 12, 0.80, 6, 4, 0.75);
    // 扇形辐条 (0,2) 是 (6,4)->(14,14)：缓冲里一条都不许长成这样。
    for (const sr::WireSegment& s : buf.segs) {
        SR_ASSERT(!(std::abs(s.x0 - 6.0f) < 1e-4f && std::abs(s.y0 - 4.0f) < 1e-4f &&
                   std::abs(s.x1 - 14.0f) < 1e-4f && std::abs(s.y1 - 14.0f) < 1e-4f));
    }
}

SR_TEST(collect_polygon_edges_drops_edges_wholly_outside_one_side) {
    // vp 16×16；投影落点 V0(-3,20) V1(-6,24) V2(2,26) V3(8,10)（凸四边形，顶点按环序）。
    // 平凡剔除挡的是"整条边在同一侧之外"的巨型线段——不挡的话一条 x=-1e7 的边会把一帧拖成
    // 几十万次空步进。跨边界的边必须留下：它在画布内的部分是真看得见的。
    const sr::ClipVertex q[4] = {
        {{-1.375f, -1.50f, 0.5f, 1.0f}, {}},
        {{-1.750f, -2.00f, 0.5f, 1.0f}, {}},
        {{-0.750f, -2.25f, 0.5f, 1.0f}, {}},
        {{ 0.000f, -0.25f, 0.5f, 1.0f}, {}},
    };
    sr::Viewport vp;
    vp.width = 16;
    vp.height = 16;
    sr::WireframeBuffer buf;
    sr::collectPolygonEdges(q, 4, vp, buf);
    // V0-V1 两端都 x<0 ⇒ 剔；V1-V2 两端都 y>16 ⇒ 剔（"同一侧"判据的另一侧）；
    // V2-V3、V3-V0 跨边界 ⇒ 留，且仍按轮廓顺序。
    SR_ASSERT_EQ(static_cast<long long>(buf.size()), 2);
    expectSeg(buf.segs[0], 2, 26, 0.75, 8, 10, 0.75);
    expectSeg(buf.segs[1], 8, 10, 0.75, -3, 20, 0.75);
}

SR_TEST(wireframe_triangle_has_three_edges_after_one_drawRange) {
    // 接线的端到端证据：drawRange 里那一个 collectPolygonEdges 调用真的读 clipped/n/vp
    // 并写进 RenderTarget::wireframe 指向的缓冲。
    Canvas c{kBig, kBig};
    sr::WireframeBuffer buf;
    c.rt.wireframe = &buf;
    const sr::Mesh m = redTriangle32();
    auto st = wireState(c);
    sr::BackendA backend;
    backend.drawRange(m, st, 0, 3);
    SR_ASSERT_EQ(static_cast<long long>(buf.size()), 3);
    // 边 0 = 轮廓边 (v0,v1)。坐标是投影后的**屏幕**值（clip 原值是 -0.5/0.75，另一量级），
    // 深度 0.75 = ndcZ*0.5+0.5 ⇒ 证明进缓冲的确实是 vp.project(clipped[k])。
    expectSeg(buf.segs[0], 8, 4, 0.75, 16, 28, 0.75);
    expectSeg(buf.segs[1], 16, 28, 0.75, 24, 4, 0.75);
    expectSeg(buf.segs[2], 24, 4, 0.75, 8, 4, 0.75);
}

SR_TEST(wireframe_shared_edge_survives_the_triangle_drawn_after_it) {
    // 共边情形的"描两遍无害"锚：红绿两片共享 x=8 这条边，各收一次 ⇒ 帧末各描一遍；
    // 因 strokeLine 入口按 (y,x) 规范化（M7.1），两遍落在完全相同的像素上，同色覆写
    // 幂等，边仍是完整一条。**本夹具不钉"啃边"**：共边时后画的绿片自己也会重描这条
    // 边，就地描边同样补得回来；真正的擦除者是**不共边**的后画三角形，那条锚在
    // wireframe_edge_survives_a_later_non_adjacent_overlap（设计 §4.1 原句"共享边 ⇒
    // 虚线"的机制陈述有误，已由 fc521c1 修正；变异 #4 在那条用例上以最终像素断言见血）。
    Canvas c{kN, kN};
    sr::Mesh m;
    // 红 [A,C,B]、绿 [B,C,D]（屏幕像素 A(2,2) B(8,2) C(8,13) D(14,2)；NDC CCW ⇒ 正面）。
    m.positions = {{-0.75f, 0.75f, 0.5f}, {0.0f, -0.625f, 0.5f}, {0.0f, 0.75f, 0.5f},
                   {0.0f, 0.75f, 0.5f}, {0.0f, -0.625f, 0.5f}, {0.75f, 0.75f, 0.5f}};
    m.colors = {{1, 0, 0, 1}, {1, 0, 0, 1}, {1, 0, 0, 1},
                {0, 1, 0, 1}, {0, 1, 0, 1}, {0, 1, 0, 1}};
    m.indices = {0, 1, 2, 3, 4, 5};
    sr::WireframeBuffer buf;
    c.rt.wireframe = &buf;
    auto st = wireState(c);
    sr::BackendA backend;
    backend.drawRange(m, st, 0, 6);
    // 共享边被相邻两个三角形各收一次 ⇒ 6 条。**不去重是已裁定的设计**：strokeLine 在
    // 入口按 (y,x) 规范化、与绕向无关（M7.1），重复描边落在完全相同的像素上。
    // 将来若有人"优化"成去重，这条断言会红——那时该重读 M7.1 的裁定而不是改测试。
    SR_ASSERT_EQ(static_cast<long long>(buf.size()), 6);
    // 夹具的牙齿：共享边像素 (8,5) 在描边前已是绿填充 ⇒ 后画者的覆盖确实落在这条边上
    //（覆盖关系证据；"若先描后被覆盖会怎样"的擦除后果由不共边那条用例的变异实测钉）。
    SR_ASSERT_EQ(c.rt.color.readPacked(8, 5), kGreen);
    SR_ASSERT_EQ(c.rt.color.readPacked(6, 8), kRed);   // 红也确实画了（两遍都进了管线）
    sr::strokeWireframe(c.rt, buf, kInk);
    for (int y = 2; y <= 13; ++y) SR_ASSERT_EQ(c.rt.color.readPacked(8, y), kInk);
    SR_ASSERT_EQ(c.rt.color.readPacked(5, 2), kInk);    // 红侧水平上沿
    SR_ASSERT_EQ(c.rt.color.readPacked(11, 2), kInk);   // 绿侧水平上沿
}

SR_TEST(wireframe_edge_survives_a_later_non_adjacent_overlap) {
    // Review Focus 2 的正锚（设计 §4.1 修正版）：啃掉就地描边的是**不共边**的后画三角形
    // ——它的填充盖住边中段，而它自己的轮廓不含这条边、补不回被擦的像素。
    // A(红)：屏幕 (2,2)(5,7)(12,7)，clip z=0 ⇒ 面深 0.5；水平底边在行 7，像素中心 7.5
    //   全部在 A 覆盖之外 ⇒ A 的填充从不写这些格，只有描边写得到。
    // C(绿)：屏幕 (2,13)(14,13)(8,5)，clip z=0.4 ⇒ 面深 0.7，比 A 远 ⇒ 盖不掉 A 的填充，
    //   但行 7 的列 6..9（中心 (6.5..9.5,7.5)）在 C 内部 ⇒ 就地描边时这几格的红墨被
    //   C 的填充抹成绿，而 C 的轮廓只把列 6、10 描回来——列 7..9 留白，线断成三截。
    //   C 与 A 不共边、C 的边界不与行 7 重合，这就是"不共边的后续覆盖"本身。
    Canvas c{kN, kN};
    sr::Mesh m;
    m.positions = {{-0.75f,  0.75f,  0.0f}, {-0.375f, 0.125f, 0.0f}, {0.5f,  0.125f, 0.0f},
                   {-0.75f, -0.625f, 0.4f}, { 0.75f, -0.625f, 0.4f}, {0.0f,  0.375f, 0.4f}};
    m.colors = {{1, 0, 0, 1}, {1, 0, 0, 1}, {1, 0, 0, 1},
                {0, 1, 0, 1}, {0, 1, 0, 1}, {0, 1, 0, 1}};
    m.indices = {0, 1, 2, 3, 4, 5};   // 先 A 后 C，同一个 drawRange
    sr::WireframeBuffer buf;
    c.rt.wireframe = &buf;
    auto st = wireState(c);
    sr::BackendA backend;
    backend.drawRange(m, st, 0, 6);
    SR_ASSERT_EQ(static_cast<long long>(buf.size()), 6);
    // 夹具的牙齿：行 7 中段在描边前已是 C 的绿填充（A 的红从未到过这一行）。
    SR_ASSERT_EQ(c.rt.color.readPacked(8, 7), kGreen);
    SR_ASSERT_EQ(c.rt.color.readPacked(5, 6), kRed);   // A 的填充活着（C 比它远，遮不掉）
    sr::strokeWireframe(c.rt, buf, kInk);
    // 延迟描边在所有填充之后：A 的整条底边逐格回到线色。边深 0.5 < C 面深 0.7 ⇒
    // hidden-line 放行（边本来就在 C 前方，该看见）。
    for (int x = 5; x <= 12; ++x) SR_ASSERT_EQ(c.rt.color.readPacked(x, 7), kInk);
}

SR_TEST(wireframe_strokes_survive_the_depth_sink_when_applied_after_it) {
    // Review Focus 1：描边必须在 sink **之后**。正确帧序写进断言；错误的"先描后 present"
    // 作为对照断言也写进本测试——否则将来有人把描边提前而无人察觉。
    const sr::Mesh m = redTriangle32();
    sr::BackendA backend;
    sr::DebugViewSink sink;
    sink.view = sr::DebugViewSink::View::Depth;   // depthNear/depthFar 默认 [0,1]：整屏按深度重写颜色

    Canvas good{kBig, kBig};
    sr::WireframeBuffer gbuf;
    good.rt.wireframe = &gbuf;
    auto gst = wireState(good);
    backend.drawRange(m, gst, 0, 3);
    sink.present(good.rt);            // 先 sink……
    sr::strokeWireframe(good.rt, gbuf, kInk);   // ……后描边（§4.1 Q1 裁定的帧序）
    for (int x = 8; x <= 24; ++x) SR_ASSERT_EQ(good.rt.color.readPacked(x, 4), kInk);
    // present 真的覆写过：三角形内部已不是填充红（是深度灰），否则上面几条形同虚设。
    SR_ASSERT(good.rt.color.readPacked(16, 20) != kRed);

    // 对照：顺序反过来——先描边再 present(Depth)。这时线色会被整屏重写覆掉。
    // 这条断言（描上墨 → 被覆写 → 不再是墨色）是"提前描边"的显式证人。
    Canvas bad{kBig, kBig};
    sr::WireframeBuffer bbuf;
    bad.rt.wireframe = &bbuf;
    auto bst = wireState(bad);
    backend.drawRange(m, bst, 0, 3);
    sr::strokeWireframe(bad.rt, bbuf, kInk);
    for (int x = 8; x <= 24; ++x) SR_ASSERT_EQ(bad.rt.color.readPacked(x, 4), kInk);   // 此刻还在
    sink.present(bad.rt);
    for (int x = 8; x <= 24; ++x) SR_ASSERT(bad.rt.color.readPacked(x, 4) != kInk);    // 被 sink 抹掉了
}

SR_TEST(wireframe_coincident_edge_survives_the_bias) {
    // hidden-line 两侧的第一条：边深度与它所贴的面**数学同深**。两条路径各算一遍、
    // 浮点差 ulp（填充走平面方程在像素中心的值，描边走端点沿屏幕直线的内插），
    // 同深（含 ±ulp）必须放行；真藏在后面（+0.01）必须拒——另一半在下一条用例，
    // 两条合起来钉住 bias 的**上界**。下界锚（"差半个 bias 仍放、差 10 个 bias 必拒"）
    // 由 M7.1 的 wire_line_never_writes_depth_and_honours_the_hidden_line_test 逐格钉死，
    // 这里不重复声称本对能杀 bias=0。
    Canvas c{kBig, kBig};
    sr::WireframeBuffer buf;
    c.rt.wireframe = &buf;
    const sr::Mesh m = redTriangle32();
    auto st = wireState(c);
    sr::BackendA backend;
    backend.drawRange(m, st, 0, 3);
    sr::strokeWireframe(c.rt, buf, kInk);
    // 上沿水平边在填充**内部**的那一段（行 4、列 9..22 的像素中心都在三角形内）：
    // 存的是平面方程算出的 ~0.75，线与面同深 ⇒ 必须逐格画得出。
    for (int x = 9; x <= 22; ++x) SR_ASSERT_EQ(c.rt.color.readPacked(x, 4), kInk);
    // 描边只写线像素：内部填充不动（也只不写深度——这条由 M7.1 的同名契约测试钉）。
    SR_ASSERT_EQ(c.rt.color.readPacked(16, 20), kRed);
}

SR_TEST(wireframe_edge_behind_the_surface_is_culled) {
    // 同一条轮廓边、同一个面，只是深度 +0.01 ⇒ 它藏在面后面，hidden-line 必须拒。
    Canvas c{kBig, kBig};
    sr::WireframeBuffer buf;
    c.rt.wireframe = &buf;
    const sr::Mesh m = redTriangle32();
    auto st = wireState(c);
    sr::BackendA backend;
    backend.drawRange(m, st, 0, 3);
    // 夹具的牙齿：行 4 中段确实被填充覆盖过（深度已写到 ~0.75）。
    SR_ASSERT_EQ(c.rt.color.readPacked(15, 4), kRed);
    for (sr::WireSegment& s : buf.segs) {
        s.d0 += 0.01f;
        s.d1 += 0.01f;
    }
    sr::strokeWireframe(c.rt, buf, kInk);
    for (int x = 9; x <= 22; ++x) SR_ASSERT(c.rt.color.readPacked(x, 4) != kInk);
    // 面外的线段部分（未覆盖像素深度 1.0）仍该描上——证明"拒"来自深度比较，
    // 而不是描边 API 整个没跑。
    SR_ASSERT(!inked(c.rt.color, kInk, kBig, kBig).empty());
}

// ============ M8.0（Task 0.2）：whollyOutside 挪进视口局部坐标 + 四侧/防御用例 ============
//
// 背景：M7 收口时记了两条账——① 旧剔除判据剔的是绝对 [0,width]/[0,height]，忽略 Viewport::x/y
// 偏移（notes ⑥.3）；② 四侧判据今天只测两侧、防御分支一条用例都没有（「开工前」#2）。两件事必须
// 一起补，否则"届时不补用例，就是给只测一半的剔除层改判据"。今天没有任何调用点给 Viewport 传非零
// 偏移（fromColorTarget 只填 width/height），所以修复在现有全部场景下必须逐字节等价（见 md5 锚）。
//
// 下面每条用例都用带偏移的**非方形**视口：方形或零偏移在 x↔y 对调下不变，会把 x/y 两套判据写成同
// 一个仍全绿——本仓库已抓过 6 次这种"夹具在对称操作下不变"的假测试。四侧用例的每一侧还必须只有那一
// 侧能触发（否则"只测两侧"的老毛病换个形式复现），所以逐条钉住"留下的是哪几条边"而不止数条数。

SR_TEST(collect_polygon_edges_drops_edges_wholly_outside_each_of_the_four_sides) {
    // 视口 vp.x=8,y=6,width=16,height=12 ⇒ 可见矩形 x∈[8,24]、y∈[6,18]。凸八边形=方盒
    // [6,26]×[3,21] 切四角，先按屏幕坐标设计再按 project 逆算成 clip：
    //   screenX = vp.x + (ndcX*0.5+0.5)*vp.width = 16 + 8*ndcX ⇒ ndcX = (screenX-16)/8
    //   screenY = vp.y + (1-(ndcY*0.5+0.5))*vp.height = 12 - 6*ndcY ⇒ ndcY = (12-screenY)/6
    // 全部 ndc ∈ {0, ±0.5, ±1.25, ±1.5} ⇒ 投影回整数屏幕坐标、无浮点毛刺（数字是跑出来的，非猜）。
    const sr::ClipVertex q[8] = {
        {{-0.50f,  1.50f, 0.0f, 1.0f}, {}},   // A 屏幕(12, 3)
        {{ 1.00f,  1.50f, 0.0f, 1.0f}, {}},   // B 屏幕(24, 3) ← x 恰落在 hi_x=24，钉住严格 ">"（>= 会误剔 BC）
        {{ 1.25f,  0.50f, 0.0f, 1.0f}, {}},   // C 屏幕(26, 9)
        {{ 1.25f, -0.50f, 0.0f, 1.0f}, {}},   // D 屏幕(26,15)
        {{ 0.50f, -1.50f, 0.0f, 1.0f}, {}},   // E 屏幕(20,21)
        {{-0.50f, -1.50f, 0.0f, 1.0f}, {}},   // F 屏幕(12,21)
        {{-1.25f, -0.50f, 0.0f, 1.0f}, {}},   // G 屏幕( 6,15)
        {{-1.25f,  0.50f, 0.0f, 1.0f}, {}},   // H 屏幕( 6, 9)
    };
    sr::Viewport vp;
    vp.x = 8; vp.y = 6; vp.width = 16; vp.height = 12;
    sr::WireframeBuffer buf;
    sr::collectPolygonEdges(q, 8, vp, buf);
    // 四条裁剪边各只被一侧剔：AB(两端 y=3<6 ⇒ 仅上)、CD(两端 x=26>24 ⇒ 仅右)、
    // EF(两端 y=21>18 ⇒ 仅下)、GH(两端 x=6<8 ⇒ 仅左)。留下的四条对角里，DE/FG/HA 各真跨入
    // 可见矩形；但 BC (24,3)->(26,9) **从不跨入**：它的 x 全程 ∈[24,26] 都 ≥ hiX=24（矩形只到 x<24），
    // 哪怕 C 端 y=9 已落进 [6,18]，那一刻 x=26 仍在带外 ⇒ 线上没有同时满足 x∈[8,24] 且 y∈[6,18] 的点。
    // 它被留是逐轴半平面判据的**保守结果**：x 上只有 C 端 26>24、B 端 24 严格 >24 不成立，凑不齐"两端
    // 都 >hi"；y 上 B 端 3<6 但 C 端 9 不 <6，也凑不齐"两端都 <lo" ⇒ 两侧判据都不命中，交给 strokeLine
    // 的 writePacked 目标边界去丢。"角外的对角边不剔"是刻意的保守性，不是遗漏。
    // 旧绝对判据 [0,16]×[0,12]：BC/DE 因两端 x>16 被**右侧**误剔、FG 因两端 y(21,15)>12 被**下侧**
    // 误剔，同时 AB(3 不小于绝对 0)与 GH(6 不小于绝对 0)反而漏剔 ⇒ 本条此刻红（旧 size 3≠4）。
    SR_ASSERT_EQ(static_cast<long long>(buf.size()), 4);
    // 条数一旦不对就别再按索引取边：MSVC 的 vector::operator[] 越界会 abort 掉整个 --only 运行，
    // 把"红在哪条断言"的证据连同后面的用例一起吞掉。条数对才逐条钉内容。
    if (buf.size() != 4) return;
    // 逐条钉坐标（不止条数）：删任一侧判据 → 恰好那条裁剪边复活 → 条数与内容同时变红；
    // 而八边形在 x↔y 对调下条数不变，只有坐标能揭穿"把 x 判据与 y 判据写反"这种变异。
    expectSeg(buf.segs[0], 24, 3, 0.5, 26, 9, 0.5);    // BC
    expectSeg(buf.segs[1], 26, 15, 0.5, 20, 21, 0.5);  // DE
    expectSeg(buf.segs[2], 12, 21, 0.5, 6, 15, 0.5);   // FG
    expectSeg(buf.segs[3], 6, 9, 0.5, 12, 3, 0.5);     // HA
}

SR_TEST(collect_polygon_edges_keeps_edges_touching_the_viewport_bounds_exactly) {
    // R-P13：既有两套用例都没喂 n == kMaxClippedVerts 的合法多边形，也没有 `<lo` 严格方向的独立
    // 锚——四侧用例的 BC 只压了 hiX（"恰好 = hi 不剔"），lo 侧没有对应锚。两类变异因此杀不掉：
    // ① 上界守卫从 `n > kMax` 收紧成 `n >= kMax`（过度防御、悄悄少收一个合法十边形）；
    // ② `<lo` 放宽成 `<=lo`（恰在边界上的边被误剔）。本用例给这两类各一条独立断言。
    //
    // 视口 vp.x=8,y=6,width=16,height=12 ⇒ 可见矩形 [8,24]×[6,18]（同四侧用例视口）。凸十边形顶点
    // 全部落在矩形**内或边界上**（无顶点 <8 或 >24、无顶点 <6 或 >18），四条边**贴着**矩形的四条边
    // （两端点同 = 边界值）：顶 P1-P2 两端 y==6=loY、右 P4-P5 两端 x==24=hiX、底 P6-P7 两端
    // y==18=hiY、左 P9-P10 两端 x==8=loX。当前判据严格 `<lo` / `>hi` ⇒ 这 4 条贴边边**都不**被剔、
    // 全部 10 条边都留下。（严格方向被任一"顺手修正"就掉边：`n >= kMax` 会整条拒绝、`<=lo` 会误剔
    // 顶+左两条 flat 边。）
    // 屏幕→clip 换算：ndcX=(sx-16)/8、ndcY=(12-sy)/6；取 sx∈{8,9,...,24} 与 sy∈{6,7,...,18} 的整数格
    // ⇒ 屏幕坐标可精确到 1e-5 内断言（数字跑过一遍核对，非猜）。
    const sr::ClipVertex q[10] = {
        {{-0.500f,  1.000f,     0.0f, 1.0f}, {}},   // P1  屏幕(12, 6)  顶 flat 起点
        {{ 0.500f,  1.000f,     0.0f, 1.0f}, {}},   // P2  屏幕(20, 6)  顶 flat 终点（两端 y==6=loY）
        {{ 0.875f,  0.8333333f, 0.0f, 1.0f}, {}},   // P3  屏幕(23, 7)  角切
        {{ 1.000f,  0.500f,     0.0f, 1.0f}, {}},   // P4  屏幕(24, 9)  右 flat 起点
        {{ 1.000f, -0.500f,     0.0f, 1.0f}, {}},   // P5  屏幕(24,15)  右 flat 终点（两端 x==24=hiX）
        {{ 0.500f, -1.000f,     0.0f, 1.0f}, {}},   // P6  屏幕(20,18)  底 flat 起点
        {{-0.500f, -1.000f,     0.0f, 1.0f}, {}},   // P7  屏幕(12,18)  底 flat 终点（两端 y==18=hiY）
        {{-0.875f,-0.8333333f,  0.0f, 1.0f}, {}},   // P8  屏幕( 9,17)  角切
        {{-1.000f, -0.500f,     0.0f, 1.0f}, {}},   // P9  屏幕( 8,15)  左 flat 起点
        {{-1.000f,  0.500f,     0.0f, 1.0f}, {}},   // P10 屏幕( 8, 9)  左 flat 终点（两端 x==8=loX）
    };
    sr::Viewport vp;
    vp.x = 8; vp.y = 6; vp.width = 16; vp.height = 12;
    sr::WireframeBuffer buf;
    sr::collectPolygonEdges(q, sr::kMaxClippedVerts, vp, buf);   // 显式 n == kMax：钉上界严格 ">"
    // 十条边全留：任何一条被剔 ⇒ 边界方向被"顺手修正"过；n==kMax 被整条拒 ⇒ 上界守卫被收紧成 ">="。
    SR_ASSERT_EQ(static_cast<long long>(buf.size()), 10);
    if (buf.size() != 10) return;   // 条数不对就不再索引，同本文件另两处护栏的注释
    // 逐条钉住四条贴边边（按循环序 k=0..9，第 k 条边连接 q[k] 与 q[(k+1)%n]）：
    //   segs[0] = P1-P2（顶 flat，两端 y==6=loY）—— `<lo` 严格性在 y 上的独立锚；
    //   segs[3] = P4-P5（右 flat，两端 x==24=hiX）—— 与四侧用例 BC 各按不同视口独立钉 hi 侧；
    //   segs[5] = P6-P7（底 flat，两端 y==18=hiY）；
    //   segs[8] = P9-P10（左 flat，两端 x==8=loX）—— `<lo` 严格性在 x 上的独立锚（与顶侧各一根轴）。
    expectSeg(buf.segs[0], 12, 6, 0.5, 20, 6, 0.5);      // 顶 flat
    expectSeg(buf.segs[3], 24, 9, 0.5, 24, 15, 0.5);     // 右 flat
    expectSeg(buf.segs[5], 20, 18, 0.5, 12, 18, 0.5);    // 底 flat
    expectSeg(buf.segs[8], 8, 15, 0.5, 8, 9, 0.5);       // 左 flat
}

SR_TEST(collect_polygon_edges_honours_the_viewport_origin_offset) {
    // 一条"零偏移会留、带偏移必须剔"的干净证人：两端 x=4 落在 [0, vp.x=8)。
    // 旧绝对判据看 x<0 ⇒ 4 不小于 0 ⇒ 保留；视口局部判据看 x<vp.x=8 ⇒ 两端都 <8 ⇒ 剔除。
    // 与四侧用例分开的价值：这里新旧只差这一条边的去留，红/绿一目了然（旧判据 size 3、新 size 2）。
    const sr::ClipVertex q[3] = {
        {{-1.50f,  0.50f, 0.0f, 1.0f}, {}},   // P0 屏幕( 4, 9)
        {{-1.50f, -0.50f, 0.0f, 1.0f}, {}},   // P1 屏幕( 4,15)
        {{ 0.50f,  0.00f, 0.0f, 1.0f}, {}},   // P2 屏幕(20,12)
    };
    sr::Viewport vp;
    vp.x = 8; vp.y = 6; vp.width = 16; vp.height = 12;
    sr::WireframeBuffer buf;
    sr::collectPolygonEdges(q, 3, vp, buf);
    // P0-P1 两端 x=4<8 ⇒ 剔（且 y∈[6,18] ⇒ 只被左侧剔）；P1-P2、P2-P0 跨入可见矩形 ⇒ 留。
    SR_ASSERT_EQ(static_cast<long long>(buf.size()), 2);
    if (buf.size() != 2) return;   // 同上：条数不对时不越界索引
    expectSeg(buf.segs[0], 4, 15, 0.5, 20, 12, 0.5);   // P1-P2
    expectSeg(buf.segs[1], 20, 12, 0.5, 4, 9, 0.5);    // P2-P0
}

SR_TEST(collect_polygon_edges_rejects_polygons_with_fewer_than_three_vertices) {
    // 契约（wireframe.h:59）：裁剪输出只会是 0 或 3..kMaxClippedVerts，n<3 是上游违约，本函数
    // 必须整条不收集，而不是按下标配对去读 clipped[越界/取模出的非法邻居]。给一张 3 顶点有效数组，
    // 只用前 0/1/2 个调用——守卫在时 size 恒 0；把守卫删掉，n=1 会配出退化边、n=2 配出两条边 ⇒
    // 断言级红（都在数组容量内、不越界，故为"多收边"而非崩溃）。
    const sr::ClipVertex q[3] = {
        {{-0.50f,  0.50f, 0.0f, 1.0f}, {}},
        {{ 0.50f,  0.50f, 0.0f, 1.0f}, {}},
        {{ 0.00f, -0.50f, 0.0f, 1.0f}, {}},
    };
    sr::Viewport vp;
    vp.x = 8; vp.y = 6; vp.width = 16; vp.height = 12;
    for (int n = 0; n < 3; ++n) {
        sr::WireframeBuffer buf;
        sr::collectPolygonEdges(q, n, vp, buf);
        SR_ASSERT_EQ(static_cast<long long>(buf.size()), 0);
    }
}

SR_TEST(collect_polygon_edges_rejects_polygons_above_kMaxClippedVerts) {
    // 上界防御（wireframe.h:60）：n 超过 kMaxClippedVerts 时函数体按下标写的定容数组会越界——
    // 宁可整条不收集。夹具备满 kMaxClippedVerts+1 个**有效**顶点（读侧不越界）。实现侧 sv 特意留
    // 了一格哨兵（kMaxClippedVerts + 1），所以"守卫被删"时 n=11 的投影写落在**已分配内存**里 ⇒
    // 后果确定是"多收 kMax+1 条边"，Debug 与 Release 两配置都拿到**确定性断言红**（size==0 变 11），
    // 不再是越界 UB / RTC 报栈腐蚀（见 task-0.2-report.md「修复轮 1」变异②）。哨兵只为让违约可被
    // 断言证伪而存在——守卫本身不许删、不许放宽（n>kMaxClippedVerts 是上游违约）。
    constexpr int k = sr::kMaxClippedVerts + 1;   // 11
    sr::ClipVertex q[k];
    for (int i = 0; i < k; ++i) q[i] = sr::ClipVertex{{0.0f, 0.0f, 0.0f, 1.0f}, {}};
    sr::Viewport vp;
    vp.x = 8; vp.y = 6; vp.width = 16; vp.height = 12;
    sr::WireframeBuffer buf;
    sr::collectPolygonEdges(q, k, vp, buf);
    SR_ASSERT_EQ(static_cast<long long>(buf.size()), 0);
}
