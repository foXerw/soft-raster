#include <cstdint>

#include "harness.h"
#include "render/builtin_shaders.h"
#include "render/color.h"
#include "render/render_backend.h"
#include "render/stats.h"
#include "scene/mesh.h"
#include "test_util.h"

// M5.0：后端的索引区间入口 drawRange(mesh, state, firstIndex, indexCount)。
// firstIndex 是 **mesh.indices 的下标**，不是顶点下标（MeshGroup 会按同一单位喂偏移）。
//
// 夹具的牙齿在哪里：顶点刻意按"B 在前、A 在后"存放，indices = {3,4,5, 0,1,2} 是
// **非恒等**映射。若把 firstIndex 当顶点下标用（变异①），两个 slice 会画反三角形，
// 像素断言立刻红；若 indices 是恒等的 {0..5}，这个错误将完全不可见。
// 两个三角形分居屏幕两角、颜色不同，"画的是哪一个"从像素读得出来。

namespace {

constexpr int kW = 64;
constexpr int kH = 64;
constexpr uint32_t kBg = 0xFF000000u;

// 顶点 0..2 = 右上角绿色三角形 B；顶点 3..5 = 左下角红色三角形 A。
// 位置直接写在 clip 空间（w=1，三个矩阵都是单位阵），NDC CCW ⇒ 屏幕 CW ⇒ 正面。
sr::Mesh twoTriangles() {
    sr::Mesh m;
    m.positions = {
        {0.1f, 0.1f, 0.5f},   {0.9f, 0.1f, 0.5f},  {0.5f, 0.9f, 0.5f},    // B
        {-0.9f, -0.9f, 0.5f}, {-0.1f, -0.9f, 0.5f}, {-0.5f, -0.1f, 0.5f}, // A
    };
    m.colors = {
        {0, 1, 0, 1}, {0, 1, 0, 1}, {0, 1, 0, 1},
        {1, 0, 0, 1}, {1, 0, 0, 1}, {1, 0, 0, 1},
    };
    m.indices = {3, 4, 5, 0, 1, 2};   // slice [0,3) = A(红)，slice [3,6) = B(绿)
    return m;
}

sr::PipelineState makeState(Canvas& c, sr::FrameStats& stats) {
    sr::PipelineState st;
    st.target = &c.rt;
    st.vertexShader = sr::transformVS;
    st.fragmentShader = sr::vertexColorFS;
    st.stats = &stats;
    st.vu.model = sr::Mat4::identity();
    st.vu.view = sr::Mat4::identity();
    st.vu.proj = sr::Mat4::identity();
    st.vu.normalMatrix = sr::Mat4::identity();
    st.depthTest = false;
    st.depthWrite = false;
    return st;
}

// 两个三角形各自的质心像素（视口映射 x=(ndcX/2+0.5)*W, y=(1-(ndcY/2+0.5))*H）。
constexpr int kAx = 16, kAy = 52;   // A(红) 的质心 ≈ (16, 52.3)
constexpr int kBx = 48, kBy = 20;   // B(绿) 的质心 ≈ (48, 20.3)

// M7.3 夹具（设计 §4.2）：两个**同位置、深度不同**的三角形完全重叠 —— 先画的（近）赢深度，
// 后画的（远）整片被拒。这正是"覆盖即计"与"写回才计"会在同一帧分道扬镳的形状。
// XY 与绕序同 B（NDC CCW ⇒ 正面），覆盖域与质心像素 kBx/kBy 由既有夹具证明过。
sr::Mesh stackedTriangles() {
    sr::Mesh m;
    m.positions = {
        {0.1f, 0.1f, 0.5f},  {0.9f, 0.1f, 0.5f},  {0.5f, 0.9f, 0.5f},
        {0.1f, 0.1f, 0.9f},  {0.9f, 0.1f, 0.9f},  {0.5f, 0.9f, 0.9f},
    };
    m.colors = {
        {1, 0, 0, 1}, {1, 0, 0, 1}, {1, 0, 0, 1},
        {0, 1, 0, 1}, {0, 1, 0, 1}, {0, 1, 0, 1},
    };
    m.indices = {0, 1, 2, 3, 4, 5};   // 先近后远：第二个才是"被浪费的光栅化"
    return m;
}

// 深度测试开启 —— 上面那对夹具的牙齿只有在这个状态下才存在（默认 makeState 是关的）。
sr::PipelineState makeDepthState(Canvas& c, sr::FrameStats& stats) {
    auto st = makeState(c, stats);
    st.depthTest = true;
    st.depthWrite = true;
    return st;
}

// 走**调用方自己的裸数组**求和（不是 OverdrawTarget::read）：钉的是"增量落在了这块内存"，
// 而视图读法只能证明 OverdrawTarget 内部寻址自洽。
int64_t sumOverdraw(const std::vector<uint8_t>& od, const sr::RenderTarget& rt) {
    int64_t sum = 0;
    for (int y = 0; y < rt.color.height; ++y)
        for (int x = 0; x < rt.color.width; ++x)
            sum += od[static_cast<size_t>(y) * static_cast<size_t>(rt.color.width) + x];
    return sum;
}

}  // namespace

