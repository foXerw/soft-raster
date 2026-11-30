#include "render/render_target.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

#include "harness.h"

namespace {

// 故意用不连续的 pitch，这样"行内偏移写对但行跨度写错"这类 bug 立刻暴露。
constexpr int kPitch = 64 * 4 + 16;

std::vector<uint8_t> makeMemory(int w, int h) {
    // 夹具本身的前提：pitch 必须容得下 width 个像素，否则下面所有断言都在测一个不存在的目标。
    SR_ASSERT(w * 4 <= kPitch);
    return std::vector<uint8_t>(static_cast<size_t>(kPitch) * h, 0);
}

}  // namespace

SR_TEST(color_target_roundtrip_with_nontrivial_pitch) {
    auto mem = makeMemory(64, 32);
    sr::ColorTarget t{reinterpret_cast<uint32_t*>(mem.data()), 64, 32, kPitch};

    t.clear(0xFF112233u);
    SR_ASSERT_EQ(t.readPacked(0, 0), 0xFF112233u);
    SR_ASSERT_EQ(t.readPacked(63, 31), 0xFF112233u);   // 右下角：行跨度写错时这里最先错

    t.writePacked(7, 5, 0xDEADBEEFu);
    SR_ASSERT_EQ(t.readPacked(7, 5), 0xDEADBEEFu);
    SR_ASSERT_EQ(t.readPacked(8, 5), 0xFF112233u);     // 邻居没被踩
    SR_ASSERT_EQ(t.readPacked(7, 6), 0xFF112233u);
}

SR_TEST(color_target_clears_only_the_declared_rows_and_cols) {
    auto mem = makeMemory(64, 32);
    sr::ColorTarget t{reinterpret_cast<uint32_t*>(mem.data()), 64, 32, kPitch};
    t.clear(0xFF000000u);
    // pitch 的填充字节必须留在目标之外：DIB 的 stride 尾随字节没人显示，
    // 但 golden 比对读的是 ColorTarget 的语义像素，所以越界写入必须不发生。
    const uint32_t* row1 = reinterpret_cast<const uint32_t*>(mem.data() + kPitch);
    SR_ASSERT_EQ(mem[kPitch - 4], 0);                  // 第 0 行的 padding 区保持 0
    SR_ASSERT_EQ(row1[-1], 0u);                        // 前一行 padding 读出来仍是 0
}

SR_TEST(color_target_out_of_bounds_writes_are_dropped_not_wrapped) {
    auto mem = makeMemory(16, 16);
    sr::ColorTarget t{reinterpret_cast<uint32_t*>(mem.data()), 16, 16, 16 * 4};
    t.clear(0xFF000000u);
    t.writePacked(-1, 0, 0xFF445566u);
    t.writePacked(0, 16, 0xFF445566u);
    t.writePacked(16, 0, 0xFF445566u);
    t.writePacked(0, -1, 0xFF445566u);
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 16; ++x) SR_ASSERT_EQ(t.readPacked(x, y), 0xFF000000u);
    // 越界读也必须有定义的值（0），这样调试视图不会读到垃圾。
    SR_ASSERT_EQ(t.readPacked(-3, 5), 0u);
    SR_ASSERT_EQ(t.readPacked(100, 100), 0u);
}

SR_TEST(color_target_contains_matches_the_iteration_domain) {
    auto mem = makeMemory(8, 4);
    sr::ColorTarget t{reinterpret_cast<uint32_t*>(mem.data()), 8, 4, 8 * 4};
    SR_ASSERT(t.contains(0, 0));
    SR_ASSERT(t.contains(7, 3));
    SR_ASSERT_FALSE(t.contains(8, 3));
    SR_ASSERT_FALSE(t.contains(7, 4));
    SR_ASSERT_FALSE(t.contains(-1, 0));
}

SR_TEST(top_down_row_zero_is_the_top_edge) {
    // C8：第 0 行就是图像上边缘 ⇒ 行 1 的地址比行 0 **大**一个 pitch。
    auto mem = makeMemory(8, 2);
    sr::ColorTarget t{reinterpret_cast<uint32_t*>(mem.data()), 8, 2, 8 * 4};
    t.writePacked(0, 0, 0xFF000000u);   // 上边缘：黑
    t.writePacked(0, 1, 0xFF0000FFu);   // 下边缘：蓝
    SR_ASSERT_EQ(t.pixels[0], 0xFF000000u);                       // 内存起点即第 0 行
    SR_ASSERT_EQ(t.pixels[t.pitch / 4], 0xFF0000FFu);              // 加一个 pitch 是下一行
    SR_ASSERT_EQ(t.readPacked(0, 0), 0xFF000000u);
}

