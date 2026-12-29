// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
#include "sweep_window.hpp"
#include "analysis/display_worker.hpp"
#include "analysis/window_inspection.hpp"
#include "viewers/line_plot_view.hpp"
#include "viewers/surface_plot.hpp"

#include <s7/sweep_results.hpp>

#include <QComboBox>
#include <QCheckBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QLineEdit>
#include <QLineSeries>
#include <QLocale>
#include <QPushButton>
#include <QProcess>
#include <QSaveFile>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <ranges>
#include <set>

namespace s7studio::viewers {
namespace {
enum View { Traces, Curve, Surface };
enum Metric { Final, Mean, Rms, Peak, Deviation, Rmse };
const QStringList metricNames{"Final value", "Mean", "RMS", "Peak magnitude", "Standard deviation", "RMSE"};
constexpr std::size_t traceLimit = 12;
constexpr std::size_t traceBuckets = 900;

struct Channel {
    std::size_t probe{};
    bool imaginary{};
};

struct ReadingChoice {
    std::size_t instrument;
    bool rms;
    bool operator==(const ReadingChoice&) const = default;
};

struct Request {
    std::shared_ptr<const s7::SweepResults> data;
    Channel signal, reference;
    View view;
    Metric metric;
    double start, end;
    int x, y;
    bool showRecentTraces;
    std::vector<std::optional<std::string>> slice;
    int group = -1;
    std::vector<ReadingChoice> readings{};
    bool logRate = false;
};

struct Frame {
    struct Trace { QString label; QList<QPointF> points; };
    std::vector<Trace> traces;
    QList<QPointF> curve;
    struct ResponsePoint { QPointF point; std::size_t run; };
    struct ResponseSeries {
        QString label;
        std::optional<ReadingChoice> reading;
        QList<QList<ResponsePoint>> segments;
    };
    std::vector<ResponseSeries> responses;
    QString responseAxis;
    std::optional<QPointF> best;
    std::optional<std::pair<int, int>> bestCell;
    std::shared_ptr<const analysis::SurfaceGrid> grid;
    QString status;
};

double timeAt(s7::Rate rate, std::size_t index)
{
    return static_cast<double>((static_cast<long double>(index) + 1) * rate.denominator / rate.numerator);
}

QString parameterLabel(const s7::SweepHeader& header, std::size_t index)
{
    if (index < header.parameter_labels.size() && !header.parameter_labels[index].empty())
        return QString::fromStdString(header.parameter_labels[index]);
    return QString::fromStdString(header.parameters[index]);
}

QString runLabel(const s7::SweepResults& data, std::size_t index)
{
    QStringList values;
    const auto& settings = data.runs()[index].settings;
    for (std::size_t i = 0; i < settings.size(); ++i) {
        if (i == 0 && data.header().rate_axis) {
            values << QString::fromStdString(data.runs()[index].rate.to_string());
            continue;
        }
        const auto value = settings[i].is_double()
            ? QLocale::c().toString(settings[i].as_double(), 'g', QLocale::FloatingPointShortest)
            : QString::fromStdString(boost::json::serialize(settings[i]));
        values << QStringLiteral("%1=%2").arg(parameterLabel(data.header(), i),
                                             value);
    }
    return values.isEmpty() ? QStringLiteral("Run %1").arg(index + 1) : values.join(QStringLiteral(", "));
}

std::optional<double> numeric(const boost::json::value& value)
{
    if (!value.is_number()) return std::nullopt;
    const auto number = value.to_number<double>();
    if (!std::isfinite(number)) return std::nullopt;
    return number;
}

std::optional<double> responseX(const Request& request, const s7::SweepRun& run)
{
    const auto value = numeric(run.settings[request.x]);
    if (value && request.logRate) return std::log10(*value);
    return value;
}

std::optional<double> estimate(Metric metric, const std::vector<double>& values)
{
    if (values.empty()) return std::nullopt;
    const auto statistics = analysis::regionStatistics(values, 0, values.size() - 1);
    if (statistics.invalid) return std::nullopt;
    switch (metric) {
    case Final: return values.back();
    case Mean: return statistics.mean;
    case Rms: case Rmse: return statistics.rms;
    case Peak: return std::max(std::abs(*statistics.minimum), std::abs(*statistics.maximum));
    case Deviation: return statistics.standardDeviation;
    }
    return std::nullopt;
}

QList<QPointF> tracePoints(s7::Rate rate, std::size_t first, const std::vector<double>& values)
{
    QList<QPointF> points;
    const auto add = [&](std::size_t index) { points.emplace_back(timeAt(rate, first + index), values[index]); };
    if (values.size() <= 2 * traceBuckets) {
        for (std::size_t i = 0; i < values.size(); ++i) add(i);
        return points;
    }
    add(0);
    for (std::size_t bucket = 0; bucket < traceBuckets; ++bucket) {
        const auto start = 1 + bucket * (values.size() - 2) / traceBuckets;
        const auto end = 1 + (bucket + 1) * (values.size() - 2) / traceBuckets;
        const auto [low, high] = std::minmax_element(values.begin() + start, values.begin() + end);
        add(std::min(low, high) - values.begin());
        if (low != high) add(std::max(low, high) - values.begin());
    }
    add(values.size() - 1);
    return points;
}

bool includesRun(const Request& request, const s7::SweepRun& run)
{
    for (std::size_t i = 0; i < request.slice.size(); ++i)
        if (request.slice[i] && *request.slice[i] != boost::json::serialize(run.settings[i])) return false;
    return true;
}

struct SignalWindow {
    std::size_t first;
    std::vector<double> samples;
};

SignalWindow readSignalWindow(const Request& request, std::size_t index,
                              const analysis::DisplayWorker<Frame>::Cancel& canceled)
{
    const auto& data = *request.data;
    const auto& run = data.runs()[index];
    const auto indices = std::views::iota(std::size_t(0), data.available_steps(index));
    const auto time = [&](std::size_t i) { return timeAt(run.rate, i); };
    const auto first = std::ranges::lower_bound(indices, request.start, {}, time);
    const auto end = std::ranges::upper_bound(indices, request.end, {}, time);
    SignalWindow window{static_cast<std::size_t>(first - indices.begin()), {}};
    window.samples.reserve(static_cast<std::size_t>(end - first));
    for (auto i = first; i != end; ++i) {
        if (*i % 4096 == 0 && canceled()) return {window.first, {}};
        double value = data.display_value(index, *i, request.signal.probe, request.signal.imaginary);
        if (request.view != Traces && request.metric == Rmse)
            value -= data.display_value(index, *i, request.reference.probe, request.reference.imaginary);
        window.samples.push_back(value);
    }
    return window;
}

QString readingName(const s7::SweepInstrument& instrument, bool rms)
{
    return QStringLiteral("%1 · %2%3").arg(QString::fromStdString(instrument.label),
        rms ? QStringLiteral("RMS") : QStringLiteral("Peak magnitude"),
        instrument.unit.empty() ? QString{} : QStringLiteral(" (%1)").arg(QString::fromStdString(instrument.unit)));
}

Frame buildResponseCurves(const Request& request, const analysis::DisplayWorker<Frame>::Cancel& canceled)
{
    const auto& data = *request.data;
    const auto& header = data.header();
    using Coordinates = std::map<double, std::vector<std::size_t>>;
    std::map<std::string, Coordinates> groups;
    for (std::size_t i = 0; i < data.runs().size(); ++i) {
        if (canceled()) return {};
        const auto& run = data.runs()[i];
        if (!includesRun(request, run)) continue;
        const auto x = responseX(request, run);
        if (!x) continue;
        const auto group = request.group < 0 ? std::string{} : boost::json::serialize(run.settings[request.group]);
        auto& repeats = groups[group][*x];
        if (!repeats.empty()) {
            const auto& other = data.runs()[repeats.front()].settings;
            if (other != run.settings)
                throw std::invalid_argument("Several settings share a plot coordinate. Use Group by or Slice to choose the other parameters.");
        }
        repeats.push_back(i);
    }
    Frame frame;
    std::size_t unavailable = 0;
    std::set<QString> units;
    std::vector<std::optional<ReadingChoice>> choices;
    for (const auto& reading : request.readings) choices.emplace_back(reading);
    if (choices.empty()) choices.emplace_back();
    for (const auto& reading : choices) {
        const auto* instrument = reading ? &header.instruments[reading->instrument] : nullptr;
        const auto name = instrument ? readingName(*instrument, reading->rms)
                                     : metricNames[request.metric] + QStringLiteral(" · ") + QString::fromStdString(header.probes[request.signal.probe].name);
        const auto unit = instrument ? QString::fromStdString(instrument->unit) : QString{};
        units.insert(unit);
        for (const auto& [group, coordinates] : groups) {
            Frame::ResponseSeries series{name, reading, {}};
            if (request.group >= 0)
                series.label += QStringLiteral(" · %1 = %2").arg(parameterLabel(header, request.group), QString::fromStdString(group));
            QList<Frame::ResponsePoint> segment;
            const auto endSegment = [&] {
                if (segment.isEmpty()) return;
                series.segments.push_back(std::move(segment));
                segment.clear();
            };
            for (const auto& [x, runs] : coordinates) {
                if (canceled()) return {};
                const bool repeat = runs.size() > 1;
                if (repeat) endSegment();
                for (const auto index : runs) {
                    std::optional<double> value;
                    const auto& run = data.runs()[index];
                    if (instrument) {
                        if (reading->instrument < run.measurements.size()) {
                            const auto& result = run.measurements[reading->instrument];
                            value = reading->rms ? result.rms : result.peak;
                        }
                    } else if (run.complete) {
                        value = estimate(request.metric, readSignalWindow(request, index, canceled).samples);
                    }
                    if (!value) {
                        ++unavailable;
                        endSegment();
                        continue;
                    }
                    segment.push_back({{x, *value}, index});
                    if (repeat) endSegment();
                }
            }
            endSegment();
            if (!series.segments.empty()) frame.responses.push_back(std::move(series));
        }
    }
    frame.responseAxis = units.size() == 1 && !units.begin()->isEmpty()
        ? QStringLiteral("Reading (%1)").arg(*units.begin())
        : units.size() > 1 ? QStringLiteral("Reading (units in legend)") : QStringLiteral("Reading");
    frame.status = frame.responses.empty() ? QStringLiteral("No readings available")
        : QStringLiteral("%1 curves").arg(frame.responses.size());
    if (unavailable) frame.status += QStringLiteral(" · %1 readings unavailable").arg(unavailable);
    return frame;
}

Frame makeFrame(const Request& request, const analysis::DisplayWorker<Frame>::Cancel& canceled)
{
    const auto& data = *request.data;
    if (request.view == Curve && request.x < 0)
        throw std::invalid_argument("A response curve needs one varying numeric parameter.");
    if (request.view == Curve && (request.group >= 0 || !request.readings.empty()))
        return buildResponseCurves(request, canceled);
    if (request.view == Surface && (request.x < 0 || request.y < 0 || request.x == request.y))
        throw std::invalid_argument("A response surface needs two distinct varying numeric parameters.");
    Frame frame;
    struct Cell { double value; std::size_t run; };
    std::map<std::pair<double, double>, Cell> cells;
    std::size_t matches = 0, unavailable = 0;
    const auto runCount = data.runs().size();
    for (std::size_t position = 0; position < runCount; ++position) {
        if (canceled()) return {};
        const auto index = request.showRecentTraces ? runCount - 1 - position : position;
        const auto& run = data.runs()[index];
        if (!includesRun(request, run)) continue;
        ++matches;
        if (request.view == Traces && frame.traces.size() >= traceLimit) continue;
        if (request.view != Traces && !run.complete) {
            --matches;
            continue;
        }
        const auto [first, values] = readSignalWindow(request, index, canceled);
        if (values.empty()) { ++unavailable; continue; }
        if (request.view == Traces) {
            if (std::ranges::any_of(values, [](double value) { return !std::isfinite(value); })) {
                ++unavailable;
                continue;
            }
            frame.traces.push_back({runLabel(data, index), tracePoints(run.rate, first, values)});
            continue;
        }
        const auto value = estimate(request.metric, values);
        const auto x = responseX(request, run);
        const auto y = request.view == Surface ? numeric(run.settings[request.y]) : std::optional{0.0};
        if (!value || !x || !y) { ++unavailable; continue; }
        if (!cells.emplace(std::pair{*x, *y}, Cell{*value, index}).second)
            throw std::invalid_argument("Multiple runs share a plot coordinate. Use Slice to choose values of the other parameters.");
    }
    if (request.view == Traces) {
        if (request.showRecentTraces) std::ranges::reverse(frame.traces);
        frame.status = QStringLiteral("Showing %1 of %2 traces").arg(frame.traces.size()).arg(matches);
    } else if (cells.empty()) {
        frame.status = QStringLiteral("No runs with an estimate in this window");
    } else {
        const auto best = std::ranges::min_element(cells, {}, [](const auto& entry) {
            return std::pair{entry.second.value, entry.second.run};
        });
        frame.status = QStringLiteral("Minimum %1 · %2 · %3 · %4 runs")
            .arg(metricNames[request.metric], analysis::exactNumber(best->second.value), runLabel(data, best->second.run))
            .arg(cells.size());
        if (request.view == Curve) {
            QList<Frame::ResponsePoint> points;
            for (const auto& [point, cell] : cells) {
                frame.curve.emplace_back(point.first, cell.value);
                points.push_back({frame.curve.back(), cell.run});
            }
            frame.responses.push_back({metricNames[request.metric], {}, {std::move(points)}});
            frame.best = QPointF(best->first.first, best->second.value);
        } else {
            std::set<double> x, y;
            for (const auto& [point, cell] : cells) {
                x.insert(point.first);
                y.insert(point.second);
            }
            const std::vector<double> xs(x.begin(), x.end()), ys(y.begin(), y.end());
            if (xs.size() < 2 || ys.size() < 2)
                throw std::invalid_argument("A response surface needs at least two values on each axis in this slice.");
            if (xs.size() > analysis::SurfaceGrid::maxAxis || ys.size() > analysis::SurfaceGrid::maxAxis)
                throw std::invalid_argument("The selected surface exceeds 513 values on an axis. Choose a smaller sweep.");
            auto grid = std::make_shared<analysis::SurfaceGrid>();
            for (const auto& [point, cell] : cells) {
                const auto column = std::ranges::lower_bound(xs, point.first) - xs.begin();
                const auto row = std::ranges::lower_bound(ys, point.second) - ys.begin();
                grid->append({point.first, point.second, double(row * xs.size() + column),
                              double(xs.size()), double(ys.size()), 1.0, cell.value, 0.0});
                if (cell.run == best->second.run) frame.bestCell = {static_cast<int>(row), static_cast<int>(column)};
            }
            if (!grid->complete()) frame.status += QStringLiteral(" · %1 empty cells").arg(xs.size() * ys.size() - cells.size());
            frame.grid = std::move(grid);
        }
    }
    if (unavailable) frame.status += QStringLiteral(" · %1 unavailable in this window").arg(unavailable);
    return frame;
}

} // namespace

struct SweepWindow::State {
    explicit State(SweepWindow* owner) : window(owner) {}
    SweepWindow* window;
    analysis::DisplayWorker<std::optional<s7::SweepResults>> loader;
    analysis::DisplayWorker<Frame> worker;
    std::unique_ptr<QTemporaryDir> directory;
    std::unique_ptr<QProcess> process;
    QString streamPath;
    QByteArray diagnostics;
    QElapsedTimer updateClock;
    qint64 lastBytes = -1;
    std::shared_ptr<const s7::SweepResults> data;
    std::vector<Channel> channels;
    std::vector<std::vector<std::string>> values;
    std::vector<std::optional<std::string>> slice;
    std::vector<ReadingChoice> selectedReadings;
    std::vector<Frame::ResponseSeries> displayedResponses;
    QComboBox* group;
    QCheckBox* logRate;
    QPushButton* addCurve;
    QLabel* curveReadout;
    QComboBox *signal, *reference, *metric, *xAxis, *yAxis;
    QLabel *status, *metricLabel, *xLabel, *yLabel, *referenceLabel, *surfaceReadout;
    QLineEdit *start, *end;
    QTabWidget* tabs;
    QTimer* timer;
    QLabel* progress;
    QPushButton *stopButton, *saveButton, *timingsButton;
    LinePlotView *traces, *curve;
    SurfacePlotView* surface;
    QWidget* controls;
    std::optional<std::pair<int, int>> bestCell;
    bool loading = false, preparing = false, stopping = false, finished = false, succeeded = false;
    bool finalRead = false, failureReported = false;
    bool fitTraces = true, fitCurve = true;

