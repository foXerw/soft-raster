// 本文件的用例：backend_b_matches_a_byte_for_byte_at_every_thread_count、
// parity_counters_match_exactly_across_backends_and_thread_counts（spec §3.10 矩阵）、
// backend_b_bin_snapshot_describes_the_last_draw_call、
// backend_b_set_threads_rebuilds_the_pool_on_the_next_draw、b_stage_timers_partition_the_total
// （下面整段文件头讲的是第一条）。
// M9 追加：backend_c_matches_a_within_one_color_step（深度/overdraw/计数逐位、颜色 ≤1）与
// backend_c_color_within_one_step_on_every_fixture（cube/twomats/dense/lit/bigtri/flat 矩阵）。
//
// M8.4 Task 4.4：Backend A 与 Backend B 在 {1, 2, hardware_concurrency} 三档线程数下的
// 逐字节一致性（本里程碑的第一条 parity，Task 4.3 只跑过 B@1）。
//
// 这条用例是整个 M8 的承重墙：B 的"分箱 + tile pass"必须与 A 的"整帧逐像素"产出
// **完全相同**的三块缓冲（color/depth/overdraw）与 12 个计数字段——不管 tile pass 由几个线程跑。
// 成立的理由（spec D3/D4）：几何阶段只跑一次、坐标永远是全帧的，tile 只用 extent∩tileRect
// 限制循环范围；同一像素只属于一个 tile（tile 互不重叠 ⇒ 没有两个线程会写同一像素）、tile 内
// 按提交顺序走 ⇒ 每个像素看到的深度测试序列与 A 完全一致（含 `<=` 的"后画者赢"）。线程数只
// 改变"哪个线程在什么时候处理哪个 tile"，不改变任何一个像素的处理序列。
//
// 线程数矩阵 = {1, 2, 0}：1 = parallelFor 内联（B@1 与 A 的差别只剩分箱，没有调度）；
// 2 = 调用者线程 + 1 个 worker；0 = hardware_concurrency（与 CLI 的 `--threads 0` 同一口径，
// 由 ThreadPool 构造归一化）。本任务是 tile pass 第一次真的并发。
//
// 夹具（每个都跑满三档线程数）：
//   cube      程序立方体（applyPositionColors），golden 姿态；320×180 与 160×90
//   bigtri    跨多 tile 的大三角形；160×90 与 100×70（两轴都不满）
//   coplanar  两个共面四边形、后画者赢——tile 内 slot 顺序变异的唯一落点（Review Focus 2）
//   twomats   assets/obj/twomats.obj 三组材质 ⇒ DC=3 ⇒ 三次分箱 + 三次屏障（同一个 bin 连续
//             begin 三次、同一个池连续三次 parallelFor；FS 走 drawModel 默认的带 mip 贴图路径）
//   dense     renderDenseScene(1600) 同心壳 ⇒ DC=8、overdraw≈8：8 次屏障 + 8 轮 per-tile 统计
//             merge、每像素 8 层深度测试，是并发负载最重的夹具
// 分辨率都含 160×90（tile 网格 5×3，末行 tile 高 26，**不满**，正是边界锚）。
//
// 假测试防线（本项目栽过 6 次）：
//   - "B 根本没跑 tile pass（像素全空）"会红吗？会：每个夹具先断言 A、B 各自
//     fragmentsWritten > 0（真的画了东西），再 memcmp 三块缓冲——B 全空则 color 与 A 不等。
//     另断言 B 的 lastTileEntryCounts() 非空且格数 == 网格 tile 数（分箱真的发生了）。
//   - "B 把 tile 边界算错、最后一行 tile 越界写邻居"会红吗？会：分辨率含边界 tile 不满的
//     形状（160×90 ⇒ 90 = 2×32+26；100×70 ⇒ 100 = 3×32+4、70 = 2×32+6，两轴都不满），
//     整帧 memcmp 会把任何写进邻居 tile 的像素抓出来。
//     Task 5.1 实测补注：只去掉 tile 高度那处夹取（`th = min(kTileSizePx, height - tileY)`
//     改成 `th = kTileSizePx`）时这条**不红**——Debug 在 `view()` 的断言上 abort（不算证据），
//     Release 全绿：`view()` 自己把高度夹回 26 行，`scissor ∩ extent` 也出不了目标。挡住越界的
//     是 view 的断言/夹取与 setupTriangle 的 extent 夹取这两层，不是本条用例。
//   - 顺序变异（反转 bin 遍历）在无重叠夹具上**抓不到**：立方体的可见面互不重叠，顺序无关。
//     所以必须有一个"两个共面四边形、后画者赢"的夹具（coplanar_triangles_last_writer_wins
//     的同族）：共面 ⇒ 深度相等 ⇒ `<=` 让后画者赢，反转顺序就变成先画者赢 ⇒ color 红。
//     该夹具另断言 A 的中心像素 == 后画色、overdraw == 2，证明重叠与 tie-break 真的被行使。
//     Task 4.4 实测（反转 tile 内 slot 顺序，8 夹具 × 3 线程数）：**仍然只有 coplanar 红**，
//     twomats 与 dense 一样抓不到——壳层/盒面的可见三角形互不重叠，顺序无关。
//     Task 5.1 在加了 320×180 矩阵之后重测：结论不变（见任务报告的变异⑨）。
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include "harness.h"
#include "loader/model.h"
#include "math/mat.h"
#include "render/backend_b.h"
#include "render/backend_c.h"   // M9：C 的 parity（先标量微 tile，Task 4/5 再 SIMD）
#include "render/builtin_shaders.h"
#include "render/color.h"
#include "render/render_backend.h"
#include "render/stats.h"
#include "scene/dense_scene.h"
#include "scene/flat_scene.h"
#include "scene/golden_scene.h"
#include "scene/mesh.h"
#include "test_util.h"