SR_TEST(depth_target_clear_default_is_far) {
    std::vector<float> buf(16 * 16, 0.0f);
    sr::DepthTarget d{buf.data(), 16, 16};
    d.clear();                                   // 约定：默认 clear 到 1.0（最远）
    SR_ASSERT_NEAR(d.read(0, 0), 1.0f, 1e-6f);
    SR_ASSERT_NEAR(d.read(15, 15), 1.0f, 1e-6f);
}

SR_TEST(depth_target_view_aliases_the_parent_buffer) {
    std::vector<float> buf(16 * 16, 1.0f);
    sr::DepthTarget d{buf.data(), 16, 16};
    auto sub = d.view(4, 4, 8, 8);
    sub.write(0, 0, 0.25f);                     // 子矩形的 (0,0) == 全局 (4,4)
    SR_ASSERT_NEAR(d.read(4, 4), 0.25f, 1e-6f); // **同一块内存**，不是拷贝
    SR_ASSERT_NEAR(d.read(5, 4), 1.0f, 1e-6f);
    SR_ASSERT_NEAR(d.read(4, 5), 1.0f, 1e-6f);
    SR_ASSERT_EQ(sub.width, 8);
    SR_ASSERT_EQ(sub.height, 8);
}

SR_TEST(depth_target_out_of_bounds_read_is_infinity) {
    std::vector<float> buf(8 * 8, 0.5f);
    sr::DepthTarget d{buf.data(), 8, 8};
    // +inf 是"必然失败"的深度：tile 边界外的测试不会碰巧通过（Backend B 的正确性依赖它）。
    SR_ASSERT(std::isinf(d.read(-1, 0)) && d.read(-1, 0) > 0.0f);
    SR_ASSERT(std::isinf(d.read(0, 8)) && d.read(0, 8) > 0.0f);
    // 越界写同样被丢弃，不能踩到缓冲外面。
    d.write(0, 8, 0.1f);
    SR_ASSERT_NEAR(d.read(0, 7), 0.5f, 1e-6f);
}

SR_TEST(render_target_bundles_the_two_attachments) {
    std::vector<uint8_t> color(4 * 4 * 4);
    std::vector<float> depth(4 * 4, 1.0f);
    sr::RenderTarget rt;
    rt.color = sr::ColorTarget{reinterpret_cast<uint32_t*>(color.data()), 4, 4, 4 * 4};
    rt.depth = sr::DepthTarget{depth.data(), 4, 4};
    rt.color.clear(0xFF000000u);
    rt.depth.clear();
    SR_ASSERT_EQ(rt.color.readPacked(3, 3), 0xFF000000u);
    SR_ASSERT_NEAR(rt.depth.read(3, 3), 1.0f, 1e-6f);
}

SR_TEST(overdraw_target_add_saturates_at_255_and_does_not_touch_neighbours) {
    std::vector<uint8_t> mem(4 * 2, 0);
    sr::OverdrawTarget od{mem.data(), 4, 2};
    for (int i = 0; i < 300; ++i) od.add(1, 0);
    SR_ASSERT_EQ(od.read(1, 0), 255);        // 饱和：uint8_t 回绕成 44 是最坏症状（画面闪）
    SR_ASSERT_EQ(od.read(0, 0), 0);          // 邻居一个没加到
    SR_ASSERT_EQ(od.read(2, 0), 0);
}

