#include "render/sink.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "harness.h"
#include "render/color.h"
#include "test_util.h"

SR_TEST(depth_view_maps_near_to_bright_and_far_to_dark) {
    // 方向必须显式决定并 pin 住：读深度图时"亮=近"还是"亮=远"决定了你能不能一眼看出 bug。
    // 约定：近 = 白，远 = 黑（与 depth 数值相反，因为 1.0 是"最远"）。
    Canvas c{4, 4};
    c.rt.depth.clear(1.0f);
    c.rt.depth.write(0, 0, 0.0f);
    c.rt.depth.write(3, 3, 1.0f);
    sr::DebugViewSink sink;
    sink.view = sr::DebugViewSink::View::Depth;
    sink.depthNear = 0.0f;
    sink.depthFar = 1.0f;
    sink.present(c.rt);

    const uint32_t nearPix = c.rt.color.readPacked(0, 0);
    const uint32_t farPix = c.rt.color.readPacked(3, 3);
    SR_ASSERT_EQ(nearPix & 0xFF, 255u);          // 近：全亮
    SR_ASSERT_EQ(farPix & 0xFF, 0u);             // 远：全暗
    SR_ASSERT(nearPix > farPix);
}

SR_TEST(depth_view_normalizes_between_the_given_bounds_and_saturates) {
    Canvas c{4, 1};
    c.rt.depth.write(0, 0, 0.10f);
    c.rt.depth.write(1, 0, 0.25f);
    c.rt.depth.write(2, 0, 0.75f);
    c.rt.depth.write(3, 0, 0.90f);
    sr::DebugViewSink sink;
    sink.view = sr::DebugViewSink::View::Depth;
    sink.depthNear = 0.25f;
    sink.depthFar = 0.75f;
    sink.present(c.rt);

    const int b0 = c.rt.color.readPacked(0, 0) & 0xFF;
    const int b1 = c.rt.color.readPacked(1, 0) & 0xFF;
    const int b2 = c.rt.color.readPacked(2, 0) & 0xFF;
    const int b3 = c.rt.color.readPacked(3, 0) & 0xFF;
    SR_ASSERT_EQ(b0, 255);   // 0.10 比 near 还近 ⇒ 饱和到亮端
    SR_ASSERT_EQ(b1, 255);   // 正好在 near ⇒ 亮
    SR_ASSERT_EQ(b2, 0);     // 正好在 far ⇒ 暗
    SR_ASSERT_EQ(b3, 0);     // 比 far 还远 ⇒ 饱和到暗端
}

SR_TEST(color_view_is_the_identity) {
    Canvas c{4, 4};
    c.rt.color.clear(0xFF112233u);
    sr::DebugViewSink sink;
    sink.view = sr::DebugViewSink::View::Color;
    sink.present(c.rt);
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) SR_ASSERT_EQ(c.rt.color.readPacked(x, y), 0xFF112233u);
}

SR_TEST(gray_view_uses_only_the_linear_channels) {
    Canvas c{2, 2};
    c.rt.color.writePacked(0, 0, sr::encodeSRGB({1.0f, 1.0f, 1.0f}));
    c.rt.color.writePacked(1, 0, sr::encodeSRGB({0.0f, 0.0f, 0.0f}));
    sr::DebugViewSink sink;
    sink.view = sr::DebugViewSink::View::Gray;
    sink.present(c.rt);
    SR_ASSERT_EQ(c.rt.color.readPacked(0, 0) & 0xFF, 255u);
    SR_ASSERT_EQ(c.rt.color.readPacked(1, 0) & 0xFF, 0u);
}

SR_TEST(debug_view_never_writes_depth) {
    // sink 只改写颜色。若它哪天开始写深度，"切到深度视图再切回来"就会改变渲染结果，
    // 那种 bug 极难归因（症状是调试视图本身让画面变了）。
    Canvas c{8, 8};
    c.rt.color.clear(0xFF000000u);
    c.rt.depth.clear(0.4f);
    sr::DebugViewSink sink;
    sink.view = sr::DebugViewSink::View::Depth;
    sink.present(c.rt);
    sink.view = sr::DebugViewSink::View::Gray;
    sink.present(c.rt);
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x) SR_ASSERT_NEAR(c.rt.depth.read(x, y), 0.4f, 1e-6f);
}

SR_TEST(sink_is_polymorphic_through_the_base_interface) {
    Canvas c{4, 4};
    c.rt.color.clear(0xFF112233u);
    sr::DebugViewSink d;
    d.view = sr::DebugViewSink::View::Color;
    sr::OutputSink& base = d;          // app 层只通过基类持有，才能把 debug 换成 stats
    base.present(c.rt);
    SR_ASSERT_EQ(c.rt.color.readPacked(0, 0), 0xFF112233u);
}

// —— M7.3：overdraw 色阶（View::Overdraw 读整张计数缓冲，D23 分界的 sink 侧）——
// C1′ 纪律：含 pow 的色阶**不写死中段字节**，只断言端点、通道关系、同输入两次相等与平台段。

