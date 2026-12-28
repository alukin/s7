// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
#include "observer_presentation.hpp"
#include <QLabel>
#include "analysis_preview.hpp"
#include "line_plot_view.hpp"
#include "trajectory_plot.hpp"
#include "surface_plot.hpp"
#include "surface_window.hpp"
#include "analysis/latest_worker.hpp"
#include <QtGraphs/QLineSeries>
#include <QtGraphs/QScatterSeries>
#include <QThreadPool>
#include <QVBoxLayout>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <mutex>
#include <numeric>

namespace s7studio::viewers {
namespace {
QString unit(const QString& text) { return text.isEmpty() ? "unit unspecified" : text; }
QList<QPointF> reduce(const QList<QPointF>& points, int maximum) {
    if (points.size() <= maximum) return points;
    QList<QPointF> reduced;
    const auto buckets = std::max(1, maximum/4);
    for (int b = 0; b < buckets; ++b) {
        const auto begin = points.size()*b/buckets, end = points.size()*(b+1)/buckets;
        auto lo = begin, hi = begin;
        for (auto i = begin; i < end; ++i) { if (points[i].y() < points[lo].y()) lo = i; if (points[i].y() > points[hi].y()) hi = i; }
        std::array<qsizetype, 4> indices{begin, lo, hi, end-1}; std::sort(indices.begin(), indices.end());
        qsizetype previous = -1;
        for (auto i : indices) if (i != previous) { reduced.push_back(points[i]); previous = i; }
    }
    return reduced;
}
}
PreviewData preparePreview(const PreviewRequest& request)
{
    if (request.descriptor.type == "SignalStatistics") {
        PreviewData result;
        result.revision = request.revision;
        result.status = QStringLiteral("Connect a real signal to measure.");
        if (!request.source || request.descriptor.inputs.isEmpty()) return result;
        result.run = request.source->runId();
        result.capture = request.source->status();
        result.captureSource = request.source;
        if (!request.descriptor.measurement) {
            result.status = QStringLiteral("Invalid measurement window.");
            return result;
        }
        const auto& input = request.descriptor.inputs.front();
        for (const auto& channel : request.source->channels()) {
            if (channel.name != input.name) continue;
            const auto tail = request.source->tail({channel.id}, 1);
            if (tail.channels.isEmpty() || tail.channels.front().samples.isEmpty()) break;
            const auto& sample = tail.channels.front().samples.back();
            result.status = QStringLiteral("Open for peak magnitude and RMS in the configured window.");
            result.details << QStringLiteral("Latest sample  %1 %2 at %3 s")
                .arg(sample.value, 0, 'g', 10).arg(input.unit).arg(sample.timeSeconds, 0, 'g', 10);
            return result;
        }
        result.status = QStringLiteral("Waiting for samples.");
        return result;
    }
    if (auto analysis = prepareAnalysisPreview(request))
        return std::move(*analysis);
    PreviewData result; result.revision = request.revision;
    QVector<QVector<observation::Sample>> samples(request.descriptor.inputs.size());
    bool phase = request.descriptor.type == "PhasePortrait" || request.descriptor.type == "PhaseTrajectory3D";
    const bool surface = request.descriptor.type == "Surface3D" || request.descriptor.type == "ComplexSurface3D";
    QVector<int> selected = request.channels;
    if (surface) { selected.clear(); for (int i=0; i<request.descriptor.inputs.size() && i<8; ++i) selected.push_back(i); }
    if (phase) { selected.clear(); for (int i = 0; i < request.descriptor.inputs.size() && i < 3; ++i) selected.push_back(i); }
    if (selected.size() > 8) selected.resize(8);
    double origin = 0;
    bool timeEnvelope = false, envelopeGaps = false;
    std::array<bool, 8> envelopeInvalid{};
    if (request.live) {
        const auto frame = request.trigger.mode == observation::TriggerMode::Rolling ? std::optional{request.live->timeSnapshot()} : request.live->triggerSnapshot();
        if (!frame) { result.status = "Waiting for a completed sampled trigger capture."; return result; }
        timeEnvelope = frame->timeEnvelope; envelopeGaps = frame->envelopeGaps; envelopeInvalid = frame->envelopeInvalid;
        result.run = frame->runId;
        result.summary = frame->trigger ? (frame->trigger->triggered ? "Triggered" : "Auto timeout") : "Rolling";
        if (!frame->error.isEmpty()) result.summary.prepend("Error • ");
        else if (frame->gaps) result.summary.prepend("Data gaps • ");
        const auto begin = frame->steps.size() > 4096 ? frame->steps.size()-4096 : 0;
        for (auto channel : selected) if (channel >= 0 && channel < samples.size() && channel < frame->channels.size())
            for (auto i = begin; i < frame->steps.size(); ++i) samples[channel].push_back({static_cast<observation::ChannelId>(channel), frame->steps[i], frame->times[i], frame->values[i*static_cast<std::size_t>(frame->channels.size())+static_cast<std::size_t>(channel)]});
        if (frame->trigger && frame->trigger->triggered) { origin = frame->trigger->time; result.timeAxis = "Time from sampled trigger (s)"; }
        if (!frame->times.empty()) {
            const double span = request.live->timeSpan();
            if (frame->trigger && frame->trigger->triggered) {
                const double fraction = static_cast<double>(frame->trigger->settings.pretriggerPercent) / 100.;
                result.timeRange = std::pair{-fraction*span, (1-fraction)*span};
            } else result.timeRange = std::pair{frame->times.back()-span, frame->times.back()};
        }
        result.status = QStringLiteral("Recent ≤4096 positions/channel • %1 • gaps %2%3%4").arg(frame->trigger ? (frame->trigger->triggered ? "Triggered" : "Auto timeout: UNTRIGGERED") : "Rolling")
            .arg(frame->gaps).arg(frame->trigger && frame->trigger->partial ? " • PARTIAL" : "").arg(frame->finished ? " • run finished" : "");
        if (!frame->times.empty()) result.status += QStringLiteral(" • model time %1–%2 s (%3 s window)")
            .arg(frame->times[begin], 0, 'g', 10).arg(frame->times.back(), 0, 'g', 10)
            .arg(frame->times.back()-frame->times[begin], 0, 'g', 6);
        if (result.timeRange && (result.timeRange->first < frame->plottedTime(begin)-1e-12 ||
            result.timeRange->second > frame->plottedTime(frame->times.size()-1)+1e-12)) result.status += " • partial display history";
        if (!frame->error.isEmpty()) result.status += " • ERROR: " + frame->error;
    } else if (request.source) {
        result.summary = "Recorded";
        result.run = request.source->runId(); const auto channels = request.source->channels();
        QVector<observation::ChannelId> ids; QVector<int> indices;
        for (auto index : selected) if (index >= 0 && index < samples.size())
            for (const auto& channel : channels) if (channel.name == request.descriptor.inputs[index].name) { ids.push_back(channel.id); indices.push_back(index); break; }
        auto overview = request.descriptor.type == "Scope" ? request.source->scopeOverview(ids) : std::nullopt;
        if (overview) {
            timeEnvelope = true;
            result.timeRange = std::pair{overview->startSeconds, overview->endSeconds};
            result.timeAxis = "Model time (s)";
        }
        const auto tail = overview ? std::move(overview->snapshot) : request.source->tail(ids);
        if (!tail.status.storageError.isEmpty() || !tail.status.runError.isEmpty()) result.summary.prepend("Error • ");
        else if (tail.status.captureDropped) result.summary.prepend("Capture loss • ");
        for (int i = 0; i < tail.channels.size(); ++i) samples[indices[i]] = tail.channels[i].samples;
        result.status = (overview ? QStringLiteral("Model-time overview • capture loss %1%2")
                                  : QStringLiteral("Recent ≤4096 positions/channel • capture loss %1%2")).arg(tail.status.captureDropped)
            .arg(tail.status.finished ? (tail.status.stopped ? " • stopped" : " • run finished") : "");
        if (!tail.status.storageError.isEmpty() || !tail.status.runError.isEmpty()) result.status += " • ERROR: " + tail.status.storageError + " " + tail.status.runError;
    } else { result.status = "Waiting for this observer's prepared run source."; return result; }
    if (surface) {
        const bool complex = request.descriptor.type == "ComplexSurface3D";
        const auto roles = SurfaceWindow::roles(complex);
        std::map<std::int64_t, std::array<std::optional<double>,8>> cells;
        for (int channel=0;channel<samples.size();++channel) {
            const auto name=request.descriptor.inputs[channel].name;
            const auto axis=roles.indexOf(name.mid(name.indexOf('/')+1));
            if (axis<0) continue;
            for(const auto& sample:samples[channel]) cells[sample.step][std::size_t(axis)]=sample.value;
        }
        auto grid=std::make_shared<analysis::SurfaceGrid>();
        try {
            for(auto& [step, values]:cells) {
                (void)step;
                if(!complex) values[7]=0;
                std::array<double,8> data{}; bool complete=true;
                for(std::size_t i=0;i<8;++i) { if(!values[i]) { complete=false; break; } data[i]=*values[i]; }
                if(complete) grid->append(data);
            }
            result.surface=grid; result.vertices=grid->received;
            result.summary=QString("%1/%2 recent grid cells").arg(grid->received).arg(grid->values.size());
            result.status+=" • bounded recent-cell preview; full viewer replays retained grid";
        } catch(const std::exception& e) { result.status+=" • INVALID GRID: "+QString::fromUtf8(e.what()); }
        return result;
    }
    std::size_t invalid = 0, gaps = 0;
    std::optional<double> firstTime, lastTime;
    QStringList unavailable;
    QStringList units;
    for (auto index : selected) if (index < 0 || index >= samples.size()) unavailable.push_back(QString::number(index));
    for (auto index : selected) if (index >= 0 && index < samples.size()) {
        const auto& input = request.descriptor.inputs[index]; const auto& data = samples[index];
        if (!units.contains(unit(input.unit))) units.push_back(unit(input.unit));
        for (const auto& sample : data) if (std::isfinite(sample.timeSeconds)) {
            firstTime = firstTime ? std::min(*firstTime, sample.timeSeconds) : sample.timeSeconds;
            lastTime = lastTime ? std::max(*lastTime, sample.timeSeconds) : sample.timeSeconds;
        }
        const auto label = input.name + " [" + unit(input.unit) + "]";
        result.axes.push_back(phase ? QStringList{"X", "Y", "Z"}.value(index)+" ["+unit(input.unit)+"]" : label);
        QString latest = "no sample";
        if (!data.empty()) { const auto& value = data.back(); latest = QStringLiteral("step %1 • %2 s • %3").arg(value.step).arg(value.timeSeconds, 0, 'g', 12).arg(value.value, 0, 'g', 17); }
        result.details.push_back(QStringLiteral("%1 ← %2.output %3 • %4").arg(label, input.element).arg(input.port).arg(latest));
        result.rawPositions += static_cast<std::size_t>(data.size());
        if (!phase) {
            PreviewData::Trace trace; trace.name = label; trace.channel = index; QList<QPointF> segment;
            std::optional<std::int64_t> previous;
            for (const auto& value : data) {
                const bool liveInvalid = request.live && static_cast<std::size_t>(index) < envelopeInvalid.size() &&
                    envelopeInvalid[static_cast<std::size_t>(index)];
                const bool finite = std::isfinite(value.value) && std::isfinite(value.timeSeconds) && !envelopeGaps && !liveInvalid;
                if (!finite || (!timeEnvelope && previous && value.step != *previous+1)) {
                    if (!segment.empty()) { trace.segments.push_back(std::move(segment)); segment.clear(); }
                    if (!finite) ++invalid; else ++gaps;
                }
                previous = value.step;
                if (finite) segment.push_back({value.timeSeconds-origin, value.value});
            }
            if (!segment.empty()) trace.segments.push_back(std::move(segment));
            while (trace.segments.size() > 16) trace.segments.pop_front();
            const int budget = trace.segments.empty() ? 1024 : 1024/static_cast<int>(trace.segments.size());
            for (auto& line : trace.segments) { line = reduce(line, budget); result.vertices += static_cast<std::size_t>(line.size()); }
            result.traces.push_back(std::move(trace));
        }
    }
    result.valueAxis = units.size() == 1 ? "Value (" + units.front() + ")" :
        units.empty() ? "Value (unit unspecified)" : "Value (mixed units; see channels)";
    if (phase && samples.size() >= (request.descriptor.type == "PhaseTrajectory3D" ? 3 : 2)) {
        const int axes = request.descriptor.type == "PhaseTrajectory3D" ? 3 : 2;
        std::map<std::int64_t, std::array<std::optional<observation::Sample>, 3>> aligned;
        for (int axis = 0; axis < axes; ++axis) for (const auto& sample : samples[axis]) aligned[sample.step][axis] = sample;
        QList<QPointF> xy; std::optional<std::int64_t> previous;
        for (const auto& [step, values] : aligned) {
            bool valid = true; for (int axis = 0; axis < axes; ++axis) valid &= values[axis].has_value() && std::isfinite(values[axis]->value);
            if (!valid) { ++invalid; continue; }
            if (previous && step != *previous+1) { ++gaps; xy.clear(); result.trajectory.clear(); }
            previous = step;
            if (axes == 2) xy.push_back({values[0]->value, values[1]->value});
            else result.trajectory.push_back({values[0]->value, values[1]->value, values[2]->value});
        }
        if (axes == 2) {
            // Preserve causal trajectory order; extrema-in-time reduction is for Time only.
            QList<QPointF> reduced; const auto count = std::min<qsizetype>(1024, xy.size());
            for (qsizetype i = 0; i < count; ++i) reduced.push_back(xy[count == 1 ? 0 : i*(xy.size()-1)/(count-1)]);
            result.vertices = static_cast<std::size_t>(reduced.size()); result.traces.push_back({"Same-step XY", {std::move(reduced)}});
        } else {
            QList<TrajectoryPoint> reduced; const auto count = std::min<qsizetype>(1024, result.trajectory.size());
            for (qsizetype i = 0; i < count; ++i) reduced.push_back(result.trajectory[count == 1 ? 0 : i*(result.trajectory.size()-1)/(count-1)]);
            result.trajectory = std::move(reduced); result.vertices = static_cast<std::size_t>(result.trajectory.size());
        }
        result.status += " • same-step coordinates; latest continuous segment";
        if (axes == 3) result.status += " • " + result.axes.join(" • ");
    }
    result.status += QStringLiteral(" • gaps %1 • invalid/unpaired %2 • plotted %3/%4 channels").arg(gaps).arg(invalid).arg(selected.size()-unavailable.size()).arg(request.descriptor.inputs.size());
    if (!unavailable.empty()) result.status += " • Unavailable selected channel indices: " + unavailable.join(", ");
    if (result.vertices == 0) result.status += " • Waiting for finite, connected samples";
    if (firstTime && lastTime) result.summary += QStringLiteral(" • %1–%2 s").arg(*firstTime, 0, 'g', 5).arg(*lastTime, 0, 'g', 5);
    if (gaps || invalid) result.summary.prepend("Data gaps • ");
    if (result.vertices == 0 && !result.summary.startsWith("Error")) result.summary = "Waiting for finite samples";
    if (!unavailable.empty()) result.summary.prepend("Unavailable channels • ");
    return result;
}

struct PreviewWorker::State : analysis::LatestWorker<State, PreviewRequest, PreviewData> {
    PreviewData process(const PreviewRequest& request, std::uint64_t)
    {
        try { return preparePreview(request); }
        catch (const std::exception& error) {
            PreviewData data;
            data.revision = request.revision;
            data.status = QString::fromUtf8(error.what());
            return data;
        }
    }
};
PreviewWorker::PreviewWorker() : state_(std::make_shared<State>()) {}
PreviewWorker::~PreviewWorker() { cancel(); }
void PreviewWorker::cancel() { state_->cancel(); }
void PreviewWorker::submit(PreviewRequest request) { state_->submit(std::move(request)); }
std::optional<PreviewData> PreviewWorker::takeResult() { return state_->take(); }
bool PreviewWorker::busy() const { return state_->busy(); }

ObserverPresentation::ObserverPresentation(const QString& type, QWidget* parent) : QWidget(parent), type_(type) {
    setObjectName("observer.presentation"); auto* root = new QVBoxLayout(this); root->setContentsMargins(0, 0, 0, 0);
    // Dock previews need no more than 10 frames per second; full viewers keep their rate.
    constexpr int previewFrameIntervalMs = 100;
    if (type == "SignalStatistics") {
        reading_ = new QLabel(this);
        reading_->setTextFormat(Qt::PlainText);
        reading_->setWordWrap(true);
        root->addWidget(reading_);
        return;
    }
    if (type == "Surface3D" || type == "ComplexSurface3D" || type == "TimeFrequency") { surface_=new SurfacePlotView(type=="ComplexSurface3D",this); surface_->setCompact(true); if(type=="TimeFrequency")surface_->setPresentation(2); root->addWidget(surface_); }
    else if (type == "PhaseTrajectory3D") { trajectory_ = new ui::TrajectoryPlotView(this); trajectory_->bridge()->setAntialiased(false);
        trajectory_->setMinimumFrameInterval(previewFrameIntervalMs); root->addWidget(trajectory_); }
    else { line_ = new LinePlotView(this); line_->setLegendVisible(false); line_->bridge()->compactAxes = true; line_->setMinimumFrameInterval(previewFrameIntervalMs);
        line_->bridge()->horizontalNavigation = type == "LiveOscilloscope"; root->addWidget(line_);
        connect(line_, &LinePlotView::navigated, this, &ObserverPresentation::navigated); }
}
void ObserverPresentation::present(const PreviewData& data) {
    if (reading_) {
        reading_->setText(data.details.isEmpty() ? data.status : data.details.front());
        return;
    }

    if (surface_) {
        if (!data.axes.empty()) surface_->setAxes(data.axes);
        surface_->setXRange(data.timeRange);
        surface_->setGrid(data.surface);
        return;
    }
    if (trajectory_) {
        const auto bounds = TrajectoryBounds::of(data.trajectory); trajectory_->setAxisLabels(bounds, data.axes, true);
        trajectory_->bridge()->trajectoryGeometry().setTrajectory(data.trajectory, bounds, 1024);
        trajectory_->bridge()->setHead(!data.trajectory.empty(), data.trajectory.empty() ? QVector3D{} : toScene(data.trajectory.back(), bounds));
        return;
    }
    int needed = 0; for (const auto& trace : data.traces) for (const auto& segment : trace.segments) needed += segment.size()>1;
    while (line_->series().size() < needed) line_->addSeries("", {channelColor(type_, 0)});
    int i = 0;
    while (isolated_.size() < data.traces.size()) isolated_.push_back(line_->addScatterSeries("", channelColor(type_, 0)));
    int channel = 0;
    for (const auto& trace : data.traces) {
        QList<QPointF> singlePoints;
        for (const auto& points : trace.segments) {
            if (points.size()==1) { singlePoints.push_back(points.front()); continue; }
            if (points.empty()) continue;
            auto* series = line_->series()[i++]; series->setColor(channelColor(type_, trace.channel)); LinePlotView::setPoints(series, points);
        }
        isolated_[channel]->setColor(channelColor(type_, trace.channel)); LinePlotView::setScatterPoints(isolated_[channel++], singlePoints);
    }
    for (; i < line_->series().size(); ++i) LinePlotView::setPoints(line_->series()[i], {});
    for (; channel < isolated_.size(); ++channel) LinePlotView::setScatterPoints(isolated_[channel], {});
    line_->setAxisTitles(type_ == "PhasePortrait" ? data.axes.value(0) : data.timeAxis, type_ == "PhasePortrait" || type_ == "FrequencyResponse" ? data.axes.value(1) : data.valueAxis);
    static_cast<void>(line_->fitAll());
    if (data.timeRange) line_->setXRange(data.timeRange->first, data.timeRange->second);
}
QColor ObserverPresentation::channelColor(const QString& type, int channel) {
    static const QList<QColor> scope{QColor("#1f77b4"), QColor("#d62728"), QColor("#2ca02c"), QColor("#9467bd"), QColor("#ff7f0e"), QColor("#17becf")};
    static const QList<QColor> live{QColor("#1565c0"), QColor("#c62828"), QColor("#00875a"), QColor("#8e24aa"), QColor("#c25e00"), QColor("#007b83"), QColor("#544d00"), QColor("#555555")};
    const auto& palette = type == "Scope" ? scope : live; return palette[std::max(0, channel)%palette.size()];
}
}
