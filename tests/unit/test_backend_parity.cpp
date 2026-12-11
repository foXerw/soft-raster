// M8.4 Task 4.3：Backend A 与 Backend B@1 的逐字节一致性（本里程碑的第一条 parity）。
//
// 这条用例是整个 M8 的承重墙：B 的"分箱 + tile pass"必须与 A 的"整帧逐像素"产出
// **完全相同**的三块缓冲（color/depth/overdraw）与 12 个计数字段。成立的理由（spec D3/D4）：
// 几何阶段只跑一次、坐标永远是全帧的，tile 只用 extent∩tileRect 限制循环范围；同一像素
// 只属于一个 tile、tile 内按提交顺序走 ⇒ 每个像素看到的深度测试序列与 A 完全一致（含 `<=`
// 的"后画者赢"）。本任务线程数固定为 1（parallelFor 内联），所以 B@1 与 A 的差别**只有分箱
// 与 tile 切分**，没有调度——一次只引入一个变量（spec §3.1）。Task 5.1 才扩成线程数矩阵。
//
// 假测试防线（本项目栽过 6 次）：
//   - "B 根本没跑 tile pass（像素全空）"会红吗？会：每个夹具先断言 A、B 各自
//     fragmentsWritten > 0（真的画了东西），再 memcmp 三块缓冲——B 全空则 color 与 A 不等。
//     另断言 B 的 lastTileEntryCounts() 非空且格数 == 网格 tile 数（分箱真的发生了）。
//   - "B 把 tile 边界算错、最后一行 tile 越界写邻居"会红吗？会：分辨率含边界 tile 不满的
//     形状（160×90 ⇒ 90 = 2×32+26；100×70 ⇒ 100 = 3×32+4、70 = 2×32+6，两轴都不满），
//     整帧 memcmp 会把任何写进邻居 tile 的像素抓出来。
//   - 顺序变异（反转 bin 遍历）在无重叠夹具上**抓不到**：立方体的可见面互不重叠，顺序无关。
//     所以必须有一个"两个共面四边形、后画者赢"的夹具（coplanar_triangles_last_writer_wins
//     的同族）：共面 ⇒ 深度相等 ⇒ `<=` 让后画者赢，反转顺序就变成先画者赢 ⇒ color 红。
//     该夹具另断言 A 的中心像素 == 后画色、overdraw == 2，证明重叠与 tie-break 真的被行使。
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "harness.h"
#include "math/mat.h"
#include "render/backend_b.h"
#include "render/builtin_shaders.h"
#include "render/color.h"
#include "render/render_backend.h"
#include "render/stats.h"
#include "scene/golden_scene.h"
#include "scene/mesh.h"
#include "test_util.h"

