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

// 恰好覆盖 tile (tx,ty) 内部、一像素都不越界的 setup。x0 掺入 id 让同 tile 的三角形
// 在 arena 里**可区分**（用例 2 靠它交叉核对 slot→三角形的对应关系）；掺法是
// **(id*2)%5 的置换而不是 +id 的平移**（修复轮 1，Important）：提交序 0..4 的 x0
// 在 tile 内的列偏移是 {1,3,5,2,4}（tx=1 时即 33,35,37,34,36）。若 x0 与提交序
// 单调同序，"按 extent.x0 升序排"这类**优化性重排**就是恒等置换——全绿存活
// （评审指出，且已在修复前夹具上实测坐实；修复后同变异红，见报告修复轮 1）。
sr::TriangleSetup setupInTile(int tx, int ty, int id) {
    const int sx = tx * kTile + 1 + (id * 2) % 5;   // id 0..4 ⇒ tile 内第 1..5 列，非单调
    return setupCovering(sx, ty * kTile + 1, sx, ty * kTile + 30);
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
        if (hit) SR_ASSERT(binIs(bin.tile(i), {slot}));   // 先判 size 再读，变异下不许空 bin 下标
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

    // 修复轮 2（评审 M1 的意图，期望值按**实测**订正）：负 x 的**非空**像素矩形不走
    // extent.empty() 守卫——(-1,0,-1,0) 的 x0==x1==-1 不是空矩形；截断除法 -1/32==0
    // 使它**幻影进 tile(0)**。这不判为 bug 的依据是调用方契约：全离屏三角形在
    // setupTriangle 就按 RejectReason::Offscreen 拒掉，push 只应收与目标相交的 setup
    // （4.3 保证）。本断言把现状语义**钉成绊线**：若将来 clamp/截断语义变更（如 push
    // 先用 clampedTo 预拦界外矩形），这里红，逼着重读契约而不是静默改行为。
    const uint32_t slot3 = bin.push(setupCovering(-1, 0, -1, 0));
    SR_ASSERT_EQ(slot3, 2);
    SR_ASSERT_EQ(bin.entryCount(), 7);              // 幻影一条：6→7
    SR_ASSERT(binIs(bin.tile(0), {slot3}));
    // 分界备忘（**刻意不断言**，修复轮 2 实测教训）：x1 ≤ -32 时 -32/32 == -1 < 夹取后的
    // x0=0，tr 走 empty 守卫不进箱——但若写成断言，"删 rangeOf 夹取"的取证变异会先让
    // 这条 push 以**负 idx** 越到 bins_ 数据区之下（吸收格在尾部，兜不住负落点），
    // MSVC Debug 直接 "vector subscript out of range" abort。abort 不算证据（纪律），
    // 所以夹取删除的可断言红由用例 5 的"只越 x 向一 tile"夹具独家承担。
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
    // 公式与夹具的 (id*2)%5 置换**同步**——它因此不是 {0..4} 断言的复述：任何按 x0
    // （或 area2、或 slot 号本身）重排 bin 的实现，会在 binIs 或这里露形（修复轮 1）。
    for (std::size_t k = 0; k < bin.tile(1).size(); ++k) {
        SR_ASSERT_EQ(bin.triangle(bin.tile(1)[k]).setup.extent.x0,
                     1 * kTile + 1 + (static_cast<int>(k) * 2) % 5);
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

    bin.push(setupCovering(0, 0, 4 * kTile - 1, 3 * kTile - 1));   // slot0 整帧 4×3 ⇒ 12 条
    bin.push(setupInTile(3, 2, 0));                                  // slot1 角上 tile ⇒ 1 条
    bin.push(setupCovering(kTile, kTile, 3 * kTile - 1, 2 * kTile - 1));   // slot2 tx∈[1,2]×ty∈[1] ⇒ 2 条
    // slot3 与 slot2 在同一批 bin 上**二次重叠**（tx∈[1,2]×ty∈[1,2] ⇒ tile 5,6,9,10）：
    // 修复轮 1 的第二层——评审的 M3 型变异（"先重排既有内容、再追加新 slot"）在触发时刻
    // bin 里只有 1 条旧目时重排是恒等的，**前缀长度 ≥2 才显形**。slot3 让 tile5/6 在触发
    // 时已持有 {0,2} 两元素前缀（12+1+2+4 = 19 条）。
    bin.push(setupCovering(kTile, kTile, 3 * kTile - 1, 3 * kTile - 1));

    SR_ASSERT_EQ(bin.tileEntryCounts().size(), bin.tileCount());
    int sum = 0;
    for (int i = 0; i < bin.tileCount(); ++i) {
        SR_ASSERT_EQ(bin.tileEntryCounts()[i], bin.tile(i).size());   // 逐项一致（R-P4 契约）
        sum += static_cast<int>(bin.tile(i).size());
    }
    SR_ASSERT_EQ(bin.entryCount(), sum);
    SR_ASSERT_EQ(bin.entryCount(), 19);

    // （修复轮 1，Important 族 2）重叠 bin 的**内容顺序**锚：tile5/tile6 = {0,2,3}、
    // tile9/tile10 = {0,3}、tile11 = {0,1}。修复前这轮只查计数——"只对覆盖 >1 tile
    // 的三角形重排"这类**分支条件性乱序**在 6/6 全绿下存活（已在修复前夹具上实测坐实：
    // 头插版 M2 与"先重排再追加"版 M3 都绿过）。9 与 5 的区别在前缀长度：M3 型变异
    // 在 bin 只有一条旧目时无损，故必须让多 tile 三角形在**已有 ≥2 条**的 bin 上再压
    // 一次（slot3 之于 tile5/6），断言才兜得住整族。
    SR_ASSERT(binIs(bin.tile(5), {0, 2, 3}));
    SR_ASSERT(binIs(bin.tile(6), {0, 2, 3}));
    SR_ASSERT(binIs(bin.tile(9), {0, 3}));
    SR_ASSERT(binIs(bin.tile(10), {0, 3}));
    SR_ASSERT(binIs(bin.tile(11), {0, 1}));
}

SR_TEST(tile_bin_clear_keeps_arena_capacity_but_drops_entries) {
    // 跨 draw call 复用是本容器的存在意义之一：clear()/begin() 只该抹掉"条目"，
    // 不该抹掉已长成的缓冲。**容量经公开接口不可观测**（tile_bin.h 的接口就是任务卡
    // 锁定的接口，没有 capacity 透出口）；能钉的是 clear 的全部可观测语义——条目清零、
    // slot 编号从 0 重启、网格记忆保留。"clear/assign 都不缩 inner 容量"的 caps 探针
    // 逐字输出见报告"变异②探针"节（四配置）；实现选 resize+逐个 clear 而非 assign 的
    // 理由写在 tile_bin.h 的 begin 注释里——但改判的正当性不依赖容量：公开接口没有
    // capacity 透出口，容量类断言本来就写不出来。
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

    // 修复轮 2（评审 M4 的意图，落点编号按本实现实测订正：(1,1) 在 {4,2} 下行主序是
    // 1*4+1 = **5**，不是评审写的 1；转置式给 1*2+1 = 3——5≠3，分得开）。**同一 extent
    // 连提两次**再压一个与前序重叠的单 tile 三角形：bin 的 {0,1,2} 前缀把"先提交者排前"
    // 锁死在每个格上；若实现按 slot 升序以外的任何确定性重排，tile5/tile3 两头都会散架。
    bin.begin(sr::TileGrid{4, 2}, state);
    const sr::TriangleSetup whole = setupCovering(0, 0, 4 * kTile - 1, 2 * kTile - 1);
    bin.push(whole);                                   // slot0 整帧 = 8 格
    bin.push(whole);                                   // slot1 与前次**同一 extent**
    bin.push(setupInTile(1, 1, 0));                    // slot2 落 tile(1,1) → idx 5
    SR_ASSERT_EQ(bin.entryCount(), 17);
    SR_ASSERT(binIs(bin.tile(5), {0, 1, 2}));          // 转置式把 slot2 送去 3 ⇒ 此红
    SR_ASSERT(binIs(bin.tile(3), {0, 1}));             // 转置式下变 {0,1,2} ⇒ 此红
    SR_ASSERT(binIs(bin.tile(1), {0, 1}));             // 同 extent 两次的追加锁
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
