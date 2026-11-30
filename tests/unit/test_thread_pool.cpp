#include "harness.h"

#include "render/thread_pool.h"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <mutex>
#include <thread>
#include <vector>

// M8.3（Task 3.1）自建线程池的行为契约。这个池是 M8 唯一的并发原语，Task 4.3 的
// BackendB 会独占一个实例、把"每 tile 一个任务"投进来。M8 的硬约束是
// "Backend A / B@1 / B@N 的像素逐字节相同"，翻译成对池的要求就是：
//   parallelFor 返回时所有 fn 必须**已经完成**（不是已提交）——否则 tile pass 之后
//   紧接着读缓冲会读到半张图。下面的用例就是围绕这条屏障 + n==1 内联 + 析构 join 钉死的。
//
// 房风沿用 tests/unit/test_texture.cpp 的 8 线程计数用例（Task 0.3 先例）：
// 用 std::thread / std::atomic，join 后再断言，SR_ASSERT 系列宏（无 GT/GE，SR_ASSERT_EQ 只吃整型）。

// ① per-index 计数数组而不是"求和"：求和会让"漏跑 i、重复跑 j"（i+j 相同）互相抵消，
//    假绿。逐格计数给出三种可区分签名——恰 1 / 0（漏）/ >1（重）——任何漏跑都红。
//    块区间互不相交 ⇒ 每个 hits[i] 只被一个线程写，普通 int 数组无数据竞争（false sharing
//    是性能问题不是正确性问题）。
SR_TEST(parallel_for_completes_every_index_exactly_once) {
    constexpr int kCount = 1000;
    std::vector<int> hits(static_cast<std::size_t>(kCount), 0);
    {
        sr::ThreadPool pool(7);
        pool.parallelFor(kCount, [&](int i) { ++hits[static_cast<std::size_t>(i)]; });
    }
    int ones = 0, zeros = 0, many = 0;
    for (int i = 0; i < kCount; ++i) {
        if (hits[static_cast<std::size_t>(i)] == 1) {
            ++ones;
        } else if (hits[static_cast<std::size_t>(i)] == 0) {
            ++zeros;
        } else {
            ++many;
        }
    }
    // 变异②（固定块长不处理余数）⇒ 尾部索引没人跑 ⇒ zeros > 0 ⇒ ones < 1000 ⇒ 红。
    SR_ASSERT_EQ(ones, kCount);
    SR_ASSERT_EQ(zeros, 0);
    SR_ASSERT_EQ(many, 0);
}

// ② 屏障：慢活儿（index 0）放在**投给 worker 的第 0 块**，调用者只跑最后一块（index 7，不睡）；
//    断言必须在 **parallelFor 返回后、析构之前**（池仍在作用域内）读 done——这样红来自
//    "200ms sleep 还没醒"，与析构/stop_ 无关：
//      变异①（无屏障）：调用者走完 7 次入队 + 跑 index 7 只用 µs，返回瞬间 index 0 的 200ms
//        窗口远未结束 ⇒ done ≤ 7 < kCount，**逻辑确定红**（不依赖 worker 是否已 pop、不依赖 stop_）。
//      真实现：doneCv 等到 pending==0 才返回 ⇒ index 0 已睡完 ⇒ done == kCount ⇒ 绿。
//    （修复轮 I1：原先断言在作用域外，红其实来自析构 stop_ 丢弃未取走的任务，是"经验 robust"非
//    "逻辑确定"；移位后机制与断言位置一致。）
SR_TEST(parallel_for_returns_only_after_all_work_is_done) {
    constexpr int kCount = 8;   // == workerCount() ⇒ 每块恰 1 个索引；调用者跑最后一块(index 7)
    std::atomic<int> done{0};
    {
        sr::ThreadPool pool(8);
        pool.parallelFor(kCount, [&](int i) {
            if (i == 0) {
                // index 0 属第 0 块，被投给 worker（调用者只跑最后一块）。200ms 是关键：
                // 它保证"parallelFor 返回的那一刻"index 0 必定还没跑完，与调用者用多久无关。
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
            }
            done.fetch_add(1, std::memory_order_relaxed);
        });
        // 断言紧贴 parallelFor 返回、且在析构之前：读到的 done 反映"屏障是否兑现"，
        // 而不是"析构有没有替我们 join 收尾"。
        SR_ASSERT_EQ(done.load(std::memory_order_acquire), kCount);
    }
}