#ifndef SR_SOURCE_DIR
#define SR_SOURCE_DIR "."
#endif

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

sr::PipelineState makeParityState(sr::RenderTarget& rt, sr::FrameStats& s,
                                  const sr::VertexUniforms& vu) {
    sr::PipelineState st;
    st.target = &rt;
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

// 一个"场景"= 往给定的 target/stats 上提交若干 draw call。A 与 B 拿到的是**同一个**函数，
// 唯一的差别是传进去的后端引用（dense 夹具直接就是生产函数 renderDenseScene，与"测试与 CLI
// 调同一个函数"的 Ruling 39 同形；其余夹具是 lambda）。
using SceneFn = std::function<void(sr::RenderBackend&, sr::RenderTarget&, sr::FrameStats&)>;

// 单 mesh + 单状态的一次 draw（立方体/大三角形/共面四边形）。引用捕获：mesh 与 vu 必须活到
// 场景被调用完（都在用例的栈上）。
SceneFn meshScene(const sr::Mesh& m, const sr::VertexUniforms& vu) {
    return [&m, &vu](sr::RenderBackend& be, sr::RenderTarget& rt, sr::FrameStats& s) {
        const sr::PipelineState st = makeParityState(rt, s, vu);
        be.draw(m, st);
    };
}

// lit 球的状态：transformVS + blinnPhongPerPixelFS + goldenLitRig() + litDefaultMaterialShade()
//（两个阶段挂同一份 rig/材质，与 renderGoldenSceneLit 同一套；无贴图 ⇒ fu.texture 保持
// nullptr，albedo = 白）。姿态由调用方给（goldenVu(w, h)）。
sr::PipelineState makeLitState(sr::RenderTarget& rt, sr::FrameStats& s,
                                const sr::VertexUniforms& vu) {
    sr::PipelineState st = makeParityState(rt, s, vu);
    st.fragmentShader = sr::blinnPhongPerPixelFS;
    const sr::LightRig& rig = sr::goldenLitRig();
    st.vu.lights = &rig;
    st.fu.lights = &rig;
    st.vu.mat = &sr::litDefaultMaterialShade();
    st.fu.mat = &sr::litDefaultMaterialShade();
    return st;
}

// twomats.obj（三组材质 ⇒ DC=3 ⇒ 三次分箱 + 三次屏障）。载入路径与 test_model.cpp 同一写法
// （SR_SOURCE_DIR 由 CMake 注入）。失败时打一行 [load] 并返回 false：模型为空时后面的比较
// 全是噪声，调用方直接收场。
bool loadTwomats(sr::LoadedModel& out) {
    std::string err;
    const std::filesystem::path obj =
        std::filesystem::path(SR_SOURCE_DIR) / "assets" / "obj" / "twomats.obj";
    const bool ok = sr::loadModel(obj, out, err);
    SR_ASSERT(ok);
    if (!ok) {
        std::printf("[load] twomats 加载失败: %s\n", err.c_str());
        return false;
    }
    SR_ASSERT_EQ(out.model.groups.size(), 3);
    return true;
}

// twomats 场景：姿态/采样用 golden 的那一份，FS 走 drawModel 默认的 texturedFS（带 mip 的
// 三线性采样，贴图路径也进 parity）。引用捕获：模型必须活到场景被调用完（在用例的栈上）。
SceneFn twomatsScene(const sr::LoadedModel& twomats) {
    return [&twomats](sr::RenderBackend& be, sr::RenderTarget& rt, sr::FrameStats& s) {
        sr::FragmentUniforms base;
        base.baseColor = sr::LinearColor{1, 1, 1};   // drawModel 按组覆写成线性 Kd
        base.sampler = sr::goldenSampler();
        sr::drawModel(be, twomats, rt, goldenVu(rt.color.width, rt.color.height), base, &s);
        SR_ASSERT_EQ(s.drawCalls, 3);   // 夹具存在的理由：三组 ⇒ 三次分箱 + 三次屏障
    };
}

// 密集同心壳场景（生产函数 renderDenseScene，DC=8、overdraw≈8）。小预算 1600：实测提交
// 1568 个三角形（−2.0%，makeDenseShells 的取整锯齿，见 dense_scene.h 承诺 (1)）。
SceneFn denseScene() {
    return [](sr::RenderBackend& be, sr::RenderTarget& rt, sr::FrameStats& s) {
        sr::renderDenseScene(1600, rt, &s, be);
        SR_ASSERT_EQ(s.drawCalls, sr::kDenseShells);   // 夹具存在的理由：8 次分箱 + 8 次屏障
    };
}

// compareBytes（逐字节比较 + 首差像素坐标）在 test_util.h：golden-under-B 的共用比较也用它，
// 同一份逻辑不抄两遍。红行指向 test_util.h 里那一份，定位靠消息里的标签
// （夹具@线程数 + 缓冲名 + 首差像素坐标）。

// 12 个计数字段逐个相等（7 三角形 + 4 片元 + interpClampedCount）。计时字段不参与。
// 用一张带名字的表而不是 12 行 SR_ASSERT_EQ：参数化成"8 夹具 × 3 线程数 = 24 次运行"之后，
// 只印表达式与两个值的红行定位不到是哪一档线程数、哪个夹具（Task 4.3 只有 6 次运行且固定
// B@1，用不着）。消息格式与 compareBytes 同一房风（reportFailure + 自带标签的整句）。
void expectCountsEqual(const sr::FrameStats& sa, const sr::FrameStats& sb, const std::string& tag) {
    const struct Field {
        const char* name;
        int64_t a;
        int64_t b;
    } fields[] = {
        {"drawCalls", sa.drawCalls, sb.drawCalls},
        {"trianglesSubmitted", sa.trianglesSubmitted, sb.trianglesSubmitted},
        {"trianglesClippedOut", sa.trianglesClippedOut, sb.trianglesClippedOut},
        {"trianglesDegenerate", sa.trianglesDegenerate, sb.trianglesDegenerate},
        {"trianglesBackfaceCulled", sa.trianglesBackfaceCulled, sb.trianglesBackfaceCulled},
        {"trianglesRasterized", sa.trianglesRasterized, sb.trianglesRasterized},
        {"trianglesOffscreen", sa.trianglesOffscreen, sb.trianglesOffscreen},
        {"fragmentsCovered", sa.fragmentsCovered, sb.fragmentsCovered},
        {"fragmentsWritten", sa.fragmentsWritten, sb.fragmentsWritten},
        {"fragmentsDepthRejected", sa.fragmentsDepthRejected, sb.fragmentsDepthRejected},
        {"fragmentsShaded", sa.fragmentsShaded, sb.fragmentsShaded},
        {"interpClampedCount", sa.interpClampedCount, sb.interpClampedCount},
    };
    for (const Field& f : fields) {
        if (f.a == f.b) continue;
        char msg[256];
        std::snprintf(msg, sizeof msg, "%s %s  实际 %lld  期望 %lld", tag.c_str(), f.name, f.a, f.b);
        srtest::reportFailure(__FILE__, __LINE__, msg);
    }
}

// 同一场景函数，分别跑 A 与 B@threads，比较三块缓冲与 12 个计数字段。
// threads：1 / 2 / 0（0 = hardware_concurrency，池内归一化，兜底 ≥1）。
void expectParity(const SceneFn& scene, int w, int h, unsigned threads, const char* label) {
    Canvas ca{w, h}, cb{w, h};
    std::vector<uint8_t> oda(static_cast<size_t>(w) * h, 0), odb(static_cast<size_t>(w) * h, 0);
    ca.rt.overdraw = sr::OverdrawTarget{oda.data(), w, h};
    cb.rt.overdraw = sr::OverdrawTarget{odb.data(), w, h};
    ca.rt.color.clear(kBg);
    cb.rt.color.clear(kBg);
    ca.rt.depth.clear();
    cb.rt.depth.clear();

    sr::FrameStats sa, sb;
    sr::BackendA a;
    sr::BackendB b;
    b.setThreads(threads);
    scene(a, ca.rt, sa);
    scene(b, cb.rt, sb);
    // 失败信息里的标签带上线程数：三档线程数跑的是同一条用例，红了要知道是哪一档。
    const std::string tag =
        std::string(label) + "@" + (threads == 0 ? std::string("all") : std::to_string(threads));

    // 牙齿：两侧都真的画了东西（B 全空则下面 memcmp 必红，这条把"空转"单独点名）。
    SR_ASSERT(sa.fragmentsWritten > 0);
    SR_ASSERT(sb.fragmentsWritten > 0);
    // setThreads 的承诺：池建好后 threads() 报的是 **worker 数**（0 = auto ⇒ hardware_concurrency，
    // 探测不到时兜底 1）。--threads 0 "用满逻辑核"这条 CLI 承诺在 backend 层就钉在这里。
    const unsigned expectThreads =
        threads == 0 ? std::max(1u, std::thread::hardware_concurrency()) : threads;
    SR_ASSERT_EQ(b.threads(), expectThreads);
    // 分箱真的发生了：格数 == 网格 tile 数、条目总数 > 0（读的是**最后一次** draw call 的分箱）。
    const int expectTiles = ((w + sr::kTileSizePx - 1) / sr::kTileSizePx) *
                            ((h + sr::kTileSizePx - 1) / sr::kTileSizePx);
    SR_ASSERT_EQ(b.lastTileEntryCounts().size(), expectTiles);
    int64_t entries = 0;
    for (uint32_t c : b.lastTileEntryCounts()) entries += c;
    SR_ASSERT(entries > 0);

    // 三块缓冲逐字节。depth 用 memcmp（float 的 == 对 NaN/−0.0 有坑，memcmp 更严格）。
    compareBytes(ca.colorMem.data(), cb.colorMem.data(), ca.colorMem.size(), 4, w, "color", tag.c_str());
    compareBytes(ca.depthMem.data(), cb.depthMem.data(), ca.depthMem.size() * sizeof(float),
                 sizeof(float), w, "depth", tag.c_str());
    compareBytes(oda.data(), odb.data(), oda.size(), 1, w, "overdraw", tag.c_str());

    // 12 个计数字段完全相等（7 三角形 + 4 片元 + interpClampedCount）。计时字段不参与。
    expectCountsEqual(sa, sb, tag);

    // spec D9 的 A 列：A 的 msRasterCpu **等于** msRaster，不是"约等于"——raster 段的同一次
    // lap 得到的同一个 double 被同时加进两个字段（两者都从 0.0 出发、加的次数与顺序相同）
    // ⇒ 逐位相同，所以这里用 == 而不是容差比较。
    SR_ASSERT(sa.msRasterCpu == sa.msRaster);

    // 计时自洽（spec D9）：msRasterCpu = Σ 各 tile raster 墙钟，msRaster = tile pass 墙钟。
    // 上界由线程池的**实际最大并发度**决定（读 thread_pool.h 的 parallelFor，不凭印象）：
    // [0, tileCount) 被切成 chunks = min(tileCount, workerCount()) 块，前 chunks-1 块投给 worker
    // （一个 worker 同时只跑一个任务），最后一块由调用者线程自己跑 ⇒ 任一时刻至多 chunks 个 tile
    // 在跑；每个 tile 的秒表区间又整个落在 rasterWall 的窗口之内 ⇒ Σ tile 墙钟 ≤ 窗口 × chunks。
    // 1.05 是 B@1 那条断言原有的时钟噪声余量，1e-9 兜浮点。下界只要求 > 0：Task 4.3 的
    // `>= 0.5×msRaster`（"tile 任务几乎占满窗口"）在小夹具被抢占时会偶发翻红（4.3 评审 Minor 1），
    // N 线程下 cpu ≈ N×wall 更没有固定比例可钉。"并行度是否被吃到"由 --bench 的 rasterCpu 列
    // 看数字，不靠一条会闪红的断言。
    // 夹具里每个 draw call 用的是同一个 target ⇒ 同一个网格 ⇒ chunks 逐次相同，多 draw call
    // （twomats ×3、dense ×8）时把各次的墙钟与 Σ 各自相加后不等式仍然成立。
    const int tiles = static_cast<int>(b.lastTileEntryCounts().size());
    const int maxConcurrent = std::min(tiles, static_cast<int>(b.threads()));
    SR_ASSERT(sb.msRasterCpu > 0.0);
    SR_ASSERT(sb.msRasterCpu <= sb.msRaster * static_cast<double>(maxConcurrent) * 1.05 + 1e-9);
}

// M9：A 与 C@threads 的 parity。Task 2/4 的 C 是标量微 tile，逐字节等于 A；Task 5 起
// colorTolerance=1（颜色每通道 ≤1），depth/overdraw/counts 仍逐位。与 expectParity 的差别
// 只有后端类型与颜色比较；其余断言（分箱快照、线程数、计时自洽）逐条保留。
void expectParityC(const SceneFn& scene, int w, int h, unsigned threads, const char* label,
                   int colorTolerance) {
    Canvas ca{w, h}, cc{w, h};
    std::vector<uint8_t> oda(static_cast<size_t>(w) * h, 0), odc(static_cast<size_t>(w) * h, 0);
    ca.rt.overdraw = sr::OverdrawTarget{oda.data(), w, h};
    cc.rt.overdraw = sr::OverdrawTarget{odc.data(), w, h};
    ca.rt.color.clear(kBg);
    cc.rt.color.clear(kBg);
    ca.rt.depth.clear();
    cc.rt.depth.clear();

    sr::FrameStats sa, sc;
    sr::BackendA a;
    sr::BackendC c;
    c.setThreads(threads);
    scene(a, ca.rt, sa);
    scene(c, cc.rt, sc);
    const std::string tag =
        std::string(label) + "@C" + (threads == 0 ? std::string("all") : std::to_string(threads));

    SR_ASSERT(sa.fragmentsWritten > 0);
    SR_ASSERT(sc.fragmentsWritten > 0);
    // M9：C 必须真的走了 SIMD micro tile 路径（否则"退回标量"时 parity 仍绿）。
    SR_ASSERT(sc.microTilesEntered > 0);
    SR_ASSERT(sc.simdBlocksExecuted > 0);
    const unsigned expectThreads =
        threads == 0 ? std::max(1u, std::thread::hardware_concurrency()) : threads;
    SR_ASSERT_EQ(c.threads(), expectThreads);
    const int expectTiles = ((w + sr::kTileSizePx - 1) / sr::kTileSizePx) *
                            ((h + sr::kTileSizePx - 1) / sr::kTileSizePx);
    SR_ASSERT_EQ(c.lastTileEntryCounts().size(), expectTiles);
    int64_t entries = 0;
    for (uint32_t n : c.lastTileEntryCounts()) entries += n;
    SR_ASSERT(entries > 0);

    // depth/overdraw 必须逐字节；color 按契约（Task 2/4 = 0，Task 5 = 1）。
    compareBytes(ca.depthMem.data(), cc.depthMem.data(), ca.depthMem.size() * sizeof(float),
                 sizeof(float), w, "depth", tag.c_str());
    compareBytes(oda.data(), odc.data(), oda.size(), 1, w, "overdraw", tag.c_str());
    if (colorTolerance == 0) {
        compareBytes(ca.colorMem.data(), cc.colorMem.data(), ca.colorMem.size(), 4, w, "color",
                     tag.c_str());
    } else {
        compareColorTolerance(ca.colorMem.data(), cc.colorMem.data(), ca.colorMem.size(), 4, w,
                              colorTolerance, "color", tag.c_str());
    }
    expectCountsEqual(sa, sc, tag);
    SR_ASSERT(sa.msRasterCpu == sa.msRaster);   // A 的 D9 口径
    const int tiles = static_cast<int>(c.lastTileEntryCounts().size());
    const int maxConcurrent = std::min(tiles, static_cast<int>(c.threads()));
    SR_ASSERT(sc.msRasterCpu > 0.0);
    SR_ASSERT(sc.msRasterCpu <= sc.msRaster * static_cast<double>(maxConcurrent) * 1.05 + 1e-9);
}

}  // namespace

