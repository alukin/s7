// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission

#include "viewers/line_plot_view.hpp"
#include <QPointer>

#include "viewers/quick_support.hpp"

#include <QQuickWidget>
#include <QQuickWindow>
#include <QShortcut>
#include <QVBoxLayout>
#include <QVariantMap>
#include <QtGraphs/QLineSeries>
#include <QtGraphs/QScatterSeries>
#include <QQuickImageProvider>
#include <QQmlEngine>
#include <mutex>

#include <algorithm>
#include <cmath>
#include <limits>

namespace s7studio::viewers {
class DensityProvider : public QQuickImageProvider {
public:
    DensityProvider() : QQuickImageProvider(QQuickImageProvider::Image) {}
    void setImage(QImage image) { std::lock_guard lock(mutex_); image_ = std::move(image); }
    QImage requestImage(const QString&, QSize* size, const QSize&) override {
        std::lock_guard lock(mutex_); if (size) *size = image_.size(); return image_;
    }
private:
    std::mutex mutex_;
    QImage image_;
};

namespace {

// Keeps an axis usable for a degenerate or non-finite request.
auto sanitizedRange(double lower, double upper) -> std::pair<double, double>
{
    if (!std::isfinite(lower) || !std::isfinite(upper)) return {0.0, 1.0};
    if (upper < lower) std::swap(lower, upper);
    if (upper - lower <= std::abs(lower) * 1e-12 || upper == lower) {
        const double half = lower == 0.0 ? 0.5 : std::abs(lower) * 0.05;
        return {lower - half, upper + half};
    }
    return {lower, upper};
}

// Y padding so a trace at its extremes is not drawn on the frame.
auto paddedRange(const double lower, const double upper) -> std::pair<double, double>
{
    const double pad = (upper - lower) * 0.04;
    return sanitizedRange(lower - pad, upper + pad);
}

} // namespace

auto roundDivisionRange(double low, double high, const int divisions) -> std::pair<double, double>
{
    if (!std::isfinite(low) || !std::isfinite(high) || divisions < 1) return {0.0, 1.0};
    if (high < low) std::swap(low, high);
    if (high == low) {
        const double half = std::max(0.5, std::abs(low) * 0.05);
        low -= half; high += half;
    }
    const double margin = (high - low) * 0.02;
    low -= margin; high += margin;
    const double raw = (high - low) / divisions;
    if (!std::isfinite(raw) || !(raw > 0)) return sanitizedRange(low, high);
    double decade = std::pow(10.0, std::floor(std::log10(raw)));
    for (int attempt = 0; attempt < 8; ++attempt) {
        for (const double mantissa : {1.0, 2.0, 2.5, 5.0}) {
            const double step = mantissa * decade;
            if (step < raw * (1 - 1e-12)) continue;
            // Prefer a gridline at the centre (an even split around zero for
            // symmetric signals), then the tightest boundary below the data.
            const double half = divisions / 2.0;
            for (const double first : {(std::round((low + high) / 2 / step) - half) * step, std::floor(low / step) * step}) {
                const double last = first + divisions * step;
                if (first <= low && last >= high) return {first, last};
            }
        }
        decade *= 10;
    }
    return sanitizedRange(low, high);
}

LinePlotBridge::LinePlotBridge(LinePlotView& view)
    : QObject(&view)
    , view_(view)
{
}

auto LinePlotBridge::xMin() const -> double { return view_.xMin_; }
auto LinePlotBridge::xMax() const -> double { return view_.xMax_; }
auto LinePlotBridge::yMin() const -> double { return view_.yMin_; }
auto LinePlotBridge::yMax() const -> double { return view_.yMax_; }
auto LinePlotBridge::xTitle() const -> QString { return view_.xTitle_; }
auto LinePlotBridge::yTitle() const -> QString { return view_.yTitle_; }
auto LinePlotBridge::legendVisible() const -> bool { return view_.legendVisible_; }

auto LinePlotBridge::legend() const -> QVariantList
{
    QVariantList entries;
    for (auto* series : view_.allSeries()) {
        if ((!series->isVisible() && !checkableLegend) || view_.hiddenLegend_.contains(series)) continue;
        const auto* line = qobject_cast<const QLineSeries*>(series);
        entries.push_back(QVariantMap{{QStringLiteral("name"), series->name()},
                                      {QStringLiteral("color"), series->color()},
                                      {QStringLiteral("overlay"), line && view_.isOverlay(line)},
                                      {QStringLiteral("index"), view_.series_.indexOf(line)},
                                      {QStringLiteral("checked"), series->isVisible()}});
    }
    return entries;
}

int LinePlotBridge::scatterStyle(QObject* series) const
{
    if (!qobject_cast<QScatterSeries*>(series)) return -1;
    return view_.denseScatter_.contains(series) ? 1 : 0;
}

QList<QObject*> LinePlotBridge::seriesObjects() const
{
    QList<QObject*> result; for (auto* series : view_.allSeries()) result.push_back(series);
    for (auto* series : view_.spare_) result.push_back(series);
    return result;
}

void LinePlotBridge::pick(double xFraction, double yFraction)
{
    if (inspectionEnabled && xFraction >= 0 && xFraction <= 1 && yFraction >= 0 && yFraction <= 1)
        emit view_.pointPicked(view_.xMin_+xFraction*(view_.xMax_-view_.xMin_), view_.yMin_+yFraction*(view_.yMax_-view_.yMin_));
}

void LinePlotBridge::hoverPoint(double xFraction, double yFraction, bool inside)
{
    if (inspectionEnabled) emit view_.hoveredPoint(view_.xMin_+xFraction*(view_.xMax_-view_.xMin_),
        view_.yMin_+yFraction*(view_.yMax_-view_.yMin_), inside);
}

void LinePlotBridge::hover(double fraction, bool inside)
{
    if (inspectionEnabled) emit view_.hovered(view_.xMin_ + fraction * (view_.xMax_ - view_.xMin_), inside);
}

void LinePlotBridge::zoom(const double fx, const double fy, const double factor)
{
    if (!(factor > 0.0) || !std::isfinite(factor)) return;
    emit view_.navigated();
    const double anchorX = view_.xMin_ + std::clamp(fx, 0.0, 1.0) * (view_.xMax_ - view_.xMin_);
    const double anchorY = view_.yMin_ + std::clamp(fy, 0.0, 1.0) * (view_.yMax_ - view_.yMin_);
    view_.setXRange(anchorX - (anchorX - view_.xMin_) * factor, anchorX + (view_.xMax_ - anchorX) * factor);
    if (!horizontalNavigation) view_.setYRange(anchorY - (anchorY - view_.yMin_) * factor, anchorY + (view_.yMax_ - anchorY) * factor);
}

void LinePlotBridge::pan(const double dxFraction, const double dyFraction)
{
    emit view_.navigated();
    const double dx = dxFraction * (view_.xMax_ - view_.xMin_);
    const double dy = dyFraction * (view_.yMax_ - view_.yMin_);
    if (dx != 0.0) view_.setXRange(view_.xMin_ + dx, view_.xMax_ + dx);
    if (!horizontalNavigation && dy != 0.0) view_.setYRange(view_.yMin_ + dy, view_.yMax_ + dy);
}

void LinePlotBridge::selectRange(double x0, double x1, double y0, double y1)
{
    if (!std::isfinite(x0) || !std::isfinite(x1) || !std::isfinite(y0) || !std::isfinite(y1) ||
        x0 == x1 || (!horizontalNavigation && y0 == y1)) return;
    if (x1 < x0) std::swap(x0, x1);
    if (y1 < y0) std::swap(y0, y1);
    const auto map = [](double lo, double hi, double fraction) {
        return std::lerp(lo, hi, std::clamp(fraction, 0.0, 1.0));
    };
    const double lo = map(view_.xMin_, view_.xMax_, x0);
    const double hi = map(view_.xMin_, view_.xMax_, x1);
    if (hi <= lo || hi - lo <= std::abs(lo) * 1e-12) return;
    const double bottom = map(view_.yMin_, view_.yMax_, y0);
    const double top = map(view_.yMin_, view_.yMax_, y1);
    emit view_.navigated();
    view_.setXRange(lo, hi);
    if (!horizontalNavigation && top > bottom && top - bottom > std::abs(bottom) * 1e-12) {
        view_.setYRange(bottom, top);
    }
}

LinePlotView::LinePlotView(QWidget* parent)
    : QWidget(parent)
{
    bridge_ = new LinePlotBridge(*this);
    setFocusPolicy(Qt::StrongFocus);
    setAccessibleName(QStringLiteral("Observation plot"));
    setAccessibleDescription(QStringLiteral("Ctrl+Plus and Ctrl+Minus zoom, Ctrl+] and Ctrl+[ zoom the horizontal axis only, "
                                            "arrows pan, Home fits all data. Axes and units are shown on the plot."));
    auto shortcut = [this](const QKeySequence& key, auto operation) {
        auto* action = new QShortcut(key, this);
        action->setContext(Qt::WidgetWithChildrenShortcut);
        connect(action, &QShortcut::activated, this, operation);
        connect(bridge_, &LinePlotBridge::markerFocusChanged, action, [this, action] { action->setEnabled(!bridge_->markerFocus); });
    };
    // Main-keyboard '+' may need Shift, so Ctrl+= zooms in as well; Qt matches
    // keypad keys without their KeypadModifier.
    auto zoomIn = QKeySequence::keyBindings(QKeySequence::ZoomIn), zoomOut = QKeySequence::keyBindings(QKeySequence::ZoomOut);
    for (const auto& key : {QKeySequence(Qt::CTRL | Qt::Key_Equal), QKeySequence(Qt::CTRL | Qt::Key_Plus),
                            QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Plus)})
        if (!zoomIn.contains(key)) zoomIn.append(key);
    if (!zoomOut.contains(QKeySequence(Qt::CTRL | Qt::Key_Minus))) zoomOut.append(QKeySequence(Qt::CTRL | Qt::Key_Minus));
    for (const auto& key : zoomIn) shortcut(key, [this] { bridge_->zoom(.5, .5, .85); });
    for (const auto& key : zoomOut) shortcut(key, [this] { bridge_->zoom(.5, .5, 1 / .85); });
    // The horizontal (time) axis alone, about its centre.
    const auto zoomX = [this](double factor) {
        emit navigated();
        const double centre = (xMin_ + xMax_) / 2, half = (xMax_ - xMin_) * factor / 2;
        setXRange(centre - half, centre + half);
    };
    shortcut(QKeySequence(Qt::CTRL | Qt::Key_BracketRight), [zoomX] { zoomX(.85); });
    shortcut(QKeySequence(Qt::CTRL | Qt::Key_BracketLeft), [zoomX] { zoomX(1 / .85); });
    shortcut(Qt::Key_Left, [this] { bridge_->pan(-.1, 0); });
    shortcut(Qt::Key_Right, [this] { bridge_->pan(.1, 0); });
    shortcut(Qt::Key_Up, [this] { bridge_->pan(0, .1); });
    shortcut(Qt::Key_Down, [this] { bridge_->pan(0, -.1); });
    shortcut(Qt::Key_Home, [this] {
        if (fitHandler_) fitHandler_();
        else fitAll();
    });
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    setMinimumSize(200, 150);
}

