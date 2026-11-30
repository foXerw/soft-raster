// M8.4 Task 4.2：TileBin 的用例。
//
// 这六条合起来钉的是 M8"A 与 B 逐字节相同"的承重墙（任务卡 Review Focus 2）：
//   保序（tile 内追加顺序 = 提交顺序）、不漏（覆盖的每个 tile 都收到）、不重
//   （恰好一次）。漏与不重失败在单三角形场景就会显形；乱序只在**有重叠**时
//   显形——所以用例 2 故意把 5 个三角形全压进同一个 tile。
//
// 假测试防线（本项目栽过 6 次，成因都是夹具在某对称操作下不变）：所有网格都取
// tilesX != tilesY，所有 extent 的 tile 矩形都不是方形、不是居中对称。转置式错误
// （idx 写成 tx*tilesY+ty）在每个用例里都有落点差一格的 tile 抓着它：
//   - 用例 1：(3,1) 正确式 1*5+3 = 8，转置式 3*3+1 = 10——断言 tile(8) 有 1 条即红；
//   - 用例 2：(1,0) 正确式 1，转置式 2；
//   - 用例 4：(1,1) 在 {3,2} 下正确式 4、转置式 3；
//   - 用例 6：(0,1) 在 {2,3} 下正确式 2、转置式 1——{2,3} 特意取 {3,2} 的转置，
//     连"begin 忘了换 grid_"（0×0 网格 ⇒ 一条都不进箱）也由 entryCount 红抓。
#include "render/tile_bin.h"

#include <cstddef>
#include <initializer_list>
#include <vector>

#include "harness.h"
#include "render/pipeline.h"
#include "render/triangle_setup.h"

namespace {

constexpr int kTile = sr::kTileSizePx;   // 32

// 手工夹具：只填 extent——`push` 的契约是**只读 setup.extent**（tile_bin.h 声明处
// 写明）。setup.tileRange 特意留在默认值（空矩形）：它若被误读，一个条目都不会入
// 箱，用例 1/2/3/5 全红。这个"顺手就写错"的分支由夹具的反例作用守住。
sr::TriangleSetup setupCovering(int x0, int y0, int x1, int y1) {
    sr::TriangleSetup s;
    s.extent = sr::Rect{x0, y0, x1, y1};
    return s;
}

// 恰好覆盖 tile (tx,ty) 内部、一像素都不越界的 setup；x0 掺入 id 让 5 个同 tile 的
// 三角形在 arena 里**可区分**（用例 2 靠它交叉核对 slot→三角形的对应关系）。
sr::TriangleSetup setupInTile(int tx, int ty, int id) {
    return setupCovering(tx * kTile + 1 + id, ty * kTile + 1,
                         tx * kTile + 1 + id, ty * kTile + 30);
}

bool binIs(const std::vector<uint32_t>& bin, std::initializer_list<uint32_t> want) {
    if (bin.size() != want.size()) return false;
    std::size_t i = 0;
    for (uint32_t w : want) {
        if (bin[i] != w) return false;
        ++i;
    }
    return true;
}

}  // namespace

