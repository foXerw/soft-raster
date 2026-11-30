#pragma once

#include <vector>

#include "render/render_backend.h"  // RenderBackend / RenderTarget / FrameStats（pipeline.h 传递）
#include "scene/mesh.h"

namespace sr {

// --- M8 密集 overdraw 夹具（spec §10.1 的验收几何）------------------------------------------
// 为什么夹具必须是"同心壳"而不是"单层铺满屏"：M6 notes 实测 phong ≈ 177 ns/片元
// （10.65 ms ÷ 60024 片元），据此推算 1280×720 单层铺满（约 30–40 万片元）单线程
// 就要 55–70 ms ≈ 14–18 fps——Backend A 自己就能跨过 15 fps 门，A/B 对照表将证明不了
// 任何事。kDenseShells 层同心壳把片元数 ×8（每层都通过深度测试被着色），A 掉到
// 门以下，"15 fps 门在某个线程数上被跨过"这件事才在表里可见。**数字修正（R-P17，
// 修复轮 1 落地；原稿把标号错引成 R-P18，M8.1 补波改正）**：本行旧稿写"A 掉到 ≈2 fps"，
// 那是按"每层铺满屏"算的错账——fit 按包围球（bounds 半径 = r√3）走 ⇒ 外层轮廓只占屏
// ≈12%，满预算预估 A ≈ 7.4 fps；推导与"以 Task 1.3 实测为准"的口径见 dense_scene.cpp
// 的 renderDenseScene 注释。两条标号各管一头：**R-P17** = 覆盖率与 fps 预估的改正（本处）；
// **R-P18** = overdraw 均匀性锚必须按占比写、不是"整片等于 8"（spec §10.1，测试侧见
// test_dense_scene.cpp 占比锚）。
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

// 用 kDenseShells 层密集壳渲染一帧（spec §3.8 的验收场景；与 renderGoldenScene* 同一
// 形状的**生产函数**：测试与 CLI 调的是这一个函数，参考画面不是第二份实现——Ruling 39 先例）。
// 状态：transformVS + blinnPhongPerPixelFS + goldenCheckerTexture()/goldenSampler()（三线性+mip）
// + goldenLitRig() + litDefaultMaterialShade()。本函数**只清深度、不铺颜色背景**（R-P24）：
// 底色归调用方（app 路径 = renderFrame 的纯色 clear；直接调用者自备干净 color）。
// 相机：对**最外层**壳的
// 包围盒做 fitCamera（与 --obj 路径同源，P24 同一个 fov 常量），姿态取 goldenView 的约定
// （yaw=pitch=0 ⇒ eye 精确落在 +Z 轴上）。**不读任何 app 全局**（core 层，C4）：视图/sink/
// HUD/线框缓冲都由调用方在 target 上接好，本函数只管往 target 里画。
//
// 为什么**每层是一个独立 draw call**（DC=8）而不是合并成一个大 mesh：M8 Backend B 的
// 并行边界是"每 draw call 一次分箱 + 一次屏障"（D3）。合成一个 mesh 就只测到 1 次屏障，
// "屏障会不会把加速吃光"这件事根本没发生；8 次 draw call 让屏障成本是被**测出来**的，
// --bench 的 DC 列也如实显示 8（spec §3.8）。
//
// 为什么**提交顺序 = 半径升序**（makeDenseShells 的 out[0] 最内层先画）：深度测试是
// `<=`，内层先画 ⇒ 每个外层片元都比缓冲里的更近 ⇒ 8 层**全部通过深度并被着色**
// （fragmentsShaded ≈ 8× 轮廓面积，shading-dominated——这正是 §10.1 门要压的对象）。
// 反过来外层先画，7 层内壳全被深度拒掉，夹具静默退化成"覆盖 8×、着色 1×"，
// 而 overdraw 缓冲（覆盖口径）**看不见这个退化**——顺序锚必须挂在深度拒绝/着色数上
// （dense_scene_covers_the_silhouette_about_shell_count_times 钉住）。
void renderDenseScene(int triangleBudget, RenderTarget& target, FrameStats* stats,
                      RenderBackend& backend);

}  // namespace sr
