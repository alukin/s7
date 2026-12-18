// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission

#include "viewers/waterfall_view.hpp"

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QLabel>
#include <QPainter>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <stdexcept>

namespace s7studio::viewers {

class WaterfallView::Plot final : public QWidget {
public:
    explicit Plot(QWidget* parent) : QWidget(parent)
    {
        setObjectName(QStringLiteral("waterfall.plot"));
        setAccessibleName(QStringLiteral("Waterfall time-frequency plot"));
        setMinimumSize(420, 210);
    }

    void setSnapshot(WaterfallSnapshot snapshot)
    {
        snapshot_ = std::move(snapshot);
        update();
    }

    const WaterfallSnapshot& snapshot() const { return snapshot_; }

    void setTimeSpan(double span)
    {
        span_ = span;
        update();
    }

    static void draw(QPainter& painter, const QRect& bounds, const WaterfallSnapshot& snapshot, double span)
    {
        const auto& axes = *snapshot.axes;
        const QRect raster = bounds.adjusted(90, 20, -97, -54);
        const QRect contents = raster.adjusted(1, 1, -1, -1);
        if (contents.isEmpty()) return;
        const auto [start, end] = snapshot.timeRange(span);
        const auto yAt = [&](double time) { return raster.y() + raster.height() * ((time - start) / (end - start)); };
        const double rowHeight = std::clamp(raster.height() / ((end - start) * axes.domainRate.to_hz()),
                                            1., double(contents.height()));
        painter.save();
        painter.setClipRect(contents);
        painter.fillRect(contents, QColor("#dddddd"));
        const auto gapColor = QColor::fromRgb(WaterfallHistory::gapColor);
        QList<QRectF> gapMarkers;
        for (std::size_t i = 0; i < snapshot.lines.size(); ++i) {
            const auto& row = snapshot.lines[i];
            if (!row) continue;
            const double time = axes.modelSeconds(row->domainStep);
            if (time < start) continue;
            const double top = std::clamp(yAt(time) - rowHeight / 2., double(contents.top()), contents.bottom() + 1. - rowHeight);
            if (i > 0 && !snapshot.lines[i - 1]) {
                painter.fillRect(QRectF(contents.x(), top - 2., contents.width(), 2.), gapColor);
                // Keep the gap visible when several rows share a screen pixel.
                const double markerTop = std::max(std::floor(top) - 2., double(contents.top()));
                gapMarkers.append(QRectF(contents.x(), markerTop, 4, 2));
            }
            painter.drawImage(QRectF(contents.x(), top, contents.width(), rowHeight), snapshot.image,
                              QRectF(0, static_cast<double>(i), snapshot.image.width(), 1));
        }
        for (const auto& marker : gapMarkers) painter.fillRect(marker, gapColor);
        painter.restore();
        painter.drawRect(raster.adjusted(0, 0, 1, 1));
        const auto number = [](double value) { return QString::number(value, 'g', 5); };
        const auto label = [&](int bin) {
            if (const auto hz = axes.frequencyHz(bin)) return number(*hz);
            return QString::number(axes.signedBin(bin));
        };
        const int dc = axes.bins / 2;
        const std::array ticks{0, dc / 2, dc, dc + (axes.bins - 1 - dc) / 2, axes.bins - 1};
        int previousX = -100;
        for (std::size_t index = 0; index < ticks.size(); ++index) {
            if (raster.width() < 420 && index % 2 != 0) continue;
            const int bin = ticks[index];
            const int x = raster.x() + static_cast<int>((bin + 0.5) * raster.width() / axes.bins);
            if (x - previousX < 78 && index != 2) continue;
            previousX = x;
            painter.drawLine(x, raster.bottom() + 1, x, raster.bottom() + 5);
            painter.drawText(QRect(x - 39, raster.bottom() + 7, 78, 20), Qt::AlignCenter, label(bin));
        }
        painter.drawText(QRect(raster.x(), raster.bottom() + 30, raster.width(), 20), Qt::AlignCenter,
                         axes.physicalRate ? QStringLiteral("Frequency (Hz)") : QStringLiteral("Signed DFT bin"));

        for (const auto time : {start, std::midpoint(start, end), end}) {
            const auto y = static_cast<int>(yAt(time));
            painter.drawLine(raster.x() - 4, y, raster.x(), y);
            painter.drawText(QRect(23, y - 10, raster.x() - 30, 20), Qt::AlignVCenter | Qt::AlignRight,
                             number(time));
        }
        painter.save();
        painter.translate(14, raster.center().y());
        painter.rotate(-90);
        painter.drawText(QRect(-raster.height() / 2, -10, raster.height(), 20), Qt::AlignCenter, QStringLiteral("Model time (s)"));
        painter.restore();

        const auto& scale = snapshot.scale;
        const QRect legend(raster.right() + 14, raster.top(), 12, raster.height());
        QLinearGradient gradient(legend.bottomLeft(), legend.topLeft());
        for (const double position : {0.0, 1.0 / 3.0, 2.0 / 3.0, 1.0})
            gradient.setColorAt(position, QColor::fromRgb(waterfallColor(position, scale.palette)));
        painter.fillRect(legend, gradient);
        painter.drawText(QRect(legend.right() + 5, legend.top() - 8, 58, 20), Qt::AlignVCenter, number(scale.maximumDb));
        painter.drawText(QRect(legend.right() + 5, legend.bottom() - 10, 58, 20), Qt::AlignVCenter, number(scale.minimumDb));
        painter.drawText(QRect(legend.right() + 5, legend.center().y() - 10, 50, 20), Qt::AlignVCenter, QStringLiteral("dB"));
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), palette().base());
        painter.setPen(palette().text().color());
        if (snapshot_.image.isNull()) {
            painter.drawText(rect(), Qt::AlignCenter, QStringLiteral("Waiting for spectrum rows"));
            return;
        }
        draw(painter, rect(), snapshot_, span_);
    }