SR_TEST(tile_bin_puts_a_triangle_into_every_tile_its_extent_touches) {
    // 5×3 网格；extent = 像素闭区间 [32,127]×[0,63] ⇒ tile 闭区间 tx∈[1,3]×ty∈[0,1]
    // = 3宽×2高 = 恰好 6 个 tile，行主序编号 {1,2,3,6,7,8}。
    sr::TileGrid grid{5, 3};
    sr::PipelineState state;
    sr::TileBin bin;
    bin.begin(grid, state);

    const uint32_t slot = bin.push(setupCovering(1 * kTile, 0, 4 * kTile - 1, 2 * kTile - 1));
    SR_ASSERT_EQ(slot, 0);
    SR_ASSERT_EQ(bin.tileCount(), 15);

    // 不漏（hit 全 size==1）、不重（同一 tile 不出现第二条）、界外全空。
    for (int i = 0; i < bin.tileCount(); ++i) {
        const bool hit = i == 1 || i == 2 || i == 3 || i == 6 || i == 7 || i == 8;
        SR_ASSERT_EQ(bin.tile(i).size(), hit ? 1 : 0);
        if (hit) SR_ASSERT_EQ(bin.tile(i)[0], slot);
    }
    SR_ASSERT_EQ(bin.entryCount(), 6);

    // arena 真的存了拷贝（不是只存引用/索引错乱）：extent 与 state 都能按 slot 读回。
    SR_ASSERT_EQ(bin.triangle(slot).setup.extent.x0, 1 * kTile);
    SR_ASSERT_EQ(bin.triangle(slot).setup.extent.y0, 0);
    SR_ASSERT_EQ(bin.triangle(slot).setup.extent.x1, 4 * kTile - 1);
    SR_ASSERT_EQ(bin.triangle(slot).setup.extent.y1, 2 * kTile - 1);
    SR_ASSERT(bin.triangle(slot).state == &state);

    // 空 extent 契约：默认构造的 TriangleSetup（extent = (0,0,-1,-1)，空矩形）被 push
    // 时 arena 照收（slot 1）但**不进任何箱**。这条同时钉住一个真实的截断陷阱：
    // rangeOf 把像素 -1 截断成 tile 0（-1/32 == 0，向零取整），所以空判必须发生在
    // 换算之前——删掉 push 的 extent.empty() 守卫，这个默认 setup 会悄悄塞进 tile(0)。
    const uint32_t slot2 = bin.push(sr::TriangleSetup{});
    SR_ASSERT_EQ(slot2, 1);
    SR_ASSERT_EQ(bin.entryCount(), 6);
    SR_ASSERT_EQ(bin.tile(0).size(), 0);   // tile(0) 不在覆盖集里，任何条目都证明守卫被删
    SR_ASSERT_EQ(bin.triangle(slot2).setup.extent.x1, -1);   // arena 仍如实存着它
}

SR_TEST(tile_bin_preserves_submission_order_within_a_tile) {
    // 本用例是"逐字节相同"的保险丝：tile pass 按 bin 顺序遍历 slot，同一像素看到的
    // 深度测试序列必须与 A 的绘制顺序完全一致——含 `<=` 的"后画者赢"语义（M3 的
    // coplanar_triangles_last_writer_wins 钉着那个 tie）。乱序在无 overdraw 场景全绿，
    // 所以这里把 5 个三角形**全部**压进同一个 tile 让顺序可观测。
    sr::TileGrid grid{3, 2};
    sr::PipelineState state;
    sr::TileBin bin;
    bin.begin(grid, state);

    for (uint32_t id = 0; id < 5; ++id) {
        SR_ASSERT_EQ(bin.push(setupInTile(1, 0, static_cast<int>(id))), id);
    }

    // 目标 tile (1,0) 的行主序编号 = 0*3+1 = 1；转置式 tx*tilesY+ty 给 1*2+0 = 2。
    // 断言"逐位相等 {0,1,2,3,4}"同时钉：位置（非升序/降序）、不漏（5 条都在）、
    // 不重（没有第 6 条）。
    SR_ASSERT_EQ(bin.tile(1).size(), 5);
    SR_ASSERT(binIs(bin.tile(1), {0, 1, 2, 3, 4}));

    // slot→三角形对应：bin 里第 k 个 slot 指回的 extent.x0 正是第 k 次提交写入的值。
    for (std::size_t k = 0; k < bin.tile(1).size(); ++k) {
        SR_ASSERT_EQ(bin.triangle(bin.tile(1)[k]).setup.extent.x0, 1 * kTile + 1 + static_cast<int>(k));
    }

    // 不漏到别处：其余 5 个 tile 全空（idx 公式写错时条目会出现在 2 而非 1）。
    for (int i = 0; i < bin.tileCount(); ++i) {
        if (i != 1) SR_ASSERT_EQ(bin.tile(i).size(), 0);
    }
    SR_ASSERT_EQ(bin.entryCount(), 5);
}

