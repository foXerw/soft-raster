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
inline constexpr int kDenseShells = 8;  // 壳层数 = 目标 overdraw。可调旋钮：动它必须同时改
                                        // 测试的字面量锚与 sink.h 的 kOverdrawRampTop（见 plan
                                        // 调参规程），否则色阶与几何会悄悄错位
inline constexpr float kDenseShellRadiusStep = 0.02f;  // r_i = 1.0·(1 − step·(kDenseShells−1−i))

// 按**总**三角形预算生成 kDenseShells 层同心球壳，半径升序（out[0] 最内层 ⇒
// 提交顺序 = 绘制顺序，外层逐层覆盖内层）。返回实际生成的总三角形数。
// 三条必须讲清的承诺：
//  1) **不承诺精确等于预算**。反解用整数 round() 把每层预算分解成 (stacks, slices)，
//     2·slices·(stacks−1) 只能逼近而不能命中任意预算（推导见 .cpp）。验收口径是
//     ±5% 带：三角形数差 5% 折算到 fps 远小于计时噪声，承诺"精确"只会把测试钉死
//     在今天的取整方向上。实测偏差区间（整数式全量扫描 + 二进制抽样一致）：验收段
//     budget∈[47500,105000] ≤1.3%；1600..10⁴ 峰值 +6.7%（budget=1680：per=210，
//     210/28=7.5 恰落在 lround 半 tie 上）；≲1200 出带常见（1000→+5.6%），
//     budget≤55 时 per≥6 下限主导。±5% 只是被测点 8000 的断言带，不是任意预算的承诺。
//  2) 统计一律是**提交口径**（= indices.size()/3 = Mesh::triangleCount()）。
//     makeUVSphere 的两极是共位顶点，每层有 2·slices 个三角形两条边重合，光栅阶段
//     必然被 triangle_geom.h 判 Degenerate 拒掉——提交数 ≠ 光栅数，后者由
//     renderDenseScene（Task 1.2）另行统计。
//     且退化不止"白提交"，是真实的极冠**孔洞**：mesh.cpp 顶扇形发 {a,b,c}（a、b 同在
//     共位环 0）、底扇形发 {a,c,d}（c、d 同在共位末环），正确对角线应分别为 {a,c,d}/
//     {a,b,c}——makeUVSphere 的既有缺陷，本任务不动 mesh.cpp（改它会让 M6 lit golden
//     变像素，控制器已单独记账待产品方定夺）。于是每层极冠（phi∈[0,π/stacks) 及其镜像）
//     没有任何有效三角形覆盖；8 层共用同一套 tessellation，冠孔逐层重合（投影尺寸 ∝ r_i，
//     最内层冠孔落在外层冠孔之内），交集屏幕区 overdraw = 0（露背景），整个冠区是
//     [0, kDenseShells−1] 的非均匀带。实证：assets/golden/m6_lit_sphere.bmp 行 y=60 的
//     球顶只剩 x∈[149,150] 与 [169,170] 两段孤立像素、y=62 才连片；南极孔背向被前半球
//     遮挡。**后续"OVERDRW 色阶整片落 8 档"类断言字面不可达，必须按占比容差写。**
//  3) **out 先清空**。重复调用 = 重新生成，不是追加。
int makeDenseShells(int triangleBudget, std::vector<Mesh>& out);

}  // namespace sr