namespace {

constexpr uint32_t kBg = 0xFF000000u;

sr::VertexUniforms identityVu() {
    sr::VertexUniforms vu;
    vu.model = sr::Mat4::identity();
    vu.view = sr::Mat4::identity();
    vu.proj = sr::Mat4::identity();
    vu.normalMatrix = sr::Mat4::identity();
    return vu;
}

sr::VertexUniforms goldenVu(int w, int h) {
    sr::VertexUniforms vu;
    vu.model = sr::goldenModel();
    vu.view = sr::goldenView();
    vu.proj = sr::goldenProjection(w, h);
    sr::setNormalMatrix(vu, vu.model, "parity ");
    return vu;
}

sr::PipelineState makeParityState(Canvas& c, sr::FrameStats& s, const sr::VertexUniforms& vu) {
    sr::PipelineState st;
    st.target = &c.rt;
    st.stats = &s;
    st.vertexShader = sr::transformVS;
    st.fragmentShader = sr::vertexColorFS;
    st.vu = vu;
    st.depthTest = true;
    st.depthWrite = true;
    st.cull.backfaceCull = true;
    return st;
}

// 跨多 tile 的大三角形：三个顶点分居画面三角、深度各异（0.3/0.5/0.7）⇒ 深度缓冲非常量，
// 插值坐标变异（Review Focus 1）会同时在 color 与 depth 上显形。位置写 clip 空间（w=1，
// 三矩阵单位阵），NDC CCW ⇒ 正面。颜色三顶点各异 ⇒ 插值随坐标连续变化。
sr::Mesh bigTriangle() {
    sr::Mesh m;
    m.positions = {{-0.95f, -0.95f, 0.3f}, {0.95f, -0.8f, 0.5f}, {0.1f, 0.95f, 0.7f}};
    m.colors = {{1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 1, 1}};
    m.indices = {0, 1, 2};
    return m;
}

// 两个**完全共面**的四边形（各 2 三角形），只换颜色，一次 draw call 提交（同进一个 bin）。
// 深度相等 ⇒ `<=` 让后画者（绿）赢。反转 tile 内 slot 顺序 ⇒ 先画者（红）赢 ⇒ parity 红。
// 这是顺序变异（Review Focus 2）唯一能显形的夹具：立方体可见面互不重叠，顺序无关。
sr::Mesh coplanarQuads() {
    sr::Mesh m;
    m.positions = {{-0.8f, -0.8f, 0.5f}, {0.8f, -0.8f, 0.5f},
                   {0.8f, 0.8f, 0.5f}, {-0.8f, 0.8f, 0.5f}};
    m.colors = {{1, 0, 0, 1}, {1, 0, 0, 1}, {1, 0, 0, 1}, {1, 0, 0, 1}};   // 先画：红
    m.indices = {0, 1, 2, 0, 2, 3};
    // 后画的四边形复用同一份几何，只把颜色换成绿：共面、同绕序、同深度。
    // 先拷到局部再 push_back：避免"向自身 push_back 同容器元素"的别名疑义（LWG 526 虽保证
    // 安全，但局部拷贝让意图一目了然，也不依赖实现对该条款的落实）。
    const size_t base = m.positions.size();
    for (int k = 0; k < 4; ++k) {
        const sr::Vec3 p = m.positions[static_cast<size_t>(k)];
        m.positions.push_back(p);
        m.colors.push_back({0, 1, 0, 1});   // 后画：绿
    }
    for (uint32_t idx : {0u, 1u, 2u, 0u, 2u, 3u}) m.indices.push_back(static_cast<uint32_t>(base) + idx);
    return m;
}

// 逐字节比较一块缓冲；不等时报出**首差像素坐标**（变异取证要它）。elemSize：color/depth=4、
// overdraw=1。走调用方自己的裸内存（不是视图读法），钉的是"增量落在了这块内存"。
void compareBytes(const void* a, const void* b, size_t bytes, size_t elemSize, int w,
                  const char* what, const char* label) {
    if (std::memcmp(a, b, bytes) == 0) return;
    const uint8_t* pa = static_cast<const uint8_t*>(a);
    const uint8_t* pb = static_cast<const uint8_t*>(b);
    for (size_t i = 0; i < bytes; ++i) {
        if (pa[i] != pb[i]) {
            const size_t pix = i / elemSize;
            char msg[256];
            std::snprintf(msg, sizeof msg, "%s %s 首差像素 (x=%zu,y=%zu) 字节%zu A=0x%02X B=0x%02X",
                          label, what, pix % static_cast<size_t>(w), pix / static_cast<size_t>(w),
                          i, pa[i], pb[i]);
            srtest::reportFailure(__FILE__, __LINE__, msg);
            return;
        }
    }
}

// 同一 mesh + 同一状态配置，分别跑 A 与 B@1，比较三块缓冲与 12 个计数字段。
void expectParity(const sr::Mesh& m, const sr::VertexUniforms& vu, int w, int h, const char* label) {
    Canvas ca{w, h}, cb{w, h};
    std::vector<uint8_t> oda(static_cast<size_t>(w) * h, 0), odb(static_cast<size_t>(w) * h, 0);
    ca.rt.overdraw = sr::OverdrawTarget{oda.data(), w, h};
    cb.rt.overdraw = sr::OverdrawTarget{odb.data(), w, h};
    ca.rt.color.clear(kBg);
    cb.rt.color.clear(kBg);
    ca.rt.depth.clear();
    cb.rt.depth.clear();

    sr::FrameStats sa, sb;
    auto sta = makeParityState(ca, sa, vu);
    auto stb = makeParityState(cb, sb, vu);
    sr::BackendA a;
    sr::BackendB b;
    b.setThreads(1);   // 本任务固定 1：parallelFor 内联，B@1 与 A 只差分箱（spec §3.1）
    a.draw(m, sta);
    b.draw(m, stb);

    // 牙齿：两侧都真的画了东西（B 全空则下面 memcmp 必红，这条把"空转"单独点名）。
    SR_ASSERT(sa.fragmentsWritten > 0);
    SR_ASSERT(sb.fragmentsWritten > 0);
    // 分箱真的发生了：格数 == 网格 tile 数、条目总数 > 0。
    const int expectTiles = ((w + sr::kTileSizePx - 1) / sr::kTileSizePx) *
                            ((h + sr::kTileSizePx - 1) / sr::kTileSizePx);
    SR_ASSERT_EQ(b.lastTileEntryCounts().size(), expectTiles);
    int64_t entries = 0;
    for (uint32_t c : b.lastTileEntryCounts()) entries += c;
    SR_ASSERT(entries > 0);

    // 三块缓冲逐字节。depth 用 memcmp（float 的 == 对 NaN/−0.0 有坑，memcmp 更严格）。
    compareBytes(ca.colorMem.data(), cb.colorMem.data(), ca.colorMem.size(), 4, w, "color", label);
    compareBytes(ca.depthMem.data(), cb.depthMem.data(), ca.depthMem.size() * sizeof(float),
                 sizeof(float), w, "depth", label);
    compareBytes(oda.data(), odb.data(), oda.size(), 1, w, "overdraw", label);

    // 12 个计数字段完全相等（7 三角形 + 4 片元 + interpClampedCount）。计时字段不参与。
    SR_ASSERT_EQ(sa.drawCalls, sb.drawCalls);
    SR_ASSERT_EQ(sa.trianglesSubmitted, sb.trianglesSubmitted);
    SR_ASSERT_EQ(sa.trianglesClippedOut, sb.trianglesClippedOut);
    SR_ASSERT_EQ(sa.trianglesDegenerate, sb.trianglesDegenerate);
    SR_ASSERT_EQ(sa.trianglesBackfaceCulled, sb.trianglesBackfaceCulled);
    SR_ASSERT_EQ(sa.trianglesRasterized, sb.trianglesRasterized);
    SR_ASSERT_EQ(sa.trianglesOffscreen, sb.trianglesOffscreen);
    SR_ASSERT_EQ(sa.fragmentsCovered, sb.fragmentsCovered);
    SR_ASSERT_EQ(sa.fragmentsWritten, sb.fragmentsWritten);
    SR_ASSERT_EQ(sa.fragmentsDepthRejected, sb.fragmentsDepthRejected);
    SR_ASSERT_EQ(sa.fragmentsShaded, sb.fragmentsShaded);
    SR_ASSERT_EQ(sa.interpClampedCount, sb.interpClampedCount);

    // spec D9 的 A 列：A 的 msRasterCpu **等于** msRaster，不是"约等于"——raster 段的同一次
    // lap 得到的同一个 double 被同时加进两个字段（两者都从 0.0 出发、加的次数与顺序相同）
    // ⇒ 逐位相同，所以这里用 == 而不是容差比较。
    SR_ASSERT(sa.msRasterCpu == sa.msRaster);

    // 线程数=1 时 msRasterCpu（Σ 各 tile raster 墙钟）≈ msRaster（tile pass 墙钟）：
    // 各 tile 的 lap 是 parallelFor 墙钟窗口内互不相交的子区间 ⇒ cpu ≤ wall；又因 tile
    // 任务几乎占满窗口（view 构造/循环开销占比小）⇒ cpu ≥ 0.5×wall。这是"并行度口径自洽"
    // 的可断言关系（spec D9）；N 线程下 cpu ≈ N×wall 留给 Task 4.4。
    SR_ASSERT(sb.msRasterCpu <= sb.msRaster * 1.05 + 1e-9);
    SR_ASSERT(sb.msRasterCpu >= sb.msRaster * 0.5);
    std::printf("[parity] %s %dx%d msRaster=%.6f msRasterCpu=%.6f\n",
                label, w, h, sb.msRaster, sb.msRasterCpu);
}

}  // namespace