SR_TEST(backend_c_matches_a_within_one_color_step) {
    // Task 2/4 的 C 与 A 逐字节相同；Task 5 的前向差分把 color 放宽到每通道 ≤1。
    // depth/overdraw/counts 仍逐位（expectParityC 的另外三条断言）。
    const unsigned threadMatrix[] = {1u, 2u, 0u};
    sr::Mesh cube = sr::makeCube(sr::kGoldenCubeSize, true);
    sr::applyPositionColors(cube);
    const sr::Mesh tri = bigTriangle();
    const sr::Mesh quads = coplanarQuads();
    for (const unsigned threads : threadMatrix) {
        expectParityC(meshScene(cube, goldenVu(160, 90)), 160, 90, threads, "cube", 1);
        expectParityC(meshScene(tri, identityVu()), 160, 90, threads, "bigtri", 1);
        expectParityC(meshScene(tri, identityVu()), 100, 70, threads, "bigtri", 1);
        expectParityC(meshScene(quads, identityVu()), 160, 90, threads, "coplanar", 1);
    }
}

SR_TEST(backend_c_color_within_one_step_on_every_fixture) {
    // M9 Review Focus 1 的捕手：C 的前向差分在 lit/textured/dense 场景也不能超过 ±1。
    // 若这里红，按 spec D4 的回退顺序把 offending varying 改成逐 lane 精确（normal→uv→color），
    // 不放宽容差。
    sr::Mesh cube = sr::makeCube(sr::kGoldenCubeSize, true);
    sr::applyPositionColors(cube);
    sr::LoadedModel twomats;
    if (!loadTwomats(twomats)) return;
    const SceneFn dense = denseScene();
    const sr::Mesh sphere = sr::makeUVSphere(1.0f, sr::kGoldenLitStacks, sr::kGoldenLitSlices);
    const SceneFn lit = [&sphere](sr::RenderBackend& be, sr::RenderTarget& rt, sr::FrameStats& s) {
        const sr::PipelineState st =
            makeLitState(rt, s, goldenVu(rt.color.width, rt.color.height));
        be.draw(sphere, st);
    };
    const sr::Mesh tri = bigTriangle();
    // flat 走 baseColor 路径（fragmentShader == nullptr）：不组装 Varyings、不调 FS，
    // C 的覆盖/深度/常量色应逐字节等于 A（比 ±1 更严）。
    const SceneFn flat = [](sr::RenderBackend& be, sr::RenderTarget& rt, sr::FrameStats& st) {
        sr::renderFlatScene(8000, rt, &st, be);
    };
    for (const unsigned threads : {1u, 2u, 0u}) {
        expectParityC(meshScene(cube, goldenVu(320, 180)), 320, 180, threads, "cube", 1);
        expectParityC(twomatsScene(twomats), 160, 90, threads, "twomats", 1);
        expectParityC(dense, 160, 90, threads, "dense", 1);
        expectParityC(lit, 320, 180, threads, "litsphere", 1);
        expectParityC(meshScene(tri, identityVu()), 160, 90, threads, "bigtri", 1);
        expectParityC(flat, 320, 180, threads, "flat", 0);
    }
}