SR_TEST(tile_bin_entry_count_equals_the_sum_of_all_tiles) {
    // entryCount() 是 push 同循环里维护的累加器；tileEntryCounts() 是逐 tile 计数数组。
    // 二者与 bins_ 是同一事实的**三条独立记录**——R-P4 的消费者分工（--bench 总数 +
    // 计划二的 TILEBIN 数组）要求它们永不发散，本用例用交叉和守住：三处维护代码任何
    // 一处漏加（比如只加了 bins_ 忘了 counts_），两条求和就会露出差额。
    sr::TileGrid grid{4, 3};
    sr::PipelineState state;
    sr::TileBin bin;
    bin.begin(grid, state);

    bin.push(setupCovering(0, 0, 4 * kTile - 1, 3 * kTile - 1));   // 整帧 4×3 ⇒ 12 条
    bin.push(setupInTile(3, 2, 0));                                  // 角上 tile ⇒ 1 条
    bin.push(setupCovering(kTile, kTile, 3 * kTile - 1, 2 * kTile - 1));   // tx∈[1,2]×ty∈[1] ⇒ 2 条

    SR_ASSERT_EQ(bin.tileEntryCounts().size(), bin.tileCount());
    int sum = 0;
    for (int i = 0; i < bin.tileCount(); ++i) {
        SR_ASSERT_EQ(bin.tileEntryCounts()[i], bin.tile(i).size());   // 逐项一致（R-P4 契约）
        sum += static_cast<int>(bin.tile(i).size());
    }
    SR_ASSERT_EQ(bin.entryCount(), sum);
    SR_ASSERT_EQ(bin.entryCount(), 15);
}

SR_TEST(tile_bin_clear_keeps_arena_capacity_but_drops_entries) {
    // 跨 draw call 复用是本容器的存在意义之一：clear()/begin() 只该抹掉"条目"，
    // 不该抹掉已长成的缓冲。**容量经公开接口不可观测**（tile_bin.h 的接口就是任务卡
    // 锁定的接口，没有 capacity 透出口）；能钉的是 clear 的全部可观测语义——条目清零、
    // slot 编号从 0 重启、网格记忆保留。"clear 保容量"是两工具链实测一致的行为
    // （探针见报告事实 3）；实现选 resize+逐个 clear 而非 assign 的理由写在
    // tile_bin.h 的 begin 注释里，assign 是否缩容的实测见报告变异②。
    sr::TileGrid grid{3, 2};
    sr::PipelineState state;
    sr::TileBin bin;
    bin.begin(grid, state);
    bin.push(setupCovering(0, 0, kTile - 1, kTile - 1));            // tile 0
    bin.push(setupCovering(0, 0, 2 * kTile - 1, kTile - 1));        // tile 0 与 1

    bin.clear();
    SR_ASSERT_EQ(bin.tileCount(), 6);        // 网格记忆在（clear ≠ begin，grid/state 不丢）
    SR_ASSERT_EQ(bin.entryCount(), 0);
    for (int i = 0; i < bin.tileCount(); ++i) {
        SR_ASSERT(bin.tile(i).empty());      // 判据（任务卡变异②改判后的形态）：条目全空
        SR_ASSERT_EQ(bin.tileEntryCounts()[i], 0);
    }

    // arena 已清空：重新 push 的 slot 从 0 重启，并且能正常入箱（clear 不许把 push
    // 弄成永久哑巴）。tile (1,1) 在 {3,2} 下编号 4、在转置式下编号 3——顺手再钉一格。
    SR_ASSERT_EQ(bin.push(setupInTile(1, 1, 0)), 0);
    SR_ASSERT_EQ(bin.entryCount(), 1);
    SR_ASSERT_EQ(bin.tile(4).size(), 1);
    SR_ASSERT_EQ(bin.tile(3).size(), 0);
    SR_ASSERT_EQ(bin.triangle(0).setup.extent.y0, kTile + 1);
}

