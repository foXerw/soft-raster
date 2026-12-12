#include "render/thread_pool.h"

#include <utility>

namespace sr {

ThreadPool::ThreadPool(unsigned threadCount) {
    unsigned n = threadCount;
    if (n == 0) {
        n = std::thread::hardware_concurrency();   // 不可探测时返回 0
        if (n == 0) {
            n = 1;
        }
    }
    // n 至少为 1（threadCount==0 已兜底）。创建 n 个 worker 线程，workerCount()==n。
    // n==1 时这唯一的 worker 在 parallelFor 里拿不到活（内联路径 0 入队，见头文件契约 2），
    // 构造协议对所有 n 保持一致，析构时随 stop_ 一起 join。
    workers_ = n;
    // 终审 Critical 1：构造必须异常安全。reserve 可能抛 bad_alloc/length_error；
    // emplace_back 在 OS 拒绝创建线程时抛 std::system_error——此时 pool_ 里已有
    // 若干个仍可 join 的 std::thread。若让异常直接逃出构造函数，成员 pool_ 会先析构，
    // 对 joinable 线程调用 ~thread ⇒ std::terminate（用户连诊断都拿不到）。
    // 失败路径：置 stop_ + join 所有已建 worker，再原样 rethrow——池"要么完整存在，
    // 要么失败时已把已建线程收干净"，任何状态下的 pool_ 都不含 joinable 线程。
    // 注意：这条路径无法在测试里确定性触发（要 OS 拒绝建线程），CLI 的 --threads
    // 上限才是主防线；这里是不让"意外失败"越过 terminate 的第二道。
    try {
        pool_.reserve(n);
        for (unsigned i = 0; i < n; ++i) {
            pool_.emplace_back([this] { workerMain(); });
        }
    } catch (...) {
        stopAndJoin();
        throw;
    }
}

ThreadPool::~ThreadPool() {
    stopAndJoin();
}

unsigned ThreadPool::workerCount() const {
    return workers_;
}

void ThreadPool::enqueueTask(std::function<void()> task) {
    {
        std::lock_guard<std::mutex> lock(mtx_);
        queue_.push_back(std::move(task));
        ++pending_;   // 入队即计数，保证 parallelFor 在 worker 尚未取走时也不会误判 pending==0
    }
    cv_.notify_one();
}

void ThreadPool::waitDone() {
    std::unique_lock<std::mutex> lock(mtx_);
    doneCv_.wait(lock, [this] { return pending_ == 0; });
}

void ThreadPool::stopAndJoin() {
    {
        std::lock_guard<std::mutex> lock(mtx_);
        stop_ = true;
    }
    cv_.notify_all();   // 唤醒所有仍在 cv_ 上等活的 worker，让它们走 stop 分支退出
    for (std::thread& t : pool_) {
        if (t.joinable()) {
            t.join();   // 绝不 detach：池对象销毁后 worker 不得再触碰其成员
        }
    }
}

void ThreadPool::workerMain() {
    for (;;) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lock(mtx_);
            cv_.wait(lock, [this] { return stop_ || !queue_.empty(); });
            // 析构不变式：parallelFor 返回前已 waitDone（pending_==0、队列已空），
            // 所以 stop_ 置位时队列里没有活儿，直接退出即可，无需"排空再退"。
            if (stop_) {
                return;
            }
            task = std::move(queue_.front());
            queue_.pop_front();
        }
        // fn 不许抛（见头文件）：这里不 try/catch，若抛则未捕获异常在 worker 线程直接 terminate。
        task();
        {
            std::lock_guard<std::mutex> lock(mtx_);
            --pending_;
        }
        doneCv_.notify_one();
    }
}

}  // namespace sr
