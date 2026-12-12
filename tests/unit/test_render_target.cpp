#include "render/render_target.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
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

SR_TEST(color_view_round_trips_into_the_parent_buffer) {
    // M8.2：tile 并行安全建立在"每个 tile 拿到全局缓冲的子矩形 view"之上（设计文档 §7.2），
    // 所以 view 的寻址正确性就是 M8 的正确性本身。夹具里每一个数都故意互不相等——
    // x0(7) != y0(3)、w(5) != h(4)、pitch/4(22) != width(20) != height(12)——
    // "把 x0/y0 对调、把 pitch 当 width"这类实现都会在某个断言上给出**不同落点**；
    // 存在对称性的夹具是恒绿的假测试（复审 I1 的教训）。
    constexpr int kW = 20, kH = 12, kPitchBytes = kW * 4 + 8;  // pitch/4 = 22 元素 != width
    std::vector<uint8_t> mem(static_cast<size_t>(kPitchBytes) * kH, 0);
    sr::ColorTarget t{reinterpret_cast<uint32_t*>(mem.data()), kW, kH, kPitchBytes};
    t.clear(0xFF000000u);

    auto v = t.view(7, 3, 5, 4);
    SR_ASSERT_EQ(v.width, 5);
    SR_ASSERT_EQ(v.height, 4);
    SR_ASSERT_EQ(v.pitch, kPitchBytes);                  // 关键：pitch 继承父缓冲，不是 width*4
    // 基址精确值：偏移 = y0*(pitch/4) + x0（**pitch 单位是字节**，先化成元素再乘 y0）。
    SR_ASSERT(v.pixels == t.pixels + 3 * (kPitchBytes / 4) + 7);

    v.writePacked(1, 1, 0xFF22AA55u);               // 局部 (1,1) → 父 (8,4)
    SR_ASSERT_EQ(t.readPacked(8, 4), 0xFF22AA55u);  // 经 view 写，父缓冲读到 ⇒ 同一块内存
    t.writePacked(8, 4, 0xFF7700CCu);               // 反向：父缓冲写，view 读到
    SR_ASSERT_EQ(v.readPacked(1, 1), 0xFF7700CCu);
    // view 外一格都不许变（两个轴向各钉一个邻居 + view 自己的未写角点）。
    SR_ASSERT_EQ(t.readPacked(8, 5), 0xFF000000u);
    SR_ASSERT_EQ(t.readPacked(9, 4), 0xFF000000u);
    SR_ASSERT_EQ(t.readPacked(7, 3), 0xFF000000u);
}

SR_TEST(color_view_inherits_pitch_not_width) {
    // 本条专职钉复审 I1 那一族 bug：view 里 y>0 的行是否落在父缓冲的正确行上。
    // 夹具 pitch/4(19) != width(16)，写点选在局部 (0,2)——跨度一错，第 2 行最先错位；
    // width==pitch/4 的夹具看不出这件事（DepthTarget 复审 I1 的原话理由）。
    constexpr int kW = 16, kH = 10, kPitchBytes = kW * 4 + 12;  // 76 字节 = 19 元素
    constexpr int kElt = kPitchBytes / 4;
    std::vector<uint8_t> mem(static_cast<size_t>(kPitchBytes) * kH, 0);  // 初始 0 ⇒ padding 区天然是 0
    sr::ColorTarget t{reinterpret_cast<uint32_t*>(mem.data()), kW, kH, kPitchBytes};
    t.clear(0xFF000000u);

    auto v = t.view(3, 4, 8, 5);
    v.writePacked(0, 2, 0xFFC0FFEEu);               // 局部 (0,2) → 父 (3,6)
    SR_ASSERT_EQ(t.readPacked(3, 6), 0xFFC0FFEEu);
    // 全内存扫描：整块里只许这一个 uint32 是魔数，且必须在父的 (3,6) 槽位上；
    // 错位实现（span 用 width、基址用 x0*(pitch/4)+y0）把魔数放去别的槽位，
    // 或踩进本不该动的像素/padding——都在这条扫描里变成断言级红，而不是"没人看"。
    // 取证边界（M2）：本夹具无 slack，只支持**跨度缩小族**变异（width 顶替 pitch/4 ⇒ 落点
    // 前移，界内可断言）；**跨度膨胀族**（如基址按 pitch 字节乘 y0 = 元素 307 > 190）在
    // 任何断言之前就是越界写 ⇒ 要取那族证据，用带 slack 的夹具（见 clamps 用例）或把
    // 写排在指针断言之后——别在无 slack 夹具上硬试，红不出来的那次可能是崩溃不是证据。
    const uint32_t* u = reinterpret_cast<const uint32_t*>(mem.data());
    size_t hits = 0;
    for (size_t i = 0; i < mem.size() / 4; ++i) {
        const bool inImage = (i % static_cast<size_t>(kElt)) < static_cast<size_t>(kW);
        if (u[i] == 0xFFC0FFEEu) {
            ++hits;
            SR_ASSERT_EQ(i, static_cast<size_t>(6 * kElt + 3));
        } else {
            SR_ASSERT_EQ(u[i], inImage ? 0xFF000000u : 0u);
        }
    }
    SR_ASSERT_EQ(hits, 1);
}