SR_TEST(draw_range_submits_only_the_index_slice) {
    Canvas c{kW, kH};
    const sr::Mesh m = twoTriangles();
    sr::BackendA backend;
    const uint32_t red = sr::encodeSRGB(sr::LinearColor{1, 0, 0});
    const uint32_t green = sr::encodeSRGB(sr::LinearColor{0, 1, 0});

    sr::FrameStats s1;
    auto st1 = makeState(c, s1);
    c.rt.color.clear(kBg);
    backend.drawRange(m, st1, 0, 3);
    SR_ASSERT_EQ(s1.trianglesSubmitted, 1);
    SR_ASSERT_EQ(s1.trianglesRasterized, 1);
    SR_ASSERT_EQ(c.rt.color.readPacked(kAx, kAy), red);    // 画的是 A
    SR_ASSERT_EQ(c.rt.color.readPacked(kBx, kBy), kBg);    // B 一个像素都不许有

    sr::FrameStats s2;
    auto st2 = makeState(c, s2);
    c.rt.color.clear(kBg);
    backend.drawRange(m, st2, 3, 3);
    SR_ASSERT_EQ(s2.trianglesSubmitted, 1);
    SR_ASSERT_EQ(s2.trianglesRasterized, 1);
    SR_ASSERT_EQ(c.rt.color.readPacked(kBx, kBy), green);  // 画的是 B
    SR_ASSERT_EQ(c.rt.color.readPacked(kAx, kAy), kBg);    // A 一个像素都不许有
}

SR_TEST(draw_calls_are_counted_per_submission) {
    Canvas c{kW, kH};
    const sr::Mesh m = twoTriangles();
    sr::BackendA backend;

    // 两次提交共 3 个三角形：drawCalls 必须是 2 而不是 3 —— 数的是入口，不是三角形。
    // （若自增挪进三角形循环（变异②），这里得到 3。）
    sr::FrameStats s1;
    auto st1 = makeState(c, s1);
    backend.drawRange(m, st1, 0, 6);   // 2 个三角形
    backend.drawRange(m, st1, 0, 3);   // 1 个三角形
    SR_ASSERT_EQ(s1.drawCalls, 2);

    // 整网格 draw 是非虚包装 = 一次 drawRange ⇒ 恰好 1（变异②下会是 2）。
    sr::FrameStats s2;
    auto st2 = makeState(c, s2);
    backend.draw(m, st2);
    SR_ASSERT_EQ(s2.drawCalls, 1);
    SR_ASSERT_EQ(s2.trianglesSubmitted, 2);

    // 空区间也是一次提交：循环跑 0 次，drawCalls 仍须 +1（变异②下会是 0）。
    sr::FrameStats s3;
    auto st3 = makeState(c, s3);
    backend.drawRange(m, st3, 0, 0);
    SR_ASSERT_EQ(s3.drawCalls, 1);
    SR_ASSERT_EQ(s3.trianglesSubmitted, 0);
    SR_ASSERT_EQ(s3.trianglesRasterized, 0);
}

SR_TEST(draw_range_clamps_out_of_bounds_first_index_and_count) {
    // P1（M5.0 遗留，M5.4 补）：两个防御夹钳此前**没有测试** —— 删掉 std::min 会让
    // firstIndex 越界时 nIndices-begin 下溢成巨数，进而越界读 indices。这里钉住夹钳的行为。
    // 额外断言 degenerate==0：让"夹钳被削弱但仍落在界内"的变异（begin 夹到 nIndices-1、
    // count 夹到 remaining+1）也能在断言级变红，而不必依赖越界 abort 当证据。
    Canvas c{kW, kH};
    const sr::Mesh m = twoTriangles();   // 6 个索引
    sr::BackendA backend;

    // firstIndex 远超末尾 ⇒ begin 夹到 6、count 夹到 0：一次提交、零三角形、不崩。
    sr::FrameStats s1;
    auto st1 = makeState(c, s1);
    backend.drawRange(m, st1, 99, 3);
    SR_ASSERT_EQ(s1.drawCalls, 1);
    SR_ASSERT_EQ(s1.trianglesSubmitted, 0);
    SR_ASSERT_EQ(s1.trianglesRasterized, 0);
    SR_ASSERT_EQ(s1.trianglesDegenerate, 0);   // count==0 ⇒ 无残缺尾巴

    // indexCount 超大 ⇒ 夹成剩余全量（2 个三角形），不是越界读。
    sr::FrameStats s2;
    auto st2 = makeState(c, s2);
    backend.drawRange(m, st2, 0, UINT32_MAX);
    SR_ASSERT_EQ(s2.drawCalls, 1);
    SR_ASSERT_EQ(s2.trianglesSubmitted, 2);
    SR_ASSERT_EQ(s2.trianglesRasterized, 2);
    SR_ASSERT_EQ(s2.trianglesDegenerate, 0);
}