private:
    WaterfallSnapshot snapshot_;
    double span_ = observation::defaultRollingTimeSpan;
};

WaterfallView::WaterfallView(QWidget* parent)
    : QWidget(parent), plot_(new Plot(this)), minimum_(new QDoubleSpinBox(this)),
      maximum_(new QDoubleSpinBox(this)), reference_(new QDoubleSpinBox(this)), timeSpan_(new QDoubleSpinBox(this)),
      palette_(new QComboBox(this)), scaleStatus_(new QLabel(this))
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* form = new QGridLayout;
    const auto field = [&](int index, const QString& name, const QString& label, QWidget* widget) {
        widget->setObjectName(QStringLiteral("waterfall.") + name);
        widget->setAccessibleName(label);
        auto* caption = new QLabel(label, this);
        caption->setBuddy(widget);
        form->addWidget(caption, 0, index);
        form->addWidget(widget, 1, index);
    };
    for (auto* limit : {minimum_, maximum_}) {
        limit->setRange(-600, 600);
        limit->setDecimals(1);
        limit->setKeyboardTracking(false);
    }
    minimum_->setValue(scale_.minimumDb);
    maximum_->setValue(scale_.maximumDb);
    reference_->setDecimals(12);
    reference_->setRange(1e-12, 1e12);
    reference_->setValue(scale_.reference);
    reference_->setKeyboardTracking(false);
    timeSpan_->setDecimals(6);
    timeSpan_->setRange(1e-6, 1e9);
    timeSpan_->setValue(observation::defaultRollingTimeSpan);
    timeSpan_->setKeyboardTracking(false);
    timeSpan_->setToolTip(QStringLiteral("Model seconds visible on the vertical axis. Gray marks intervals without retained rows."));
    palette_->addItems({QStringLiteral("Heat"), QStringLiteral("Grayscale")});
    field(0, "minimumDb", "Minimum (dB)", minimum_);
    field(1, "maximumDb", "Maximum (dB)", maximum_);
    field(2, "reference", "Power reference", reference_);
    field(3, "palette", "Palette", palette_);
    field(4, "timeSpan", "Time span (s)", timeSpan_);
    layout->addLayout(form);
    layout->addWidget(scaleStatus_);
    layout->addWidget(plot_, 1);
    for (auto* control : {minimum_, maximum_, reference_})
        connect(control, &QDoubleSpinBox::valueChanged, this, [this] { updateScale(); });
    connect(palette_, &QComboBox::currentIndexChanged, this, [this] { updateScale(); });
    connect(timeSpan_, &QDoubleSpinBox::valueChanged, this, [this](double span) { plot_->setTimeSpan(span); });
}

QString WaterfallView::present(const s7::CommittedArraySample& sample)
{
    const auto outcome = history_.append(sample);
    renderHistory();
    return outcome == WaterfallHistory::Append::AxesChanged ? QStringLiteral(" · Frequency or time axis changed") : QString{};
}

void WaterfallView::clear()
{
    history_.clear();
    plot_->setSnapshot({});
}

