#pragma once
// M9：SIMD 后端 C（tile + 线程 + 8×8 微 tile 像素阶段）。
//
// 与 B 的关系：几何阶段、分箱、线程池、per-tile stats、快照访问器全部共用（TiledBackend/
// tiledDrawRange/tiledPass）。C 的 drawRange 只提供"8×8 微 tile 像素阶段"这一段。
// Task 2 先落标量微 tile（C 逐字节等于 A）；Task 4 换成 simdPixelPassTile；Task 5 的属性
// 前向差分让 C 的颜色允许每通道 ±1，但覆盖/深度/计数仍严格相等（M9 spec D2）。

#include "render/tiled_backend.h"

namespace sr {

class BackendC final : public TiledBackend {
  public:
    const char* name() const override { return "tiled-simd"; }
    void drawRange(const Mesh& mesh, const PipelineState& state,
                   uint32_t firstIndex, uint32_t indexCount) override;
};

}  // namespace sr
