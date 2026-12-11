#pragma once
// M8.4 Task 4.3：tiled 后端（单线程形态先行）。
//
// 与 A 的关系：几何阶段**共用** geometry_pass.h 的唯一一份（R-P2）、像素阶段**共用**
// pixel_pass.h 的唯一一份（R-P31），坐标永远是全帧的（spec D4）；差别只在"被接受的三角形
// 之后做什么"——A 立刻把整帧三个 target 交给像素阶段，B 先分箱（TileBin）再按 tile 把三个
// 子矩形 view 交给**同一个**像素阶段（原点 = tile 左上角）。同一像素只属于一个 tile、tile 内
// 按提交顺序走 ⇒ 每个像素看到的深度测试序列与 A 完全一致 ⇒ 三块缓冲与 12 个计数字段逐字节
// 相同（test_backend_parity.cpp）。
//
// 本任务线程数固定为 1（setThreads(1) ⇒ parallelFor 内联、一次都不入队）：B@1 与 A 的差别
// **只有分箱与 tile 切分**，没有调度。多线程是 Task 4.4 的事——一次只引入一个变量（spec §3.1）。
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

    // 重建池；n==0 ⇒ hardware_concurrency（ThreadPool 构造内归一化，兜底 >=1）。
    void setThreads(unsigned n);
    // 池已建 ⇒ 返回 worker 数；未建 ⇒ 返回请求值（0 表示 auto，实际值在建池时定）。
    unsigned threads() const;

    // 上一次 drawRange 的逐 tile 条目数快照（计划二的 TILEBIN 视图消费；R-P4）。
    const std::vector<uint32_t>& lastTileEntryCounts() const;

  private:
    TileBin bin_;                          // 跨 draw call 复用（begin 只清条目、留缓冲）
    std::unique_ptr<ThreadPool> pool_;     // 懒建：第一次 drawRange 或 setThreads 时
    unsigned requested_ = 1;               // 本任务固定 1；Task 4.4 起由 CLI 给值
};

}  // namespace sr