std::optional<ViewerPrintSnapshot> WaterfallView::printSnapshot() const
{
    const auto& snapshot = plot_->snapshot();
    if (snapshot.image.isNull() || !snapshot.axes) return std::nullopt;
    const auto& axes = *snapshot.axes;
    const double span = timeSpan_->value();
    const auto [start, end] = snapshot.timeRange(span);
    const auto visible = [&](const auto& row) { return row && axes.modelSeconds(row->domainStep) >= start; };
    const auto first = std::ranges::find_if(snapshot.lines, visible);
    const auto& scale = snapshot.scale;
    ViewerPrintSnapshot page;
    page.appendixTitle = QStringLiteral("Waterfall row details");
    page.notes = {
        QStringLiteral("Domain steps %1–%2 · %3 bins · Domain rate %4")
            .arg((*first)->domainStep).arg(snapshot.lines.back()->domainStep).arg(axes.bins)
            .arg(QString::fromStdString(axes.domainRate.to_string())),
        QStringLiteral("Model time %1–%2 s").arg(start, 0, 'g', 8).arg(end, 0, 'g', 8),
        axes.physicalRate ? QStringLiteral("Physical sample rate %1")
            .arg(QString::fromStdString(axes.physicalRate->to_string()))
            : QStringLiteral("Physical sample rate unknown"),
        QStringLiteral("%1 to %2 dB re %3 %4 · %5 palette")
            .arg(scale.minimumDb).arg(scale.maximumDb).arg(scale.reference)
            .arg(axes.units == s7::SpectrumUnits::PowerPerHz ? QStringLiteral("power/Hz") : QStringLiteral("power/bin"))
            .arg(scale.palette == WaterfallPalette::Heat ? QStringLiteral("Heat") : QStringLiteral("Grayscale")),
        QStringLiteral("Blue stripes mark gaps. Row positions and source identity appear on the following pages.")
    };
    for (const auto& row : snapshot.lines) {
        if (!visible(row)) continue;
        auto line = QStringLiteral("Step %1").arg(row->domainStep);
        if (row->origin) {
            line += QStringLiteral(" · Source %1 / epoch %2 / sequence %3")
                .arg(row->origin->source_id).arg(row->origin->epoch).arg(row->origin->sequence);
        }
        page.appendix.append(line);
        if (row->skippedDomainSteps || row->sourceDiscontinuity) {
            page.appendix.append(QStringLiteral("     Gap before row · Skipped steps %1 · Source discontinuity %2")
                .arg(row->skippedDomainSteps).arg(row->sourceDiscontinuity ? QStringLiteral("yes") : QStringLiteral("no")));
        }
        if (row->sampleWindow) {
            const auto number = [](std::optional<std::uint64_t> value) {
                return value ? QString::number(*value) : QStringLiteral("unknown");
            };
            page.appendix.append(QStringLiteral("     First sample %1 · Valid samples %2 · Missing samples %3")
                .arg(number(row->sampleWindow->first_sample), number(row->sampleWindow->valid_sample_count),
                     row->sampleWindow->missing_samples ? QStringLiteral("yes") : QStringLiteral("no")));
        }
    }
    page.draw = [snapshot, span](QPainter& painter, const QRectF& bounds) {
        Plot::draw(painter, bounds.toAlignedRect(), snapshot, span);
    };
    return page;
}

void WaterfallView::updateScale()
{
    if (minimum_->value() >= maximum_->value()) {
        scaleStatus_->setText(QStringLiteral("Minimum dB must be below maximum dB."));
        return;
    }
    scale_ = {minimum_->value(), maximum_->value(), reference_->value(),
              palette_->currentIndex() == 0 ? WaterfallPalette::Heat : WaterfallPalette::Gray};
    try {
        renderHistory();
    } catch (const std::exception& error) {
        scaleStatus_->setText(QString::fromUtf8(error.what()));
    }
}

void WaterfallView::renderHistory()
{
    auto snapshot = history_.snapshot(scale_, 1024);
    if (minimum_->value() < maximum_->value()) {
        const auto units = snapshot.axes && snapshot.axes->units == s7::SpectrumUnits::PowerPerHz
            ? QStringLiteral("power/Hz") : QStringLiteral("power/bin");
        scaleStatus_->setText(QStringLiteral("dB re %1 %2 · Blue stripes mark gaps")
            .arg(scale_.reference, 0, 'g', 5).arg(units));
    }
    plot_->setSnapshot(std::move(snapshot));
}

} // namespace s7studio::viewers
