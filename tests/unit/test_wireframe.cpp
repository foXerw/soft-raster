#include "render/wireframe.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

#include "harness.h"
#include "math/vec.h"
#include "render/color.h"
#include "test_util.h"

namespace {

constexpr int kN = 16;
const uint32_t kInk = 0xFF123456u;

// 把画布上所有等于 want 的像素坐标收集出来。断言写成"像素集合"而不是"第几个像素"，
// 因为步进顺序不是接口的一部分（断顺序会让一个正确的镜像实现假红）。
std::vector<std::pair<int, int>> inked(const sr::ColorTarget& c, uint32_t want) {
    std::vector<std::pair<int, int>> out;
    for (int y = 0; y < kN; ++y) {
        for (int x = 0; x < kN; ++x) {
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
