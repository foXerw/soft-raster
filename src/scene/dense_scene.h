#pragma once

#include <vector>

#include "scene/mesh.h"

namespace sr {

// --- M8 密集 overdraw 夹具（spec §10.1 的验收几何）------------------------------------------
// 为什么夹具必须是"同心壳"而不是"单层铺满屏"：M6 notes 实测 phong ≈ 177 ns/片元
// （10.65 ms ÷ 60024 片元），据此推算 1280×720 单层铺满（约 30–40 万片元）单线程
// 就要 55–70 ms ≈ 14–18 fps——Backend A 自己就能跨过 15 fps 门，A/B 对照表将证明不了
// 任何事。kDenseShells 层同心壳把片元数 ×8（每层都通过深度测试被着色），A 掉到
// ≈2 fps，"15 fps 门在某个线程数上被跨过"这件事才在表里可见。
inline constexpr int kDenseShells = 8;                 // 壳层数 = 目标 overdraw
inline constexpr float kDenseShellRadiusStep = 0.02f;  // r_i = 1.0·(1 − step·(kDenseShells−1−i))

// 按**总**三角形预算生成 kDenseShells 层同心球壳，半径升序（out[0] 最内层 ⇒
// 提交顺序 = 绘制顺序，外层逐层覆盖内层）。返回实际生成的总三角形数。
// 三条必须讲清的承诺：
//  1) **不承诺精确等于预算**。反解用整数 round() 把每层预算分解成 (stacks, slices)，
//     2·slices·(stacks−1) 只能逼近而不能命中任意预算（推导见 .cpp）。验收口径是
//     ±5% 带：三角形数差 5% 折算到 fps 远小于计时噪声，承诺"精确"只会把测试钉死
//     在今天的取整方向上。
//  2) 统计一律是**提交口径**（= indices.size()/3 = Mesh::triangleCount()）。
//     makeUVSphere 的两极是共位顶点，每层有 2·slices 个三角形两条边重合，光栅阶段
//     必然被 triangle_geom.h 判 Degenerate 拒掉——提交数 ≠ 光栅数，后者由
//     renderDenseScene（Task 1.2）另行统计。
//  3) **out 先清空**。重复调用 = 重新生成，不是追加。
int makeDenseShells(int triangleBudget, std::vector<Mesh>& out);

}  // namespace sr