LinePlotView::~LinePlotView()
{
    // The scene refers to the bridge and the series, including retired ones;
    // it goes first.
    unloadQuickScene(quick_);
    quick_ = nullptr;
    qDeleteAll(retired_);
}

void LinePlotView::showEvent(QShowEvent* event)
{
    const QPointer<LinePlotView> alive(this);
    ensureQuickScene();
    if (alive) QWidget::showEvent(event);
}

void LinePlotView::setMinimumFrameInterval(int milliseconds)
{
    frameIntervalMs_ = milliseconds;
    if (quick_) viewers::setMinimumFrameInterval(*quick_, milliseconds);
}

void LinePlotView::setFitHandler(std::function<void()> handler)
{
    fitHandler_ = std::move(handler);
}

void LinePlotView::ensureQuickScene()
{
    if (quick_) return;
    const QPointer<LinePlotView> alive(this);
    auto* created = createQuickWidget();
    if (!alive) { unloadQuickScene(created); return; }
    quick_ = created;
    if (contextMenuPolicy() == Qt::CustomContextMenu) {
        quick_->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(quick_, &QWidget::customContextMenuRequested, this, [this](const QPoint& point) {
            emit customContextMenuRequested(quick_->mapTo(this, point));
        });
    }
    viewers::setMinimumFrameInterval(*quick_, frameIntervalMs_);
    densityProvider_ = new DensityProvider;
    densityProvider_->setImage(densityImage_);
    quick_->engine()->addImageProvider("s7density", densityProvider_);
    layout()->addWidget(quick_);
    if (!alive) return;
    loadQuickScene(*quick_, QStringLiteral("LinePlot.qml"), {{QStringLiteral("plot"), QVariant::fromValue<QObject*>(bridge_)}});
}

