#pragma once
// M8.4 Task 4.3/4.4：tiled 后端（分箱 + tile pass，线程数由 setThreads 给）。
// M9：线程池/分箱状态/访问器上移到 TiledBackend（B/C 共用）；B 只剩标量像素阶段。
//
// 与 A 的关系：几何阶段**共用** geometry_pass.h 的唯一一份（R-P2）、像素阶段**共用**
// pixel_pass.h 的唯一一份（R-P31），坐标永远是全帧的（spec D4）；差别只在"被接受的三角形
// 之后做什么"——A 立刻把整帧三个 target 交给像素阶段，B 先分箱（TileBin）再按 tile 把三个
// 子矩形 view 交给**同一个**像素阶段（原点 = tile 左上角）。同一像素只属于一个 tile、tile 内
// 按提交顺序走 ⇒ 每个像素看到的深度测试序列与 A 完全一致 ⇒ 三块缓冲与 12 个计数字段逐字节
// 相同（test_backend_parity.cpp）。
//
// 线程数：n==1 ⇒ parallelFor 内联、一次都不入队；n>1 ⇒ tile pass 真的并发，产出仍与 A 逐字节
// 相同（tile 互不重叠 ⇒ 无锁无原子；每 tile 一份 FrameStats，parallelFor 返回后按 tile 索引
// 顺序 merge）；n==0 ⇒ hardware_concurrency。线程数只改变"哪个线程在什么时候处理哪个 tile"。

#include "render/tiled_backend.h"

namespace sr {

class BackendB final : public TiledBackend {
  public:
    const char* name() const override { return "tiled"; }
    void drawRange(const Mesh& mesh, const PipelineState& state,
                   uint32_t firstIndex, uint32_t indexCount) override;
};

}  // namespace sr
