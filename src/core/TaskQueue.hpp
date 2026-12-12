#pragma once
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>

namespace rec {
    class TaskQueue {
    public:
        TaskQueue() = default;
        TaskQueue(TaskQueue const&) = delete;
        TaskQueue& operator=(TaskQueue const&) = delete;
        ~TaskQueue() { drain(); }

        void post(std::function<void()> task) {
            std::lock_guard lock(m_mutex);
            m_tasks.push_back(std::move(task));
            ++m_outstanding;
            if (!m_worker.joinable()) m_worker = std::thread([this] { run(); });
            m_cv.notify_one();
        }

        size_t outstanding() const {
            std::lock_guard lock(m_mutex);
            return m_outstanding;
        }

        void drain() {
            {
                std::lock_guard lock(m_mutex);
                m_quit = true;
            }
            m_cv.notify_all();
            if (m_worker.joinable()) m_worker.join();
            std::lock_guard lock(m_mutex);
            m_quit = false;
        }

    private:
        void run() {
            while (true) {
                std::function<void()> task;
                {
                    std::unique_lock lock(m_mutex);
                    m_cv.wait(lock, [&] { return !m_tasks.empty() || m_quit; });
                    if (m_tasks.empty()) return;
                    task = std::move(m_tasks.front());
                    m_tasks.pop_front();
                }
                task();
                std::lock_guard lock(m_mutex);
                --m_outstanding;
            }
        }

        mutable std::mutex m_mutex;
        std::condition_variable m_cv;
        std::deque<std::function<void()>> m_tasks;
        std::thread m_worker;
        size_t m_outstanding = 0;
        bool m_quit = false;
    };
}
