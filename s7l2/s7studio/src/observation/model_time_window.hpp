// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission

#pragma once

#include <QJsonObject>
#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace s7studio::observation {

inline constexpr double defaultRollingTimeSpan = 20.;

struct ModelTimeWindow {
    double span;
    bool rolling;

    [[nodiscard]] static std::optional<ModelTimeWindow> forRun(const QJsonObject& provenance)
    {
        const auto duration = provenance.value(QStringLiteral("requested_duration_seconds")).toDouble();
        if (duration > 0. && std::isfinite(duration)) return ModelTimeWindow{duration, false};
        if (provenance.value(QStringLiteral("requested_steps")) == QStringLiteral("-1"))
            return ModelTimeWindow{defaultRollingTimeSpan, true};
        return std::nullopt;
    }

    [[nodiscard]] std::pair<double, double> bounds(double latest) const
    {
        const auto end = std::max(span, latest);
        const auto start = rolling ? end - span : 0.;
        return {start < end ? start : std::nextafter(end, 0.), end};
    }
};

} // namespace s7studio::observation
