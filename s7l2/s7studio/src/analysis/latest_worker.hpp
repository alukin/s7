// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
#pragma once

#include "analysis/worker_pool.hpp"
#include <QThreadPool>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>

namespace s7studio::analysis {

// One serial analyzer per view. New input replaces only the pending request.
// Cancellation also invalidates the in-flight result.
template<class State, class Request, class Result>
class LatestWorker : public std::enable_shared_from_this<State> {
public:
    void submit(Request request)
    {
        {
            std::lock_guard lock(mutex_);
            if (pending_) ++replaced_;
            pending_ = std::move(request);
            if (running_) return;
            running_ = true;
        }
        launch();
    }

    void cancel()
    {
        std::lock_guard lock(mutex_);
        ++epoch_;
        pending_.reset();
        ready_.reset();
        replaced_ = 0;
    }
    bool busy() const { std::lock_guard lock(mutex_); return running_; }
    std::uint64_t replaced() const { std::lock_guard lock(mutex_); return replaced_; }
    std::optional<Result> take()
    {
        std::lock_guard lock(mutex_);
        return std::exchange(ready_, {});
    }

protected:
    bool cancelled(std::uint64_t epoch) const { return epoch_ != epoch; }

private:
    void launch()
    {
        analysisPool().start([self = this->shared_from_this()] { self->runOne(); });
    }
    void runOne()
    {
        std::unique_lock lock(mutex_);
        if (!pending_) { running_ = false; return; }
        auto request = std::move(*pending_);
        pending_.reset();
        const auto epoch = epoch_.load();
        lock.unlock();

        auto result = static_cast<State&>(*this).process(request, epoch);

        lock.lock();
        if (!cancelled(epoch)) ready_ = std::move(result);
        if (!pending_) { running_ = false; return; }
        lock.unlock();
        // Yield to other views even when this panel receives input continuously.
        launch();
    }

    mutable std::mutex mutex_;
    std::atomic<std::uint64_t> epoch_{1};
    std::uint64_t replaced_ = 0;
    bool running_ = false;
    std::optional<Request> pending_;
    std::optional<Result> ready_;
};
} // namespace s7studio::analysis