SR_TEST(backend_b_matches_a_byte_for_byte_at_every_thread_count) {
    // 线程数矩阵：1（内联）/ 2（调用者 + 1 worker）/ 0（auto = hardware_concurrency）。
    const unsigned threadMatrix[] = {1u, 2u, 0u};

    // 夹具 1：程序立方体（applyPositionColors），golden 姿态。两个分辨率都含边界 tile 不满：
    // 320×180 ⇒ 10×6 网格、末行高 20；160×90 ⇒ 5×3 网格、末行高 26。
    sr::Mesh cube = sr::makeCube(sr::kGoldenCubeSize, true);
    sr::applyPositionColors(cube);

    // 夹具 2：跨多 tile 的大三角形。160×90 与 100×70（后者两轴都不满，抓 x/y 双向边界错）。
    const sr::Mesh tri = bigTriangle();

    // 夹具 3：两个共面四边形、后画者赢——slot 顺序变异的唯一落点（Review Focus 2；Task 4.4
    // 实测：8 夹具 × 3 线程数下反转 slot 顺序，只有它红）。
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
        const sr::PipelineState st = makeParityState(c.rt, s, identityVu());
        sr::BackendA a;
        a.draw(quads, st);
        const uint32_t green = sr::encodeSRGB(sr::LinearColor{0, 1, 0});
        // 取样点 (40,60) 刻意避开四边形的对角线（NDC y=x）：它落在 {0,1,2} 三角形内部、
        // 离各边都远 ⇒ 每个四边形恰有一个三角形覆盖它 ⇒ overdraw 恰为 2（不是对角线上的 1 或 4）。
        SR_ASSERT_EQ(c.rt.color.readPacked(40, 60), green);   // 后画者赢
        SR_ASSERT_EQ(c.rt.overdraw.read(40, 60), 2);          // 两层都覆盖 ⇒ 顺序可观测
        SR_ASSERT_EQ(s.fragmentsDepthRejected, 0);            // 共面 ⇒ 无深度拒绝
    }

    // 夹具 4：twomats.obj（三组材质 ⇒ DC=3 ⇒ 三次分箱 + 三次屏障），见 loadTwomats/twomatsScene。
    sr::LoadedModel twomats;
    if (!loadTwomats(twomats)) return;   // 模型为空时后面的比较全是噪声，先收场

    // 夹具 5：密集同心壳（生产函数 renderDenseScene，DC=8、overdraw≈8），见 denseScene。
    const SceneFn dense = denseScene();

    for (const unsigned threads : threadMatrix) {
        expectParity(meshScene(cube, goldenVu(320, 180)), 320, 180, threads, "cube");
        expectParity(meshScene(cube, goldenVu(160, 90)), 160, 90, threads, "cube");
        expectParity(meshScene(tri, identityVu()), 160, 90, threads, "bigtri");
        expectParity(meshScene(tri, identityVu()), 100, 70, threads, "bigtri");
        expectParity(meshScene(quads, identityVu()), 160, 90, threads, "coplanar");
        expectParity(meshScene(quads, identityVu()), 320, 180, threads, "coplanar");
        expectParity(twomatsScene(twomats), 160, 90, threads, "twomats");
        expectParity(dense, 160, 90, threads, "dense");
    }
}

