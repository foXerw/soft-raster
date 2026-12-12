#pragma once
// M9 Task 4：Backend C 的 8×8 微 tile 像素阶段（SSE2 基线；AVX2 在 Task 6 加）。
//
// Task 4 的形态：SIMD 只做覆盖掩码与深度求值/比较；属性（invW/varyings）仍走标量
// interpolateAt、FS 仍逐像素标量 ⇒ C 与 A **逐字节相同**。Task 5 才把 attr/w 换成
// 前向差分，届时颜色允许每通道 ±1，覆盖/深度/计数仍严格相等（M9 spec D2/D4）。
//
// 8×8 微 tile 只迭代 extent ∩ tile 的相交区域；满 8 列走 SSE2，剩余列/极小三角形走
// 标量 pixelPass（尾部），不跑 64 lane 掩码空转。

#include "render/tiled_pass.h"

namespace sr {

void simdPixelPassTile(const TileJob& job, const TriangleSetup& setup,
                       const PipelineState& state, ColorTarget& color, DepthTarget& depth,
                       OverdrawTarget& overdraw);

}  // namespace sr
