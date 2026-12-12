#pragma once
// M9：tile 后端（B/C）的共享状态与访问器。
//
// B 与 C 的差别只有 pixelStage；线程池生命周期、TileBin 快照访问器、drawRange 公共段
// 都是同一份。把这些放进 TiledBackend，BackendB/BackendC 只保留 drawRange 与 name。
// 生命周期语义与 M8 的 BackendB 逐字一致：setThreads 记请求值并丢旧池（析构 join），
// 新池在下次 drawRange 懒建；早退的 drawRange 也算"上一次"，快照归零。

#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "render/render_backend.h"
#include "render/thread_pool.h"   // unique_ptr<ThreadPool> 的 reset 需要完整类型
#include "render/tile_bin.h"
#include "render/tiled_draw_range.h"

namespace sr {

class TiledBackend : public RenderBackend {
  public:
    // 记下请求的线程数并丢掉旧池（旧池析构时 join 全部 worker）；新池在下次 drawRange 懒建。
    // n==0 ⇒ hardware_concurrency（ThreadPool 构造内归一化，兜底 >=1）。
    void setThreads(unsigned n) {
        requested_ = n;
        pool_.reset();
    }

    // 池已建 ⇒ 返回 worker 数；未建 ⇒ 返回请求值（0 表示 auto，实际值在建池时定）。
    unsigned threads() const { return pool_ ? pool_->workerCount() : requested_; }

    // 上一次 drawRange 的分箱快照（三个访问器同一套口径）：逐 tile 条目数（TILEBIN 视图消费）、
    // 条目总数与 tile 数（`--bench` 的 "bin entries N / tiles M" 两列消费）。
    // 契约：描述的是**最后一次 drawRange**，早退的那次（无目标 / 空索引数组）也算——它没有
    // 分箱 ⇒ 条目数 0、tile 数 0、逐 tile 数组为空，而不是上一次 draw call 留下的那份。
    const std::vector<uint32_t>& lastTileEntryCounts() const {
        static const std::vector<uint32_t> kNoBins;
        return binned_ ? bin_.tileEntryCounts() : kNoBins;
    }
    int lastBinEntryCount() const { return binned_ ? bin_.entryCount() : 0; }
    int lastTileCount() const { return binned_ ? bin_.tileCount() : 0; }

  protected:
    // drawRange 的公共段（M9 Task 1 的 tiledDrawRange）；pixelStage 只负责 32×32 tile 内
    // 的像素阶段。B/C 的 drawRange 都只调它一次。
    template <class PixelStage>
    void drawTiled(const Mesh& mesh, const PipelineState& state, uint32_t firstIndex,
                   uint32_t indexCount, PixelStage&& pixelStage) {
        tiledDrawRange(mesh, state, firstIndex, indexCount, bin_, pool_, requested_, binned_,
                       std::forward<PixelStage>(pixelStage));
    }

  private:
    TileBin bin_;                          // 跨 draw call 复用（begin 只清条目、留缓冲）
    std::unique_ptr<ThreadPool> pool_;     // 懒建：第一次 drawRange 时
    unsigned requested_ = 1;               // setThreads 给的值；0 = auto（建池时归一化）
    // 上一次 drawRange 是否走到了分箱。为什么用标记而不把 bin_ 清成"无效网格"：那会把 bins_
    // 缩到只剩吸收格、释放掉 TileBin 刻意跨 draw call 留着的 inner 缓冲。bin_ 里的旧条目留着，
    // 但对外一律报"没有分箱"。
    bool binned_ = false;
};

}  // namespace sr