// spec §3.10（D17）的矩阵：{程序立方体, twomats.obj, 密集壳, lit 球} × {A, B@1, B@2, B@all}
// × {320×180, 160×90}，外加一个 bigtri（夹具 5，理由见下）。**一条用例、一个循环**（不是 32 条：
// 条数会虚高）；每次 expectParity 渲一次 A、渲一次 B@threads，比三块缓冲的字节与 12 个计数字段，
// 红行带夹具名 + 分辨率 + 线程数。
// 与上面那条 8 夹具用例的分工：那条守"边界形状"（bigtri/coplanar、100×70 两轴都不满），
// 这条守"spec 的四个夹具在两个分辨率上都齐"——新增的覆盖是 twomats/dense 的 320×180 与 lit 球
// （逐像素 Blinn-Phong 这条 FS 路径在 B 下的字节与计数）。名字取自计划 Review Focus 4
// （"per-thread FrameStats 漏 merge"那一行指向的用例）；本条同时比字节，名字只说了计数那一半。
// 夹具 5（Task 5.1 修复轮，控制器裁定）：spec 的四个夹具都是居中物体，**最后一个 tile（右下角）
// 一个片元都没有** ⇒ Review Focus 4 点名的"最后一个 tile 的 stats 不 merge"在它们身上抓不到
// （实测：矩阵绿、上面那条红 18 处）。bigtri 铺到右下角，本条自己才会在那条变异下红。
SR_TEST(parity_counters_match_exactly_across_backends_and_thread_counts) {
    // 夹具 1：程序立方体（applyPositionColors），golden 姿态。
    sr::Mesh cube = sr::makeCube(sr::kGoldenCubeSize, true);
    sr::applyPositionColors(cube);

    // 夹具 2：twomats.obj（DC=3）。
    sr::LoadedModel twomats;
    if (!loadTwomats(twomats)) return;

    // 夹具 3：密集壳（1600 预算，DC=8）。
    const SceneFn dense = denseScene();

    // 夹具 4：lit 球 makeUVSphere(1.0f, 12, 15) + blinnPhongPerPixelFS + goldenLitRig()。
    const sr::Mesh sphere = sr::makeUVSphere(1.0f, sr::kGoldenLitStacks, sr::kGoldenLitSlices);
    const SceneFn lit = [&sphere](sr::RenderBackend& be, sr::RenderTarget& rt, sr::FrameStats& s) {
        const sr::PipelineState st =
            makeLitState(rt, s, goldenVu(rt.color.width, rt.color.height));
        be.draw(sphere, st);
    };

    // 夹具 5：bigtri（Task 5.1 修复轮补，理由见用例注释）。
    const sr::Mesh tri = bigTriangle();

    for (const unsigned threads : {1u, 2u, 0u}) {   // 0 = hardware_concurrency
        expectParity(meshScene(cube, goldenVu(320, 180)), 320, 180, threads, "cube 320x180");
        expectParity(meshScene(cube, goldenVu(160, 90)), 160, 90, threads, "cube 160x90");
        expectParity(twomatsScene(twomats), 320, 180, threads, "twomats 320x180");
        expectParity(twomatsScene(twomats), 160, 90, threads, "twomats 160x90");
        expectParity(dense, 320, 180, threads, "dense 320x180");
        expectParity(dense, 160, 90, threads, "dense 160x90");
        expectParity(lit, 320, 180, threads, "litsphere 320x180");
        expectParity(lit, 160, 90, threads, "litsphere 160x90");
        expectParity(meshScene(tri, identityVu()), 320, 180, threads, "bigtri 320x180");
        expectParity(meshScene(tri, identityVu()), 160, 90, threads, "bigtri 160x90");
    }
}