SR_TEST(overdraw_view_paints_zero_as_black) {
    // n == 0 ⇒ encodeSRGB(黑) == 0xFF000000（alpha 恒 1.0）。背景与"被画过一次"必须一眼分得开。
    Canvas c{4, 4};
    std::vector<uint8_t> od(16, 0);
    c.rt.overdraw = sr::OverdrawTarget{od.data(), 4, 4};
    sr::DebugViewSink sink;
    sink.view = sr::DebugViewSink::View::Overdraw;
    sink.present(c.rt);
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) SR_ASSERT_EQ(c.rt.color.readPacked(x, y), 0xFF000000u);
}

SR_TEST(overdraw_view_ramp_goes_cold_to_warm_and_plateaus_at_the_top) {
    const int top = sr::kOverdrawRampTop;                    // = 8
    // 画布宽从写死的 16 解耦成 top 的函数：平台断言要比较"夹取生效的两格"，
    // 它成立的前提是 kOverdrawRampTop < canvasW（见下方 static_assert 的耦合方向）。
    // max 的 16 是下限而非约定值——M8 若抬上限，画布跟着长，断言不会静默变哑。
    const int canvasW = std::max(16, sr::kOverdrawRampTop + 8);
    Canvas c{canvasW, 1};                                    // canvasW 格放 n = 1..canvasW
    std::vector<uint8_t> od(canvasW);
    for (int i = 0; i < canvasW; ++i) od[i] = static_cast<uint8_t>(i + 1);
    c.rt.overdraw = sr::OverdrawTarget{od.data(), canvasW, 1};
    sr::DebugViewSink sink;
    sink.view = sr::DebugViewSink::View::Overdraw;
    sink.present(c.rt);

    // packed 布局是 BGRA：bits 0-7 = B、bits 16-23 = R（本文件 0xFF112233u 的同形约定）
    const uint32_t lo = c.rt.color.readPacked(0, 0);         // n = 1 ⇒ 冷
    SR_ASSERT((lo & 0xFF) > ((lo >> 16) & 0xFF));            // 蓝 > 红（harness 没有 GT/GE，只有四个断言宏）
    const uint32_t hi = c.rt.color.readPacked(top - 1, 0);   // n = top ⇒ 暖
    SR_ASSERT(((hi >> 16) & 0xFF) > (hi & 0xFF));            // 红 > 蓝
    // 平台：n = top+1 与 n = canvasW 必须**逐字节相等**（同一个夹取值走两次 pow，两侧编译器都相等）。
    // 它证明夹住画面的是**可视化上限 kOverdrawRampTop**，不是 uint8_t 的 255 饱和。
    // 耦合方向：**这条断言要求 kOverdrawRampTop < canvasW** —— 上限一旦抬到 ≥ canvasW，
    // readPacked(top, 0) 落到画布外（返回 0）或两格退化成同一格，比较就不再量夹取。
    // canvasW 由 max 保证 ≥ 16，所以岗哨钉在常数 16 上等于钉在 canvasW 的下限：
    // 上限越过 16 的瞬间编译期就响，而不是留一条还会绿但已失去牙齿的锚给 M8。
    static_assert(sr::kOverdrawRampTop < 16,
                  "平台断言比较第 top 格与第 canvasW-1 格，要求 kOverdrawRampTop < 16（canvasW 的下限）");
    SR_ASSERT_EQ(c.rt.color.readPacked(top, 0), c.rt.color.readPacked(canvasW - 1, 0));
    // 单调：n 从 1 到 top 时 (R − B) 不降（抓"两通道写反"；"漏了 min 夹取"只有上面的平台段抓得到，
    // 因为循环只走到 n=top，夹取在那之前不生效 —— 变异实测）。
    // **必须先在 int 里做差**：packed 是 uint32_t，冷端 R−B 本来是负数，无符号减法会绕回
    // 天文数字，n=3（负）→ n=4（0）那一跳会把"不降"判成断崖 —— 对正确实现也红（实测）。
    for (int i = 1; i < top; ++i) {
        const uint32_t a = c.rt.color.readPacked(i - 1, 0), b = c.rt.color.readPacked(i, 0);
        const int dA = static_cast<int>((a >> 16) & 0xFF) - static_cast<int>(a & 0xFF);
        const int dB = static_cast<int>((b >> 16) & 0xFF) - static_cast<int>(b & 0xFF);
        SR_ASSERT(dB >= dA);
    }
}

SR_TEST(overdraw_view_without_a_buffer_paints_black_and_leaves_depth_alone) {
    // values == nullptr（"本帧没开计数"）⇒ read 一律 0 ⇒ 整帧黑，不崩；且 depth 缓冲一个值都没变
    // （sink 不碰深度——这条同时是 M7.2 hidden-line 在帧末仍能读到真深度的前提）。
    Canvas c{4, 4};
    c.rt.color.clear(0xFF112233u);
    c.rt.depth.clear(0.4f);
    // c.rt.overdraw 保持默认：values == nullptr
    sr::DebugViewSink sink;
    sink.view = sr::DebugViewSink::View::Overdraw;
    sink.present(c.rt);
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) {
            SR_ASSERT_EQ(c.rt.color.readPacked(x, y), 0xFF000000u);
            SR_ASSERT_NEAR(c.rt.depth.read(x, y), 0.4f, 1e-6f);
        }
}
