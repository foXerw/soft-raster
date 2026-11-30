#include "scene/dense_scene.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "harness.h"
#include "math/vec.h"
#include "scene/mesh.h"
#include "test_util.h"

namespace {

// 第 i 层的标称半径。与 dense_scene.cpp 的生成公式同一表达式：
// 这是接口契约（kDenseShellRadiusStep 是公开常量），不是实现细节，允许在测试侧复写。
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
        // 同心。容差不取 0 是因为球面顶点网格本身不对称（θ 环上 max|cos| 与 min|cos|
        // 的浮点值可以差 ~1e-7·r），bbox 中心因此不会精确落回原点；1e-5 覆盖两侧
        // libm 的 sinf/cosf 差异，同时仍能抓住"壳心偏移"的真实 bug（那至少是 1e-2 量级）。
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
