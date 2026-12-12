#include "render/backend_c.h"

#include "render/simd_pixel.h"       // simdPixelPassTile（M9 的 SSE2 微 tile）
#include "render/tiled_draw_range.h"  // tiledDrawRange（与 B 共用）

namespace sr {

void BackendC::drawRange(const Mesh& mesh, const PipelineState& state,
                         uint32_t firstIndex, uint32_t indexCount) {
    // 公共段与 B 完全同一份（tiledDrawRange）；C 只在 32×32 tile 内用 8×8 微 tile 调像素阶段。
    // 覆盖/深度/计数与 A/B 严格相等；attr/w 前向差分使颜色允许每通道 ≤1（M9 spec D2/D4）。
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
