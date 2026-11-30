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
    pool_.reserve(n);
    for (unsigned i = 0; i < n; ++i) {
        pool_.emplace_back([this] { workerMain(); });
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