// M9：C 自己的分箱快照访问器（TILEBIN 与 --bench 的 bin 列消费）。与 B 同契约：
// 正常 draw 有货、空区间分箱全空、早退报"没有分箱"。
SR_TEST(backend_c_exposes_its_own_bin_snapshot) {
    constexpr int kW = 160, kH = 90;
    constexpr int kExpectTiles = 15;
    Canvas c{kW, kH};
    c.rt.color.clear(kBg);
    c.rt.depth.clear();
    sr::FrameStats s;
    sr::BackendC backend;
    backend.setThreads(2);
    const sr::Mesh tri = bigTriangle();
    const sr::PipelineState st = makeParityState(c.rt, s, identityVu());

    backend.draw(tri, st);
    SR_ASSERT_EQ(backend.lastTileCount(), kExpectTiles);
    SR_ASSERT_EQ(backend.lastTileEntryCounts().size(), kExpectTiles);
    SR_ASSERT(backend.lastBinEntryCount() > 0);
    int64_t sum = 0;
    for (uint32_t n : backend.lastTileEntryCounts()) sum += n;
    SR_ASSERT_EQ(backend.lastBinEntryCount(), sum);

    backend.drawRange(tri, st, 0, 0);
    SR_ASSERT_EQ(backend.lastBinEntryCount(), 0);
    SR_ASSERT_EQ(backend.lastTileCount(), kExpectTiles);
    sr::PipelineState noTarget = st;
    noTarget.target = nullptr;
    backend.drawRange(tri, noTarget, 0, 3);
    SR_ASSERT_EQ(backend.lastBinEntryCount(), 0);
    SR_ASSERT_EQ(backend.lastTileCount(), 0);
    SR_ASSERT(backend.lastTileEntryCounts().empty());
}

