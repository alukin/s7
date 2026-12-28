// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission

#include "nonlinear_pendulum_cases.hpp"
#include "local_schema_runner.hpp"
#include "observation/scope_results.hpp"
#include "phase_portrait_view_window.hpp"
#include "scope_view_window.hpp"
#include "viewers/viewer_manager.hpp"
#include "viewers/viewer_registry.hpp"
#include "viewers/line_plot_view.hpp"

#include <s7/builtin_element_registry.hpp>
#include <s7/signal_values.hpp>

#include <QtGraphs/QLineSeries>

#include <QApplication>
#include <QBuffer>
#include <QCheckBox>
#include <QDataStream>
#include <QFile>
#include <QLabel>
#include <QSettings>
#include <QTemporaryDir>
#include <QToolButton>
#include <chrono>
#include <iostream>
#include <limits>
#include <string>
#include <thread>

namespace {
class FailingDestination : public QIODevice {
public:
    FailingDestination() { open(QIODevice::WriteOnly); }
protected:
    qint64 readData(char*, qint64) override { return -1; }
    qint64 writeData(const char*, qint64) override { return -1; }
};
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
QByteArray csv(s7studio::ui::ScopeViewWindow& scope) {
    QBuffer result;
    result.open(QIODevice::ReadWrite);
    QString error;
    require(scope.writeRecordedCsv(result, &error), "CSV snapshot failed");
    return result.data();
}
QByteArray save(s7studio::ui::ScopeViewWindow& scope) {
    QBuffer result;
    result.open(QIODevice::ReadWrite);
    QString error;
    require(scope.writeRunResults(result, &error), "Save snapshot failed");
    return result.data();
}
void load(s7studio::ui::ScopeViewWindow& scope, const QByteArray& data, const QString& label) {
    QBuffer input;
    input.setData(data);
    input.open(QIODevice::ReadOnly);
    QString error;
    require(scope.openRunResults(input, label, &error), error.toUtf8().constData());
}
void verifySameValues(const QByteArray& first, const QByteArray& second) {
    const auto a = first.split('\n'), b = second.split('\n');
    require(a.size() == b.size(), "Saved result sample count changed");
    for (qsizetype i = 1; i + 1 < a.size(); ++i) {
        const auto x = a[i].split(','), y = b[i].split(',');
        require(x.size() == 4 && y.size() == 4 && x[1] == y[1] && x[2] == y[2] && x[3] == y[3],
            "Saved result changed a channel, timestamp or value");
    }
}
bool warningContains(s7studio::ui::ScopeViewWindow& scope, const QString& text) {
    auto* warning = scope.findChild<QToolButton*>(QStringLiteral("scope.statusWarning"));
    return warning && !warning->isHidden() && warning->toolTip().contains(text);
}

void binary128Recording(QApplication& app, const QString& directory)
{
    using namespace s7studio;
    s7::register_builtin_elements(s7::ElementRegistry::instance());
    observation::StorageOptions storage;
    storage.memoryLimit = 4;
    storage.temporaryDirectory = directory;
    LocalSchemaRunner runner(nullptr, storage);
    using boost::json::array;
    using boost::json::object;
    const auto model = object{{"name", "wide-recording"}, {"elements", array{
        object{{"id", "precise"}, {"type", "StepGenerator"}, {"params", object{{"type", "F128"},
            {"initial_value", "1.00000000000000000000000082718061255303"}, {"final_value", "1e400"}, {"start_time", 1}}}},
        object{{"id", "ordinary"}, {"type", "Constant"}, {"params", object{{"type", "F64"}, {"value", 2}}}}}},
        {"connections", array{}}};
    bool completed = false, success = false;
    QObject::connect(&runner, &LocalSchemaRunner::runCompleted, &app, [&](bool ok, const QString&) {
        success = ok;
        completed = true;
    });
    constexpr long ticks = ui::ScopeRecording::kMaxInMemorySamplesPerSeries + 7;
    runner.run(model, .25, ticks, {{"precise", "precise"}, {"ordinary", "ordinary"}});
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!completed && std::chrono::steady_clock::now() < deadline) {
        app.processEvents();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    require(completed && success, "F128 Studio execution did not complete");
    const auto source = runner.recordedSource();
    require(source && source->status().samples == 2 * ticks && !source->status().incomplete(), "F128 capture is incomplete");
    const auto channels = source->channels();
    require(channels.size() == 2 && channels[0].storedWide && !channels[1].storedWide, "Recording widths are incorrect");

    constexpr auto initial = s7::float128_t{1} + 0x1p-80;
    const auto final = s7::signal_value_from_json<s7::SignalType::F128>("1e400", "test value");
    const auto first = source->read(0, 2);
    const auto last = source->read(2 * ticks - 2, 2);
    require(first.error.isEmpty() && first.samples.size() == 2 && first.samples[0].wideValue == initial
            && first.samples[0].value == 1 && first.samples[1].value == 2, "Spilled capture lost the low F128 bit");
    require(last.error.isEmpty() && last.samples.size() == 2 && last.samples[0].wideValue == final
            && std::isinf(last.samples[0].value), "Spilled capture lost a finite value above binary64 range");
    const auto exactInitial = QByteArray::fromStdString(s7::format_binary128(initial));
    const auto exactFinal = QByteArray::fromStdString(s7::format_binary128(final));
    QBuffer rawCsv, alignedCsv;
    rawCsv.open(QIODevice::WriteOnly);
    alignedCsv.open(QIODevice::WriteOnly);
    require(source->writeCsv(rawCsv) && source->writeAlignedCsv(alignedCsv, {0, 1}), "F128 journal export failed");
    for (const auto& data : {rawCsv.data(), alignedCsv.data()}) {
        require(data.contains("\"stored_type\":\"f128\"") && data.contains(exactInitial)
                && data.contains(exactFinal), "Journal CSV rounded a recorded F128 value");
    }

    QString error;
    auto result = observation::scopeProjection(*source, QStringLiteral("binary128"), {0, 1}, &error);
    require(result && result->series().value("live:precise").spilledSamples == ticks, "F128 Scope projection did not spill");
    const auto preview = result->analysisSamples("live:precise", 0, .5, 2);
    require(preview.size() == 2 && preview[0] == QPointF(.25, 1) && preview[1] == QPointF(.5, 1),
            "Disk-backed F128 projection lost display samples or timestamps");
    QBuffer saved, before;
    saved.open(QIODevice::ReadWrite);
    before.open(QIODevice::WriteOnly);
    require(result->writeRunResults(saved) && result->writeRecordedCsv(before), "F128 Scope export failed");
    require(saved.seek(8), "Cannot read Scope result version");
    QDataStream version(&saved);
    version.setByteOrder(QDataStream::LittleEndian);
    quint32 fileVersion{};
    version >> fileVersion;
    require(fileVersion == ui::ScopeRecording::kResultVersion && saved.seek(0), "F128 Scope file has the wrong version");
    ui::ScopeRecording restored(QStringLiteral("restored"));
    require(restored.openRunResults(saved, QStringLiteral("saved"), &error), "F128 Scope result failed to reopen");
    QBuffer after;
    after.open(QIODevice::WriteOnly);
    require(restored.writeRecordedCsv(after), "Reopened F128 Scope CSV failed");
    verifySameValues(before.data(), after.data());
    require(after.data().contains(exactInitial) && after.data().contains(exactFinal), "F128 Scope CSV lost precision");

    auto truncatedData = saved.data().chopped(1);
    QBuffer truncated(&truncatedData);
    truncated.open(QIODevice::ReadOnly);
    require(!restored.openRunResults(truncated, QStringLiteral("truncated"), &error)
            && restored.series().size() == 2, "Truncated F128 result modified the existing overlays");
}
}

