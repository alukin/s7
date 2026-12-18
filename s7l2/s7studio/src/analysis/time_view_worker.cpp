// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
#include "analysis/time_view_worker.hpp"
#include "analysis/latest_worker.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>

namespace s7studio::analysis {
using Clock = std::chrono::steady_clock;

namespace {
void prepareTimeResult(TimeViewResult& result, const TimeViewSettings& settings)
{
    if (!result.frame) return;
    const auto& history = *result.frame;
    result.preparedTime = settings.prepareTime;
    if (settings.fitX && !history.times.empty()) {
        result.hasXRange = true;
        if (history.trigger && history.trigger->triggered) {
            // The exact pre-trigger fraction of the span, not the whole
            // number of pre-trigger samples, so division labels are round
            // (-5 ... 15 s rather than -4.99634 ... 15.0037 s at 25 %).
            const double span = settings.timeSpan > 0 ? settings.timeSpan : static_cast<double>(history.capacity-1)*history.dt;
            const double pre = static_cast<double>(history.trigger->settings.pretriggerPercent)/100.0;
            result.xMin = -pre*span;
            result.xMax = (1-pre)*span;
        } else {
            result.xMax = history.times.back();
            result.xMin = result.xMax-(settings.timeSpan > 0 ? settings.timeSpan : static_cast<double>(history.capacity-1)*history.dt);
        }
    }
    if (!settings.prepareTime) return;
    double lower = result.hasXRange ? result.xMin : settings.lower;
    double upper = result.hasXRange ? result.xMax : settings.upper;
    result.historyFrame = result.frame;
    // A coarse display envelope cannot recover detail when magnified. Prefer
    // original samples whenever the visible data is still retained raw.
    // Keep the history separately so zooming back out restores the wider trace.
    const auto& raw = result.rawFrame;
    if (history.timeEnvelope && !history.times.empty() && raw && raw->runId == history.runId && raw->times.size() >= 2) {
        // Follow the raw snapshot's own endpoint when it covers the window.
        const double rawEnd = raw->plottedTime(raw->times.size()-1);
        const double rawLower = settings.fitX && settings.timeSpan > 0 ? rawEnd-settings.timeSpan : lower;
        const double rawUpper = settings.fitX && settings.timeSpan > 0 ? rawEnd : upper;
        const double availableLower = std::max(rawLower, history.plottedTime(0));
        if (availableLower >= raw->plottedTime(0) && rawUpper <= rawEnd) {
            result.frame = raw; lower = rawLower; upper = rawUpper;
            if (result.hasXRange) { result.xMin = lower; result.xMax = upper; }
        }
    }
    const auto& frame = *result.frame;
    const auto started = Clock::now();
    bool warned = false, overflow = false, limitedDetail = false;
    for (std::size_t channel = 0; channel < static_cast<std::size_t>(frame.channels.size()); ++channel) {
        if (channel >= result.points.size() || !settings.visible[channel]) continue;
        bool continuous = !frame.envelopeGaps && !frame.envelopeInvalid[channel];
        for (std::size_t i = 0; i < frame.steps.size(); ++i) {
            if ((!frame.timeEnvelope && i && frame.steps[i] != frame.steps[i-1]+1) ||
                !std::isfinite(frame.values[i*static_cast<std::size_t>(frame.channels.size())+channel])) { continuous = false; break; }
        }
        if (!continuous) { warned = true; continue; }
        auto points = frame.envelope(channel, settings.buckets, lower, upper);
        if (frame.timeEnvelope && frame.dt > 0) {
            const double expected = (upper-lower)/frame.dt+1;
            const auto visible = std::count_if(points.begin(), points.end(), [&](const QPointF& p) { return p.x() >= lower && p.x() <= upper; });
            if (expected >= 4 && expected <= 4*static_cast<double>(settings.buckets) && static_cast<double>(visible)*2 < expected) limitedDetail = true;
        }
        for (auto& point : points) {
            point.setY(point.y()*settings.gain[channel]+settings.offset[channel]);
            if (!std::isfinite(point.y())) { continuous = false; overflow = true; break; }
        }
        if (!continuous) { points.clear(); warned = true; continue; }
        for (const auto& point : points) {
            if (!settings.autoY || point.x() < lower || point.x() > upper) continue;
            if (!result.hasYRange) { result.yMin = result.yMax = point.y(); result.hasYRange = true; }
            else { result.yMin = std::min(result.yMin, point.y()); result.yMax = std::max(result.yMax, point.y()); }
        }
        result.points[channel] = std::move(points);
    }
    if (overflow) result.warning = "Display gain/offset overflow; trace hidden. Reduce gain/offset; raw inspection remains available.";
    else if (warned) result.warning = "Discontinuous/nonfinite trace hidden; raw inspection remains available.";
    else if (limitedDetail) result.warning = "Finer raw detail is not retained for this interval; showing selected display samples.";
    result.prepareMs = std::chrono::duration<double, std::milli>(Clock::now()-started).count();
}
}

struct TimeViewRequest {
    std::shared_ptr<observation::LiveAcquisition> source;
    std::shared_ptr<const observation::LiveFrame> frame;
    std::shared_ptr<const observation::LiveFrame> rawFrame;
    TimeViewSettings settings;
    std::uint64_t revision = 0;
    bool triggered = false;
};

struct TimeViewWorker::State : LatestWorker<State, TimeViewRequest, TimeViewResult> {
    TimeViewResult process(const TimeViewRequest& request, std::uint64_t)
    {
        TimeViewResult result; result.revision = request.revision;
        const auto snapshotStart = Clock::now();
        try {
            if (request.source) {
                result.sourceSnapshot = true;
                std::optional<observation::LiveFrame> snapshot;
                if (request.settings.prepareTime && !request.triggered && request.settings.timeSpan > 0)
                    result.frame = std::make_shared<observation::LiveFrame>(request.source->timeSnapshot(&snapshot));
                else
                    snapshot = request.triggered ? request.source->triggerSnapshot() : request.source->snapshot();
                if (snapshot) result.rawFrame = std::make_shared<observation::LiveFrame>(std::move(*snapshot));
                if (!result.frame) result.frame = result.rawFrame;
                result.snapshotMs = std::chrono::duration<double, std::milli>(Clock::now()-snapshotStart).count();
            } else { result.frame = request.frame; result.rawFrame = request.rawFrame; }
            prepareTimeResult(result, request.settings);
        } catch (const std::exception& error) {
            result.frame.reset(); result.warning = QStringLiteral("Time-view preparation failed: %1").arg(QString::fromUtf8(error.what()));
        } catch (...) {
            result.frame.reset(); result.warning = "Time-view preparation failed.";
        }
        return result;
    }
};

TimeViewWorker::TimeViewWorker() : state_(std::make_shared<State>()) { (void)analysisPool(); }
TimeViewWorker::~TimeViewWorker() { cancel(); }
void TimeViewWorker::cancel() { state_->cancel(); }
bool TimeViewWorker::busy() const { return state_->busy(); }
std::uint64_t TimeViewWorker::replacedRequests() const { return state_->replaced(); }
std::optional<TimeViewResult> TimeViewWorker::takeResult() { return state_->take(); }
void TimeViewWorker::submitSource(std::shared_ptr<observation::LiveAcquisition> source, bool triggered,
                                  TimeViewSettings settings, std::uint64_t revision)
{
    if (!source) return;
    state_->submit(TimeViewRequest{std::move(source), {}, {}, settings, revision, triggered});
}
void TimeViewWorker::submitFrame(std::shared_ptr<const observation::LiveFrame> frame,
                                 TimeViewSettings settings, std::uint64_t revision,
                                 std::shared_ptr<const observation::LiveFrame> rawFrame)
{
    if (!frame) return;
    state_->submit(TimeViewRequest{{}, std::move(frame), std::move(rawFrame), settings, revision, false});
}
}