// setThreads 的 C 版本：懒建、改线程数重建池（与 B 的语义同一份 TiledBackend）。
SR_TEST(backend_c_set_threads_rebuilds_the_pool_on_the_next_draw) {
    Canvas c{32, 32};
    c.rt.color.clear(kBg);
    c.rt.depth.clear();
    sr::FrameStats s;
    sr::BackendC backend;
    const sr::Mesh tri = bigTriangle();
    const sr::PipelineState st = makeParityState(c.rt, s, identityVu());
    backend.setThreads(4);
    SR_ASSERT_EQ(backend.threads(), 4);
    backend.draw(tri, st);
    SR_ASSERT_EQ(backend.threads(), 4);
    backend.setThreads(2);
    SR_ASSERT_EQ(backend.threads(), 2);
    backend.draw(tri, st);
    SR_ASSERT_EQ(backend.threads(), 2);
    backend.setThreads(0);
    SR_ASSERT_EQ(backend.threads(), 0);
    backend.draw(tri, st);
    SR_ASSERT_EQ(backend.threads(), std::max(1u, std::thread::hardware_concurrency()));
}

// R-P34：`--bench` 打印的 "bin entries N / tiles M" 描述的是**最后一次 drawRange**，早退的
// 那次也算。这条钉住访问器的契约——早退路径（无目标 / 空索引数组）必须把分箱快照归零，
// 否则 `runOffscreen` 打印的是**上一次** draw call 的分箱，标签就成了撒谎。
// 三种"上一次"必须可区分：
//   正常 draw        ⇒ entries > 0、tiles == 网格 tile 数（分箱有货）
//   空索引区间       ⇒ entries == 0、tiles == 网格 tile 数（分箱全空——网格是真的建了的）
//   早退（无目标/空索引数组）⇒ entries == 0、tiles == 0（根本没有分箱）
// A 下没有分箱，--bench 打印 n/a 而不是 0（"没有分箱"与"分箱全空"不是同一个数字）。
SR_TEST(backend_b_bin_snapshot_describes_the_last_draw_call) {
    constexpr int kW = 160, kH = 90;   // 5×3 = 15 个 tile
    constexpr int kExpectTiles = 15;
    Canvas c{kW, kH};
    c.rt.color.clear(kBg);
    c.rt.depth.clear();
    sr::FrameStats s;
    sr::BackendB b;
    b.setThreads(2);
    const sr::Mesh tri = bigTriangle();
    const sr::PipelineState st = makeParityState(c.rt, s, identityVu());
    const auto sumCounts = [&b]() {
        int64_t sum = 0;
        for (const uint32_t n : b.lastTileEntryCounts()) sum += n;
        return sum;
    };

    b.draw(tri, st);
    SR_ASSERT_EQ(b.lastTileCount(), kExpectTiles);
    SR_ASSERT_EQ(b.lastTileEntryCounts().size(), kExpectTiles);
    SR_ASSERT(b.lastBinEntryCount() > 0);
    // 单一真源：总数就是逐 tile 数组之和——--bench 打印的 N 读的是 entryCount()，不许在别处另算。
    SR_ASSERT_EQ(b.lastBinEntryCount(), sumCounts());

    // 空索引区间：drawRange 走的是正常路径（目标有效、索引数组非空），只是区间里有 0 个三角形
    // ⇒ bin 照常 begin，网格有 15 个 tile、条目 0 个。
    b.drawRange(tri, st, 0, 0);
    SR_ASSERT_EQ(b.lastBinEntryCount(), 0);
    SR_ASSERT_EQ(b.lastTileCount(), kExpectTiles);
    SR_ASSERT_EQ(sumCounts(), 0);

    // 再画一次：证明上面那次"空分箱"没有把容器弄坏。
    b.draw(tri, st);
    SR_ASSERT_EQ(b.lastTileCount(), kExpectTiles);
    SR_ASSERT(b.lastBinEntryCount() > 0);

    // 早退路径一：target == nullptr。
    sr::PipelineState noTarget = st;
    noTarget.target = nullptr;
    b.drawRange(tri, noTarget, 0, 3);
    SR_ASSERT_EQ(b.lastBinEntryCount(), 0);
    SR_ASSERT_EQ(b.lastTileCount(), 0);
    SR_ASSERT(b.lastTileEntryCounts().empty());

    // 早退路径二：索引数组为空（draw() 整网格入口）。
    b.draw(sr::Mesh{}, st);
    SR_ASSERT_EQ(b.lastBinEntryCount(), 0);
    SR_ASSERT_EQ(b.lastTileCount(), 0);
    SR_ASSERT(b.lastTileEntryCounts().empty());
}

