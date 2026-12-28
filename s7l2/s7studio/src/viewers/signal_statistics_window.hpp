// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
#pragma once

#include "viewers/observation_viewer.hpp"
#include <s7/signal_statistics.hpp>
#include <QWidget>

class QLabel;

namespace s7studio::viewers {

class SignalStatisticsWindow final : public QWidget, public ObservationViewer {
public:
    explicit SignalStatisticsWindow(const QString& name);
    static ViewerType viewerType();

    QWidget* widget() override { return this; }
    void setWindow(std::optional<s7::MeasurementWindow> window);
    void clearSamples() override;
    void setDroppedSampleCount(std::uint64_t dropped) override;

protected:
    void appendObservedSample(const ObservedSample& sample) override;

private:
    std::optional<s7::MeasurementWindow> window_ = s7::MeasurementWindow{};
    s7::SignalStatistics statistics_;
    QString unit_;
    double time_ = 0;
    QLabel* latest_;
    QLabel* peak_;
    QLabel* rms_;
    QLabel* status_;
};

} // namespace s7studio::viewers