SR_TEST(color_view_clamps_out_of_range_requests) {
    // 夹具：父 40x40、pitch 176 字节（44 元素 != 40）。语义照抄 DepthTarget::view：
    // Debug assert + Release 夹取（复审 I2：只有 assert 等于没做，NDEBUG 下越界 view 会
    // 算出越界基址 + 未检查宽高 ⇒ 静默写坏邻居内存）。
    // pixels 前后各留 240 个元素的 slack：**正确代码永远用不到它**（view 被夹在父矩形内），
    // 它是变异取证的安全气囊——"删掉负原点夹取"的变异体把基址算成 pixels-225，
    // 本仓库纪律（overdraw_target_addresses_by_stride 的教训）要求越界落点仍在已分配内存里、
    // 可断言而非 UB。没有 slack，那条变异在 Release 下就是堆破坏而不是断言级红。
    constexpr int kW = 40, kH = 40, kPitchBytes = kW * 4 + 16;
    constexpr int kElt = kPitchBytes / 4;
    constexpr size_t kSlack = 240;  // ≥ 变异落点 |y0|*44+|x0| = 5*44+5 = 225
    std::vector<uint32_t> mem(kSlack + static_cast<size_t>(kElt) * kH + kSlack, 0u);
    sr::ColorTarget t{mem.data() + kSlack, kW, kH, kPitchBytes};
    t.clear(0xFF000000u);
#ifdef NDEBUG
    // 越界请求在 Debug 下会先被 assert 拦下——那是崩溃，不是断言级证据（Task 0.1 先例），
    // 所以"夹取"这一半语义只能在 Release 里取证：assert 消失后，夹取是唯一的边界防线。
    auto v = t.view(30, 30, 100, 100);              // 请求远超父边界
    SR_ASSERT_EQ(v.width, 10);                      // 夹到 width - x0
    SR_ASSERT_EQ(v.height, 10);                     // 夹到 height - y0
    SR_ASSERT_EQ(v.pitch, kPitchBytes);
    v.writePacked(9, 9, 0xFFBEEF00u);               // 夹后的局部 (9,9) → 父右下角 (39,39)
    SR_ASSERT_EQ(t.readPacked(39, 39), 0xFFBEEF00u);
    SR_ASSERT_EQ(t.readPacked(39, 38), 0xFF000000u);  // 没多写一列
    SR_ASSERT_EQ(t.readPacked(38, 39), 0xFF000000u);  // 没多写一行
    auto n = t.view(-5, -5, 100, 100);              // 负原点：夹回 (0,0)，尺寸夹到整幅
    SR_ASSERT_EQ(n.width, kW);
    SR_ASSERT_EQ(n.height, kH);
    SR_ASSERT(n.pixels == t.pixels);
    n.writePacked(0, 0, 0xFF00F00Du);
    SR_ASSERT_EQ(t.readPacked(0, 0), 0xFF00F00Du);
#else
    // Debug 分支钉"恰好铺满"是合法请求：边缘 tile 的 x0+w == width，assert 必须用 <= 而不是 <；
    // 若 assert 写成 <，10x10 tile 铺 40x40 的最后一个 tile 会在 Debug 当场 abort——
    // M8 的 tile 网格第一个踩的就是这条。
    auto e = t.view(30, 30, 10, 10);
    SR_ASSERT_EQ(e.width, 10);
    SR_ASSERT_EQ(e.height, 10);
    e.writePacked(9, 9, 0xFFBEEF00u);               // 与 Release 分支同一个落点：父 (39,39)
    SR_ASSERT_EQ(t.readPacked(39, 39), 0xFFBEEF00u);
    SR_ASSERT_EQ(t.readPacked(39, 38), 0xFF000000u);
    std::printf("[skip] 越界 view 的夹取在 Debug 下被 assert 先行拦截，证据在 Release 取（Task 0.1 先例）\n");
#endif
}

