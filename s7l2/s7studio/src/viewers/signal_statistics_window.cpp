// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
#include "viewers/signal_statistics_window.hpp"

#include <QFormLayout>
#include <QLabel>

namespace s7studio::viewers {

SignalStatisticsWindow::SignalStatisticsWindow(const QString& name)
{
    setWindowTitle(QStringLiteral("Signal Statistics — %1").arg(name));
    setMinimumWidth(360);
    auto* form = new QFormLayout(this);
    const auto add = [this, form](const QString& label, const QString& objectName) {
        auto* value = new QLabel(this);
        value->setTextFormat(Qt::PlainText);
        value->setObjectName(objectName);
        form->addRow(label, value);
        return value;
    };
    latest_ = add(QStringLiteral("Latest value"), QStringLiteral("statistics.latest"));
    peak_ = add(QStringLiteral("Peak magnitude"), QStringLiteral("statistics.peak"));
    rms_ = add(QStringLiteral("RMS"), QStringLiteral("statistics.rms"));
    status_ = add(QStringLiteral("Measurement"), QStringLiteral("statistics.status"));
    status_->setWordWrap(true);
    clearSamples();
}

ViewerType SignalStatisticsWindow::viewerType()
{
    return {.typeId = QStringLiteral("SignalStatistics"), .displayName = {},
            .portSummary = QStringLiteral("1 → meter"), .description = {}, .inputSuffixes = {QStringLiteral("signal0")},
            .create = [](const ViewerInstanceSpec& spec) { return new SignalStatisticsWindow(spec.instanceId); }};
}

void SignalStatisticsWindow::setWindow(std::optional<s7::MeasurementWindow> window)
{
    window_ = window;
    clearSamples();
}

void SignalStatisticsWindow::clearSamples()
{
    statistics_ = {};
    time_ = 0;
    unit_.clear();
    latest_->setText(QStringLiteral("—"));
    peak_->setText(QStringLiteral("—"));
    rms_->setText(QStringLiteral("—"));
    status_->setText(QStringLiteral("Waiting for samples"));
}

void SignalStatisticsWindow::appendObservedSample(const ObservedSample& sample)
{
    if (window_ && window_->contains(sample.timeSeconds)) statistics_.sample(sample.value);
    unit_ = sample.unit;
    time_ = sample.timeSeconds;
}

void SignalStatisticsWindow::setDroppedSampleCount(std::uint64_t dropped)
{
    if (!window_) {
        status_->setText(QStringLiteral("Invalid measurement window"));
        return;
    }
    const auto capture = source() ? source()->status() : observation::SourceStatus{};
    const auto reading = statistics_.reading();
    auto status = QString::fromStdString(reading.status);
    const bool incomplete = dropped || !capture.storageError.isEmpty() || !capture.runError.isEmpty() ||
        (capture.finished && window_->stop && time_ < *window_->stop);
    if (incomplete) status = QStringLiteral("Incomplete capture");
    const auto format = [&](const std::optional<double>& readingValue) {
        return readingValue && !incomplete ? QString::number(*readingValue, 'g', 12) +
            (unit_.isEmpty() ? QString{} : QStringLiteral(" ") + unit_) : QStringLiteral("—");
    };
    latest_->setText(format(reading.latest));
    peak_->setText(format(reading.peak));
    rms_->setText(format(reading.rms));
    if (status.isEmpty()) status = QStringLiteral("%1 samples%2").arg(reading.samples)
        .arg(!capture.finished && (!window_->stop || time_ < *window_->stop) ? QStringLiteral(" · measuring") : QString{});
    status_->setText(status);
}

} // namespace s7studio::viewers
