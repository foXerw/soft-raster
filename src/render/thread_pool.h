#pragma once

#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace sr {

// ---------------------------------------------------------------------------
// M8.3 自建固定大小线程池（spec §6；裁定 R-P5 / R-P8）。
//
// 为什么自建，而不用 std::async / std::jthread / OS 线程池：
//   - std::async(launch::async) 每次调用都可能新建线程，且析构会隐式 join 全部 future——
//     "投一个 tile 起一个线程"在成千上万个 tile 上开销不可控，也无法表达"固定 N 个 worker"。
//   - 这个池是 M8 唯一的并发原语（Task 4.3 的 BackendB 独占一个实例、跨帧存活），
//     必须简单到能被读懂、被证伪：一个互斥 + 两个条件变量 + 一个任务队列，仅此而已。
//
// 关键契约（决定它在 M8 里的用法）：
//   1. parallelFor 是**屏障**——返回时所有 fn 都已**完成**（不是已提交）。M8 要求
//      Backend A / B@1 / B@N 像素逐字节相同；若 tile pass 之后还能读到没写完的 tile，
//      这条逐字节相同就不成立。所以 parallelFor 末尾 waitDone 到 pending==0。
//   2. workerCount()==1（即 ThreadPool(1)）⇒ parallelFor 在调用者线程上内联跑完，
//      一次都不入队（enqueue chunks-1 = 0）。这不是优化，是为了让"B@1 与 A 的差别只剩
//      分箱"这句话可证——如果 B@1 还多一次线程 hop，性能对照里就混进了第二个变量。
//      注意：ThreadPool(1) 仍会建 1 个 worker 线程（threadCount == workerCount == 池的线程数，
//      构造保持统一协议），但内联路径 0 入队 ⇒ 那个 worker 在 parallelFor 里从头到尾拿不到活、
//      一直阻塞在 cv_ 上，被测路径里没有任何线程 hop；析构时它随 stop_ 一起被 join 掉。
//   3. 析构置停止标志 + notify_all + join 所有 worker，**绝不 detach**。detach 会让
//      worker 在池对象销毁后仍可能访问其成员（含 mtx_/cv_/queue_），是 use-after-free。
//   4. 构造异常安全（终审 Critical 1）：**部分构造的池绝不让 std::thread 的析构看见
//      joinable 线程**。reserve/建线程任一失败（bad_alloc、length_error、OS 拒绝创建
//      线程的 system_error）时，构造函数把已建 worker join 掉再原样 rethrow；否则
//      vector<std::thread> 成员先析构 ⇒ 对 joinable 线程 ~thread ⇒ std::terminate。
//      这条失败路径无法在测试里确定性触发，CLI 的 --threads 上限是主防线，这里是第二道。
//
// 静态切分、不做工作窃取（spec §6 明确记为已知边界）：
//   把 [0, count) 切成 chunks = min(count, workerCount()) 块，第 k 块 =
//   [⌊k*count/chunks⌋, ⌊(k+1)*count/chunks⌋)。令 q=count/chunks、r=count mod chunks，
//   块大小**恒为 q 或 q+1（至多差 1）**，恰好 r 个块各得 +1，准均匀摊开——第 k 块是否 +1 由
//   ⌊(k+1)*r/chunks⌋ - ⌊k*r/chunks⌋ 决定；末块必含 +1 之一（r≥1 时末块恰为 q+1），但
//   **绝不是"余数全在末块"**——那只在 r==1 成立。例：count=10/chunks=3 ⇒ 3,3,4（r=1，看似
//   全在末块）；count=100/chunks=7 ⇒ 14,14,14,15,14,14,15（r=2，+1 落在第 3、6 块）；
//   count=1000/chunks=7 ⇒ 142,143,143,143,143,143,143（r=6）。
//   又因 chunks=min(count,workerCount())≤count，**每块至少 1 个索引，不会有空块**
//   （count=2/workerCount=7 走的是 chunks=2 ⇒ 1,1，不是 7 块）。
//   对"每 tile 工作量大致相等"的光栅化，静态切分已经够用；窃取只在负载严重不均时才有收益，
//   那属于以后可优化的范畴，这里刻意不做以保持可读、可证伪。
//
// workerCount() 的语义：返回**池的 worker 线程数**，等于构造时的 threadCount（0 归一化为
//   hardware_concurrency，兜底 >=1）。parallelFor 把 [0,count) 切成 chunks=min(count,workerCount())
//   块，调用者自己跑最后一块、把前 chunks-1 块投给 worker。所以 count >= workerCount() 时，
//   调用者 + (workerCount()-1) 个 worker 活跃、恰有 1 个 worker 空转（第 3.1 步刻意不做窃取，
//   这点不均衡在"每 tile 工作量近似相等"的光栅化里可忽略，spec §6）；workerCount()==1 时纯内联。
//
// 不支持嵌套：parallelFor 里再调 parallelFor 会死锁——外层任务占住一个 worker 并 waitDone，
//   等待一个排在它后面、永远轮不到的内层块；外层 join 又等不到这个卡死的 worker。
//   裁定：不在头/测试里给"支持嵌套"留任何口子，也不写一条会死锁的用例（会死锁的用例会把
//   整个 ctest 拖成 Timeout，比没有用例更危险）。Task 4.3 的用法是"每个 tile 一个 parallelFor
//   任务、任务内不再 parallelFor"，天然不触发嵌套。
//
// 不支持两个线程并发调用同一个池的 parallelFor：pending_ 是全池共享计数，且 doneCv_ 用的是
//   notify_one()。若两个调用者线程各自 parallelFor 后都 doneCv_.wait(pending_==0)，最后一个任务
//   完成时只 notify 一个 waiter，另一个会在 pending_ 已为 0 时永久阻塞（丢唤醒）。
//   **本池假定单调用者**（BackendB 独占一个实例、由渲染线程串行发起每个 tile pass），这正是
//   M8.3 的用法。要支持并发调用者需改成"每调用一个 done 计数 + doneCv_.notify_all()"，属后续
//   scope，此处明确划红线，避免 Task 4.3 误把 parallelFor 从多个 worker 里并发调用。
//
// fn 不许抛异常：worker 线程里未捕获异常本就会 std::terminate，本项目生产代码没有 throw
//   路径，故裁定不额外 try/catch 包住 fn（包了也只是把 terminate 换个位置，反而掩盖问题）。
//   调用方必须保证 fn 不抛。
// ---------------------------------------------------------------------------
class ThreadPool {
public:
    // threadCount == 0 ⇒ std::thread::hardware_concurrency()（探测不到时兜底为 1）；最终值至少 1。
    // 创建 threadCount 个 worker 线程（== workerCount()）。
    explicit ThreadPool(unsigned threadCount);

