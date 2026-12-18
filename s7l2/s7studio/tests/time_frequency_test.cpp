// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
#include "analysis/result_file.hpp"
#include "viewers/surface_plot.hpp"
#include "viewers/time_frequency_window.hpp"
#include "viewers/line_plot_view.hpp"
#include "viewers/observer_presentation.hpp"
#include "analysis/worker_pool.hpp"
#include <QApplication>
#include <QComboBox>
#include <QElapsedTimer>
#include <QDoubleSpinBox>
#include <QSpinBox>
#include <QLabel>
#include <QPushButton>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTabWidget>
#include <QThreadPool>
#include <QtGraphs/QLineSeries>
#include <QFile>
#include <QTemporaryDir>
#include <QThread>
#include <cmath>
#include <algorithm>
#include <iostream>
#include <numbers>
#include <stdexcept>
namespace {
void require(bool ok, const char *what) {
    if (!ok)
        throw std::runtime_error(what);
}
} // namespace
void waitForDisplay(s7studio::viewers::TimeFrequencyWindow &window) {
    QElapsedTimer timer; timer.start();
    do { QApplication::processEvents(); QThread::msleep(5); }
    while (window.isPreparingDisplay() && timer.elapsed() < 10000);
    require(!window.isPreparingDisplay(), "Time-frequency display preparation timeout");
}

