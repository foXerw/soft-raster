#pragma once
// M8.4 Task 4.3/4.4：tiled 后端（分箱 + tile pass，线程数由 setThreads 给）。
//
// 与 A 的关系：几何阶段**共用** geometry_pass.h 的唯一一份（R-P2）、像素阶段**共用**
// pixel_pass.h 的唯一一份（R-P31），坐标永远是全帧的（spec D4）；差别只在"被接受的三角形
// 之后做什么"——A 立刻把整帧三个 target 交给像素阶段，B 先分箱（TileBin）再按 tile 把三个
// 子矩形 view 交给**同一个**像素阶段（原点 = tile 左上角）。同一像素只属于一个 tile、tile 内
// 按提交顺序走 ⇒ 每个像素看到的深度测试序列与 A 完全一致 ⇒ 三块缓冲与 12 个计数字段逐字节
// 相同（test_backend_parity.cpp）。
//
// 线程数（Task 4.4 起接 CLI 的 --threads）：n==1 ⇒ parallelFor 内联、一次都不入队，B@1 与 A 的
// 差别**只有分箱与 tile 切分**、没有调度；n>1 ⇒ tile pass 真的并发，产出仍与 A 逐字节相同
// （tile 互不重叠 ⇒ 无锁无原子；每 tile 一份 FrameStats，parallelFor 返回后按 tile 索引顺序
// merge）；n==0 ⇒ hardware_concurrency。线程数只改变"哪个线程在什么时候处理哪个 tile"。
//
// 每 draw call 内部就完成"分箱 + tile pass + 屏障"（spec D3），drawRange 自包含 ⇒ app 侧
// 不需要 flush()。跨 draw call 的顺序由调用顺序保证（与 A 同）。

#include <cstdint>
#include <memory>
#include <vector>

#include "render/render_backend.h"
#include "render/thread_pool.h"   // unique_ptr<ThreadPool> 的析构需要完整类型
#include "render/tile_bin.h"

namespace sr {

class BackendB final : public RenderBackend {
  public:
    const char* name() const override { return "tiled"; }
    void drawRange(const Mesh& mesh, const PipelineState& state,
                   uint32_t firstIndex, uint32_t indexCount) override;

    // 记下请求的线程数并丢掉旧池（旧池析构时 join 全部 worker）；新池在**下次 drawRange**
    // 懒建。n==0 ⇒ hardware_concurrency（ThreadPool 构造内归一化，兜底 >=1）。
    void setThreads(unsigned n);
    // 池已建 ⇒ 返回 worker 数；未建 ⇒ 返回请求值（0 表示 auto，实际值在建池时定）。
    unsigned threads() const;

    // 上一次 drawRange 的分箱快照（三个访问器同一套口径）：逐 tile 条目数（计划二的 TILEBIN
    // 视图消费）、条目总数与 tile 数（R-P4：`--bench` 的 "bin entries N / tiles M" 两列消费，
    // N = TileBin::entryCount()、M = TileBin::tileCount()）。
    // 契约：描述的是**最后一次 drawRange**，早退的那次（无目标 / 空索引数组）也算——它没有
    // 分箱 ⇒ 条目数 0、tile 数 0、逐 tile 数组为空，而不是上一次 draw call 留下的那份。
    const std::vector<uint32_t>& lastTileEntryCounts() const;
    int lastBinEntryCount() const;
    int lastTileCount() const;

  private:
    TileBin bin_;                          // 跨 draw call 复用（begin 只清条目、留缓冲）
    std::unique_ptr<ThreadPool> pool_;     // 懒建：第一次 drawRange 时
    unsigned requested_ = 1;               // setThreads 给的值；0 = auto（建池时归一化）
    // 上一次 drawRange 是否走到了分箱。为什么用标记而不把 bin_ 清成"无效网格"：那会把 bins_
    // 缩到只剩吸收格、释放掉 TileBin 刻意跨 draw call 留着的 inner 缓冲，下一次 draw 得重新
    // 长起来——为一个访问器的诚实付这笔钱不值。bin_ 里的旧条目留着，但对外一律报"没有分箱"。
    bool binned_ = false;
};

}  // namespace sr
