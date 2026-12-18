// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
#pragma once
#include "latest_worker.hpp"
#include <QString>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

namespace s7studio::analysis {
// One executing request and one replaceable pending request per display. Jobs
// capture immutable values, never widgets; destruction does not wait on the UI.
template <class Result> class DisplayWorker {
  public:
    using Cancel = std::function<bool()>;
    using Job = std::function<Result(const Cancel &)>;
    struct Completion {
        std::shared_ptr<const Result> value;
        QString error;
    };
    DisplayWorker() : state_(std::make_shared<State>()) {}
    ~DisplayWorker() { cancel(); }
    DisplayWorker(const DisplayWorker &) = delete;
    DisplayWorker &operator=(const DisplayWorker &) = delete;
    void submit(Job job) {
        // Each display update supersedes even a running render.
        state_->cancel();
        state_->submit(std::move(job));
    }
    void cancel() { state_->cancel(); }
    std::optional<Completion> take() { return state_->take(); }
    bool busy() const { return state_->busy(); }

  private:
    struct State : LatestWorker<State, Job, Completion> {
        Completion process(const Job &job, std::uint64_t epoch) {
            Completion ready;
            const Cancel canceled = [this, epoch] { return this->cancelled(epoch); };
            try {
                if (!canceled())
                    ready.value = std::make_shared<const Result>(job(canceled));
            } catch (const std::exception &error) {
                ready.error = QString::fromUtf8(error.what());
            } catch (...) {
                ready.error = QStringLiteral("Unknown display preparation error.");
            }
            return ready;
        }
    };
    std::shared_ptr<State> state_;
};
} // namespace s7studio::analysis
