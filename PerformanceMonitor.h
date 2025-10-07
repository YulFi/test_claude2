#pragma once

#include "ILogger.h"
#include <chrono>
#include <string>
#include <unordered_map>
#include <memory>
#include <mutex>

namespace globe
{

using Clock = std::chrono::high_resolution_clock;
using TimePoint = std::chrono::time_point<Clock>;
using Duration = std::chrono::duration<double, std::milli>;

struct PerformanceMetrics
{
    double averageMs = 0.0;
    double minMs = std::numeric_limits<double>::max();
    double maxMs = 0.0;
    int sampleCount = 0;
    double totalMs = 0.0;

    void addSample(double ms) {
        totalMs += ms;
        sampleCount++;
        averageMs = totalMs / sampleCount;
        minMs = std::min(minMs, ms);
        maxMs = std::max(maxMs, ms);
    }

    void reset() {
        averageMs = 0.0;
        minMs = std::numeric_limits<double>::max();
        maxMs = 0.0;
        sampleCount = 0;
        totalMs = 0.0;
    }
};

class PerformanceMonitor
{
private:
    std::unordered_map<std::string, PerformanceMetrics> metrics_;
    std::unordered_map<std::string, TimePoint> activeTimers_;
    mutable std::mutex mutex_;
    std::shared_ptr<ILogger> logger_;
    bool enabled_ = true;

public:
    explicit PerformanceMonitor(std::shared_ptr<ILogger> logger = nullptr)
        : logger_(std::move(logger)) {
    }

    void setEnabled(bool enabled) {
        enabled_ = enabled;
    }

    void startTimer(const std::string& name) {
        if (!enabled_) return;

        std::lock_guard<std::mutex> lock(mutex_);
        activeTimers_[name] = Clock::now();
    }

    void stopTimer(const std::string& name) {
        if (!enabled_) return;

        TimePoint endTime = Clock::now();

        std::lock_guard<std::mutex> lock(mutex_);
        auto it = activeTimers_.find(name);
        if (it != activeTimers_.end())
        {
            Duration elapsed = endTime - it->second;
            metrics_[name].addSample(elapsed.count());
            activeTimers_.erase(it);
        }
    }

    PerformanceMetrics getMetrics(const std::string& name) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = metrics_.find(name);
        return it != metrics_.end() ? it->second : PerformanceMetrics{};
    }

    void reset(const std::string& name) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = metrics_.find(name);
        if (it != metrics_.end())
        {
            it->second.reset();
        }
    }

    void resetAll() {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& [name, metrics] : metrics_)
        {
            metrics.reset();
        }
    }

    void printAll() const {
        if (!logger_) return;

        std::lock_guard<std::mutex> lock(mutex_);

        logger_->info("=== Performance Metrics ===");
        for (const auto& [name, metrics] : metrics_)
        {
            if (metrics.sampleCount > 0)
            {
                logger_->info("  " + name + ":");
                logger_->info("    Avg: " + std::to_string(metrics.averageMs) + " ms");
                logger_->info("    Min: " + std::to_string(metrics.minMs) + " ms");
                logger_->info("    Max: " + std::to_string(metrics.maxMs) + " ms");
                logger_->info("    Samples: " + std::to_string(metrics.sampleCount));
            }
        }
    }

    void printSummary(const std::string& name) const {
        if (!logger_) return;

        auto metrics = getMetrics(name);
        if (metrics.sampleCount > 0)
        {
            logger_->info(name + ": " +
                          std::to_string(metrics.averageMs) + " ms avg (" +
                          std::to_string(metrics.minMs) + " - " +
                          std::to_string(metrics.maxMs) + " ms)");
        }
    }
};

// RAII timer helper
class ScopedTimer
{
private:
    PerformanceMonitor& monitor_;
    std::string name_;

public:
    ScopedTimer(PerformanceMonitor& monitor, std::string name)
        : monitor_(monitor), name_(std::move(name)) {
        monitor_.startTimer(name_);
    }

    ~ScopedTimer() {
        monitor_.stopTimer(name_);
    }

    // No copy, no move
    ScopedTimer(const ScopedTimer&) = delete;
    ScopedTimer& operator=(const ScopedTimer&) = delete;
};

// Macro for easy usage
#define PERF_TIMER(monitor, name) \
    ScopedTimer _perf_timer_##__LINE__(monitor, name)

} // namespace globe