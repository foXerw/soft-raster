#pragma once

#include <vector>

#include "render/color.h"        // LinearColor / encodeSRGB（测试断言中心像素）
#include "render/render_backend.h"
#include "scene/mesh.h"

namespace sr {

// M9：`--flat` 的像素/覆盖主导夹具（与 M8 的 dense 分工：dense 是 shading 主导，
// flat 是覆盖/插值主导）。为什么不是"大量几像素小三角形"：那种夹具会被串行几何阶段
//（VS/clip/setup）主导，SIMD 只能加速较小的 raster 部分，测不出 M9 的收益。
// flat 用**分层四边形**：屏幕空间单位变换（顶点直接给 NDC），每层一张 16×16 px 量级的
// quad 网格，kFlatLayers 层叠在同一屏幕上、unlit/flat color。几何量 ≈ 数万三角形，
// 像素量 ≈ kFlatLayers × 屏幕像素 —— 像素阶段主导，C 的覆盖/插值 SIMD 才有可测空间。
//
// 层序 = 提交顺序 = 远→近（z 从 0.9 递减）；深度测试 `<=` ⇒ 远层先画、近层后画，
// 每层都通过深度并被着色（overdraw ≈ kFlatLayers）。unlit 让 shading 成本可忽略，
// 直视覆盖/插值本身。
inline constexpr int kFlatLayers = 4;

// 每层的平色（近层在数组末尾）。暴露给测试：中心像素必须等于最近层的颜色，
// 避免测试抄死魔数、也避免"一层都没画/颜色被 FS 改掉"时断言仍绿。
inline constexpr LinearColor kFlatLayerColors[kFlatLayers] = {
    {0.35f, 0.20f, 0.20f}, {0.20f, 0.35f, 0.20f},
    {0.20f, 0.20f, 0.35f}, {0.85f, 0.85f, 0.85f},
};

// 生成 kFlatLayers 层四边形网格。triangleBudget 是**总**三角形预算；每层均分（整数除），
// 实际数可能因网格取整略少，不承诺精确等于预算（与 dense 的锯齿口径同族）。
void makeFlatQuads(int triangleBudget, std::vector<Mesh>& out);

// 渲染一帧 flat 场景（生产函数：CLI 与测试共用）。只清深度、不铺颜色背景（底色归调用方，
// 与 renderDenseScene 的 R-P24 同规）；每层一次独立 draw call（DC=kFlatLayers）。
void renderFlatScene(int triangleBudget, RenderTarget& target, FrameStats* stats,
                     RenderBackend& backend);

}  // namespace sr