SR_TEST(backend_b_at_one_thread_matches_a_byte_for_byte) {
    // 夹具 1：程序立方体（applyPositionColors），golden 姿态。两个分辨率都含边界 tile 不满：
    // 320×180 ⇒ 10×6 网格、末行高 20；160×90 ⇒ 5×3 网格、末行高 26。
    sr::Mesh cube = sr::makeCube(sr::kGoldenCubeSize, true);
    sr::applyPositionColors(cube);
    expectParity(cube, goldenVu(320, 180), 320, 180, "cube");
    expectParity(cube, goldenVu(160, 90), 160, 90, "cube");

    // 夹具 2：跨多 tile 的大三角形。160×90 与 100×70（后者两轴都不满，抓 x/y 双向边界错）。
    const sr::Mesh tri = bigTriangle();
    expectParity(tri, identityVu(), 160, 90, "bigtri");
    expectParity(tri, identityVu(), 100, 70, "bigtri");

    // 夹具 3：两个共面四边形、后画者赢——顺序变异的唯一落点（Review Focus 2）。
    // 先单独证明这个夹具真的行使了重叠与 tie-break：A 的中心像素 == 后画色（绿）、
    // overdraw == 2（两层都覆盖）、深度拒绝 == 0（共面 ⇒ `<=` 全过）。没有这条，
    // "顺序变异红"可能只是夹具恰好有差异，而不是顺序本身可观测。
    const sr::Mesh quads = coplanarQuads();
    {
        Canvas c{160, 90};
        std::vector<uint8_t> od(static_cast<size_t>(160) * 90, 0);
        c.rt.overdraw = sr::OverdrawTarget{od.data(), 160, 90};
        c.rt.color.clear(kBg);
        c.rt.depth.clear();
        sr::FrameStats s;
        auto st = makeParityState(c, s, identityVu());
        sr::BackendA a;
        a.draw(quads, st);
        const uint32_t green = sr::encodeSRGB(sr::LinearColor{0, 1, 0});
        // 取样点 (40,60) 刻意避开四边形的对角线（NDC y=x）：它落在 {0,1,2} 三角形内部、
        // 离各边都远 ⇒ 每个四边形恰有一个三角形覆盖它 ⇒ overdraw 恰为 2（不是对角线上的 1 或 4）。
        SR_ASSERT_EQ(c.rt.color.readPacked(40, 60), green);   // 后画者赢
        SR_ASSERT_EQ(c.rt.overdraw.read(40, 60), 2);          // 两层都覆盖 ⇒ 顺序可观测
        SR_ASSERT_EQ(s.fragmentsDepthRejected, 0);            // 共面 ⇒ 无深度拒绝
    }
    expectParity(quads, identityVu(), 160, 90, "coplanar");
    expectParity(quads, identityVu(), 320, 180, "coplanar");
}