    void initialize();
    void updateAxes();
    void updateGrouping();
    void chooseSlice();
    void chooseCurves();
    void inspectCurve(double x, double y);
    void refresh();
    void apply(const Frame& frame);
    void poll();
    void load(const QString& path, std::optional<std::uint64_t> available = {});
    void launch(const LiveRun& run);
    void requestStop();
    void save();
    void showTimingAdjustments();
    void updateProgress();
};

SweepWindow::SweepWindow(QWidget* parent)
    : QWidget(parent, Qt::Window), state_(std::make_unique<State>(this))
{
    auto& s = *state_;
    setObjectName(QStringLiteral("sweep.window"));
    setAttribute(Qt::WA_DeleteOnClose);
    setAttribute(Qt::WA_QuitOnClose, false);
    resize(1050, 680);
    setMinimumSize(660, 400);

    auto* layout = new QVBoxLayout(this);
    s.controls = new QWidget(this);
    auto* form = new QGridLayout(s.controls);
    form->setContentsMargins(0, 0, 0, 0);
    const auto combo = [&](const char* name) {
        auto* box = new QComboBox(s.controls);
        box->setObjectName(QString::fromLatin1(name));
        box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        box->setMinimumContentsLength(12);
        connect(box, &QComboBox::currentIndexChanged, this, [&s, box] {
            if (s.data && box == s.xAxis) s.updateGrouping();
            s.refresh();
        });
        return box;
    };
    const auto place = [&](int row, int column, const QString& title, QWidget* control) {
        auto* label = new QLabel(title, s.controls);
        label->setBuddy(control);
        form->addWidget(label, row, column);
        form->addWidget(control, row, column + 1);
        return label;
    };
    s.signal = combo("sweep.signal");
    place(0, 0, QStringLiteral("&Signal"), s.signal);
    s.start = new QLineEdit(s.controls);
    s.end = new QLineEdit(s.controls);
    s.start->setObjectName(QStringLiteral("sweep.start"));
    s.end->setObjectName(QStringLiteral("sweep.end"));
    place(0, 2, QStringLiteral("&From (s)"), s.start);
    place(0, 4, QStringLiteral("&To (s)"), s.end);
    for (auto* box : {s.start, s.end}) {
        box->setMaximumWidth(160);
        connect(box, &QLineEdit::editingFinished, this, [&s] { s.refresh(); });
    }
    auto* slice = new QPushButton(QStringLiteral("S&lice…"), s.controls);
    slice->setObjectName(QStringLiteral("sweep.slice"));
    form->addWidget(slice, 0, 6, 1, 2);
    connect(slice, &QPushButton::clicked, this, [&s] { s.chooseSlice(); });
    s.metric = combo("sweep.metric");
    s.metric->addItems(metricNames);
    s.metricLabel = place(1, 0, QStringLiteral("&Estimator"), s.metric);
    s.xAxis = combo("sweep.x");
    s.xLabel = place(1, 2, QStringLiteral("&X parameter"), s.xAxis);
    s.yAxis = combo("sweep.y");
    s.yLabel = place(1, 4, QStringLiteral("&Y parameter"), s.yAxis);
    s.reference = combo("sweep.reference");
    s.referenceLabel = place(1, 6, QStringLiteral("&Reference"), s.reference);
    s.controls->setEnabled(false);
    layout->addWidget(s.controls);

    s.tabs = new QTabWidget(this);
    s.tabs->setObjectName(QStringLiteral("sweep.views"));
    s.traces = new LinePlotView(s.tabs);
    s.traces->setObjectName(QStringLiteral("sweep.traces"));
    s.traces->setLegendVisible(true);
    s.traces->setAccessibleDescription(QStringLiteral("Wheel to zoom, drag to pan, and Home to fit the traces."));
    s.curve = new LinePlotView(s.tabs);
    s.curve->setObjectName(QStringLiteral("sweep.curve"));
    const auto trackFit = [this](LinePlotView* plot, bool& follow) {
        connect(plot, &LinePlotView::navigated, this, [&follow] { follow = false; });
        plot->setFitHandler([plot, &follow] {
            follow = true;
            plot->fitAll();
        });
    };
    trackFit(s.traces, s.fitTraces);
    trackFit(s.curve, s.fitCurve);
    s.tabs->addTab(s.traces, QStringLiteral("Time traces"));
    auto* curvePage = new QWidget(s.tabs);
    auto* curveLayout = new QVBoxLayout(curvePage);
    curveLayout->setContentsMargins(0, 0, 0, 0);
    auto* curveTools = new QHBoxLayout;
    s.addCurve = new QPushButton(QStringLiteral("Add curve…"), curvePage);
    s.addCurve->setObjectName(QStringLiteral("sweep.addCurve"));
    s.addCurve->setEnabled(false);
    curveTools->addWidget(s.addCurve);
    auto* groupLabel = new QLabel(QStringLiteral("Group by"), curvePage);
    s.group = new QComboBox(curvePage);
    s.group->setObjectName(QStringLiteral("sweep.group"));
    groupLabel->setBuddy(s.group);
    curveTools->addWidget(groupLabel);
    curveTools->addWidget(s.group);
    s.logRate = new QCheckBox(QStringLiteral("Log sampling rate"), curvePage);
    s.logRate->setObjectName(QStringLiteral("sweep.logRate"));
    s.logRate->hide();
    curveTools->addWidget(s.logRate);
    connect(s.logRate, &QCheckBox::toggled, this, [&s] { s.fitCurve = true; s.refresh(); });
    curveTools->addStretch();
    curveLayout->addLayout(curveTools);
    curveLayout->addWidget(s.curve, 1);
    s.curveReadout = new QLabel(curvePage);
    s.curveReadout->setObjectName(QStringLiteral("sweep.curveReadout"));
    s.curveReadout->setTextFormat(Qt::PlainText);
    s.curveReadout->setWordWrap(true);
    curveLayout->addWidget(s.curveReadout);
    s.curve->bridge()->inspectionEnabled = true;
    connect(s.addCurve, &QPushButton::clicked, this, [&s] { s.chooseCurves(); });
    connect(s.group, &QComboBox::currentIndexChanged, this, [&s] { s.refresh(); });
    connect(s.curve, &LinePlotView::pointPicked, this, [&s](double x, double y) { s.inspectCurve(x, y); });
    s.tabs->addTab(curvePage, QStringLiteral("2D response"));
    auto* surfacePage = new QWidget(s.tabs);
    auto* surfaceLayout = new QVBoxLayout(surfacePage);
    auto* surfaceControls = new QHBoxLayout;
    auto* presentation = new QComboBox(surfacePage);
    presentation->setAccessibleName(QStringLiteral("Surface presentation"));
    presentation->addItems({QStringLiteral("Surface"), QStringLiteral("Wireframe"), QStringLiteral("Heatmap")});
    surfaceControls->addWidget(presentation);
    auto* resetView = new QPushButton(QStringLiteral("Reset view"), surfacePage);
    surfaceControls->addWidget(resetView);
    s.surfaceReadout = new QLabel(surfacePage);
    s.surfaceReadout->setTextFormat(Qt::PlainText);
    surfaceControls->addWidget(s.surfaceReadout, 1);
    surfaceLayout->addLayout(surfaceControls);
    s.surface = new SurfacePlotView(false, surfacePage);
    s.surface->setObjectName(QStringLiteral("sweep.surface"));
    surfaceLayout->addWidget(s.surface, 1);
    connect(presentation, &QComboBox::currentIndexChanged, s.surface, &SurfacePlotView::setPresentation);
    connect(resetView, &QPushButton::clicked, this, [&s] { s.surface->setViewRotation({-30, 35, 0}); });
    connect(s.surface, &SurfacePlotView::inspected, s.surfaceReadout, &QLabel::setText);
    connect(s.surface, &SurfacePlotView::presentationReady, this, [&s] {
        if (s.bestCell) {
            const auto [row, column] = *s.bestCell;
            s.bestCell.reset();
            s.surface->selectCell(row, column);
        }
    });
    s.tabs->addTab(surfacePage, QStringLiteral("3D response"));
    connect(s.tabs, &QTabWidget::currentChanged, this, [&s] { s.refresh(); });
    layout->addWidget(s.tabs, 1);
    auto* actions = new QHBoxLayout;
    s.progress = new QLabel(this);
    s.progress->setObjectName(QStringLiteral("sweep.progress"));
    s.progress->setTextFormat(Qt::PlainText);
    s.progress->setWordWrap(true);
    s.progress->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    actions->addWidget(s.progress, 1);
    s.stopButton = new QPushButton(QStringLiteral("Stop Sweep"), this);
    s.stopButton->setObjectName(QStringLiteral("sweep.stop"));
    s.saveButton = new QPushButton(QStringLiteral("Save Results…"), this);
    s.saveButton->setObjectName(QStringLiteral("sweep.save"));
    s.saveButton->setEnabled(false);
    s.timingsButton = new QPushButton(this);
    s.timingsButton->setObjectName(QStringLiteral("sweep.timingAdjustments"));
    actions->addWidget(s.timingsButton);
    actions->addWidget(s.stopButton);
    actions->addWidget(s.saveButton);
    s.timingsButton->hide(); s.stopButton->hide(); s.saveButton->hide(); s.progress->hide();
    connect(s.stopButton, &QPushButton::clicked, this, [&s] { s.requestStop(); });
    connect(s.saveButton, &QPushButton::clicked, this, [&s] { s.save(); });
    connect(s.timingsButton, &QPushButton::clicked, this, [&s] { s.showTimingAdjustments(); });
    layout->addLayout(actions);
    s.status = new QLabel(this);
    s.status->setObjectName(QStringLiteral("sweep.status"));
    s.status->setTextFormat(Qt::PlainText);
    s.status->setWordWrap(true);
    s.status->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    layout->addWidget(s.status);

    s.timer = new QTimer(this);
    s.timer->setInterval(25);
    connect(s.timer, &QTimer::timeout, this, [&s] { s.poll(); });
}

SweepWindow::SweepWindow(const QString& path, QWidget* parent) : SweepWindow(parent)
{
    setWindowTitle(QStringLiteral("Sweep Results — %1").arg(QFileInfo(path).fileName()));
    state_->status->setText(QStringLiteral("Reading sweep results…"));
    state_->load(path);
}

SweepWindow::SweepWindow(const LiveRun& run, QWidget* parent) : SweepWindow(parent)
{
    setWindowTitle(QStringLiteral("Live Parameter Sweep"));
    QTimer::singleShot(0, this, [this, run] { state_->launch(run); });
}

SweepWindow::~SweepWindow()
{
    if (state_->process && state_->process->state() != QProcess::NotRunning) {
        state_->process->disconnect(this);
        state_->process->kill();
        state_->process->waitForFinished(750);
    }
}

void SweepWindow::State::initialize()
{
    const auto& header = data->header();
    const QSignalBlocker blockSignal(signal), blockReference(reference);
    for (std::size_t i = 0; i < header.probes.size(); ++i) {
        const auto& probe = header.probes[i];
        const auto name = QString::fromStdString(probe.name);
        const bool complex = s7::is_complex_signal_type(probe.type);
        channels.push_back({i, false});
        signal->addItem(complex ? name + QStringLiteral(".real") : name);
        if (complex) {
            channels.push_back({i, true});
            signal->addItem(name + QStringLiteral(".imag"));
        }
    }
    reference->addItems([&] {
        QStringList names;
        for (int i = 0; i < signal->count(); ++i) names << signal->itemText(i);
        return names;
    }());
    const int output = signal->findText(QStringLiteral("output"));
    if (output >= 0) signal->setCurrentIndex(output);
    const int target = reference->findText(QStringLiteral("reference"));
    if (target >= 0) reference->setCurrentIndex(target);
    double first = std::numeric_limits<double>::infinity(), last = 0.0;
    for (const auto& run : data->runs()) {
        first = std::min(first, timeAt(run.rate, 0));
        last = std::max(last, timeAt(run.rate, run.expected_steps - 1));
    }
    if (header.duration_seconds) {
        first = 0.0;
        last = *header.duration_seconds;
    }
    start->setText(analysis::exactNumber(first));
    end->setText(analysis::exactNumber(last));
    controls->setEnabled(true);
    addCurve->setEnabled(!header.instruments.empty());
}

void SweepWindow::State::updateAxes()
{
    const auto& header = data->header();
    const QSignalBlocker blockX(xAxis), blockY(yAxis);
    const auto previousX = xAxis->currentData(), previousY = yAxis->currentData();
    xAxis->clear(); yAxis->clear();
    values.resize(header.parameters.size());
    slice.resize(header.parameters.size());
    for (std::size_t i = 0; i < header.parameters.size(); ++i) {
        std::set<std::string> choices;
        std::set<double> numbers;
        bool allNumeric = true;
        for (const auto& run : data->runs()) {
            choices.insert(boost::json::serialize(run.settings[i]));
            if (const auto value = numeric(run.settings[i])) numbers.insert(*value);
            else allNumeric = false;
        }
        values[i].assign(choices.begin(), choices.end());
        if (allNumeric && numbers.size() > 1) {
            const auto name = parameterLabel(header, i);
            xAxis->addItem(name, static_cast<int>(i));
            yAxis->addItem(name, static_cast<int>(i));
        }
    }
    const int selectedX = xAxis->findData(previousX);
    if (selectedX >= 0) xAxis->setCurrentIndex(selectedX);
    const int selectedY = yAxis->findData(previousY);
    if (selectedY >= 0 && selectedY != xAxis->currentIndex()) yAxis->setCurrentIndex(selectedY);
    else if (yAxis->count() > 1) yAxis->setCurrentIndex(xAxis->currentIndex() == 0 ? 1 : 0);
    updateGrouping();
    controls->findChild<QPushButton*>(QStringLiteral("sweep.slice"))->setEnabled(
        std::ranges::any_of(values, [](const auto& choices) { return choices.size() > 1; }));
}

void SweepWindow::State::updateGrouping()
{
    if (!data) return;
    const QSignalBlocker blocker(group);
    const auto previous = group->currentData();
    const auto x = xAxis->currentData();
    group->clear();
    group->addItem(QStringLiteral("None"), -1);
    for (std::size_t i = 0; i < values.size(); ++i) {
        const auto index = static_cast<int>(i);
        if (values[i].size() > 1 && (!x.isValid() || x.toInt() != index))
            group->addItem(parameterLabel(data->header(), i), index);
    }
    group->setCurrentIndex(std::max(0, group->findData(previous)));
    group->setEnabled(group->count() > 1);
}

void SweepWindow::State::chooseSlice()
{
    QDialog dialog(window);
    dialog.setWindowTitle(QStringLiteral("Select parameter values"));
    auto* outer = new QVBoxLayout(&dialog);
    auto* scroll = new QScrollArea(&dialog);
    auto* page = new QWidget(scroll);
    auto* form = new QFormLayout(page);
    std::vector<std::pair<std::size_t, QComboBox*>> controls;
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (values[i].size() < 2) continue;
        auto* choice = new QComboBox(page);
        choice->addItem(QStringLiteral("All values"));
        for (const auto& value : values[i]) choice->addItem(QString::fromStdString(value), QString::fromStdString(value));
        if (slice[i]) choice->setCurrentText(QString::fromStdString(*slice[i]));
        form->addRow(parameterLabel(data->header(), i), choice);
        controls.emplace_back(i, choice);
    }
    scroll->setWidgetResizable(true);
    scroll->setWidget(page);
    outer->addWidget(scroll);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    outer->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) return;
    for (const auto& [i, choice] : controls) {
        slice[i] = choice->currentIndex() > 0 ? std::optional{choice->currentData().toString().toStdString()} : std::nullopt;
    }
    refresh();
}

