#include "render/backend_c.h"

#include "render/simd_pixel.h"       // simdPixelPassTile（M9 的 SSE2 微 tile）
#include "render/tiled_draw_range.h"  // tiledDrawRange（与 B 共用）

namespace sr {

void BackendC::drawRange(const Mesh& mesh, const PipelineState& state,
                         uint32_t firstIndex, uint32_t indexCount) {
    // 公共段与 B 完全同一份（tiledDrawRange）；C 只在 32×32 tile 内用 8×8 微 tile 调像素阶段。
    // Task 4：SIMD 覆盖/深度，属性仍标量 ⇒ C 仍与 A 逐字节相同；Task 5 换成前向差分属性。
    drawTiled(mesh, state, firstIndex, indexCount,
              [](const TileJob& job, RenderTarget& target) {
        ColorTarget color = target.color.view(job.tileX, job.tileY, job.tileW, job.tileH);
        DepthTarget depth = target.depth.view(job.tileX, job.tileY, job.tileW, job.tileH);
        OverdrawTarget overdraw = target.overdraw.values
                                      ? target.overdraw.view(job.tileX, job.tileY, job.tileW, job.tileH)
                                      : OverdrawTarget{};
        for (uint32_t slot : *job.slots) {
            const PreparedTriangle& p = job.bin->triangle(slot);
            simdPixelPassTile(job, p.setup, *p.state, color, depth, overdraw);
        }
    });
}

}  // namespace sr