// ③ count<=0 是 no-op；且 no-op 不破坏池状态（之后投正数仍能正常跑完），防止"提前返回/漏复位 pending"。
SR_TEST(parallel_for_with_count_zero_or_negative_is_a_noop) {
    std::atomic<int> calls{0};
    {
        sr::ThreadPool pool(4);
        pool.parallelFor(0, [&](int) { calls.fetch_add(1); });
        pool.parallelFor(-5, [&](int) { calls.fetch_add(1); });
        SR_ASSERT_EQ(calls.load(), 0);
        // 空投之后再来一批真活，确认池没被前面的 0/负数卡住或留脏 pending。
        pool.parallelFor(10, [&](int) { calls.fetch_add(1); });
        SR_ASSERT_EQ(calls.load(), 10);
    }
}

// ④ n==1 必须在调用者线程内联跑完、一次都不入队。
//    这不是优化，是为了让"B@1 与 A 的差别只剩分箱"可证——若 B@1 还多一次线程 hop，
//    性能对照里就混进了第二个变量。
//    变异③（workerCount()==1 时仍入队走 worker）⇒ 执行发生在 worker 线程 ⇒ foreign 标志为真 ⇒ 红。
SR_TEST(parallel_for_with_one_worker_runs_inline) {
    const std::thread::id caller = std::this_thread::get_id();
    std::vector<std::thread::id> ranOn;
    std::mutex m;
    {
        sr::ThreadPool pool(1);
        pool.parallelFor(50, [&](int) {
            const std::thread::id self = std::this_thread::get_id();
            std::lock_guard<std::mutex> g(m);
            ranOn.push_back(self);
        });
    }
    SR_ASSERT_EQ(ranOn.size(), 50u);   // 50 个索引各跑一次
    bool sawForeignThread = false;
    for (const std::thread::id& id : ranOn) {
        if (!(id == caller)) {
            sawForeignThread = true;
        }
    }
    // n==1 ⇒ 一次都不入队 ⇒ 所有执行都发生在调用者线程上，绝看不到别的 thread::id。
    SR_ASSERT_FALSE(sawForeignThread);
}

// ⑤ threadCount==0 ⇒ hardware_concurrency()（至少 1）。workerCount() 必须 >=1，且池真能用。
//    注意 1 核机器上 hardware_concurrency()==1，此时 parallelFor 走内联路径——所以断言只钉
//    "全覆盖 + >=1"，不钉"多线程"（否则会在 1 核 CI 上假红）。
SR_TEST(parallel_for_zero_threads_means_hardware_concurrency) {
    {
        sr::ThreadPool pool(0);
        SR_ASSERT(pool.workerCount() >= 1u);
        constexpr int kCount = 100;
        std::vector<int> hits(static_cast<std::size_t>(kCount), 0);
        pool.parallelFor(kCount, [&](int i) { ++hits[static_cast<std::size_t>(i)]; });
        int ones = 0;
        for (int i = 0; i < kCount; ++i) {
            if (hits[static_cast<std::size_t>(i)] == 1) {
                ++ones;
            }
        }
        SR_ASSERT_EQ(ones, kCount);
    }
}

// ⑥ R-P5：析构等待排队的活儿。flag 在池作用域之外，由 fn 在 sleep 后设置；
//    出作用域后断言 flag 已置。原稿那条"只确认 fn 跑过、证据是进程能退出"被裁掉——那条几乎没断言。
//    本条的牙齿来自组合：parallelFor 的屏障 + 析构的 join 共同保证出作用域后 flag 必已置位。
//    单删析构的 join 不会让它偶发未置（因为 parallelFor 已经等完）——那部分由"整套 ctest 正常
//    退出、无 Timeout"守护（detach 变异的典型症状是挂死或退出崩溃，见报告"变异④"）。
//    真正会让本条偶发红的组合是"parallelFor 提前返回 + 析构 detach"（detached worker 可能在
//    读 flag 之后才置位，甚至写已析构的栈对象）。
SR_TEST(pool_destructor_waits_for_queued_work) {
    std::atomic<bool> flag{false};
    {
        sr::ThreadPool pool(6);
        pool.parallelFor(36, [&](int) {
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
            flag.store(true, std::memory_order_release);
        });
    }
    SR_ASSERT(flag.load(std::memory_order_acquire));
}

// 嵌套裁定（记在这里，不写成用例）：
//   parallelFor 里再调 parallelFor 会死锁——外层任务占住 worker 并 waitDone 等一个队列里
//   永远轮不到的内层块，而外层 join 又等不到该 worker。裁定（spec §6 / brief Step 1 末条）：
//   在头文件注释里写明"不支持嵌套"，**不写测试**。一条会死锁的用例会把整个 ctest 拖成 Timeout，
//   那比没有用例更危险（Timeout 看起来像环境问题，会掩盖真正的缺陷）。
