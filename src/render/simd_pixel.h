#pragma once
// M9：Backend C 的 8×8 微 tile 像素阶段（SSE2 基线；AVX2 是可选编译，见 SR_SIMD_AVX2）。
//
// 覆盖掩码、深度与 1/w 逐 lane 求值；attr/w 在行内做前向差分，再逐像素除以 1/w。
// FS 仍是逐像素标量调用。C 的颜色允许每通道 ±1；覆盖/深度/计数严格相等
//（M9 spec D2/D4）。
//
// 8×8 微 tile 只迭代 extent ∩ tile 的相交区域；满 8 列走 SIMD，剩余列/极小三角形走
// 标量 pixelPass（尾部），不跑 64 lane 掩码空转。

#include "render/tiled_pass.h"

namespace sr {

void simdPixelPassTile(const TileJob& job, const TriangleSetup& setup,
                       const PipelineState& state, ColorTarget& color, DepthTarget& depth,
                       OverdrawTarget& overdraw);

}  // namespace sr
