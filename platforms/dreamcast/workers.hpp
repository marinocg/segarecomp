#pragma once
// Threads for the software renderer (scene.h: dc_work).
#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

#include "scene.h"

class Workers {
 public:
  Workers() {
    const unsigned cores = std::max(2U, std::thread::hardware_concurrency());
    for (unsigned k = 0; k < std::min(cores - 1, 8U); ++k) threads_.emplace_back([this] { run(); });
    self() = this;
    dc_work = [](void (*job)(void *, unsigned), void *argument, unsigned count) { self()->begin(job, argument, count); };
    dc_work_wait = [] { self()->wait(); };
  }
  Workers(const Workers &) = delete;
  Workers &operator=(const Workers &) = delete;
  ~Workers() {
    wait();
    dc_work = nullptr, dc_work_wait = nullptr;
    {
      const std::lock_guard hold(lock_);
      leaving_ = true;
    }
    wake_.notify_all();
    for (std::thread &t : threads_) t.join();
  }

 private:
  static Workers *&self() {
    static Workers *one = nullptr;
    return one;
  }
  void begin(void (*job)(void *, unsigned), void *argument, unsigned count) {
    wait();
    {
      const std::lock_guard hold(lock_);
      job_ = job, argument_ = argument, next_ = 0, count_ = count, left_ = count;
    }
    wake_.notify_all();
  }
  void wait() {  // helps
    std::unique_lock hold(lock_);
    while (next_ < count_) one(hold);
    done_.wait(hold, [this] { return !left_; });
  }
  void one(std::unique_lock<std::mutex> &hold) {
    const unsigned k = next_++;
    hold.unlock();
    job_(argument_, k);
    hold.lock();
    if (!--left_) done_.notify_all();
  }
  void run() {
    std::unique_lock hold(lock_);
    for (;;) {
      wake_.wait(hold, [this] { return leaving_ || next_ < count_; });
      if (leaving_) return;
      one(hold);
    }
  }

  std::mutex lock_;
  std::condition_variable wake_, done_;
  void (*job_)(void *, unsigned) = nullptr;
  void *argument_ = nullptr;
  unsigned next_ = 0, count_ = 0, left_ = 0;
  bool leaving_ = false;
  std::vector<std::thread> threads_;
};