auto LinePlotView::addSeries(const QString& name, const SeriesStyle& style) -> QLineSeries*
{
    const bool reused = !spare_.isEmpty();
    auto* series = reused ? spare_.takeFirst() : new QLineSeries(this);
    series->setName(name);
    series->setColor(style.color);
    series->setWidth(style.width);
    series->setOpacity(style.overlay ? 0.55 : 1.0);
    if (style.overlay) overlays_.push_back(series);
    series_.push_back(series);
    if (reused) series->setVisible(true);
    else emit bridge_->seriesAdded(series);
    emitLegendChanged();
    return series;
}

auto LinePlotView::addScatterSeries(const QString& name, QColor color, bool dense) -> QScatterSeries*
{
    auto* series = new QScatterSeries(this); series->setName(name); series->setColor(color);
    if (dense) denseScatter_.insert(series);
    scatterSeries_.push_back(series); emit bridge_->seriesAdded(series); emitLegendChanged(); return series;
}
void LinePlotView::setScatterPoints(QScatterSeries* series, const QList<QPointF>& points) { series->replace(points); }
void LinePlotView::setLegendEntryVisible(QXYSeries* series, bool visible)
{
    if (visible) hiddenLegend_.remove(series); else hiddenLegend_.insert(series); emitLegendChanged();
}
QList<QXYSeries*> LinePlotView::allSeries() const
{
    QList<QXYSeries*> all;
    for (auto* series : series_) all.push_back(series);
    for (auto* series : scatterSeries_) all.push_back(series);
    return all;
}
void LinePlotView::setDensityImage(QImage image, QRectF bounds)
{
    densityImage_ = std::move(image); if (densityProvider_) densityProvider_->setImage(densityImage_);
    bridge_->densityVisible = !densityImage_.isNull(); bridge_->densityBounds = bounds;
    bridge_->densitySource = bridge_->densityVisible ? QStringLiteral("image://s7density/%1").arg(++densityRevision_) : QString();
    emit bridge_->densityChanged();
}