    // 置停止标志 + notify_all + join（绝不 detach）。见类注释契约 3。
    ~ThreadPool();

    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    // 把 [0, count) 静态切成连续块，投给 worker；调用者线程也干活；返回时所有 fn 已完成。
    // count <= 0 ⇒ 什么都不做。workerCount()==1 ⇒ 在调用者线程上内联跑完、一次都不入队。
    // fn(int index) 会被各块区间互不相交地并发调用——fn 不得修改被多个索引共享且非原子的状态。
    // 模板实现放头文件：Fn 要能被内联（C5），且 parallelFor 是每帧热路径。
    template <class Fn>
    void parallelFor(int count, const Fn& fn) {
        if (count <= 0) {
            return;
        }
        unsigned chunks = static_cast<unsigned>(count);
        if (chunks > workers_) {
            chunks = workers_;   // chunks = min(count, workerCount())
        }
        // 整数除法的块边界；用 ULL 兜住 k*count 的溢出（chunks <= workers_ <= hc，count <= INT_MAX）。
        const unsigned long long total = static_cast<unsigned long long>(count);
        const auto beginOf = [&](unsigned k) {
            return static_cast<int>(static_cast<unsigned long long>(k) * total / chunks);
        };
        // 前 chunks-1 块投给 worker，最后一块调用者自己跑 ⇒ "调用者线程也干活"。
        // 当 chunks==1 时循环体不执行，即"一次都不入队"。
        for (unsigned k = 0; k + 1 < chunks; ++k) {
            const int begin = beginOf(k);
            const int end = beginOf(k + 1);
            // fn 按 const& 捕获：parallelFor 直到所有任务完成才返回，调用者栈上的 fn 全程存活；
            // 各块区间互不相交 ⇒ 不同线程绝不触碰 fn 捕获的同一份可变状态，可安全并发调用。
            enqueueTask([&fn, begin, end] {
                for (int i = begin; i < end; ++i) {
                    fn(i);
                }
            });
        }
        // 最后一块：[beginOf(chunks-1), count)。上界取 count 是因为 beginOf(chunks)=
        // ⌊chunks*count/chunks⌋=count 恒成立（等价于 end-of-last，省一次乘法）。末块大小 =
        // count - beginOf(chunks-1) = q+1（当 r≥1），即 r 份 +1 里恰好有一份并进末块，它比其他块
        // 至多多 1 个——不是"其余块全 q、末块 q+r"（见类注释切分段）。
        const int lastBegin = beginOf(chunks - 1);
        for (int i = lastBegin; i < count; ++i) {
            fn(i);
        }
        waitDone();   // 屏障：返回时所有 fn 已完成（M8 逐字节相同的硬约束）
    }

    unsigned workerCount() const;

private:
    void workerMain();
    void enqueueTask(std::function<void()> task);
    void waitDone();
    void stopAndJoin();

    unsigned workers_ = 1;   // == workerCount()：池的 worker 线程数；构造后不变
    std::vector<std::thread> pool_;   // 大小 == workers_
    std::deque<std::function<void()>> queue_;
    std::mutex mtx_;
    std::condition_variable cv_;      // worker 唤醒：有新任务或停止
    std::condition_variable doneCv_;  // 调用者唤醒：pending_ 归零
    unsigned pending_ = 0;            // 已入队但未完成的任务数（入队即 ++，任务执行完 --）
    bool stop_ = false;               // 析构置位；worker 看到即退出
};

}  // namespace sr
