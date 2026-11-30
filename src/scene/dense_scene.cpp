#include "scene/dense_scene.h"

#include <algorithm>
#include <cmath>

#include "scene/mesh.h"

namespace sr {

int makeDenseShells(int triangleBudget, std::vector<Mesh>& out) {
    out.clear();
    if (triangleBudget <= 0) return 0;

    // 每层预算 = 总预算 ÷ 层数（整数除法）；下限 6 是 makeUVSphere 能产出的最小
    // 球（2 stacks × 3 slices 的赤道带 = 2·3·(2−1) = 6 个三角形）。
    const int per = std::max(6, triangleBudget / kDenseShells);

    // 反解推导：makeUVSphere(r, stacks, slices) 的索引三角形数 = 2·slices·(stacks−1)
    //（mesh.cpp 的环循环：顶/底扇形行各 slices 个，中间 stacks−2 行各 2·slices 个）。
    // 要它 ≈ per。分解不唯一，这里取"赤道分段数 ≈ √per"：
    //   slices = round(√per)  ⇒  stacks = round(per/(2·slices)) + 1 ≈ √per/2 + 1。
    // 经线粒度只给赤道一半的理由：UV 球的环向极点渐密，极点附近本就不需要等份的
    // stacks，砍半省下的三角形几乎不影响可见精度。两处 round() 正是"不承诺精确等于
    // 预算"的来源——实测偏差区间见头文件承诺 (1)（验收段 ≤1.3%，小预算可达 +6.7%）。
    const int slices =
        std::max(3, static_cast<int>(std::lround(std::sqrt(static_cast<double>(per)))));
    const int stacks = std::max(
        2, static_cast<int>(
               std::lround(static_cast<double>(per) / static_cast<double>(2 * slices))) + 1);

    int total = 0;
    for (int i = 0; i < kDenseShells; ++i) {
        // i 越大半径越大（内层在前），提交顺序即绘制顺序（spec §3.8）。
        const float r =
            1.0f - kDenseShellRadiusStep * static_cast<float>(kDenseShells - 1 - i);
        out.push_back(makeUVSphere(r, stacks, slices));
        total += out.back().triangleCount();  // 提交口径，见头文件承诺 (2)
    }
    return total;
}

}  // namespace sr