SR_TEST(overdraw_target_addresses_by_stride_not_width) {
    // 4 列的视图放在跨度 6 的父缓冲里（DepthTarget 复审 I1 的同一条教训：
    // 用 width 当跨度时 y>0 会落到上一行的第 4 列，而单测里 width==stride 看不出）。
    // 父缓冲给到 4 行（视图只声明 3 行）：第 4 行 mem[18..23] 在数组内，
    // 是"y 越界的 add 去掉了守卫会写到哪"的断言落点（见下方 fix round 1）。
    // stride 的字面量只许出现在 kStride 一处：夹具尺寸、od.stride 赋值、界内命中断言、
    // 邻行断言、负 x 的 add 与尾部扫描全部由它派生，改 stride 只动一个数——否则就是
    // "改了夹具、没改界/没改坐标"那类哑锚或 UB。
    constexpr int kStride = 6;
    constexpr size_t kHitIndex = 2 * kStride + 2;
    std::vector<uint8_t> mem(kStride * 4, 0);
    sr::OverdrawTarget od;
    od.values = mem.data(); od.width = 4; od.height = 3; od.stride = kStride;
    od.add(2, 2);
    SR_ASSERT_EQ(mem[kHitIndex], 1);
    SR_ASSERT_EQ(mem[1 * kStride + 2], 0);
    SR_ASSERT_EQ(od.read(4, 2), 0);          // x 越界：静默丢弃
    SR_ASSERT_EQ(od.read(2, 3), 0);          // y 越界
    SR_ASSERT_FALSE(od.contains(4, 2));
    SR_ASSERT(od.contains(3, 2));
    // fix round 1（M7.0 复审）："add 越界静默丢弃"此前只有 read/contains 的锚，守卫被删后
    // 原夹具只剩 null 用例的段错误——crash 不算证据。这里补三条越界 add，坐标特意选成
    // 索引式无论按 `(size_t)y*stride+x`（无符号回绕）还是 `size_t(y*stride+x)`（有符号先算）
    // 求值都落在**已分配**的 mem 槽位上，越界写因此可断言、可失败，而不是 UB 崩溃：
    od.add(5, 0);    // x 越界：去守卫 → 写 mem[5]（row 0 的 padding，视图外的邻居地盘）
    od.add(0, 3);    // y 越界：去守卫 → 写 mem[18]（第 4 行 = 邻居 tile 首行）
    od.add(-kStride, 1);   // 负 x（第一参数！）：去守卫 → `1*kStride+(-kStride)` 有符号先算或
                           // `(size_t)y*kStride+x` 无符号回绕，对任意 kStride≥1 构造性恰得 0 → 写 mem[0]。
                           // 必须写成 stride 的倍数而不是字面 -6：kStride=7 时字面量漂到 mem[1]
                           // （注释变假），kStride=5 时回绕成 2^64-1 落到已分配内存之外——本夹具的
                           // 立身之本"越界落点必在界内槽位、可断言而非 UB"当场被破坏。
    // 界取 mem.size() 而不是字面量 24：夹具若哪天加长（stride 或行数变了），
    // 扫描必须跟着盖住新槽位，而不是静默跳过尾部——锚失去牙齿的方式恰恰是"改了夹具、没改界"。
    for (size_t i = 0; i < mem.size(); ++i) {
        // 全缓冲扫一遍：整块内存只许 mem[14] 一个是 1（来自界内 add(2,2)）。
        // 任何守卫缺失的写——padding、邻居行、回绕进界内——都在此处变成断言级红。
        if (i == kHitIndex) SR_ASSERT_EQ(mem[i], 1);
        else SR_ASSERT_EQ(mem[i], 0);
    }
}

SR_TEST(overdraw_target_with_null_values_is_a_noop_not_a_crash) {
    sr::OverdrawTarget od;                   // 这就是"关闭"的样子
    od.clear();
    od.add(0, 0);
    SR_ASSERT_EQ(od.read(0, 0), 0);
    SR_ASSERT_FALSE(od.contains(0, 0));
}

SR_TEST(overdraw_target_clear_zeroes_the_view_rect_only) {
    std::vector<uint8_t> mem(6 * 2, 7);      // 跨度 6，视图只有 4 列 ⇒ 每行末尾两列是 padding
    sr::OverdrawTarget od;
    od.values = mem.data(); od.width = 4; od.height = 2; od.stride = 6;
    od.clear();
    for (int y = 0; y < 2; ++y)
        for (int x = 0; x < 4; ++x) SR_ASSERT_EQ(od.read(x, y), 0);
    SR_ASSERT_EQ(mem[4], 7);                 // padding 不许被清：越出 width 去 memset 整行的实现
    SR_ASSERT_EQ(mem[5], 7);                 // 会让"计数"写到邻居 tile 的地盘上（M8 的 tile 前因）
    SR_ASSERT_EQ(mem[10], 7);
}
