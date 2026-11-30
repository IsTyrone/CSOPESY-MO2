#include "Scheduler.h"

#include <chrono>
#include <iostream>
#include <stdexcept>

Scheduler::Scheduler(const Config& config, int tickMs, uint64_t seed)
    : m_core(config, seed),
      m_tickMs(tickMs > 0 ? tickMs : 50) {
}

Scheduler::~Scheduler() {
    stop();
}

void Scheduler::start() {
    if (m_running.exchange(true)) return;
    if (m_thread.joinable()) m_thread.join();

    m_thread = std::thread([this]() {
        using clock = std::chrono::steady_clock;
        auto next = clock::now();

        while (m_running.load()) {
            try {
                m_core.tickOnce();
            } catch (const std::runtime_error& error) {
                std::cerr << "Scheduler stopped: " << error.what()
                          << ". Run initialize to start a new session.\n";
                m_running = false;
                break;
            }

            next += std::chrono::milliseconds(m_tickMs);
            const auto now = clock::now();
            if (next < now) {
                next = now + std::chrono::milliseconds(m_tickMs);
            }
            std::this_thread::sleep_until(next);
        }
    });
}

void Scheduler::stop() {
    m_running.exchange(false);
    if (m_thread.joinable()) {
        m_thread.join();
    }
}