SR_TEST(color_view_clear_only_touches_its_own_pixels) {
    // 夹具：pitch/4(20) != width(18)；view = 父 18x14 上的 (5,2)+6x3 ⇒ view 同行的右侧还有
    // 7 列父像素、每行尾部还有 2 个 padding 元素。"按整行 memset 到 pitch/4"或
    // "clear 的跨度写错成 width"都会在这里红（OverdrawTarget::clear 注释的同一条纪律）。
    // 取证边界同 inherits_pitch_not_width（M2）：本夹具下"基址按字节乘"的错误落点
    // = 2*80+5 = 165，clear 最远写 = 165 + 2*20 + 5 = 210，二者都 < 280 元素（**界内**）；
    // 它不会先越界，而是写到视图外的错误像素——本用例的全缓冲区断言仍能抓到它。
    // 要取证"越界写"本身请去带 slack 的夹具（C8 改正：旧注释说它会先越界，未核算术）。
    constexpr int kW = 18, kH = 14, kPitchBytes = kW * 4 + 8;  // 80 字节 = 20 元素
    constexpr int kElt = kPitchBytes / 4;
    std::vector<uint8_t> mem(static_cast<size_t>(kPitchBytes) * kH, 0x11);  // 0x11 填充 ⇒ 每元素 0x11111111
    sr::ColorTarget t{reinterpret_cast<uint32_t*>(mem.data()), kW, kH, kPitchBytes};

    auto v = t.view(5, 2, 6, 3);
    v.clear(0x00000000u);
    const uint32_t* u = reinterpret_cast<const uint32_t*>(mem.data());
    for (size_t i = 0; i < mem.size() / 4; ++i) {
        const size_t gx = i % static_cast<size_t>(kElt);
        const size_t gy = i / static_cast<size_t>(kElt);
        const bool inside = gx >= 5 && gx < 11 && gy >= 2 && gy < 5;
        SR_ASSERT_EQ(u[i], inside ? 0x00000000u : 0x11111111u);
    }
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

    // M3（修复轮 1）：全套必须给三个 target 各留一条"恰好铺满"的边缘请求，否则把 assert 的
    // `x0 + w <= width` 改成 `<`（边缘 tile 死在断言上，M8 网格的第一个症状）能全绿存活。
    // 16x16 上的 view(8,8,8,8)：8+8 == 16，行列都顶到父边界。
    auto sub2 = d.view(8, 8, 8, 8);
    SR_ASSERT_EQ(sub2.width, 8);
    SR_ASSERT_EQ(sub2.height, 8);
    SR_ASSERT(sub2.values == d.values + 8 * 16 + 8);
    sub2.write(0, 0, 0.5f);
    SR_ASSERT_NEAR(d.read(8, 8), 0.5f, 1e-6f);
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

SR_TEST(overdraw_view_round_trips_into_the_parent_buffer) {
    // 夹具（复审 I1 口径）：stride(15) != width(12) != height(9)，view 起点 x0(4) != y0(2)、
    // 尺寸 w(6) != h(5)。OverdrawTarget::stride 单位是**元素**（不像 ColorTarget::pitch 是字节），
    // 偏移 = y0*stride + x0 —— 两者混用是本次最容易写错的一处，落点全不等才能把它钉死。
    constexpr int kW = 12, kH = 9, kStride = 15;
    std::vector<uint8_t> mem(static_cast<size_t>(kStride) * kH, 0);
    sr::OverdrawTarget od{mem.data(), kW, kH};   // 构造器 stride==width，测试要的恰是它 != width
    od.stride = kStride;

    auto v = od.view(4, 2, 6, 5);
    SR_ASSERT_EQ(v.width, 6);
    SR_ASSERT_EQ(v.height, 5);
    SR_ASSERT_EQ(v.stride, kStride);             // 关键：跨度继承父缓冲
    SR_ASSERT(v.values == mem.data() + 2 * kStride + 4);  // 基址 = y0*stride + x0（元素）
    v.add(1, 3);                                 // 局部 (1,3) → 父 (5,5) → 元素 5*15+5
    SR_ASSERT_EQ(od.read(5, 5), 1);              // view 加，父读到 ⇒ 同一块内存
    SR_ASSERT_EQ(v.read(1, 3), 1);
    od.add(5, 5);                                // 反向：父加，view 读到同一计数
    SR_ASSERT_EQ(v.read(1, 3), 2);
    // 全缓冲扫描：整块只许 (5,5) 一个非零槽位，值必须是 2（两条加都落在同一元素）。
    size_t hits = 0;
    for (size_t i = 0; i < mem.size(); ++i) {
        if (mem[i] != 0) {
            ++hits;
            SR_ASSERT_EQ(i, static_cast<size_t>(5 * kStride + 5));
            SR_ASSERT_EQ(mem[i], 2);
        }
    }
    SR_ASSERT_EQ(hits, 1);

    // M3（修复轮 1）："恰好铺满"的边缘请求（view(6,4,6,5) 于 12x9：6+6==12、4+5==9，
    // 行列都顶到父边界）——没有它，OverdrawTarget::view 的 <= 改成 < 会全绿存活。
    auto e = od.view(6, 4, 6, 5);
    SR_ASSERT_EQ(e.width, 6);
    SR_ASSERT_EQ(e.height, 5);
    SR_ASSERT(e.values == mem.data() + 4 * kStride + 6);
    e.add(5, 4);                                  // 局部右下角 → 父 (11, 8) = 元素 8*15+11
    SR_ASSERT_EQ(mem[8 * kStride + 11], 1);       // 边缘 tile 的最后一个像素可寻址
    SR_ASSERT_EQ(od.read(11, 8), 1);
}

SR_TEST(overdraw_view_with_null_values_stays_null) {
    // "开关就是指针"（OverdrawTarget 的头注）：values == nullptr 表示本帧不计数。
    // null 目标的宽高天然是 0，任何 w>0 的请求都会把照抄来的 assert 假响——所以 null 必须
    // **先于**断言被拦下，返回空 view：不 assert、不崩，add/read/clear 全是 no-op。
    sr::OverdrawTarget od;                       // 默认形状 = 开关关闭
    auto v = od.view(0, 0, 4, 4);
    SR_ASSERT(v.values == nullptr);
    SR_ASSERT_EQ(v.width, 0);
    SR_ASSERT_EQ(v.height, 0);
    v.add(1, 1);
    SR_ASSERT_EQ(v.read(1, 1), 0);
    SR_ASSERT_FALSE(v.contains(1, 1));
    v.clear();                                   // 空 view 的 clear 也须无动作（OverdrawTarget::clear 的 null 早退）

    // 第二形状：开关关闭但几何已铺好（后端按整帧尺寸建对象、只是没接缓冲）。
    sr::OverdrawTarget sized;
    sized.values = nullptr; sized.width = 6; sized.height = 4; sized.stride = 6;
    auto v2 = sized.view(1, 1, 2, 2);
    SR_ASSERT(v2.values == nullptr);
    v2.add(0, 0);
    SR_ASSERT_EQ(v2.read(0, 0), 0);
    v2.clear();
}