SR_TEST(draw_range_with_a_truncated_tail_drops_it_and_counts_degenerate) {
    // 防御性分支（Ruling 45）：parseObj（M5.2）保证 group 一律 3 对齐，生产代码目前
    // **到不了**这条尾巴 —— 保留它不是死代码，而是"一个坏 group 只记一次 degenerate，
    // 不许断言带走整帧、更不许越界读"（Review Focus 3）。
    // 6 索引的网格只提交 5 个：完整三角形只有 A；残缺的 2 索引尾巴不许长成 B
    // （循环条件若写成 i + 2 <= end（变异③），indices[5] 会被多吃进来，B 被画出）。
    Canvas c{kW, kH};
    const sr::Mesh m = twoTriangles();
    sr::BackendA backend;
    sr::FrameStats s;
    auto st = makeState(c, s);
    c.rt.color.clear(kBg);
    backend.drawRange(m, st, 0, 5);
    SR_ASSERT_EQ(s.trianglesSubmitted, 1);
    SR_ASSERT_EQ(s.trianglesRasterized, 1);
    SR_ASSERT_EQ(s.trianglesDegenerate, 1);
    SR_ASSERT_EQ(c.rt.color.readPacked(kAx, kAy), sr::encodeSRGB(sr::LinearColor{1, 0, 0}));
    SR_ASSERT_EQ(c.rt.color.readPacked(kBx, kBy), kBg);
}

// —— M7.3：overdraw 累加（覆盖即计：通过覆盖判定、进入深度测试之前，设计 §4.2）——

SR_TEST(overdraw_counts_fragments_rejected_by_depth_test) {   // Review Focus 3
    // 语义（设计 §4.2）：计"通过覆盖判定、进入深度测试之前"的片元 = fragmentsCovered 的逐像素版。
    // 两个三角形完全重叠，先画的赢深度；若 ++ 被挪到深度测试之后，重叠区会数成 1 而不是 2。
    Canvas c{kW, kH};
    std::vector<uint8_t> od(static_cast<size_t>(kW) * kH, 0);
    c.rt.overdraw = sr::OverdrawTarget{od.data(), kW, kH};
    const sr::Mesh m = stackedTriangles();
    sr::BackendA backend;
    sr::FrameStats s;
    auto st = makeDepthState(c, s);
    backend.drawRange(m, st, 0, 6);

    SR_ASSERT_EQ(c.rt.overdraw.read(kBx, kBy), 2);
    // 牙齿证据：本帧**确实发生了深度拒绝**——若深度测试被静默关掉，"2"来自两次写入，
    // 这条用例就退化成了普通累加测试，挪位置的变异也就不红了。
    SR_ASSERT(s.fragmentsDepthRejected > 0);
    // 赢深度的是先画的（近、红）：颜色证明第二个片元真被拒了，不是两个都写回。
    SR_ASSERT_EQ(c.rt.color.readPacked(kBx, kBy), sr::encodeSRGB(sr::LinearColor{1, 0, 0}));
}

SR_TEST(overdraw_pixel_counts_sum_to_fragments_covered) {
    // 跨校验：逐像素计数之和必须 == stats.fragmentsCovered（设计 §4.2 说"复用现有语义"，
    // 这条把那句话变成可执行的定义，而不是注释里的一句承诺）。
    Canvas c{kW, kH};
    std::vector<uint8_t> od(static_cast<size_t>(kW) * kH, 0);
    c.rt.overdraw = sr::OverdrawTarget{od.data(), kW, kH};
    const sr::Mesh m = stackedTriangles();
    sr::BackendA backend;
    sr::FrameStats s;
    auto st = makeDepthState(c, s);
    backend.drawRange(m, st, 0, 6);

    SR_ASSERT(s.fragmentsDepthRejected > 0);   // 没有拒绝时两个 add 位置同样绿 ⇒ 牙齿证据（同上）
    SR_ASSERT_EQ(sumOverdraw(od, c.rt), s.fragmentsCovered);
}

SR_TEST(overdraw_channel_off_writes_not_a_byte) {   // 反目标 #4
    // 本条的真实牙齿（M7.3 修复轮1 核定）：**门为 null 时不崩**——values == nullptr ⇒ add 在
    // contains() 的指针检查处短路；外加 fragmentsCovered > 0 锚证明覆盖循环确实跑过、不是空转。
    // 它**不证明**"关着也不白写"：这块 od 从未接进 rt.overdraw，后端没有任何路径写得到它，
    // 下面的逐字节 0xAB 循环因而不可证伪（任何后端行为都绿），留着只为确认夹具自身没脏。
    // 真要钉"关了零成本写"，需要另一条**先把缓冲接上、再显式断言 null 门**的对照用例——本轮裁定不增。
    std::vector<uint8_t> od(static_cast<size_t>(kW) * kH, 0xAB);
    Canvas c{kW, kH};   // c.rt.overdraw 保持默认（values == nullptr）
    const sr::Mesh m = stackedTriangles();
    sr::BackendA backend;
    sr::FrameStats s;
    auto st = makeDepthState(c, s);
    backend.drawRange(m, st, 0, 6);
    SR_ASSERT(s.fragmentsCovered > 0);   // null 门两种变异都 abort 现形（非断言级红，牙齿见上）
    for (size_t i = 0; i < od.size(); ++i) SR_ASSERT_EQ(od[i], 0xAB);
}
