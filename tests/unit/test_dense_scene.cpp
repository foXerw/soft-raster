#include "scene/dense_scene.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "app/scene.h"   // SceneState.modelLabel / setDenseFixtureLabel（scene.cpp 无 Win32，可被 tests 链接）
#include "harness.h"
#include "math/vec.h"
#include "render/render_backend.h"
#include "render/stats.h"
#include "scene/mesh.h"
#include "test_util.h"

namespace {

// 第 i 层的标称半径。与 dense_scene.cpp 的生成公式同一表达式。
// 复写公式可以，但要清楚它的副作用：本 helper 随常量同步变化，所以这里只约束
// **相对关系**、锚不住**绝对值**——评审 I-1 的算术：step 0.02→0.01 时四条用例
// 全绿。绝对值由 dense_shells_spec_identity_values_are_anchored 用数字字面量单独钉。
float shellRadius(int i) {
    return 1.0f - sr::kDenseShellRadiusStep * static_cast<float>(sr::kDenseShells - 1 - i);
}

bool vec3Finite(const sr::Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

}  // namespace

// 钉住夹具的两条几何契约：同心（bounds 中心重合于原点）+ 半径**升序**（out[0] 最内层）。
// 升序为什么值得这么重的断言：提交顺序 = 绘制顺序，内层先画才能被外层逐层覆盖，
// 这正是 overdraw≈8 的来源；顺序一反转，深度测试会把内层全数拒掉，夹具静默退化成
// overdraw≈1，fps 对照表整个失去意义，而"总数在预算内"式的断言对此完全无感。
SR_TEST(dense_shells_are_concentric_and_radius_ascending) {
    std::vector<sr::Mesh> out;
    sr::makeDenseShells(8000, out);
    SR_ASSERT_EQ(out.size(), sr::kDenseShells);
    for (int i = 0; i < sr::kDenseShells; ++i) {
        // 同心（**副锚**，容差 1e-5）。中心偏移的量级取决于 slices 奇偶（实测）：
        // 偶数 slices（本预算 8000 给 32）⇒ θ 网格同时命中 cos=±1 的对称点，中心 ≈0；
        // 奇数 slices（50000 那档给 79）⇒ 网格命不中 −x 极值，center.x 偏移
        // ≈ r(1−cos(π/slices))/2 ≈ 3.9e-4，比本容差大 40 倍（slices=31 时 2.6e-3）。
        // 所以同心性的**主锚**是下面的逐顶点球面断言（对任意奇偶都成立）；
        // 这条只在 slices 为偶数的预算下有效，后续照抄"bbox 中心+1e-5"到别的预算会假红。
        // 1e-5 是偶数网格下两侧 libm sinf/cosf 舍入差（<1e-6）的余量。
        expectVec3Near(out[i].boundCenter(), 0, 0, 0, 1e-5f);
        // 逐顶点落在标称球面上。这条同时钉住半径的**数值**与**顺序**——
        // 把半径序列反转的变异会让 out[0] 的顶点长度变成 1.0 而非 0.86，此处即红；
        // 下面的"严格递增"是第二道闸（单看递增抓不到整体错位，单看球面抓不到乱序等半径）。
        const float r = shellRadius(i);
        for (const sr::Vec3& p : out[i].positions) {
            SR_ASSERT_NEAR(sr::length(p), r, 1e-4f);
        }
    }
    // 相邻层的标称半径比 ≥ 1/0.98 ≈ 2%，远大于浮点噪声，所以裸 > 比较是安全的。
    for (int i = 1; i < sr::kDenseShells; ++i) {
        SR_ASSERT(out[i].boundRadius() > out[i - 1].boundRadius());
    }
}

SR_TEST(dense_shells_triangle_count_is_within_five_percent_of_the_budget) {
    // **提交口径**：本用例断言的是 indices.size()/3（即 Mesh::triangleCount()），
    // 它不等于光栅口径。makeUVSphere 的两极是共位顶点（i=0 与 i=stacks 环的 sinφ=0，
    // 整环塌到一点），所以每层顶/底扇形各有 slices 个三角形有两条边重合，
    // triangle_geom.h 会以 area2≈0 判 Degenerate 拒掉——它们计入提交数但永远产生不了像素。
    // "每个提交的三角形都有像素"式的断言在这里永远是假的；光栅口径由 Task 1.2 单独统计。
    // 而且这些退化不是"白提交"而是**几何孔**：顶/底极冠各 slices 个三角形塌掉后，
    // 冠带（phi∈[0,π/stacks) 与镜像）没有任何有效三角形覆盖；8 层共用同一套 tessellation，
    // 冠孔逐层重合 ⇒ 交集屏幕区 overdraw=0（露背景），不是 kDenseShells−1。
    // 机理与实测证据见 dense_scene.h 承诺(2)；overdraw 均匀性断言必须按占比写。
    std::vector<sr::Mesh> out;
    const int n = sr::makeDenseShells(8000, out);
    SR_ASSERT_EQ(out.size(), sr::kDenseShells);
    int sum = 0;
    for (const sr::Mesh& m : out) sum += m.triangleCount();
    SR_ASSERT_EQ(n, sum);
    // ±5% 而不是精确等于：反解里有两处整数 round()（slices 与 stacks 各一处），
    // 2·slices·(stacks−1) 对任意预算不可能精确命中，函数契约本来就不承诺精确
    // （见 dense_scene.h 注释）。夹具的真实需求只是"overdraw≈8 × 数万片元"，
    // 三角形数 ±5% 折算成 fps 的偏差远小于计时噪声；写成 == 只是把测试钉死在
    // 今天的取整方向上，属于假精确。
    SR_ASSERT(n >= 7600 && n <= 8400);
    // **连调两次**才有牙：这是变异"删掉 out.clear()"的捕夹——删掉后第二次调用
    // 会让 out.size() 变成 16，只调一次则任何断言都抓不到它。
    const int n2 = sr::makeDenseShells(8000, out);
    SR_ASSERT_EQ(out.size(), sr::kDenseShells);
    SR_ASSERT_EQ(n2, n);
}

SR_TEST(dense_shells_have_normals_uvs_and_no_nonfinite_positions) {
    // 用验收量级（spec §10.1 的 5–10 万三角形区间）的预算，而不是只测 8000 这一档：
    // 反解公式要在真实工作区间同样成立，测试夹具与被测对象用同一个数域才有外推力。
    std::vector<sr::Mesh> out;
    sr::makeDenseShells(50000, out);
    SR_ASSERT_EQ(out.size(), sr::kDenseShells);
    for (const sr::Mesh& m : out) {
        SR_ASSERT(!m.positions.empty());
        // 属性数组与位置同长：lit shader 逐顶点取 normals[i]/uvs[i]，错位不会崩，
        // 只会静默画错——所以长度断言必须在。
        SR_ASSERT_EQ(m.normals.size(), m.positions.size());
        SR_ASSERT_EQ(m.uvs.size(), m.positions.size());
        for (size_t v = 0; v < m.positions.size(); ++v) {
            SR_ASSERT(vec3Finite(m.positions[v]));
            SR_ASSERT(vec3Finite(m.normals[v]));
            // 法线是单位方向（makeUVSphere 里法线=单位球面方向，未显式归一化，
            // 长度对 1 的偏差 ~1e-7）。抓的是"法线被拷成位置/忘写"这类错位。
            SR_ASSERT_NEAR(sr::length(m.normals[v]), 1.0f, 1e-5f);
        }
        // 索引必须落在界内：越界索引在几何阶段无声无息，到绘制时才炸成 UB。
        for (const uint32_t ix : m.indices) {
            SR_ASSERT(static_cast<size_t>(ix) < m.positions.size());
        }
    }
}

SR_TEST(dense_shells_zero_or_negative_budget_yields_empty_not_a_crash) {
    std::vector<sr::Mesh> out;
    // 先装满再给非法预算：证明 ≤0 分支会**清空** out（返回空壳），而不是"不碰入参"。
    // 若只测 fresh 空 vector，"budget≤0 时直接 return"这种没 clear 的实现也能过关。
    sr::makeDenseShells(8000, out);
    SR_ASSERT(!out.empty());
    SR_ASSERT_EQ(sr::makeDenseShells(0, out), 0);
    SR_ASSERT(out.empty());
    SR_ASSERT_EQ(sr::makeDenseShells(-5, out), 0);
    SR_ASSERT(out.empty());
}

// 数值字面量锚（修复轮 1，评审 I-1；修复轮 2 改正本注释的算术证明）。其余用例引用
// 常量、或复写常量参与的表达式，所以它们约束的是"相对结构"：常量本身变了，断言会跟着
// 一起挪，值就脱锚了。真正**隐形**的两个变异（Task 1.2 变异取证，非纸面推演）：
//  * kDenseShellRadiusStep 0.02→0.01：用例 1 的 shellRadius 复写了同一个常量 ⇒ 相对
//    结构不变，同心/升序/±5% 预算/法线属性四条全绿，只有本锚的字面量 rInner=0.86 与
//    step=0.02 红（实测 2 处断言红）。
//  * kDenseShells 8→16：per=500⇒slices=22（偶数 ⇒ 同心副锚仍绿）、总 7744 仍落
//    [7600,8400]，dense_shells 套件内四条全绿，只有本锚的字面量红（实测 3 处：常量 8、
//    size 8、rInner 0.86）。注意"四条全绿"的范围**只在 dense_shells 套件内**：全套件下
//    dense_scene_covers 的占比锚在 →16 时同样红（r_min→0.70 ⇒ 补波真取证实测占比 47.1%
//    < 66%，见下面占比锚注释与 wave-m81 报告），那正是占比锚有牙的证据，不是本锚的功劳被分薄。
// 旧证明曾写"kDenseShells 8→4 四条全绿"——**错**：8→4 时 per=2000⇒slices=45 恰为奇数，
// 用例 1 的同心副锚（boundCenter，容差 1e-5）会红出 center.x≈1.1e-3（实测 4 处）。那是
// 网格奇偶的巧合，不是锚的功劳；锚的正当性由上面两个**真隐形**变异承载（假注释比无注释危险）。
// 本用例因此只写**字面量**：层数、步长、最内/最外层的实际几何半径。
// kDenseShells 在 plan 里是可调旋钮（A 过门时提 12/16，"改夹具不改门"），本锚不是
// 拦着调参，而是让调参必须响：**动旋钮 = 同时、有意识地改三处**——
// dense_scene.h 的常量、本用例的字面量、以及 sink.h:40 `kOverdrawRampTop = 8`
// 与依赖它的"overdraw 8 档"色阶断言（plan 的调参规程）。
SR_TEST(dense_shells_spec_identity_values_are_anchored) {
    SR_ASSERT_EQ(sr::kDenseShells, 8);
    // 0.02f 字面量与被测常量同源于 IEEE-754 舍入，容差 1e-9 只用于避开
    // "常量被改成可整除但不同值的 0.0200001"这类漏网；step 改成 0.01 差 1e-2，必红。
    SR_ASSERT_NEAR(sr::kDenseShellRadiusStep, 0.02f, 1e-9f);
    std::vector<sr::Mesh> out;
    sr::makeDenseShells(8000, out);
    SR_ASSERT_EQ(out.size(), 8);  // 字面量，不是 kDenseShells
    // 几何侧的字面量：最内层球面半径 0.86、最外层 1.00（= r_i 公式的两端点）。
    // 取每层 positions[0]：i=0、j=0 的顶点恒为精确 (0, r, 0)
    //（sin(0)=0、cos(0)=1 无舍入），它的长度不含任何网格几何误差，就是标称半径本身。
    if (!out.empty()) {
        const float rInner = sr::length(out.front().positions[0]);
        const float rOuter = sr::length(out.back().positions[0]);
        SR_ASSERT_NEAR(rInner, 0.86f, 1e-4f);
        SR_ASSERT_NEAR(rOuter, 1.00f, 1e-4f);
    }
}

// ---- Task 1.2：renderDenseScene —— 夹具第一次被真的渲染，overdraw 对着量 ----------------

// 夹具自己的锚（Review Focus 5）：这个场景的存在意义是"每像素 ≈ kDenseShells 层着色"，
// 如果渲染出来的 overdraw 只有 1（或任何与层数无关的量），M8 的 A/B fps 表就是空转。
// 三条事实决定了断言的形状（见 dense_scene.h 承诺(2) 与 spec R-P14/R-P15）：
//  * **overdraw 是覆盖口径**（render_backend.cpp:86 "覆盖即计，含随后被深度拒掉的"），
//    与提交顺序无关 ⇒ 抓"外层先画"的变异靠的是下面的**深度/着色**断言，不是 max 断言。
//  * 极冠有孔（makeUVSphere 扇形对角线缺陷）⇒ "所有覆盖像素都落 8 档"字面不可达，
//    均匀性必须按**占比**写，容差从预算几何推（下面详述）。
//  * 提交数 ≠ 光栅数（两极退化被 Setup 判 Degenerate 拒掉）⇒ 不许假设"每个提交的
//    三角形都产像素"。
SR_TEST(dense_scene_covers_the_silhouette_about_shell_count_times) {
    constexpr int kW = 160, kH = 120;
    constexpr int kBudget = 1600;   // 小预算快跑；实测提交数 1568（−2.0%，锯齿见 R-P15，
                                    // 断言一律引用同预算的 makeDenseShells 返回值，不写字面预算）
    Canvas canvas(kW, kH);
    std::vector<uint8_t> od(static_cast<size_t>(kW) * kH, 0);
    canvas.rt.overdraw = sr::OverdrawTarget{od.data(), kW, kH};
    sr::BackendA backend;
    sr::FrameStats stats;
    sr::renderDenseScene(kBudget, canvas.rt, &stats, backend);

    // 提交口径锚：renderDenseScene 与 makeDenseShells 是同一套几何（同一个生产函数），
    // 提交三角形数必须等于夹具返回值；DC = 层数（spec §3.8：每层独立 draw call）。
    std::vector<sr::Mesh> shells;
    const int submitted = sr::makeDenseShells(kBudget, shells);
    SR_ASSERT_EQ(stats.trianglesSubmitted, submitted);
    SR_ASSERT_EQ(stats.drawCalls, sr::kDenseShells);
    // 提交 ≠ 光栅（事实 2）：两极退化 + 背面剔除都发生在 Setup，两者必须都非零地把
    // 光栅数压到提交数以下。写成 == 的那类断言（"每个提交三角形都产像素"）在这条
    // 夹具上永远是假的——那才是"实现正确但永远不可能红"的反面教材。
    SR_ASSERT(stats.trianglesDegenerate > 0);
    SR_ASSERT(stats.trianglesRasterized < stats.trianglesSubmitted);

    // overdraw 缓冲的三个独立统计。
    long long sum = 0;
    int covered = 0;      // overdraw > 0 的像素数
    int atShells = 0;     // overdraw == kDenseShells 的像素数
    int mx = 0;
    for (int y = 0; y < kH; ++y) {
        for (int x = 0; x < kW; ++x) {
            const int v = od[static_cast<size_t>(y) * kW + x];
            sum += v;
            if (v > 0) ++covered;
            if (v == sr::kDenseShells) ++atShells;
            if (v > mx) mx = v;
        }
    }

    SR_ASSERT(stats.fragmentsShaded > 0);
    // 非孔区严格 8 档：抓"层数腰斩/几何塌了"这类整体失效（孔只影响占比，不影响 max）。
    SR_ASSERT_EQ(mx, sr::kDenseShells);
    // 两个独立计数互相印证：光栅每计一次 covered 就 overdraw.add 一次，
    // 全帧缓冲 ⇒ 总和必须严格相等。uint8 饱和在 255 档，本夹具上限 8 碰不到。
    SR_ASSERT_EQ(stats.fragmentsCovered, sum);

    // **顺序锚**（变异①的真捕手，评审修复轮 1 判为"正确且完备"）：内层先画 ⇒ 每个外层
    // 片元都比深度缓冲里的内层更近 ⇒ 零深度拒绝、covered 全部走到 shading。把提交顺序
    // 反转（外层先画）后内壳全被深度拒掉，这两条当场红——实测 shaded 掉到 3032（恰等于
    // 外层覆盖面积）、rejected=17740，且 covered − shaded == depthRejected 严格成立
    //（3032 + 17740 = 20772；blinnPhongPerPixelFS 永不 discard，该恒等式由评审独立核实）。
    // 两条已被证伪的旧预期都记录在此，防止下一个人再照抄：brief 原话"反转后
    // max==kDenseShells 红"在"覆盖即计"语义（render_backend.cpp:86）下不成立——反动的
    // 是深度拒绝不是覆盖；任务书另一句"反转后 trianglesRasterized 变小"同样不成立——
    // rasterized 计在 Setup 接受之后，与深度/顺序无关。
    SR_ASSERT_EQ(stats.fragmentsDepthRejected, 0);
    SR_ASSERT_EQ(stats.fragmentsShaded, stats.fragmentsCovered);

    // 占比锚（事实 1；推导按 R-P17/R-P18 修复轮 1 改写——旧版把 28% 缺口归因于冠孔、
    // 还把 r_min/r_max=0.86 当 cos(22.5°) 用，是假陈述，会误导下一个调参的人）：
    // "整片 8 档"字面不可达（R-P14），但多数覆盖像素必须落 8 档。**主导项是壳间环带**：
    // 8 层同心球的轮廓半径不同（屏幕半径 ∝ r_i），只有最内层盘（r_min = 1 − 0.02·7 = 0.86）
    // 之内才被全部 8 层覆盖 ⇒ at8/covered ≈ 最内盘面积/最外盘面积 ≈ 0.86² ≈ 0.74（上界）。
    // 实测 **71.9%**（2180/3032，160×120/budget1600，MSVC Debug；g++ 侧同断言绿）。
    // 极冠孔的贡献 **< 0.5pp**，不是那 2pp 缺口的大头：eye@+Z 下北极投影贴在轮廓上缘、
    // 孔区与轮廓外背景连通 ⇒ 不是盘中央的封闭洞（与 m6_lit_sphere 把极转进盘内的肉眼
    // 差异同源）。下界 66%：0.74 再扣掉透视/边缘像素化/两侧 libm 差异后仍有 ~8pp 余量。
    // 这条**有牙**（M8.1 补波真取证，R-P20 纪律：标"取证"必须当场跑过本过滤器）：把
    // kDenseShells 临时改 16 后跑 `--only dense_scene_covers`，本断言红——实测
    // covered=2920、at8=1376 ⇒ 占比 47.1% < 66%（r_min=1−0.02·15=0.70 ⇒ 环带上界
    // 0.70²=0.49，透视/边缘取整再吃掉一点）。命令、完整红法与还原确认见 wave-m81 报告。
    // 修复轮 1 只跑了 dense_shells、没跑本用例就写"取证"，那正是 R-P20 记的账。
    SR_ASSERT(covered > 0);
    SR_ASSERT(static_cast<long long>(atShells) * 100 >= 66 * covered);
    // 非均匀性也在场（壳间环带的存在证明，孔只是配角）：全落 8 档意味着"环带不存在"的
    // 假陈述复活；这条同时给上一行的占比断言兜底（covered==atShells 时占比退化成 1）。
    SR_ASSERT(atShells < covered);
}

SR_TEST(dense_scene_is_deterministic_across_two_runs) {
    // fps 表的资格前提：同一个预算渲两遍必须逐字节相同（颜色 + 深度 + 计数）。
    // 夹具里没有任何时间/随机项；这条断言的是**实现**没有偷偷引入（逐帧重建几何的
    // 分配顺序、单例初始化次序都会在红线上漂）。
    constexpr int kW = 160, kH = 120;
    Canvas canvas(kW, kH);
    sr::BackendA backend;
    sr::FrameStats s1;
    sr::renderDenseScene(1600, canvas.rt, &s1, backend);
    const std::vector<uint8_t> colorSnap = canvas.colorMem;
    const std::vector<float> depthSnap = canvas.depthMem;
    sr::FrameStats s2;
    sr::renderDenseScene(1600, canvas.rt, &s2, backend);
    // SR_ASSERT_EQ 只吃整型 ⇒ memcmp 用 SR_ASSERT 包（brief 明说）。
    SR_ASSERT(std::memcmp(colorSnap.data(), canvas.colorMem.data(), colorSnap.size()) == 0);
    SR_ASSERT(std::memcmp(depthSnap.data(), canvas.depthMem.data(), depthSnap.size()) == 0);
    SR_ASSERT_EQ(s2.trianglesSubmitted, s1.trianglesSubmitted);
    SR_ASSERT_EQ(s2.drawCalls, s1.drawCalls);
    SR_ASSERT_EQ(s2.fragmentsCovered, s1.fragmentsCovered);
    SR_ASSERT_EQ(s2.fragmentsShaded, s1.fragmentsShaded);
}

// 修复轮 1 · 评审 Important #1：HUD 第二行的模型标签必须跟着画面走。dense 分支画的是
// 8 层同心壳，标签若仍显示兜底的 CUBE 就是"标签撒谎"（M7 BACK 位、R-P19 同族规矩）。
// 赋值收在**被 tests 链接的 scene.cpp** TU 里（main.cpp 不在链接范围），所以删掉赋值
// 会被本用例断言级抓到——肉眼验收不再是这条规矩的唯一守门人。
SR_TEST(dense_scene_hud_label_says_dense_not_cube) {
    app::SceneState scene;
    app::AppOptions opts;
    SR_ASSERT(scene.modelLabel == "CUBE");            // 兜底基线（scene.h 字段默认值）
    opts.denseTriangles = 4000;
    app::setDenseFixtureLabel(scene, opts);
    SR_ASSERT(scene.modelLabel == "DENSE");           // 夹具在画时标签必须说实话
    // 门收在 helper 自己：denseTriangles==0 时**一个字段都不许碰**（立方体/OBJ 的标签
    // 由各自路径管理，夹具 helper 不许越界改写——"没给旗标 ⇒ 一行代码都不该走到"的 HUD 侧对应物）。
    app::SceneState objLike;
    objLike.modelLabel = "thing.obj";
    app::AppOptions off;
    app::setDenseFixtureLabel(objLike, off);
    SR_ASSERT(objLike.modelLabel == "thing.obj");
}