void checkTimeScaleAcrossRates() {
    using namespace s7studio::viewers;
    const ObserverDescriptor descriptor{"map", "TimeFrequency", {{"map/in", {}, "source", 0}}};
    for (const int rate : {1000, 10000}) {
        auto source = std::make_shared<s7studio::observation::ObservationSource>(1);
        const auto channel = source->channel("map/in");
        source->setProvenance({{"requested_duration_seconds", 10.}});
        std::vector<s7studio::observation::Sample> samples;
        for (int step = 1; step <= 10 * rate; ++step)
            samples.push_back({channel, step, double(step) / rate, std::sin(.01 * step)});
        require(source->append(samples) && source->finish(), "Capture for time scale check");
        const auto preview = preparePreview({descriptor, {0}, source});
        require(preview.surface && preview.timeRange == std::optional{std::pair{0., 10.}}, "Preview must retain the model time range");
        if (rate == 10000)
            require(preview.surface->x.front() > 9., "High-rate preview should test partial transform coverage");

        TimeFrequencyWindow window("Time scale");
        window.show();
        window.attachSource(source, {{"in", channel}});
        while (window.refreshSource()) {}
        window.analyze();
        QElapsedTimer timer;
        timer.start();
        while (!window.hasResult() && window.error().isEmpty() && timer.elapsed() < 10000) {
            window.poll(); QApplication::processEvents(); QThread::msleep(5);
        }
        require(window.hasResult(), window.error().toUtf8().constData());
        waitForDisplay(window);
        const auto* map = window.findChild<SurfacePlotView*>();
        const auto* trace = window.findChild<LinePlotView*>("timeFrequency.inputTrace");
        const auto& range = map->bridge()->geometry.bounds();
        require(range.min[0] == 0. && range.max[0] == 10., "Time-frequency map changed scale with the model rate");
        require(trace->xMin() == 0. && trace->xMax() == 10., "Input trace changed scale with the model rate");
        if (rate == 10000)
            require(window.result()->x.front() > 3., "High-rate map should test partial transform coverage");
    }
}

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    try {
        QTemporaryDir directory;
        require(directory.isValid(), "Temporary directory");
        checkTimeScaleAcrossRates();
        // Education SP11 runs at 128 Hz, below the old 100 Hz CWT upper
        // default. Untouched defaults must work when changing transforms.
        for (const double rate : {128., 1., .01}) {
            auto source = std::make_shared<s7studio::observation::ObservationSource>(8);
            source->channel("map/in");
            for (int n = 1; n <= 512; ++n)
                require(source->append({0, n, n / rate, std::cos(2 * std::numbers::pi * n / 8)}), "Low-rate capture");
            require(source->finish(), "Low-rate capture finish");
            s7studio::viewers::TimeFrequencyWindow window("low-rate");
            window.show();
            window.attachSource(source, {{"in", 0}});
            while (window.refreshSource()) {}
            QElapsedTimer timer;
            timer.start();
            while (!window.hasResult() && window.error().isEmpty() && timer.elapsed() < 10000) {
                window.poll(); QApplication::processEvents(); QThread::msleep(5);
            }
            require(window.hasResult(), "Low-rate initial STFT");
            window.setWavelet(true);
            timer.restart();
            while (!window.result()->metadata["method"].toString().startsWith("Morlet") &&
                   window.error().isEmpty() && timer.elapsed() < 10000) {
                window.poll(); QApplication::processEvents(); QThread::msleep(5);
            }
            require(window.error().isEmpty() && window.result()->metadata["method"].toString().startsWith("Morlet"),
                    "Untouched CWT defaults must fit the captured Nyquist band");
            require(window.result()->y.front() > 0 && window.result()->y.back() < rate / 2,
                    "CWT defaults outside captured frequency band");
            auto *maximum = window.findChild<QDoubleSpinBox *>("timeFrequency.cwtMaximum");
            require(maximum, "Named CWT frequency control");
            maximum->setValue(rate / 2);
            window.poll();
            require(!window.error().isEmpty() && maximum->value() == rate / 2,
                    "Explicit invalid CWT range must remain visible, without silent clamping");
            maximum->setValue(rate * .4);
            timer.restart();
            while ((!window.error().isEmpty() || std::abs(window.result()->y.back() - rate * .4) > rate * 1e-8) && timer.elapsed() < 10000) {
                window.poll(); QApplication::processEvents(); QThread::msleep(5);
            }
            require(window.error().isEmpty() && std::abs(window.result()->y.back() - rate * .4) <= rate * 1e-8,
                    "Valid explicit CWT range must be honored");
        }
        for (int kind = 0; kind < 5; ++kind) {
            const bool wavelet = kind == 1 || kind == 3, impulse = kind == 2;
            const int rate = kind == 2 || kind == 3 ? 1024 : 256,
                      count = kind == 4 ? 256 : kind >= 2 ? 8192 : 2048;
            auto source = std::make_shared<s7studio::observation::ObservationSource>(123);
            source->channel("map/in");
            for (int n = 0; n < count; ++n)
                require(source->append(
                            {0, n + 1, double(n + 1) / rate,
                             impulse ? (n == 1535 ? 1024.0 : 0.0) : std::sin(2 * std::numbers::pi * 32 * n / rate)}),
                        "Capture");
            require(source->finish(), "Flush");
            s7studio::viewers::TimeFrequencyWindow window;
            window.show();
            window.setWavelet(wavelet);
            window.attachSource(source, {{"in", 0}});
            while (window.refreshSource()) {
            }
            auto *analyze = window.findChild<QPushButton *>("timeFrequency.analyze");
            require(analyze && analyze->styleSheet().contains("#1565c0"), "Prominent analysis action");
            QElapsedTimer timer;
            timer.start();
            while (!window.hasResult() && window.error().isEmpty() && timer.elapsed() < 10000) {
                window.poll();
                app.processEvents();
                QThread::msleep(5);
            }
            require(window.hasResult(), window.error().toUtf8().constData());
            waitForDisplay(window);
            std::cout << "Automatic " << (wavelet ? "CWT" : "STFT") << " for " << count
                      << " samples: " << timer.elapsed() << " ms including presentation\n";
            require(!window.findChild<QLabel *>("timeFrequency.empty")->isVisible(), "Hide empty-state guidance after automatic analysis");
            if (kind == 0) {
                auto &pool = s7studio::analysis::analysisPool();
                QSemaphore entered, release;
                bool released = false;
                const auto cleanup = qScopeGuard([&] {
                    if (!released) release.release(2);
                    pool.waitForDone(5000);
                });
                for (int i = 0; i < 2; ++i)
                    pool.start([&] { entered.release(); release.acquire(); });
                entered.acquire(2);
                analyze->click();
                const bool retained = window.hasResult();
                auto *tabs = window.findChild<QTabWidget *>("timeFrequency.views");
                tabs->setCurrentIndex(1);
                window.poll();
                release.release(2); released = true;
                require(pool.waitForDone(5000), "Cancelled analysis completion");
                window.poll();
                std::cout << "Reanalysis retained result: " << retained
                          << "; action recovered on input trace: " << analyze->isEnabled() << '\n';
                require(retained, "Reanalysis must retain the last valid map while work is pending");
                require(analyze->isEnabled(), "Input trace must allow Analyze after cancelling derived work");
                tabs->setCurrentIndex(0);
                window.poll();
            }
            if (kind == 4) {
                const auto image = window.findChild<QWidget *>("surface.heatmap")->grab().toImage();
                int red = 0;
                for (int y = 0; y < image.height(); ++y)
                    for (int x = 0; x < image.width(); ++x) {
                        const auto color = image.pixelColor(x, y);
                        red += color.red() > 200 && color.green() < 100 && color.blue() < 100;
                    }
                require(red > 1000, "A single FFT frame must display its real coefficients as a heatmap band");
            }
            if (!wavelet && !impulse) {
                auto *quantity = window.findChild<QComboBox *>("timeFrequency.quantity");
                require(quantity, "Quantity control");
                quantity->setCurrentIndex(4);
                waitForDisplay(window);
                auto *plot = window.findChild<s7studio::viewers::SurfacePlotView *>();
                require(plot && std::abs(plot->bridge()->geometry.bounds().max[2] - 1.0 / 3) < 1e-10,
                        "Displayed PSD normalization");
                quantity->setCurrentIndex(0);
                waitForDisplay(window);
            }
            if (impulse) {
                auto *column = window.findChild<QSpinBox *>("timeFrequency.column");
                require(std::abs(window.result()->x[std::size_t(column->value())] - 1.5) < .125,
                        "Initial inspection must show the transient rather than a silent record midpoint");
                auto *trace = window.findChild<s7studio::viewers::LinePlotView *>("timeFrequency.inputTrace");
                require(trace && trace->series().size() == 1, "Input trace");
                const auto &points = trace->series().front()->points();
                require(std::any_of(points.begin(), points.end(), [](const QPointF &p) {
                    return p.x() == 1.5 && p.y() == 1024;
                }), "Envelope must preserve the exact one-sample impulse and its timestamp");
                auto *band = window.findChild<QDoubleSpinBox *>("timeFrequency.displayMaximum");
                auto *plot = window.findChild<s7studio::viewers::SurfacePlotView *>();
                band->setValue(40);
                waitForDisplay(window);
                require(plot->bridge()->geometry.bounds().max[1] == 40, "Displayed frequency band");
                require(window.result()->y.back() == 512, "Display band must retain full transform");
                auto *tabs = window.findChild<QTabWidget *>("timeFrequency.views");
                tabs->setCurrentIndex(2); waitForDisplay(window);
                auto &pool = s7studio::analysis::analysisPool();
                require(pool.waitForDone(5000), "Previous slice jobs retire");
                QSemaphore entered, release;
                const auto cleanup = qScopeGuard([&] { release.release(2); pool.waitForDone(5000); });
                for (int i = 0; i < 2; ++i) pool.start([&] { entered.release(); release.acquire(); });
                require(entered.tryAcquire(2, 5000), "Queue selected slice behind workers");
                column->setValue(column->maximum());
                window.hide(); window.show();
                release.release(2); waitForDisplay(window);
                auto *slice = window.findChild<s7studio::viewers::LinePlotView *>("timeFrequency.frequencySlice");
                require(slice && !slice->series().isEmpty(), "Restart canceled slice after reopening");
                for (auto *series : slice->series())
                    for (const auto &point : series->points())
                        require(point.y() == 0, "Reopened slice must match the latest quiet time column");
                tabs->setCurrentIndex(0); waitForDisplay(window);
            }
            const auto path = directory.filePath(wavelet ? "wavelet.s7analysis" : "stft.s7analysis");
            window.saveResult(path);
            auto saved = s7studio::analysis::ResultFile::open(path);
            require(saved.metadata["run_id"].toString() == "123", "Transform run identity");
            require(saved.kind == "time_frequency" && saved.metadata["rate_hz"].toDouble() == rate,
                    "Result identity/rate");
            if (!wavelet && !impulse) {
                const auto row = std::size_t(std::find(saved.y.begin(), saved.y.end(), 32) - saved.y.begin());
                require(row < saved.y.size(), "Tone frequency");
                for (std::size_t t = 0; t < saved.x.size(); ++t)
                    require(std::abs(std::abs(saved.values[row * saved.x.size() + t]) - 1) < 1e-10,
                            "Tone coefficient normalization/transpose");
            }
            require(saved.input.size() == std::size_t(count), "Frozen raw interval must be retained");
            const auto csvPath = directory.filePath("roundtrip.csv");
            saved.csv(csvPath);
            const auto csv = s7studio::analysis::ResultFile::open(csvPath);
            require(csv.values == saved.values && csv.valid == saved.valid, "Coefficient CSV round-trip");
            window.clearSamples();
            require(!window.hasResult(), "Clear result");
            window.poll();
            require(!window.hasResult(), "Clear must not immediately restart automatic analysis");
            window.openResult(path);
            require(window.hasResult(), "Open result");
            QFile bad(directory.filePath("bad.s7analysis"));
            require(bad.open(QIODevice::WriteOnly), "Bad fixture");
            bad.write("invalid");
            bad.close();
            bool rejected = false;
            try {
                window.openResult(bad.fileName());
            } catch (const std::exception &) {
                rejected = true;
            }
            require(rejected && window.hasResult(), "Malformed import rollback");
            if (kind == 0) {
                auto *column = window.findChild<QSpinBox *>("timeFrequency.column");
                const auto time = window.result()->x[std::size_t(column->value())];
                window.setWavelet(true);
                timer.restart();
                while (!window.result()->metadata["method"].toString().startsWith("Morlet") &&
                       window.error().isEmpty() && timer.elapsed() < 10000) {
                    window.poll();
                    app.processEvents();
                    QThread::msleep(5);
                }
                require(window.result()->metadata["method"].toString().startsWith("Morlet"),
                        "Frozen interval method switch");
                require(std::abs(window.result()->x[std::size_t(column->value())] - time) <= 1.0 / rate,
                        "Switching transform must retain cursor model time");
                auto *row = window.findChild<QSpinBox *>("timeFrequency.row");
                require(std::abs(window.result()->y[std::size_t(row->value())] - 32) < 4,
                        "Switching transform must retain cursor frequency rather than row number");
                require(!window.findChild<QComboBox *>("timeFrequency.fftSize")->isEnabled(),
                        "CWT must disable irrelevant FFT control");
                require(!window.findChild<QSpinBox *>("timeFrequency.hopSize")->isEnabled(),
                        "CWT must disable irrelevant STFT hop control");
            }
            saved.csv(directory.filePath("map.csv"));
            require(QFile::exists(directory.filePath("map.csv")), "CSV export");
        }
        {
            auto source = std::make_shared<s7studio::observation::ObservationSource>(124);
            source->channel("map/in");
            for (int n = 0; n < 8193; ++n)
                require(source->append({0, n + 1, double(n + 1) / 1024, std::sin(.1 * n)}), "Long capture");
            require(source->finish(), "Long capture finish");
            s7studio::viewers::TimeFrequencyWindow window;
            window.show();
            window.attachSource(source, {{"in", 0}});
            while (window.refreshSource()) {}
            window.poll();
            require(!window.hasResult(), "Long recordings require explicit analysis");
            require(window.findChild<QPushButton *>("timeFrequency.analyze")->isEnabled(), "Long recording primary action enabled");
            require(window.findChild<QLabel *>("timeFrequency.empty")->isVisible(), "Explain the empty map for manual analysis");
        }
        {
            auto source = std::make_shared<s7studio::observation::ObservationSource>(125);
            source->channel("map/in");
            auto append = [&](int first, int last) {
                for (int n = first; n < last; ++n)
                    require(source->append({0, n + 1, double(n + 1) / 256,
                        std::sin(2 * std::numbers::pi * 32 * n / 256)}), "Growing capture");
            };
            append(0, 512);
            s7studio::viewers::TimeFrequencyWindow window;
            window.show();
            window.attachSource(source, {{"in", 0}});
            while (window.refreshSource()) {}
            auto waitForSize = [&](std::size_t count) {
                QElapsedTimer timer; timer.start();
                while ((!window.hasResult() || window.result()->input.size() != count) &&
                       window.error().isEmpty() && timer.elapsed() < 5000) {
                    window.poll(); app.processEvents(); QThread::msleep(5);
                }
                require(window.hasResult() && window.result()->input.size() == count,
                        "Analyze / freeze must use the latest capture, not the preceding frozen input");
            };
            window.analyze();
            waitForSize(512);
            append(512, 1024);
            while (window.refreshSource()) {}
            auto *button = window.findChild<QPushButton *>("timeFrequency.analyze");
            button->click();
            require(window.hasResult() && window.result()->input.size() == 512, "Retain preceding snapshot while refreshing");
            waitForSize(1024);
            require(window.result()->metadata["last_step"].toString() == "1024", "Fresh capture provenance");
            require(source->finish(), "Growing capture finish");
            auto *fft = window.findChild<QComboBox *>("timeFrequency.fftSize");
            fft->setCurrentIndex(fft->findData(65536));
            QElapsedTimer failedJob; failedJob.start();
            while (window.error().isEmpty() && failedJob.elapsed() < 5000) {
                window.poll(); app.processEvents(); QThread::msleep(5);
            }
            require(!window.error().isEmpty() && window.hasResult() && window.result()->input.size() == 1024,
                    "Failed reanalysis must retain the last valid result");
            const auto waitForFft = [&](int size) {
                fft->setCurrentIndex(fft->findData(size));
                failedJob.restart();
                while (window.result()->metadata["window_size"].toInt() != size && failedJob.elapsed() < 5000) {
                    window.poll(); app.processEvents(); QThread::msleep(5);
                }
                require(window.error().isEmpty() && window.result()->metadata["window_size"].toInt() == size,
                        "Valid settings must recover from a failed analysis");
                waitForDisplay(window);
            };
            waitForFft(512);
            waitForFft(8);
            auto imported = *window.result();
            for (auto &value : imported.values) value *= 2;
            waitForFft(512); // Import a smaller result over an already displayed larger matrix.
            imported.input.clear();
            const auto path = directory.filePath("read-only.s7analysis");
            imported.save(path);
            auto &pool = s7studio::analysis::analysisPool();
            QSemaphore entered, release;
            bool released = false;
            const auto cleanup = qScopeGuard([&] {
                if (!released) release.release(2);
                pool.waitForDone(5000);
            });
            for (int i = 0; i < 2; ++i)
                pool.start([&] { entered.release(); release.acquire(); });
            entered.acquire(2);
            button->click();
            window.openResult(path);
            window.hide(); window.poll();
            auto *column = window.findChild<QSpinBox *>("timeFrequency.column");
            column->setValue(column->value() ? 0 : 1); // A pending smaller import has different slice dimensions.
            release.release(2); released = true;
            require(pool.waitForDone(5000), "Retired worker after import");
            window.show();
            for (int i = 0; i < 20; ++i) { window.poll(); app.processEvents(); QThread::msleep(5); }
            waitForDisplay(window);
            require(window.result()->values == imported.values && window.result()->input.empty(),
                    "Retired work must not overwrite an imported result after hiding/showing");
            require(!button->isEnabled() && !window.findChild<QComboBox *>("timeFrequency.method")->isEnabled(),
                    "Imported results without input must disable reanalysis controls");
            require(!window.findChild<QSpinBox *>("timeFrequency.hopSize")->isEnabled(),
                    "Read-only imports must disable STFT hop changes");
        }
        std::cout << "Time-frequency capture, workers, save/open and rollback passed\n";
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
