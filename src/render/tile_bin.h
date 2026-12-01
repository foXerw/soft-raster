#pragma once
// M8.4 Task 4.2：每 draw call 的分箱容器（spec §5.2 tile pass 的数据来源）。
//
// 任务 4.3 的 BackendB 流程：几何阶段每接受一个三角形就 push 一次（进 arena +
// 追加进它覆盖的每个 tile），tile pass 里每个 tile 按 bin 的列表顺序遍历 slot。
// "A 与 B 逐字节相同"的成立条件正是**同一个像素看到的深度测试序列与 A 完全一致**，
// 所以 bin 不是可随意重排的加速结构，而是语义载体。三条承重性质，逐条有用例钉：
//   保序——追加顺序 = 提交顺序（tile_bin_preserves_submission_order_within_a_tile；
//         乱序只在有重叠的场景显形，无 overdraw 夹具下全绿，所以必须显式钉）；
//   不漏——覆盖的每个 tile 都收到它（tile_bin_puts_a_triangle_into_every_tile…；漏 ⇒ 那块没画）；
//   不重——每个覆盖 tile 恰好收到一次（同用例 size==1；重 ⇒ 同一三角形同 tile 画两遍，深度颜色全错）。

#include <cstdint>
#include <vector>

#include "render/pipeline.h"        // PipelineState
#include "render/triangle_setup.h"  // TriangleSetup / TileGrid / kTileSizePx

namespace sr {

// 几何阶段的产物：一个已经 Setup 完的三角形 + 画它需要的状态引用。
// **状态用指针不用拷贝**：一个 draw call 里所有三角形共享同一份 PipelineState
// （生命周期由调用方保证覆盖整个 draw call——Backend B 在 draw 内部同步消费 bin，
// begin 之后 state 悬垂不属于本容器的责任范围）。
struct PreparedTriangle {
    TriangleSetup setup;              // 全帧坐标（spec D4）
    const PipelineState* state = nullptr;
};

// 一个 draw call 的分箱容器。跨 draw call 复用：clear()/begin() 只清条目，
// arena 与每个小 bin 的已分配缓冲都留着（这是整个容器复用设计的意义）。
class TileBin {
  public:
    // 清空条目并记住本次 draw call 的网格与状态。网格无效（0×0 等）也合法：
    // 之后的 push 只进 arena、不进任何箱（rejects_an_invalid_grid 用例钉住）。
    void begin(const TileGrid& grid, const PipelineState& state);

    // setup 进 arena，并按 extent 把 slot **追加**到每个覆盖 tile 的列表尾部；
    // 返回 arena slot 号。契约（测试夹具就按这个构造）：
    //   - push 只读 setup.extent——setup.tileRange 是 setupTriangle 拿**当时的**网格
    //     算出的快照（triangle_setup.cpp:87），与本容器 begin 的网格不是同一来源；
    //     分箱只能依赖本容器自己的 grid_，换算交给 grid_.rangeOf（valid() 时它已把
    //     像素闭区间夹成网格内闭区间，triangle_setup.h:29-42）。
    //   - 空 extent / 无效网格：arena 照收、返回有效 slot，但一条都不进箱、不崩。
    uint32_t push(const TriangleSetup& setup);

    // 清空 arena/bins/counts 的全部条目；网格与状态记忆、已分配缓冲都保留。
    void clear();

    int tileCount() const;   // grid_.valid() ? tilesX*tilesY : 0

    // 0 ≤ idx < tileCount() 才有定义。tile 内顺序 = 提交顺序，不许重排（文件头）。
    const std::vector<uint32_t>& tile(int idx) const;

    // slot 必须来自当前一代 push（clear()/begin() 之后旧 slot 失效）。
    const PreparedTriangle& triangle(uint32_t slot) const;

    // 所有 tile 的条目总数（= 历次 push 写入 bin 的条目数之和）。
    // 消费者：Task 4.4 的 `--bench` 行打印 "bin entries N"。
    int entryCount() const { return entries_; }

    // 逐 tile 条目数快照：size() == tileCount()，与 bins_ 由 push 同步维护。
    // R-P4 的消费者分工（别把它当休眠接口）：本计划内的消费者是 Task 4.4 的
    // `--bench` 行（它经 entryCount() 用总数；数组本身在 4.2 的用例里逐项断言与
    // bins_ 一致），**计划二**的 TILEBIN 视图是 per-tile 数组的生产消费者。
    const std::vector<uint32_t>& tileEntryCounts() const { return counts_; }

  private:
    std::vector<PreparedTriangle> arena_;

    // 元素数 = tileCount() + 1：末尾多出的那一格是**吸收格**（先例：wireframe.cpp
    // 的 sv[kMaxClippedVerts + 1]，"留一格只为让违约可被断言证伪"）。入箱路径的
    // "夹进网格"前提住在 rangeOf（另一个 TU）；若它被删/退化，一个 x 向越界一个
    // tile 的 extent 的最大落点恰是 bins_[tileCount()]——让它已分配，夹取缺失的
    // 症状就是可断言的分布错误而不是越界 UB（本仓库纪律：abort 不算证据）。
    // 边界直写（修复轮 1，Minor 2）：本格**只兜 x 向 ≤1 tile 的越界**（用例 5 夹具的
    // 形状，也是评审取证的形状）；更大幅度的越界——x 向 ≥2 tile、任何 y 向下溢、
    // 负坐标下溢——都会越过或绕开这一格，仍是 UB，**本格不兜**。它不是越界防护，
    // 只是给那一族可取证的变异留的落点。
    // 正确代码永远碰不到这一格，公开的 tile(idx) 域是 [0, tileCount())。
    //
    // 不用 counting sort：spec §6 已把它（一遍计数 + 前缀和 + 一遍填充，40 万条目
    // 规模下更快）记录为 M9 选项——M8 的 920 bin（1280×720/32²）不值得为它把分箱
    // 变成两遍，还要在填充时重造每 bin 的提交顺序（错一处的代价就是 A/B 不齐字节）。
    std::vector<std::vector<uint32_t>> bins_;
    std::vector<uint32_t> counts_;   // 无吸收格：对外 size()==tileCount() 是遍历契约
    TileGrid grid_;
    const PipelineState* state_ = nullptr;
    int entries_ = 0;
};

}  // namespace sr
