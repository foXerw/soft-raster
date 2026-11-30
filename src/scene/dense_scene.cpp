#include "scene/dense_scene.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "math/mat.h"
#include "math/transform.h"
#include "render/builtin_shaders.h"
#include "render/color.h"
#include "render/lights.h"
#include "scene/camera.h"
#include "scene/fit.h"
#include "scene/golden_scene.h"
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

void renderDenseScene(int triangleBudget, RenderTarget& target, FrameStats* stats,
                      RenderBackend& backend) {
    // 深度清零 → 建 PipelineState → 提交（每层一次 draw call、半径升序提交的理由见
    // 头文件，DC=8 与顺序锚）。R-P24：**颜色背景不再由夹具自铺**。旧稿在这里调
    // goldenBackground（fillLinearGradient，逐像素 floor/lerp/encodeSRGB/writePacked，
    // `patterns.cpp:7-24`），它每帧**重写**调用方刚 clear 过的整张 color 缓冲——720p 下
    // 实测 40.2–42.2 ms/帧的"非 draw 常数税"（notes §① 双背景偏移表），让一个渐变生成器
    // 决定了 Backend B 的 drawRange 门槛。颜色底色归**调用方**：app 路径由 renderFrame
    // 的纯色 clear 负责（main.cpp:155，每帧必需、不冗余——不清底色则上一帧像素会残留），
    // 直接调本函数的测试需自备干净的 color 缓冲。深度 clear 保留在这里：它是本函数
    // 契约的一部分（对任意调用方成立，app 路径由此幂等）；renderFrame 帧首另有一次
    // depth.clear（main.cpp:144），app 路径上的这次重复本任务不动（纯色 memset 量级，
    // 不在 R-P24 要杀的逐像素渐变税里）。
    target.depth.clear();

    std::vector<Mesh> shells;
    makeDenseShells(triangleBudget, shells);
    if (shells.empty()) return;  // 预算 ≤0 ⇒ 只清深度、不发明场景（makeDenseShells 契约 (3)）

    PipelineState st;
    st.target = &target;
    st.stats = stats;
    st.vertexShader = sr::transformVS;
    st.fragmentShader = sr::blinnPhongPerPixelFS;
    st.depthTest = true;
    st.depthWrite = true;
    st.cull.backfaceCull = true;

    // 相机：对最外层壳的包围盒做 fit，姿态 = goldenView 约定（eye 在 +Z）。
    // 为什么用 fit 而不是抄 golden 的 kGoldenCamZ=5.0：夹具的屏幕覆盖率是 fps 分母的
    // 前提，fit 让"贴着棋盘的球"对任意 target 尺寸都成立；写死距离会让 160×120 的小
    // target 上球只占一角，overdraw 断言直接失真。aspect 取 target 的真实宽高比。
    // 覆盖率与 fps 的量级是**预估算**（R-P17：旧稿"每层铺满屏/44%/≈2fps"是错账——原稿
    // 把标号错引成 R-P18，M8.1 补波改正——fit
    // 按包围球走，球的 bounds 半径 = AABB 半对角线 r√3〔bbox.h:28〕，distance =
    // r√3/sin(30°) = 3.464r〔fit.h:61〕⇒ 外层轮廓屏幕半径 ≈0.52 倍半高 ⇒ 面积 ≈**12%
    // 屏**，720p 上半径 ≈188px）：8 层加权 Σ(1−0.02k)² ≈ 6.94 ⇒ 满预算 10⁵ 时
    // fragmentsCovered ≈ 7.7×10⁵ 片元 ⇒ 按 M6 实测 177 ns/片元，A 单线程 ≈ 136 ms ≈
    // **7.4 fps**（不是 2 fps）。结论方向不变（A 过不了 15 fps 门、B 在某个线程数上跨过
    // 它，门仍成立），但预估只用于选型——验收数字一律以 notes §① 的 Release 实测为准
    //（R-P24 改背景前=Task 1.3 基线表，改后=R-P24 重测表；本行旧稿只指了前者）。
    // 标号分工（补波补上，防下一个人引错）：**R-P17** 管覆盖率与 fps 预估（本段）；
    // **R-P18** 管另一件事——overdraw 均匀性锚按占比写，不是"整片等于 8"（spec §10.1）。
    OrbitCamera base;
    base.yaw = 0.0f;
    base.pitch = 0.0f;   // eye = target + (0,0,distance) ⇒ 精确落在 +Z（goldenView 的约定）
    const float aspect = static_cast<float>(target.color.width) / static_cast<float>(target.color.height);
    const FittedCamera fit = fitCamera(shells.back().bounds, kDefaultFovYRadians, aspect, base);

    st.vu.model = Mat4::identity();
    st.vu.view = fit.camera.view();
    st.vu.proj = makePerspective(kDefaultFovYRadians, aspect, fit.nearPlane, fit.farPlane);
    // 纯旋转/单位 model ⇒ normalMatrix = 自身；奇异兜底走 P91 单一实现。
    setNormalMatrix(st.vu, st.vu.model, "dense ");

    // lit 状态全部复用 golden 单例（spec §3.8：材质/光照/采样沿用 golden 的那一套）。
    const LightRig& rig = goldenLitRig();
    st.vu.lights = &rig;
    st.fu.lights = &rig;
    st.vu.mat = &litDefaultMaterialShade();
    st.fu.mat = &litDefaultMaterialShade();
    st.fu.texture = &goldenCheckerTexture();
    st.fu.sampler = goldenSampler();
    st.fu.baseColor = LinearColor{1.0f, 1.0f, 1.0f};

    for (const Mesh& shell : shells) {
        backend.draw(shell, st);  // 每层独立 draw call（DC=8，见头文件）
    }
}

}  // namespace sr
