#include "render/tile_bin.h"

#include <algorithm>
#include <cstddef>

namespace sr {

// 报告事实 3 的实测锚：x64 下 MSVC 与 g++ 都得 416（TriangleSetup 408 + 指针 8）。
// 断的是等号而不是区间——它变了说明 arena 元素的拷贝成本变了，push 的"只拷一次"
// 注释与任务的取证要跟着重读，这正是该响的警报。
static_assert(sizeof(PreparedTriangle) == 416,
              "M8.4 实测值：TriangleSetup=408（planeAttr[12] 占大头）+ state 指针；"
              "布局变了就重测并同步 tile_bin.cpp push 的单拷贝注释与任务报告");

void TileBin::begin(const TileGrid& grid, const PipelineState& state) {
    grid_ = grid;
    state_ = &state;
    const int tiles = tileCount();
    // 外层 resize（容量只增不减）+ 逐个 inner clear，**而不是** bins_.assign(tiles+1, {})：
    // inner clear() 保容量是标准语义、两工具链实测（-f/-MDd 均如此）；assign(n, T) 对
    // 已分配存储是否复用是实现定义的——实测（报告变异②）MSVC 与 libstdc++ 在 n 等于
    // 旧 size 时同样**不缩** inner 容量，所以这里不是性能修正，是意图声明：跨 draw call
    // 复用的全部意义就是"inner 缓冲一直活着"（spec §6），写法上只依赖有保证的那条路。
    bins_.resize(static_cast<std::size_t>(tiles) + 1);   // +1 吸收格，见类注释
    counts_.resize(static_cast<std::size_t>(tiles));
    clear();
}

void TileBin::clear() {
    arena_.clear();
    for (auto& b : bins_) {
        b.clear();
    }
    std::fill(counts_.begin(), counts_.end(), 0u);
    entries_ = 0;
}

uint32_t TileBin::push(const TriangleSetup& setup) {
    const std::uint32_t slot = static_cast<std::uint32_t>(arena_.size());
    // 进 arena 的整结构体拷贝**恰好一次**。写成 push_back(PreparedTriangle{setup, state_})
    // 会写两遍（先物化临时对象 416 字节，再拷进存储）；emplace 默认构造只是给成员写
    // 初始零，随后一次赋值拷贝才是主体——大结构体（planeAttr[12] 在场）不容顺手翻倍。
    arena_.emplace_back();
    arena_.back().setup = setup;
    arena_.back().state = state_;

    if (!grid_.valid()) return slot;      // 无效网格：收进 arena 而不碰 bins_（rangeOf 此时不夹取）
    if (setup.extent.empty()) return slot;
    // 空判必须在 rangeOf **之前**：像素 -1 经截断除法成 tile 0（-1/32 == 0），
    // 先换算再判 tr.empty() 已经拦不住默认构造的 setup（会幻影塞进 tile(0)）。
    const Rect tr = grid_.rangeOf(setup.extent);   // 闭区间；valid() 时已被夹进网格
    if (tr.empty()) return slot;                    // 例：extent 全在网格左外且 x1 ≤ -32（-33/32 == -1，
                                                    // 夹后变空）。x1 ∈ [-31,-1] 的贴边矩形截断成 0 ⇒
                                                    // 幻影入 tile(0)——现状由用例 1 尾段钉成绊线。

    for (int ty = tr.y0; ty <= tr.y1; ++ty) {
        for (int tx = tr.x0; tx <= tr.x1; ++tx) {
            const int idx = ty * grid_.tilesX + tx;   // 行主序：与 tile(i)/counts_ 同一编号域
            // 界内论证（正确代码）：rangeOf 已把 0 ≤ tx ≤ tilesX-1、0 ≤ ty ≤ tilesY-1，
            // 故 idx < tileCount() ≤ bins_.size()-1。若夹取失效：只有"x 向越界 ≤1 tile"
            // 这一族（用例 5 夹具的形状）最大落到吸收格 bins_[tileCount()]，是断言红；
            // 更大越界仍是越界写，吸收格不兜（边界见 tile_bin.h 类注释）。counts_ 的
            // 守卫把吸收格挡在对外数组外。
            bins_[static_cast<std::size_t>(idx)].push_back(slot);   // 保序 = 只追加（文件头）
            if (idx < tileCount()) ++counts_[static_cast<std::size_t>(idx)];
            ++entries_;
        }
    }
    return slot;
}

int TileBin::tileCount() const {
    return grid_.valid() ? grid_.tilesX * grid_.tilesY : 0;
}

const std::vector<std::uint32_t>& TileBin::tile(int idx) const {
    // 域 [0, tileCount())：bins_ 末尾的吸收格对外不可达（类注释）。
    return bins_[static_cast<std::size_t>(idx)];
}

const PreparedTriangle& TileBin::triangle(std::uint32_t slot) const {
    return arena_[slot];
}

}  // namespace sr