void SweepWindow::State::chooseCurves()
{
    QDialog dialog(window);
    dialog.setWindowTitle(QStringLiteral("Instrument curves"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* scroll = new QScrollArea(&dialog);
    scroll->setWidgetResizable(true);
    auto* page = new QWidget(scroll);
    auto* choicesLayout = new QVBoxLayout(page);
    std::vector<std::pair<QCheckBox*, ReadingChoice>> choices;
    for (std::size_t index = 0; index < data->header().instruments.size(); ++index) {
        const auto& instrument = data->header().instruments[index];
        for (bool rms : {false, true}) {
            const ReadingChoice reading{index, rms};
            auto* box = new QCheckBox(readingName(instrument, rms), page);
            box->setChecked(std::ranges::find(selectedReadings, reading) != selectedReadings.end());
            choicesLayout->addWidget(box);
            choices.emplace_back(box, reading);
        }
    }
    scroll->setWidget(page);
    layout->addWidget(scroll);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Apply curves"));
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) return;
    selectedReadings.clear();
    for (const auto& [box, reading] : choices)
        if (box->isChecked()) selectedReadings.push_back(reading);
    refresh();
}

void SweepWindow::State::inspectCurve(double x, double y)
{
    if (!data) return;
    const auto area = curve->bridge()->plotAreaSize;
    const auto xScale = std::max(1.0, area.width()) / (curve->xMax() - curve->xMin());
    const auto yScale = std::max(1.0, area.height()) / (curve->yMax() - curve->yMin());
    double closest = 12;
    const Frame::ResponseSeries* selected = nullptr;
    const Frame::ResponsePoint* point = nullptr;
    for (const auto& series : displayedResponses) for (const auto& segment : series.segments) for (const auto& candidate : segment) {
        const auto distance = std::hypot((candidate.point.x() - x) * xScale, (candidate.point.y() - y) * yScale);
        if (distance >= closest) continue;
        closest = distance;
        point = &candidate;
        selected = &series;
    }
    if (!point) { curveReadout->clear(); return; }
    auto from = start->text();
    auto to = end->text();
    if (selected->reading) {
        const auto& instrument = data->header().instruments[selected->reading->instrument];
        from = analysis::exactNumber(instrument.window.start);
        to = instrument.window.stop ? analysis::exactNumber(*instrument.window.stop)
            : analysis::exactNumber(timeAt(data->runs()[point->run].rate, data->runs()[point->run].expected_steps - 1));
    }
    curveReadout->setText(QStringLiteral("Run %1 · %2 · %3 = %4 · %5–%6 s").arg(point->run + 1)
        .arg(runLabel(*data, point->run), selected->label, analysis::exactNumber(point->point.y()), from, to));
}

void SweepWindow::State::refresh()
{
    if (!data) return;
    const auto view = static_cast<View>(tabs->currentIndex());
    const auto estimator = static_cast<Metric>(metric->currentIndex());
    const bool measured = view == Curve && !selectedReadings.empty();
    for (auto* field : {start, end}) {
        field->setEnabled(!measured);
        field->setToolTip(measured ? QStringLiteral("Instrument curves use their saved measurement windows.") : QString{});
    }
    signal->setEnabled(!measured);
    addCurve->setText(selectedReadings.empty() ? QStringLiteral("Add curve…") : QStringLiteral("Edit curves…"));
    metric->setVisible(view != Traces && !measured);
    metricLabel->setVisible(view != Traces && !measured);
    xAxis->setVisible(view != Traces);
    xLabel->setVisible(view != Traces);
    yAxis->setVisible(view == Surface);
    yLabel->setVisible(view == Surface);
    reference->setVisible(view != Traces && !measured && estimator == Rmse);
    referenceLabel->setVisible(view != Traces && !measured && estimator == Rmse);
    bool startOk = false, endOk = false;
    const double from = start->text().toDouble(&startOk), to = end->text().toDouble(&endOk);
    if (!measured && (!startOk || !endOk || !std::isfinite(from) || !std::isfinite(to) || from > to)) {
        worker.cancel();
        preparing = false;
        apply(Frame{.status = QStringLiteral("Enter finite model times with From ≤ To.")});
        return;
    }
    const auto axis = [](const QComboBox* box) { return box->currentIndex() < 0 ? -1 : box->currentData().toInt(); };
    const bool rateCurve = view == Curve && data->header().rate_axis && axis(xAxis) == 0;
    logRate->setVisible(rateCurve);
    const Request request{data, channels.at(signal->currentIndex()), channels.at(reference->currentIndex()),
                          view, estimator, from, to, axis(xAxis), axis(yAxis),
                          process && view == Traces, slice,
                          group->currentData().isValid() ? group->currentData().toInt() : -1,
                          selectedReadings, rateCurve && logRate->isChecked()};
    status->setText(QStringLiteral("Preparing sweep view…"));
    preparing = true;
    worker.submit([request](const auto& canceled) { return makeFrame(request, canceled); });
    timer->start();
}

void SweepWindow::State::apply(const Frame& frame)
{
    static const QList<QColor> colors{"#1f77b4", "#d62728", "#2ca02c", "#9467bd", "#c46d13", "#00838f",
                                      "#a14c78", "#766726", "#5358ac", "#757575", "#a44c39", "#5d8b17"};
    const auto view = static_cast<View>(tabs->currentIndex());
    if (view == Traces) {
        traces->clearSeries();
        traces->setAxisTitles(QStringLiteral("Model time (s)"), signal->currentText());
        for (std::size_t i = 0; i < frame.traces.size(); ++i) {
            const auto& trace = frame.traces[i];
            auto* series = traces->addSeries(trace.label, {colors[i % colors.size()]});
            LinePlotView::setPoints(series, trace.points);
        }
        if (fitTraces) traces->fitAll();
    } else {
        const auto estimate = QStringLiteral("%1 · %2").arg(metric->currentText(), signal->currentText());
        if (view == Curve) {
            curve->clearSeries();
            curveReadout->clear();
            displayedResponses = frame.responses;
            curve->setLegendVisible(frame.curve.isEmpty() && !frame.responses.empty());
            const auto title = logRate->isVisible() && logRate->isChecked()
                ? QStringLiteral("log₁₀(sampling rate in Hz)") : xAxis->currentText();
            curve->setAxisTitles(title, frame.responseAxis.isEmpty() ? estimate : frame.responseAxis);
            for (std::size_t index = 0; frame.curve.isEmpty() && index < frame.responses.size(); ++index) {
                const auto& item = frame.responses[index];
                const auto color = colors[index % colors.size()];
                QList<QPointF> markers;
                for (const auto& segment : item.segments) {
                    QList<QPointF> points;
                    for (const auto& value : segment) points.push_back(value.point);
                    markers.append(points);
                    if (points.size() < 2) continue;
                    auto* line = curve->addSeries(item.label, {color});
                    LinePlotView::setPoints(line, points);
                    curve->setLegendEntryVisible(line, false);
                }
                auto* markersSeries = curve->addScatterSeries(item.label, color);
                LinePlotView::setScatterPoints(markersSeries, markers);
            }
            if (!frame.curve.isEmpty()) {
                LinePlotView::setPoints(curve->addSeries(estimate, {colors.front()}), frame.curve);
                LinePlotView::setScatterPoints(curve->addScatterSeries(estimate, colors.front()), frame.curve);
                if (frame.best) LinePlotView::setScatterPoints(
                    curve->addScatterSeries(QStringLiteral("Minimum"), colors[1]), {*frame.best});
            }
            if (fitCurve) curve->fitAll();
        } else {
            surfaceReadout->clear();
            bestCell = frame.bestCell;
            surface->setAxes({xAxis->currentText(), yAxis->currentText(), estimate});
            surface->setGrid(frame.grid);
        }
    }
    status->setText(frame.status);
}

void SweepWindow::State::load(const QString& path, std::optional<std::uint64_t> available)
{
    loading = true;
    loader.submit([path, available](const auto& canceled) -> std::optional<s7::SweepResults> {
        std::ifstream input(std::filesystem::path(path.toStdU16String()), std::ios::binary);
        if (!input) throw std::runtime_error("Cannot open sweep results.");
        if (available) return s7::SweepResults::read_prefix(input, *available, canceled);
        return s7::SweepResults::read(input, canceled);
    });
    timer->start();
}

void SweepWindow::State::launch(const LiveRun& run)
{
    progress->show();
    stopButton->show();
    saveButton->show();
    progress->setText(QStringLiteral("Starting sweep…"));
    const QDir appDir(QCoreApplication::applicationDirPath());
#if defined(Q_OS_WIN)
    const QString executable = QStringLiteral("s7runtime.exe");
#else
    const QString executable = QStringLiteral("s7runtime");
#endif
    QString program = appDir.filePath(executable);
    if (!QFileInfo(program).isExecutable()) program = appDir.absoluteFilePath(QStringLiteral("../s7runtime/") + executable);
    if (!QFileInfo(program).isExecutable()) {
        diagnostics = "Cannot find the s7runtime executable beside Studio or in the build's s7runtime directory.";
        finished = finalRead = true;
        updateProgress();
        return;
    }
    directory = std::make_unique<QTemporaryDir>();
    QFile snapshot(directory->filePath(QStringLiteral("diagram.s7diagram")));
    if (!directory->isValid() || !snapshot.open(QIODevice::WriteOnly) ||
        snapshot.write(run.document) != run.document.size() || !snapshot.flush()) {
        diagnostics = "Cannot create the temporary diagram snapshot.";
        finished = finalRead = true;
        updateProgress();
        return;
    }
    snapshot.close();
    streamPath = directory->filePath(QStringLiteral("live.s7sweep"));
    process = std::make_unique<QProcess>();
    process->setStandardOutputFile(streamPath);
    if (!run.workingDirectory.isEmpty()) process->setWorkingDirectory(run.workingDirectory);
    connect(process.get(), &QProcess::readyReadStandardError, window, [this] {
        diagnostics = (diagnostics + process->readAllStandardError()).right(8192);
    });
    connect(process.get(), &QProcess::finished, window, [this](int code, QProcess::ExitStatus exit) {
        finished = true;
        succeeded = !stopping && exit == QProcess::NormalExit && code == 0;
        diagnostics = (diagnostics + process->readAllStandardError()).right(8192);
        updateProgress();
        timer->start();
    });
    connect(process.get(), &QProcess::errorOccurred, window, [this](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        diagnostics = process->errorString().toUtf8();
        finished = finalRead = true;
        updateProgress();
    });
    QStringList arguments{QStringLiteral("simulate"), QStringLiteral("--schema"), snapshot.fileName(),
                          QStringLiteral("--duration"), analysis::exactNumber(run.durationSeconds),
                          QStringLiteral("--sweep-file"), QStringLiteral("-")};
    arguments << QStringLiteral("--diagram-sweep");
    if (run.snapTimings) arguments << QStringLiteral("--snap-timings");
    process->start(program, arguments);
    timer->start();
}

void SweepWindow::State::requestStop()
{
    if (!process || finished || stopping) return;
    stopping = true;
    updateProgress();
    process->terminate();
    QTimer::singleShot(750, window, [this] {
        if (process->state() != QProcess::NotRunning) process->kill();
    });
}

void SweepWindow::State::save()
{
    const auto destination = QFileDialog::getSaveFileName(window, QStringLiteral("Save Sweep Results"),
        QStringLiteral("results.s7sweep"), QStringLiteral("S7 Sweep Results (*.s7sweep)"));
    if (destination.isEmpty()) return;
    QFile source(streamPath);
    QSaveFile file(destination);
    const auto reportError = [&] { progress->setText(QStringLiteral("Could not save sweep results to %1.").arg(destination)); };
    if (!source.open(QIODevice::ReadOnly) || !file.open(QIODevice::WriteOnly)) { reportError(); return; }
    while (!source.atEnd()) {
        const auto bytes = source.read(256 * 1024);
        if (bytes.isEmpty() || file.write(bytes) != bytes.size()) { reportError(); return; }
    }
    if (!file.commit()) { reportError(); return; }
    progress->setText(QStringLiteral("Saved sweep results to %1.").arg(destination));
}

void SweepWindow::State::showTimingAdjustments()
{
    if (!data) return;
    QStringList warnings;
    for (std::size_t i = 0; i < data->runs().size(); ++i) {
        for (const auto& warning : data->runs()[i].timing_warnings)
            warnings << QStringLiteral("Run %1 · %2").arg(i + 1).arg(QString::fromStdString(warning));
    }
    QDialog dialog(window);
    dialog.setWindowTitle(QStringLiteral("Timing adjustments"));
    dialog.resize(640, 330);
    auto* layout = new QVBoxLayout(&dialog);
    auto* details = new QPlainTextEdit(warnings.join('\n'), &dialog);
    details->setObjectName(QStringLiteral("sweep.timingWarnings"));
    details->setReadOnly(true);
    layout->addWidget(details);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.exec();
}

void SweepWindow::State::updateProgress()
{
    stopButton->setEnabled(!finished && !stopping);
    std::size_t completed = 0;
    std::size_t current = 0;
    std::size_t expected = 0;
    if (data) {
        for (std::size_t i = 0; i < data->runs().size(); ++i) {
            current = data->available_steps(i);
            expected = data->runs()[i].expected_steps;
            if (data->runs()[i].complete) ++completed;
        }
    }
    const bool complete = finished && succeeded && finalRead && !loading && data && completed == data->header().runs;
    saveButton->setEnabled(complete);
    if (complete) {
        progress->setText(QStringLiteral("Sweep complete · %1 runs").arg(completed));
    } else if (finished && !succeeded && !stopping) {
        const auto diagnostic = QString::fromUtf8(diagnostics).trimmed();
        const auto message = QStringLiteral("Sweep failed · %1").arg(diagnostic.isEmpty()
            ? QStringLiteral("The runtime exited without an error message.") : diagnostic);
        if (progress->text() != message) progress->setText(message);
        if (!failureReported) {
            failureReported = true;
            Q_EMIT window->failed(message);
        }
    } else if (finished && stopping) {
        progress->setText(QStringLiteral("Sweep stopped · %1 completed runs").arg(completed));
    } else if (stopping) {
        progress->setText(QStringLiteral("Stopping sweep…"));
    } else if (data) {
        if (data->runs().empty()) {
            progress->setText(QStringLiteral("Preparing %1 runs…").arg(data->header().runs));
        } else {
            const auto& run = data->runs().back();
            const double elapsed = current ? timeAt(run.rate, current - 1) : 0.0;
            const double target = expected ? timeAt(run.rate, expected - 1) : 0.0;
            progress->setText(QStringLiteral("%1 of %2 runs complete · %3 of %4 s at %5")
                .arg(completed).arg(data->header().runs)
                .arg(QString::number(elapsed, 'g', 8), QString::number(target, 'g', 8),
                     QString::fromStdString(run.rate.to_string())));
        }
    }
}

void SweepWindow::State::poll()
{
    if (auto loaded = loader.take()) {
        loading = false;
        if (loaded->value && *loaded->value && !loaded->value->value().runs().empty()) {
            const auto& snapshot = loaded->value->value();
            const bool first = !data;
            const bool axesChanged = first || data->runs().size() != snapshot.runs().size();
            data = std::shared_ptr<const s7::SweepResults>(loaded->value, &snapshot);
            if (first) initialize();
            if (axesChanged) {
                updateAxes();
                std::size_t adjustments = 0;
                for (const auto& run : data->runs()) adjustments += run.timing_warnings.size();
                timingsButton->setVisible(adjustments != 0);
                timingsButton->setText(QStringLiteral("Timing adjustments (%1)…").arg(adjustments));
            }
            refresh();
        } else if (!loaded->error.isEmpty()) {
            status->setText(loaded->error);
            if (process) {
                if (diagnostics.trimmed().isEmpty() || succeeded) diagnostics = loaded->error.toUtf8();
                succeeded = false;
                finalRead = true;
                if (process->state() != QProcess::NotRunning) process->kill();
            }
        }
        if (process) updateProgress();
    }
    if (auto ready = worker.take()) {
        preparing = false;
        if (ready->value) apply(*ready->value);
        else apply(Frame{.status = ready->error});
    }
    if (process && !loading && !preparing && !finalRead) {
        const auto bytes = QFileInfo(streamPath).size();
        if (finished) {
            finalRead = true;
            if (succeeded) load(streamPath);
            else if (bytes > 0 && bytes != lastBytes) load(streamPath, static_cast<std::uint64_t>(bytes));
            updateProgress();
        } else if (bytes > 0 && bytes != lastBytes &&
                   (!updateClock.isValid() || updateClock.elapsed() >= 200 + bytes / (256 * 1024))) {
            lastBytes = bytes;
            updateClock.restart();
            load(streamPath, static_cast<std::uint64_t>(bytes));
        }
    }
    if (!loading && !preparing && (!process || (finished && finalRead))) timer->stop();
}

} // namespace s7studio::viewers