void LinePlotView::removeSeries(QLineSeries* series)
{
    if (!series_.removeOne(series)) return;
    overlays_.removeOne(series);
    hiddenLegend_.remove(series);
    spare(series);
    emitLegendChanged();
}

void LinePlotView::spare(QLineSeries* series)
{
    if (!quick_) { retire(series); return; }
    series->setVisible(false);
    series->clear();
    spare_.push_back(series);
}

void LinePlotView::retire(QXYSeries* series)
{
    // Notify the still-attached renderer before detaching. A hidden GraphsView
    // can retain its preceding geometry until its next polish.
    series->setVisible(false);
    series->setOpacity(0);
    series->clear();
    if (!quick_) {
        emit bridge_->seriesRemoved(series);
        delete series;
        return;
    }
    retired_.push_back(series);
    // Let the attached GraphsView synchronize the empty/hidden series before
    // removing it. Detaching first can strand its old geometry while hidden.
    connect(quick_->quickWindow(), &QQuickWindow::afterSynchronizing, this, [this, series] {
        if (quick_) emit bridge_->seriesRemoved(series);
    }, static_cast<Qt::ConnectionType>(Qt::QueuedConnection | Qt::SingleShotConnection));
    quick_->update();
}

void LinePlotView::clearSeries()
{
    const auto all = std::exchange(series_, {});
    const auto scatter = std::exchange(scatterSeries_, {});
    denseScatter_.clear();
    overlays_.clear();
    hiddenLegend_.clear();
    for (auto* series : all) spare(series);
    for (auto* series : scatter) retire(series);
    emitLegendChanged();
}

