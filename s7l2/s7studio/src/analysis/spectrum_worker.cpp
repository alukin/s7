// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
#include "analysis/spectrum_worker.hpp"
#include "analysis/latest_worker.hpp"
#include <QStringList>

namespace s7studio::analysis {
struct SpectrumRequest {
    std::shared_ptr<const observation::LiveFrame> frame;
    SpectrumSettings settings;
    std::uint64_t revision;
    bool allChannels;
};
struct SpectrumWorker::State : LatestWorker<State, SpectrumRequest, SpectrumResult> {
    std::uint64_t analyzedEpoch = 0; // Accessed only by the sole active runnable.
    std::vector<std::unique_ptr<SpectrumAnalyzer>> analyzers;
    std::shared_ptr<const observation::LiveFrame> analyzedFrame;
    SpectrumResult process(const SpectrumRequest& request, std::uint64_t epoch)
    {
        if (analyzedEpoch != epoch) {
            analyzers.clear(); analyzedFrame.reset(); analyzedEpoch = epoch;
        }
        SpectrumResult result;
        try {
            const bool all = request.allChannels && !request.settings.iq;
            const auto count = all ? static_cast<std::size_t>(request.frame->channels.size()) : std::size_t(1);
            if (analyzers.size() != count) {
                analyzers.clear();
                for (std::size_t i = 0; i < count; ++i) analyzers.push_back(std::make_unique<SpectrumAnalyzer>());
            }
            if (!all) {
                result = analyzers.front()->analyze(*request.frame, request.settings,
                    [&] { return cancelled(epoch); });
            } else if (count == 0) {
                result.message = QStringLiteral("No input channels are available for Spectrum.");
            } else {
                QStringList failures;
                bool ready = false, allReused = true;
                for (std::size_t i = 0; i < count; ++i) {
                    auto settings = request.settings;
                    settings.channel = i;
                    auto channel = analyzers[i]->analyze(*request.frame, settings,
                        [&] { return cancelled(epoch); });
                    if (channel.state == SpectrumResult::State::Cancelled) {
                        result.state = SpectrumResult::State::Cancelled;
                        break;
                    }
                    if (channel.state != SpectrumResult::State::Ready) {
                        if (!ready && failures.isEmpty()) result = channel;
                        failures.push_back(request.frame->channels[static_cast<qsizetype>(i)].name
                            + QStringLiteral(": ") + channel.message);
                        continue;
                    }
                    if (!ready) { result = channel; ready = true; }
                    allReused &= channel.reused;
                    result.traces.push_back({i, channel.unit, std::move(channel.values), std::move(channel.peakHold)});
                }
                if (result.state != SpectrumResult::State::Cancelled) {
                    result.reused = ready && allReused;
                    result.message = failures.join(QStringLiteral("; "));
                }
            }
        } catch (const std::exception& ex) {
            analyzers.clear();
            result.state = SpectrumResult::State::Unavailable;
            result.message = QStringLiteral("Spectrum error: %1").arg(QString::fromUtf8(ex.what()));
        } catch (...) {
            analyzers.clear(); result.message = QStringLiteral("Unknown spectrum error.");
        }
        result.runId = request.frame->runId; result.generation = request.frame->generation;
        if (!result.reused) analyzedFrame = request.frame;
        result.frame = analyzedFrame;
        result.revision = request.revision;
        return result;
    }
};

SpectrumWorker::SpectrumWorker() : state_(std::make_shared<State>()) { (void)analysisPool(); }
SpectrumWorker::~SpectrumWorker() { cancel(); }
void SpectrumWorker::cancel() { state_->cancel(); }
bool SpectrumWorker::busy() const { return state_->busy(); }
std::uint64_t SpectrumWorker::replacedRequests() const { return state_->replaced(); }
std::optional<SpectrumResult> SpectrumWorker::takeResult() { return state_->take(); }
void SpectrumWorker::submit(std::shared_ptr<const observation::LiveFrame> frame, SpectrumSettings settings,
                            std::uint64_t revision, bool allChannels)
{
    if (frame) state_->submit({std::move(frame), std::move(settings), revision, allChannels});
}
}