// setThreads 的契约（Task 4.4：真的重建池，且懒建）：改线程数之后，下一次 drawRange 用的是
// **新**池；setThreads 本身不起线程。两个变异各自红在不同的断言：
//   - 忘了 `pool_.reset()`（只记请求值）⇒ 池沿用旧 worker 数 ⇒ 第一次 draw 后的 4 仍绿、
//     改成 2 之后 `threads()` 停在 4 ⇒ 红；
//   - 退回 Task 4.3 的"setThreads 里立刻建池"⇒ `setThreads(0)` 之后、draw 之前读到的是
//     hardware_concurrency 而不是请求值 0 ⇒ 红（懒建也是 `--backend a` 启动时那次无条件
//     setThreads 不白起一池线程的前提）。
SR_TEST(backend_b_set_threads_rebuilds_the_pool_on_the_next_draw) {
    Canvas c{32, 32};   // 1 个 tile：画什么都只跑一条 tile 任务，这条只关心池
    c.rt.color.clear(kBg);
    c.rt.depth.clear();
    sr::FrameStats s;
    sr::BackendB b;
    const sr::Mesh tri = bigTriangle();
    const sr::PipelineState st = makeParityState(c.rt, s, identityVu());

    // 池未建：threads() 报请求值。
    b.setThreads(4);
    SR_ASSERT_EQ(b.threads(), 4);
    b.draw(tri, st);
    SR_ASSERT_EQ(b.threads(), 4);   // 池已建：报 worker 数

    // 改线程数：旧池被丢掉（析构 join），新池在**下一次** drawRange 才建。
    b.setThreads(2);
    SR_ASSERT_EQ(b.threads(), 2);
    b.draw(tri, st);
    SR_ASSERT_EQ(b.threads(), 2);

    // 0 = auto：未建池时如实报 0，建池后才是 hardware_concurrency（探测不到时兜底 1）。
    b.setThreads(0);
    SR_ASSERT_EQ(b.threads(), 0);
    b.draw(tri, st);
    SR_ASSERT_EQ(b.threads(), std::max(1u, std::thread::hardware_concurrency()));
}

// spec D9：B 的四段仍在**同一条时间轴**上。msVertex/msClip/msSetup 是几何阶段同一只秒表的 lap，
// msRaster 是 tile pass 的墙钟（join 前后各读一次，**不是** Σ 线程时间）⇒ 四段之和 ≤ msTotal，
// 比值 ∈ [0.5, 1.05]——与 A 的 stage_timers_partition_the_total 同一口径。那条只构造 BackendA、
// 不覆盖 B（Task 4.4 的 brief Step 5 变异③ 先核实了这一点），所以 B 的版本落在本文件。
//
// 牙齿（变异③：把 msRaster 写成 Σ per-tile）：N≥2 时 raster 段变成 N 条时间轴的和，
// 比值 ≈ (几何 + N×墙钟) / 总 > 1.05 ⇒ 红。N=1 时各 tile 区间首尾相接、Σ ≈ 墙钟，**抓不到**
// ——所以矩阵里必须有 N≥2，而且每次 draw 的 tile pass 要足够重，线程唤醒延迟才不会把并行重叠
// 抹平：夹具用密集壳 320×180（60 个 tile、8 次 draw call），不用立方体 160×90（Debug 下一次
// draw 的 raster 只有 0.1–0.2 ms，R84 的"重复到 msTotal ≥ 2.0ms"凑得够时间、凑不出重叠）。
SR_TEST(b_stage_timers_partition_the_total) {
    constexpr int kW = 320, kH = 180;
    constexpr int kBudget = 1600;
    constexpr double kMinTotalMs = 2.0;   // R84：计时断言的前提（单次 draw 的 lap 可能小于时钟分辨率）
    for (const unsigned threads : {1u, 2u, 0u}) {
        Canvas c{kW, kH};
        c.rt.color.clear(kBg);
        sr::FrameStats stats;
        sr::BackendB b;
        b.setThreads(threads);

        // 先用一次 1×1 网格的小 draw 把池建起来，再清零统计：第一次 drawRange 懒建池，线程创建
        // 的时间落在 msTotal 里却不属于四段中的任何一段（那是"建池"不是"分阶段"），不该进这条
        // 用例的账。B 的池与 target 无关，所以这一步用一个顺手的小画布即可。
        {
            Canvas warm{1, 1};
            warm.rt.color.clear(kBg);
            warm.rt.depth.clear();
            sr::FrameStats warmStats;
            b.draw(bigTriangle(), makeParityState(warm.rt, warmStats, identityVu()));
        }
        stats.reset();

        // 每次 renderDenseScene = 8 次 drawRange（8 层壳各一次分箱 + 一次屏障），stats 跨次累加。
        for (int i = 0; i < 100000 && stats.msTotal < kMinTotalMs; ++i) {
            sr::renderDenseScene(kBudget, c.rt, &stats, b);
        }
        SR_ASSERT(stats.msTotal >= kMinTotalMs);
        SR_ASSERT(stats.msVertex > 0.0);
        SR_ASSERT(stats.msClip > 0.0);
        SR_ASSERT(stats.msSetup > 0.0);
        SR_ASSERT(stats.msRaster > 0.0);
        const double sum = stats.msVertex + stats.msClip + stats.msSetup + stats.msRaster;
        const double ratio = sum / stats.msTotal;
        SR_ASSERT(ratio >= 0.5);
        SR_ASSERT(ratio <= 1.05);
    }
}