auto LinePlotView::isOverlay(const QLineSeries* series) const -> bool
{
    return std::find(overlays_.cbegin(), overlays_.cend(), series) != overlays_.cend();
}

void LinePlotView::setSeriesName(QLineSeries* series, const QString& name)
{
    if (series->name() == name) return;
    series->setName(name);
    emitLegendChanged();
}

void LinePlotView::setSeriesVisible(QLineSeries* series, bool visible)
{
    if (series->isVisible() == visible) return;
    series->setVisible(visible); emitLegendChanged();
}

void LinePlotView::setPoints(QLineSeries* series, const QList<QPointF>& points)
{
    series->replace(points);
}

void LinePlotView::setAxisTitles(const QString& xTitle, const QString& yTitle)
{
    if (xTitle_ == xTitle && yTitle_ == yTitle) return;
    xTitle_ = xTitle;
    yTitle_ = yTitle;
    emit bridge_->titlesChanged();
}

void LinePlotView::setLegendVisible(const bool visible)
{
    legendVisible_ = visible;
    emitLegendChanged();
}

void LinePlotView::emitLegendChanged()
{
    emit bridge_->legendChanged();
}

void LinePlotView::setXRange(const double lower, const double upper)
{
    const auto [low, high] = sanitizedRange(lower, upper);
    if (low == xMin_ && high == xMax_) return;
    xMin_ = low;
    xMax_ = high;
    emit bridge_->xRangeChanged();
    emit xRangeChanged(xMin_, xMax_);
}

void LinePlotView::setYRange(const double lower, const double upper)
{
    const auto [low, high] = sanitizedRange(lower, upper);
    if (low == yMin_ && high == yMax_) return;
    yMin_ = low;
    yMax_ = high;
    emit bridge_->yRangeChanged();
    emit yRangeChanged(yMin_, yMax_);
}

auto LinePlotView::fitYToVisibleData() -> bool
{
    double low = std::numeric_limits<double>::infinity();
    double high = -std::numeric_limits<double>::infinity();
    for (const auto* series : allSeries()) {
        if (!series->isVisible()) continue;
        for (const auto& point : series->points()) {
            if (point.x() < xMin_ || point.x() > xMax_) continue;
            low = std::min(low, point.y());
            high = std::max(high, point.y());
        }
    }
    if (!(low <= high)) return false;
    const auto [paddedLow, paddedHigh] = paddedRange(low, high);
    setYRange(paddedLow, paddedHigh);
    return true;
}

auto LinePlotView::fitAll() -> bool
{
    double xLow = std::numeric_limits<double>::infinity(), xHigh = -xLow;
    double yLow = xLow, yHigh = -xLow;
    for (const auto* series : allSeries()) {
        if (!series->isVisible()) continue;
        for (const auto& point : series->points()) {
            xLow = std::min(xLow, point.x());
            xHigh = std::max(xHigh, point.x());
            yLow = std::min(yLow, point.y());
            yHigh = std::max(yHigh, point.y());
        }
    }
    if (!(xLow <= xHigh)) return false;
    const auto [paddedXLow, paddedXHigh] = paddedRange(xLow, xHigh);
    const auto [paddedYLow, paddedYHigh] = paddedRange(yLow, yHigh);
    setXRange(paddedXLow, paddedXHigh);
    setYRange(paddedYLow, paddedYHigh);
    return true;
}

} // namespace s7studio::viewers