SR_TEST(tile_bin_clamps_a_huge_extent_to_the_grid) {
    // 夹具的外溢方向是精心选择的，不是随手"取个巨大值"——它要让变异③（删掉 rangeOf
    // 的网格夹取，在另一个 TU 里）**取证不落进 UB**（本仓库纪律：abort/崩溃不算证据）：
    //   x1 取 127：恰好越界**一个** tile（127/32 = 3 = tilesX）；
    //   y1 取 63：贴住末行边缘、**不**越下界（63/32 = 1 = tilesY-1）。
    // 夹取在位时 tile 矩形 = tx∈[0,2]×ty∈[0,1] ⇒ 6 个 tile 各 1 条，entryCount == tileCount。
    // 夹取被删时 tx∈[0,3]×ty∈[0,1]，最大 idx = 1*3+3 = 6 = bins_ 的**吸收格**
    // （tile_bin.h 类注释；先例 wireframe.cpp 的 sv[kMaxClippedVerts + 1]）⇒
    // 全部落点在已分配内存内，症状是确定的断言红（entryCount 8≠6、tile(3) 收到 2 条），
    // 不是越界写。若夹具连下界也越，越界索引会跳出一格吸收不了——那是退化路径，所以不越。
    sr::TileGrid grid{3, 2};
    sr::PipelineState state;
    sr::TileBin bin;
    bin.begin(grid, state);

    const uint32_t slot = bin.push(setupCovering(0, 0, 3 * kTile + (kTile - 1), 2 * kTile - 1));
    SR_ASSERT_EQ(slot, 0);
    SR_ASSERT_EQ(bin.entryCount(), bin.tileCount());          // 每 tile 恰一条 ⇔ 总数 == tileCount
    for (int i = 0; i < bin.tileCount(); ++i) {
        SR_ASSERT(binIs(bin.tile(i), {0}));                   // 顺带钉"不漏不重"在夹取路径上成立
    }
}

SR_TEST(tile_bin_rejects_an_invalid_grid_without_writing) {
    // setupTriangle 只在 grid.valid() 时写 out.tileRange（triangle_setup.cpp:87），
    // rangeOf 在网格无效时**不夹取**——所以 push 必须在碰 bins_ 之前自己判
    // grid_.valid()。无效网格场景是真实的：目标非法（0×0）时 begin 照样被调，
    // push 必须安静地收进 arena 而不写任何箱、不崩。
    sr::TileGrid invalid;    // 默认 0×0，valid() == false
    sr::PipelineState state;
    sr::TileBin bin;
    bin.begin(invalid, state);
    SR_ASSERT_EQ(bin.tileCount(), 0);

    const uint32_t slot = bin.push(setupInTile(0, 0, 0));
    SR_ASSERT_EQ(slot, 0);                          // arena 照收，返回有效 slot
    SR_ASSERT_EQ(bin.entryCount(), 0);              // 但一条都不进箱
    SR_ASSERT_EQ(bin.tileEntryCounts().size(), 0);
    SR_ASSERT(bin.triangle(slot).state == &state);  // state 随 begin 记住、随 arena 存下
    SR_ASSERT_EQ(bin.triangle(slot).setup.extent.x0, 1);    // setupInTile(0,0,0) 的 extent = (1,1,1,30)
    SR_ASSERT_EQ(bin.triangle(slot).setup.extent.y1, 30);
    // 取证说明：若 !valid() 守卫被删，这条 push 会写 bins_[0]——tiles=0 时 bins_ 唯一
    // 那一格恰好是吸收格（已分配）⇒ 上面 entryCount()==0 是干净断言红，不是崩溃。

    // 换有效网格后同一次 push 应正常入箱——begin 若忘了更新 grid_，这里 grid_ 仍是
    // 0×0，push 一条都不进箱，entryCount()==1 直接红。{2,3} 特意取前面用例 {3,2} 的
    // 转置：tile (0,1) 的正确编号是 1*2+0 = 2；若 idx 式写成先 tx（tx*tilesY+ty = 0*3+1 = 1），
    // "条目在 2 不在 1/3"两头都把它抓红。
    sr::TileGrid valid{2, 3};
    bin.begin(valid, state);
    SR_ASSERT_EQ(bin.tileCount(), 6);
    bin.push(setupCovering(0, kTile, kTile - 1, 2 * kTile - 1));   // tile (0,1)
    SR_ASSERT_EQ(bin.entryCount(), 1);
    SR_ASSERT(binIs(bin.tile(2), {0}));
    SR_ASSERT_EQ(bin.tile(3).size(), 0);
}
