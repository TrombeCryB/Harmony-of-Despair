// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <condition_variable>
#include <deque>
#include <future>
#include <mutex>
#include <thread>

// One worker per command stream. A job either owns its source bytes or is
// joined before the draw returns. Never let a guest pointer escape a draw.
class DecodeQueue {
  std::mutex mutex;
  std::condition_variable ready;
  std::deque<std::packaged_task<void()>> jobs;
  bool stop = false;
  std::thread worker;
  void run() {
    for (;;) {
      std::packaged_task<void()> job;
      {
        std::unique_lock lock(mutex);
        ready.wait(lock, [&] { return stop || !jobs.empty(); });
        if (jobs.empty()) return;
        job = std::move(jobs.front());
        jobs.pop_front();
      }
      job();
    }
  }

 public:
  ~DecodeQueue() {
    if (!worker.joinable()) return;
    {
      std::lock_guard lock(mutex);
      stop = true;
    }
    ready.notify_one();
    worker.join();
  }
  template <class F>
  std::future<void> post(F&& task) {
    std::lock_guard lock(mutex);
    if (jobs.size() >= 2) return {};
    if (!worker.joinable()) {
      try {
        worker = std::thread([this] { run(); });
      } catch (const std::system_error&) {
        return {};
      }
    }
    jobs.emplace_back(std::forward<F>(task));
    auto result = jobs.back().get_future();
    ready.notify_one();
    return result;
  }
};
