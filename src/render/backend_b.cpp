#include "render/backend_b.h"

#include "render/pixel_pass.h"       // pixelPass（32×32 标量像素阶段）
#include "render/tiled_draw_range.h" // tiledDrawRange（M9：与 C 共用的 drawRange 公共段）

namespace sr {

void BackendB::setThreads(unsigned n) {
    requested_ = n;
    pool_.reset();   // 丢掉旧池（析构 join 全部 worker；parallelFor 是屏障，此刻没有活儿在跑）；
                     // 新池在下次 drawRange 懒建。n==0 ⇒ hardware_concurrency（池内归一化）
}

unsigned BackendB::threads() const {
    return pool_ ? pool_->workerCount() : requested_;
}

const std::vector<uint32_t>& BackendB::lastTileEntryCounts() const {
    // 早退的 draw call 没有分箱：给一份空数组，而不是 bin_ 里上一次 draw call 留下的那份。
    static const std::vector<uint32_t> kNoBins;
    return binned_ ? bin_.tileEntryCounts() : kNoBins;
}

int BackendB::lastBinEntryCount() const {
    return binned_ ? bin_.entryCount() : 0;
}

int BackendB::lastTileCount() const {
    return binned_ ? bin_.tileCount() : 0;
}

void BackendB::drawRange(const Mesh& mesh, const PipelineState& state,
                         uint32_t firstIndex, uint32_t indexCount) {
    // M9：drawRange 的公共段（drawCalls/早退/夹钳/pool/grid/bin/geometryPass/tiledPass/
    // per-tile merge/msTotal）收进 tiledDrawRange，B 与 C 共用唯一一份。B 只剩"32×32 标量
    // 像素阶段"这一段；坐标、view、scissor 与抽取前逐字一致 ⇒ 字节输出不变（parity/锚）。
    tiledDrawRange(mesh, state, firstIndex, indexCount, bin_, pool_, requested_, binned_,
                   [](const TileJob& job, RenderTarget& target) {
        // 三个子矩形 view：偏移指针 + 局部坐标 + 继承父跨度（spec D6）。
        ColorTarget color = target.color.view(job.tileX, job.tileY, job.tileW, job.tileH);
        DepthTarget depth = target.depth.view(job.tileX, job.tileY, job.tileW, job.tileH);
        OverdrawTarget overdraw = target.overdraw.values
                                      ? target.overdraw.view(job.tileX, job.tileY, job.tileW, job.tileH)
                                      : OverdrawTarget{};
        for (uint32_t slot : *job.slots) {   // 追加顺序 = 提交顺序，不许重排
            const PreparedTriangle& p = job.bin->triangle(slot);
            // 像素阶段唯一一份在 pixel_pass.h（R-P31）：传三个 tile view 与原点
            // (tileX,tileY)，scissor = tileRect（forEachCoveredPixelIn 内部会再与 extent 求交）。
            pixelPass(p.setup, *p.state, job.stats, color, depth, overdraw, job.tileX, job.tileY,
                      job.rect);
        }
    });
}

}  // namespace sr