int main(int argc, char** argv) try {
    QApplication app(argc, argv);
    QTemporaryDir directory;
    require(directory.isValid(), "Cannot create test directory");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory.path());
    QApplication::setOrganizationName(QStringLiteral("s7-test"));
    QApplication::setApplicationName(QStringLiteral("scope-lifecycle"));
    QSettings{}.setValue(QStringLiteral("scope/temporaryDirectory"), directory.path());
    binary128Recording(app, directory.path());

    // Exercise spill-backed save/open, snapshots followed by appends, overlay
    // independence, malformed input rollback and zooming imported history.
    {
        s7studio::ui::ScopeViewWindow source(QStringLiteral("reference"));
        for (int i = 0; i < 25000; ++i) source.appendSample(QStringLiteral("theta"), i * .001, std::sin(i * .001));
        source.setDroppedSampleCount(7);
        const auto before = csv(source);
        const auto snapshot = save(source);
        FailingDestination failure;
        QString writeError;
        require(!source.writeRunResults(failure, &writeError) && !writeError.isEmpty(),
            "Failed result writes were reported as successful");
        for (auto* check : source.findChildren<QCheckBox*>())
            if (check->text() == QStringLiteral("Fit full run")) check->setChecked(false);
        QMetaObject::invokeMethod(&source, "refreshPlot", Qt::DirectConnection);
        source.plotView()->setXRange(10.0, 10.1);
        source.appendSample(QStringLiteral("theta"), 25.0, std::sin(25.0));
        const auto after = csv(source);
        require(after.count('\n') == before.count('\n') + 1 && after.startsWith(before), "Saving disturbed append cursor");
        s7studio::ui::ScopeViewWindow restored(QStringLiteral("comparison"));
        load(restored, snapshot, QStringLiteral("previous"));
        verifySameValues(before, csv(restored));
        require(warningContains(restored, QStringLiteral("dropped 7")), "Saved capture loss was hidden");
        auto* plot = restored.plotView();
        require(plot && plot->series().size() == 1 && plot->isOverlay(plot->series().front())
            && plot->series().front()->opacity() < 1.0, "Comparison was not drawn as an overlay");
        for (auto* check : restored.findChildren<QCheckBox*>())
            if (check->text() == QStringLiteral("Fit full run")) check->setChecked(false);
        plot->setXRange(10.0, 10.1);
        require(plot->series().front()->points().size() > 90, "Imported disk-backed zoom lost full-resolution history");
        const auto unchanged = csv(restored);
        auto wrongVersion = snapshot;
        QBuffer versionEdit(&wrongVersion); versionEdit.open(QIODevice::ReadWrite); versionEdit.seek(8);
        QDataStream versionStream(&versionEdit); versionStream.setByteOrder(QDataStream::LittleEndian);
        versionStream << quint32(s7studio::ui::ScopeRecording::kResultVersion + 1);
        versionEdit.close();
        auto unordered = snapshot;
        QBuffer edit(&unordered); edit.open(QIODevice::ReadWrite); edit.seek(unordered.size() - 16);
        QDataStream editStream(&edit); editStream.setByteOrder(QDataStream::LittleEndian); editStream << 0.0;
        edit.close();
        for (const auto& invalid : {snapshot.left(10), snapshot.left(snapshot.size() - 1), snapshot + 'x',
                QByteArray("wrong"), wrongVersion, unordered}) {
            QBuffer input;
            input.setData(invalid); input.open(QIODevice::ReadOnly);
            QString error;
            require(!restored.openRunResults(input, QStringLiteral("bad"), &error) && !error.isEmpty(),
                "Malformed result was accepted");
            require(csv(restored) == unchanged, "Failed import changed existing data");
        }
        restored.appendSample(QStringLiteral("theta"), .001, 1.5);
        require(plot->series().size() == 2, "Current run collided with comparison channel");
        const auto liveOnly = save(restored);
        s7studio::ui::ScopeViewWindow live(QStringLiteral("live"));
        load(live, liveOnly, QStringLiteral("live"));
        require(csv(live).count('\n') == 2, "Save included comparison overlays");
        restored.clearSamples();
        require(csv(restored) == unchanged, "Rerun cleared comparison data");
        load(restored, snapshot, QStringLiteral("previous"));
        require(plot->series().size() == 2, "Repeated import overwrote a comparison");
        restored.clearComparisons();
        require(plot->series().isEmpty() && csv(restored).count('\n') == 1, "Removing comparisons left stale data");
    }
    // A temporary-storage failure stays visible after saving and reopening.
    {
        const auto badPath = directory.path() + QStringLiteral("/not-a-directory");
        QFile blocker(badPath); require(blocker.open(QIODevice::WriteOnly), "Cannot create failure fixture"); blocker.close();
        QSettings{}.setValue(QStringLiteral("scope/temporaryDirectory"), badPath);
        s7studio::ui::ScopeViewWindow scope(QStringLiteral("storage-failure"));
        for (int i = 0; i < 25000; ++i) scope.appendSample(i * .001, double(i));
        require(warningContains(scope, QStringLiteral("WARNING")), "Storage failure was not visible");
        const auto snapshot = save(scope);
        QSettings{}.setValue(QStringLiteral("scope/temporaryDirectory"), directory.path());
        s7studio::ui::ScopeViewWindow restored(QStringLiteral("restored"));
        load(restored, snapshot, QStringLiteral("failed recording"));
        require(warningContains(restored, QStringLiteral("incomplete")), "Saved storage failure lost its warning");
    }

    namespace p = s7tests::nonlinear_pendulum;
    s7::register_builtin_elements(s7::ElementRegistry::instance());
    const auto root = p::diagram("symplectic", 1000);
    const auto schemaJson = root.at("schema");
    auto schema = s7tests::build_schema(root);
    auto reference = std::make_unique<s7::NodeRuntime>(s7::Compiler::compile(schema));
    auto observation = std::make_unique<s7::ObservationService>(*reference);
    const std::vector<s7studio::RunProbe> probes{{"theta", "state", 0}, {"omega", "state", 1}};
    s7studio::ui::ScopeViewWindow scope(QStringLiteral("pendulum"));
    s7studio::LocalSchemaRunner runner;
    bool completed = false, success = false;
    QObject::connect(&runner, &s7studio::LocalSchemaRunner::runCompleted, &runner,
        [&](bool ok, const QString&) { completed = true; success = ok; });
    // The same batches also go through the viewer manager into a Phase
    // Portrait of theta/omega. The probes resolve to no viewer type, so the
    // manager creates no Scopes of its own (the test drives `scope` directly).
    s7studio::viewers::ViewerManager manager(s7studio::viewers::ViewerRegistry::instance());
    const auto scopes = [](const QString&) { return QString(); };
    auto* portrait = dynamic_cast<s7studio::ui::PhasePortraitViewWindow*>(
        manager.ensure(QStringLiteral("PhasePortrait"), {QStringLiteral("theta|omega"), {QStringLiteral("theta"), QStringLiteral("omega")}}));
    require(portrait, "Phase Portrait viewer was not created");
    QList<QPointF> expectedPairs;
    double pendingTheta = 0.0;
    std::size_t received = 0;
    std::uint64_t cursor = 0;
    auto consume = [&] {
        const auto source = runner.recordedSource();
        require(source && !source->status().incomplete(), "Lifecycle capture incomplete");
        manager.present(source, scopes);
        const auto page = source->read(cursor);
        require(page.error.isEmpty(), "Lifecycle capture read failed");
        for (const auto& sample : page.samples) {
            const auto channel = received % 2;
            if (channel == 0) reference->step();
            if (channel == 0) pendingTheta = sample.value;
            else expectedPairs.push_back({pendingTheta, sample.value});
            const auto expected = observation->sample_output("state", channel).to_display_double();
            require(sample.step == static_cast<long>(received / 2 + 1) && sample.channel == source->channels().at(channel).id,
                "Lifecycle skipped, duplicated or mixed steps/channels");
            if (sample.value != expected)
                throw std::runtime_error("Lifecycle changed headless values at step " + std::to_string(sample.step));
            // Model time is step / 1000 correctly rounded; step * .001 may be a
            // few ulps off, which exceeds any absolute bound past ~8 M steps.
            const double nominal = sample.step * .001;
            if (std::abs(sample.timeSeconds - nominal) > 4 * std::numeric_limits<double>::epsilon() * nominal)
                throw std::runtime_error("Lifecycle changed model timestamps at step " + std::to_string(sample.step));
            scope.appendSample(QString::fromStdString(probes[channel].name), sample.timeSeconds, sample.value);
            ++received;
        }
        cursor = page.next;
    };
    auto waitUntil = [&](const auto& predicate) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!predicate() && std::chrono::steady_clock::now() < deadline) {
            app.processEvents(); consume();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        require(predicate(), "Lifecycle operation timed out");
    };
    runner.run(schemaJson, .001, -1, probes);
    waitUntil([&] { return received >= 6000; });
    runner.pause();
    // Paused acknowledges a completed step boundary, not merely the request.
    waitUntil([&] { return runner.isPaused(); });
    app.processEvents();
    while (cursor < runner.recordedSource()->status().samples) consume(); // drain authoritative capture at the acknowledged boundary
    require(runner.isPaused(), "Pause request was not retained");
    const auto pausedCount = received;
    scope.show(); scope.close(); scope.show();
    const auto pausedSnapshot = save(scope);
    app.processEvents(); consume();
    require(received == pausedCount, "Paused runtime kept publishing samples");
    load(scope, pausedSnapshot, QStringLiteral("paused baseline"));
    // Keep recording hidden: an unthrottled worker against offscreen software
    // rendering (CI, Wine) measures the renderer, not the recording lifecycle.
    scope.close();
    runner.resume();
    waitUntil([&] { return received >= pausedCount + 6000; });
    static_cast<void>(save(scope)); // Snapshot while the worker is producing.
    static_cast<void>(csv(scope));
    runner.pause(); runner.stop();
    waitUntil([&] { return completed; });
    while (cursor < runner.recordedSource()->status().samples) consume();
    require(runner.recordedSource()->status().finished && !runner.recordedSource()->status().incomplete(), "Stopped recording incomplete");
    require(success && received > pausedCount && received % 2 == 0, "Stop while paused lost final channel or failed");
    while (portrait->refreshSource()) {} // bounded pages; drain presentation backlog explicitly
    // The portrait keeps the newest kMaxPoints pairs ("trajectory trimmed");
    // a fast continuous run can exceed that between the test's polls.
    const auto kept = std::min<qsizetype>(expectedPairs.size(), s7studio::ui::PhasePortraitViewWindow::kMaxPoints);
    require(portrait->points() == expectedPairs.mid(expectedPairs.size() - kept),
            "Phase Portrait lost, duplicated or misaligned pairs across pause/resume/stop");
    require(manager.viewers().size() == 1, "Manager created viewers for unresolved probes");
    runner.reset();
    manager.beginRun(QStringLiteral("previous"), false);
    require(portrait->points().isEmpty(), "Reset kept Phase Portrait pairs");
    require(!runner.recordedSource(), "Reset retained the previous recording");
    app.processEvents();
    scope.clearSamples();
    observation.reset();
    reference = std::make_unique<s7::NodeRuntime>(s7::Compiler::compile(schema));
    completed = false; success = false;
    runner.run(schemaJson, .001, 1000, probes);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    std::size_t rerunCount = 0;
    std::uint64_t rerunCursor = 0;
    auto consumeRerun = [&] {
        const auto source = runner.recordedSource();
        if (!source) return;
        require(!source->status().incomplete(), "Rerun capture incomplete");
        const auto page = source->read(rerunCursor);
        require(page.error.isEmpty(), "Rerun capture read failed");
        for (const auto& sample : page.samples) {
            if (rerunCount % 2 == 0) reference->step();
            s7::ObservationService fresh(*reference);
            require(sample.step == static_cast<long>(rerunCount / 2 + 1)
                && sample.value == fresh.sample_output("state", rerunCount % 2).to_display_double(), "Rerun did not restart cleanly");
            scope.appendSample(QString::fromStdString(probes[rerunCount % 2].name), sample.timeSeconds, sample.value);
            ++rerunCount;
        }
        rerunCursor = page.next;
        manager.present(source, scopes);
    };
    while ((!completed || runner.isRunning()) && std::chrono::steady_clock::now() < deadline) {
        app.processEvents();
        consumeRerun();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    while (runner.recordedSource() && rerunCursor < runner.recordedSource()->status().samples) consumeRerun();
    require(completed && success && rerunCount == 2000, "Rerun incomplete");
    require(scope.plotView()->series().size() == 4, "Rerun lost saved comparison");
    require(portrait->points().size() == 1000, "Rerun did not refill the Phase Portrait");
    runner.reset(); app.processEvents();

    // A UI that never reacts to notifications loses nothing: the recording
    // is complete, and the Scope reports capture loss only when it happens.
    completed = false; success = false;
    runner.run(schemaJson, .001, 110000, probes);
    const auto overloadDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!completed && std::chrono::steady_clock::now() < overloadDeadline) {
        app.processEvents(); std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    const auto withheld = runner.recordedSource();
    require(completed && success && withheld && withheld->status().samples == 220000
        && !withheld->status().incomplete() && withheld->status().captureDropped == 0,
        "Withheld delivery lost recorded samples");
    scope.setDroppedSampleCount(20000);
    require(warningContains(scope, QStringLiteral("20000")), "Capture loss was hidden in Scope");
    runner.reset();
    std::cout << "Scope lifecycle, saved comparisons, pause/resume/stop/reset/rerun, overload and storage failure passed\n";
    return 0;
} catch (const std::exception& ex) { std::cerr << ex.what() << '\n'; return 1; }
