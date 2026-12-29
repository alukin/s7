// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission

#include "main_window.hpp"
#include "help_dialogs.hpp"
#include "lab_workspace.hpp"
#include "education_linear_reference.hpp"
#include "education_physics_reference.hpp"
#include "education_signals_later_reference.hpp"
#include "education_stochastic_reference.hpp"
#include "education_state_space_reference.hpp"
#include "education_estimation_reference.hpp"
#include <s7/plugin_loader.hpp>
#include <iostream>
#include "education_assets.hpp"
#include "education_signals_reference.hpp"
#include "education_lti_reference.hpp"
#include "education_spectral_reference.hpp"
#include "education_convolution_reference.hpp"
#include "education_stft_reference.hpp"
#include "education_control_reference.hpp"
#include "education_loop_reference.hpp"
#include "education_compensator_reference.hpp"
#include "education_am_reference.hpp"
#include "viewers/live_spectrum_window.hpp"
#include "viewers/waterfall_view.hpp"
#include <array>
#include <tuple>
#include <cstdint>
#include <cstring>
#include <vector>
#include "diagram_editor.hpp"
#include "diagram/diagram_scene.hpp"
#include "diagram/element_ports.hpp"
#include "element_picker_panel.hpp"
#include "element_documentation.hpp"
#include "library_element.hpp"
#include "instrument_controls.hpp"
#include "tool_panels.hpp"
#include "headless_nodes_panel.hpp"
#include "observers_panel.hpp"
#include "tool_windows.hpp"
#include "viewers/viewer_registry.hpp"
#include "scope_view_window.hpp"
#include "live_oscilloscope_window.hpp"
#include "viewers/spectrum_view.hpp"
#include "viewers/pair_analysis_view.hpp"
#include "viewers/window_inspection_panel.hpp"
#include "analysis/worker_pool.hpp"
#include "analysis/result_file.hpp"
#include <QElapsedTimer>
#include <QImage>
#include <QSemaphore>
#include <QThreadPool>
#include <QJsonDocument>
#include <QJsonArray>
#include <QClipboard>
#include <QtGraphs/QLineSeries>
#include <QQuickItem>
#include "phase_portrait_view_window.hpp"
#include "phase_trajectory_3d_view_window.hpp"
#include "viewers/viewer_manager.hpp"
#include "viewers/surface_window.hpp"
#include "viewers/response_window.hpp"
#include "viewers/time_frequency_window.hpp"
#include "viewers/surface_plot.hpp"
#include "viewers/sweep_window.hpp"
#include <s7/builtin_element_registry.hpp>
#include <s7/sweep_results.hpp>
#include <sstream>
#include <filesystem>
#include <fstream>
#include <s7/runtime_service.hpp>
#include <QtTest>
#include <QAction>
#include <QDialogButtonBox>
#include <QDesktopServices>
#include <QDockWidget>
#include <QFileDialog>
#include <QGraphicsView>
#include <QLineEdit>
#include <QMessageBox>
#include <QAbstractButton>
#include <QPointer>
#include <QMenuBar>
#include <QOpenGLContext>
#include <QOffscreenSurface>
#include <QPlainTextEdit>
#include <QPrintPreviewWidget>
#include <QPushButton>
#include <QRegularExpression>
#include <QStatusBar>
#include <QQuickWidget>
#include <QSettings>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QDial>
#include <QSlider>
#include <QProgressBar>
#include <QScrollArea>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QTabWidget>
#include <QLabel>
#include <QComboBox>
#include <QRadioButton>
#include <QCheckBox>
#include "parameter_editor.hpp"
#include "schema_tabs.hpp"
#include "ui_icons.hpp"
#include "viewers/line_plot_view.hpp"
#include "tool_panels.hpp"
#include <QAccessible>
#include <QMenu>
#include <QToolBar>
#include <QToolButton>
#include <QToolTip>
#include <QWheelEvent>
#include <QDirIterator>
#include <QScopeGuard>
#include <QTextStream>
#include <QTextBrowser>
#include <QTextBlock>
#include <QTextCursor>
#include <QListWidget>
#include <QScrollBar>
#include <QScreen>
#include <QSplitter>
#include <QContextMenuEvent>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDragLeaveEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QProcess>
#include <QStandardPaths>
#include <QUndoStack>
#include <functional>
#include <memory>
#include <atomic>
#include <thread>
#include <chrono>
#include <cmath>
#include <complex>
#include <limits>

// A whole finished recording. ObservationSource::read returns at most 16384
// samples per call, so a single read silently truncates larger recordings.
static auto readRecording(const s7studio::observation::ObservationSource& source) -> s7studio::observation::Page
{
    s7studio::observation::Page all;
    const auto total = source.status().samples;
    while (all.next < total) {
        auto page = source.read(all.next, 4096);
        if (!page.error.isEmpty() || page.next == all.next) { all.error = page.error.isEmpty() ? QStringLiteral("recording read made no progress") : page.error; return all; }
        all.samples += page.samples; all.next = page.next;
    }
    return all;
}

class BrowserUrlCapture : public QObject {
    Q_OBJECT
public:
    QList<QUrl> urls;
public slots:
    void open(const QUrl& url) { urls.push_back(url); }
};

class TestWindow : public s7studio::MainWindow {
public:
    TestWindow() : MainWindow(nullptr, false) {}
    using MainWindow::currentDocument;
    using MainWindow::documentModified;
};

class Workflows : public QObject {
    Q_OBJECT
    QTemporaryDir temporary_;
    std::unique_ptr<TestWindow> window_;
    QString artifacts_;
    bool graphicsAvailable_ = false;

    static QQuickItem* visualItem(QQuickItem* root, const QString& name) {
        if (root->objectName() == name) return root;
        // Repeater delegates have visual parents which need not be their
        // QObject ownership parents.
        for (auto* child : root->childItems()) if (auto* found = visualItem(child, name)) return found;
        return nullptr;
    }

    static void capture(QWidget* widget, const QString& name, bool retainArtifact = false) {
        auto directory = qEnvironmentVariable("S7_USABILITY_CAPTURE_DIR");
        if (directory.isEmpty() && retainArtifact) directory = qEnvironmentVariable("S7_GUI_ARTIFACT_DIR");
        if (directory.isEmpty()) return;
        QDir{}.mkpath(directory);
        QTest::qWait(150);
        QVERIFY(widget->grab().save(directory + '/' + name + ".png"));
    }
    // Live views compute frames and axis ranges asynchronously, so one hover
    // can land before the data or range it targets. Hover again until done()
    // holds, recomputing the target and nudging by a pixel so each attempt is
    // a pointer move the plot reacts to.
    template <typename Target, typename Done>
    static bool hoverUntil(QWidget* widget, Target target, Done done, int timeout_ms = 5000) {
        QElapsedTimer timer; timer.start();
        for (int nudge = 0; timer.elapsed() < timeout_ms; nudge ^= 1) {
            QTest::mouseMove(widget, target() + QPoint(nudge, 0));
            QTest::qWait(50);
            if (done()) return true;
        }
        return false;
    }
    QAction* action(const char* name) { return window_->findChild<QAction*>(QString::fromLatin1(name)); }
    s7studio::diagram::DiagramEditor* editor() { return window_->findChild<s7studio::diagram::DiagramEditor*>(); }
    s7studio::diagram::DiagramScene* scene() { return editor()->scene(); }
    QTreeWidgetItem* libraryItem(QTreeWidget* tree, const QString& type) {
        for (int i = 0; i < tree->topLevelItemCount(); ++i)
            for (int j = 0; j < tree->topLevelItem(i)->childCount(); ++j) {
                auto* item = tree->topLevelItem(i)->child(j);
                if (item->data(0, Qt::UserRole).toString() == type) return item;
            }
        return nullptr;
    }
    // XTest events exercise Qt's native QDrag/XDND path, including its nested
    // event loop. Coordinates come from current widgets, never the desktop.
    bool nativeLibraryDrag(QTreeWidget* tree, QTreeWidgetItem* item, const QPoint destination, bool cancel = false) {
        tree->setCurrentItem(item); tree->scrollToItem(item);
        QCoreApplication::processEvents();
        const auto logicalStart = tree->viewport()->mapToGlobal(tree->visualItemRect(item).center());
        const auto logicalThreshold = logicalStart - QPoint(std::max(24, QApplication::startDragDistance()*2), 0);
        // The wrapper's single Xvfb screen starts at (0,0). XTest positions
        // are physical pixels; Qt widget/global coordinates are logical.
        const auto pixels = [&](QPoint point) { return (QPointF(point)*window_->devicePixelRatioF()).toPoint(); };
        const auto start = pixels(logicalStart), threshold = pixels(logicalThreshold), end = pixels(destination);
        QStringList commands{"mousemove", QString::number(start.x()), QString::number(start.y()), "mousedown", "1", "sleep", "0.08",
            "mousemove", QString::number(threshold.x()), QString::number(threshold.y()), "sleep", "0.12",
            "mousemove", QString::number(end.x()), QString::number(end.y()), "sleep", "0.2"};
        if (cancel) commands << "key" << "Escape";
        commands << "mouseup" << "1";
        QProcess driver;
        QSignalSpy done(&driver, &QProcess::finished);
        driver.start(QStandardPaths::findExecutable("xdotool"), commands);
        if (!driver.waitForStarted(2000)) return false;
        QElapsedTimer clock; clock.start();
        while (done.empty() && clock.elapsed() < 5000) QTest::qWait(10);
        return !done.empty() && driver.exitStatus() == QProcess::NormalExit && driver.exitCode() == 0;
    }

    bool modalWorkflow(const std::function<void()>& trigger, const std::function<bool(QDialog*)>& handle) {
        bool handled = false;
        QTimer driver;
        driver.setInterval(10);
        connect(&driver, &QTimer::timeout, this, [&] {
            if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
                driver.stop();
                handled = handle(dialog);
                if (!handled) dialog->reject();
            }
        });
        QTimer watchdog;
        watchdog.setSingleShot(true);
        connect(&watchdog, &QTimer::timeout, this, [&] {
            qWarning("Modal workflow watchdog expired");
            if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget())) dialog->reject();
        });
        driver.start(); watchdog.start(10000);
        trigger();
        return handled;
    }
    bool dialogAction(const char* name, const std::function<bool(QDialog*)>& handle) {
        auto* command = action(name);
        return command && command->isEnabled() && modalWorkflow([command] { command->trigger(); }, handle);
    }
    static bool selectFile(QDialog* dialog, const QString& path) {
        auto* file = qobject_cast<QFileDialog*>(dialog);
        if (!file) return false;
        file->setDirectory(QFileInfo(path).absolutePath());
        file->selectFile(QFileInfo(path).fileName());
        auto* filename = file->findChild<QLineEdit*>("fileNameEdit");
        if (!filename) return false;
        filename->setText(path);
        QTimer::singleShot(0, file, [file] { QMetaObject::invokeMethod(file, "accept", Qt::DirectConnection); });
        return true;
    }
    bool fileAction(const char* name, const QString& path) {
        return dialogAction(name, [path](QDialog* dialog) { return selectFile(dialog, path); });
    }
    // Answers successive modal dialogs in order; returns how many were answered.
    int modalSequence(const std::function<void()>& trigger, const std::vector<std::function<bool(QDialog*)>>& handlers) {
        int handled = 0;
        QPointer<QDialog> last;
        QTimer driver;
        driver.setInterval(10);
        connect(&driver, &QTimer::timeout, this, [&] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog || dialog == last) return;
            last = dialog;
            if (handled < int(handlers.size()) && handlers[std::size_t(handled)](dialog)) ++handled;
            else dialog->reject();
        });
        QTimer watchdog;
        watchdog.setSingleShot(true);
        connect(&watchdog, &QTimer::timeout, this, [&] {
            qWarning("Modal sequence watchdog expired");
            if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget())) dialog->reject();
        });
        driver.start(); watchdog.start(10000);
        trigger();
        return handled;
    }
    static std::function<bool(QDialog*)> clickButton(const char* objectName) {
        return [objectName](QDialog* dialog) {
            auto* button = dialog->findChild<QAbstractButton*>(QString::fromLatin1(objectName));
            if (!button) return false;
            QTest::mouseClick(button, Qt::LeftButton);
            return true;
        };
    }
    static std::function<bool(QDialog*)> clickStandard(QMessageBox::StandardButton which) {
        return [which](QDialog* dialog) {
            auto* box = qobject_cast<QMessageBox*>(dialog);
            if (!box || !box->button(which)) return false;
            QTest::mouseClick(box->button(which), Qt::LeftButton);
            return true;
        };
    }
    // Studio runs a saved diagram in its own folder, so a lab test opens a
    // copy beside the inputs it placed in the current (temporary) directory.
    bool openInWork(const QDir& lab, const QString& name) {
        const auto copy = QDir::current().filePath(name);
        QFile::remove(copy);
        if (!QFile::copy(lab.filePath(name), copy)) return false;
        QFile::setPermissions(copy, QFile::permissions(copy) | QFileDevice::WriteOwner);
        return fileAction("action.open", copy);
    }
    bool startRun() {
        auto* run = action("action.run");
        if (!run || !run->isEnabled()) return false;
        return !modalWorkflow([run] { run->trigger(); }, [](QDialog* dialog) {
            dialog->reject();
            return true;
        });
    }
    bool configureAndRun(const std::function<bool(QDialog*)>& handle) {
        return dialogAction("action.runConfiguration", handle) && startRun();
    }
    bool configureAndRun(double seconds, double frequencyHz = 1000) {
        return configureDuration(seconds, frequencyHz) && startRun();
    }
    bool configureDuration(double seconds, double frequencyHz = 1000) {
        return dialogAction("action.runConfiguration", [seconds, frequencyHz](QDialog* dialog) {
            auto* duration = dialog->findChild<QDoubleSpinBox*>("run.duration");
            auto* frequency = dialog->findChild<QDoubleSpinBox*>("run.frequency");
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (!duration || !frequency || !buttons) return false;
            duration->setValue(seconds);
            frequency->setValue(frequencyHz);
            capture(dialog, "run-configuration");
            QTest::mouseClick(buttons->button(QDialogButtonBox::Ok), Qt::LeftButton);
            return true;
        });
    }
    void activateMenu(const char* menuName, QAction* command) {
        auto* menu = window_->findChild<QMenu*>(QString::fromLatin1(menuName));
        QVERIFY(menu && command);
        window_->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        QTest::mouseClick(window_->menuBar(), Qt::LeftButton, Qt::NoModifier,
            window_->menuBar()->actionGeometry(menu->menuAction()).center());
        QTRY_VERIFY(menu->isVisible());
        menu->setActiveAction(command);
        QTest::keyClick(menu, Qt::Key_Return);
    }
    using TeachingBindings=QMap<QString,std::tuple<std::string,std::size_t,QString>>;
    using TeachingScopes=QMap<QString,QPointer<s7studio::ui::ScopeViewWindow>>;
    void openTeachingGuide(const QString& lab,const QString& slug) {
        auto* view=editor()->findChild<QGraphicsView*>();QVERIFY(view);const auto frames=scene()->textFrames();QCOMPARE(frames.size(),std::size_t(1));
        const auto frame=frames.front();QSet<QString> links;QPoint point(-1,-1);
        for(int y=8;y<frame->height()-8;y+=3) for(int x=10;x<frame->width()-10;x+=3) {
            const auto url=frame->linkAt(QPointF(x,y));if(!url.isEmpty()) links.insert(url.toString());
            if(url.path().contains("/labs/") && point.x()<0) point=view->mapFromScene(frame->mapToScene(QPointF(x+2,y+2)));
        }
        QCOMPARE(links.size(),qsizetype(3));QVERIFY(view->viewport()->rect().contains(point));QTest::mouseClick(view->viewport(),Qt::LeftButton,{},point);
        auto* help=window_->findChild<QDialog*>("dialog.help");QVERIFY(help && help->isVisible());
        auto* browser=help->findChild<QTextBrowser*>("help.browser");QVERIFY(browser && browser->source().path().contains(slug));
        QVERIFY(browser->toPlainText().contains("Predict",Qt::CaseInsensitive));capture(help,lab+"-student-guide",true);help->close();capture(window_.get(),lab+"-diagram",true);
    }
    void openTeachingScopes(const QStringList& ids,TeachingScopes& scopes) {
        scopes.clear();auto* manager=window_->findChild<s7studio::viewers::ViewerManager*>();QVERIFY(manager);
        for(const auto& id:ids) {
            auto* scope=dynamic_cast<s7studio::ui::ScopeViewWindow*>(manager->openObserver("Scope",id));QVERIFY(scope);scopes[id]=scope;
        }
    }
    void runTeachingProfile(double seconds,double rate) {
        auto* runner=window_->findChild<s7studio::LocalSchemaRunner*>();QVERIFY(runner);QSignalSpy complete(runner,&s7studio::LocalSchemaRunner::runCompleted);
        QVERIFY(configureAndRun([&](QDialog* dialog) {
            auto* duration=dialog->findChild<QDoubleSpinBox*>("run.duration");auto* frequency=dialog->findChild<QDoubleSpinBox*>("run.frequency");
            auto* buttons=dialog->findChild<QDialogButtonBox*>();if(!duration || !frequency || !buttons || duration->value()!=seconds || frequency->value()!=rate) return false;
            QTest::mouseClick(buttons->button(QDialogButtonBox::Ok),Qt::LeftButton);return true;
        }));
        QTRY_VERIFY_WITH_TIMEOUT(!complete.empty(),10000);QVERIFY2(complete.last()[0].toBool(),qPrintable(complete.last()[1].toString()));
        QCOMPARE(runner->completedTicks(),long(seconds*rate));
    }
    void checkTeachingCapture(const TeachingBindings& bindings,const std::function<double(const std::string&,std::size_t,int)>& expected,
                              int count,double rate,const TeachingScopes& scopes,const QString& stem,double displayEnd=0) {
        auto* runner=window_->findChild<s7studio::LocalSchemaRunner*>();QVERIFY(runner);
        const auto source=runner->recordedSource();QVERIFY(source && source->status().finished && !source->status().incomplete());
        const auto config=runner->activeConfiguration();QVERIFY(config);QCOMPARE(config->probes.size(),std::size_t(bindings.size()));
        for(const auto& probe:config->probes) {
            const auto name=QString::fromStdString(probe.name);QVERIFY(bindings.contains(name));
            const auto& [element,port,unit]=bindings[name];QCOMPARE(probe.element,element);QCOMPARE(probe.port,port);QCOMPARE(QString::fromStdString(probe.unit),unit);
        }
        const auto channels=source->channels();QCOMPARE(channels.size(),bindings.size());
        QMap<s7studio::observation::ChannelId,int> counts;std::uint64_t cursor=0;
        while(true) {
            const auto page=source->read(cursor,4096);QVERIFY(page.error.isEmpty());if(page.samples.isEmpty()) break;
            for(const auto& sample:page.samples) {
                QString name;for(const auto& c:channels) if(c.id==sample.channel) name=c.name;QVERIFY(bindings.contains(name));
                const auto& [id,port,unit]=bindings[name];(void)unit;QCOMPARE(sample.step,qint64(++counts[sample.channel]));
                QVERIFY(std::abs(sample.timeSeconds-sample.step/rate)<1e-12);
                const auto value=expected(id,port,int(sample.step)-1);QVERIFY(std::abs(sample.value-value)<1e-10*std::max(1.,std::abs(value)));
            }
            QVERIFY(page.next>cursor);cursor=page.next;
        }
        QCOMPARE(counts.size(),channels.size());for(auto n:counts) QCOMPARE(n,count);
        for(auto it=scopes.cbegin();it!=scopes.cend();++it) {
            auto* scope=it.value().data();QVERIFY(scope);scope->show();scope->resize(1100,750);
            QTRY_VERIFY(scope->source() && scope->source()->status().finished);while(scope->refreshSource()) {}
            int size=0;QStringList units;
            for(auto b=bindings.cbegin();b!=bindings.cend();++b) if(b.key().startsWith(it.key()+"/")) {++size;if(!units.contains(std::get<2>(b.value()))) units.append(std::get<2>(b.value()));}
            QCOMPARE(units.size(),qsizetype(1));QTRY_COMPARE(scope->recording().series().size(),qsizetype(size));
            for(auto s=scope->recording().series().cbegin();s!=scope->recording().series().cend();++s) {
                QVERIFY(!s->isComparison());QCOMPARE(s->receivedSamples,std::uint64_t(count));
                const auto key=it.key()+"/"+s->channelName;QVERIFY(bindings.contains(key));const auto& [id,port,unit]=bindings[key];
                QCOMPARE(s->channelUnit,unit);QCOMPARE(s->time.size(),qsizetype(count));QCOMPARE(s->value.size(),qsizetype(count));
                for(int n=0;n<count;++n) {
                    QVERIFY(std::abs(s->time[n]-(n+1)/rate)<1e-12);const auto value=expected(id,port,n);
                    QVERIFY(std::abs(s->value[n]-value)<1e-10*std::max(1.,std::abs(value)));
                }
                auto* line=scope->plottedSeries(s.key());QVERIFY(line);QTRY_VERIFY(!line->points().empty());QTRY_COMPARE(line->points().back().x(),count/rate);
                QCOMPARE(line->name(),s->displayName());QVERIFY(line->isVisible());const auto points=line->points();
                QCOMPARE(points.front().x(),1/rate);QVERIFY(points.size()<=count);double previous=0,lo=points.front().y(),hi=lo;
                for(const auto& point:points) {
                    const int n=int(std::llround(point.x()*rate))-1;QVERIFY(n>=0 && n<count);QVERIFY(point.x()>previous);previous=point.x();
                    QCOMPARE(point.x(),s->time[n]);QCOMPARE(point.y(),s->value[n]);lo=std::min(lo,point.y());hi=std::max(hi,point.y());
                }
                QCOMPARE(lo,*std::min_element(s->value.cbegin(),s->value.cend()));QCOMPARE(hi,*std::max_element(s->value.cbegin(),s->value.cend()));
            }
            QCOMPARE(scope->plotView()->xTitle(),QString("model time (s)"));QCOMPARE(scope->plotView()->yTitle(),"value ("+units.front()+")");
            QCOMPARE(scope->plotView()->xMin(),0.);QCOMPARE(scope->plotView()->xMax(),config->requestedDurationSeconds.value_or(count/rate));
            if(displayEnd>0) {
                QCheckBox* full=nullptr;for(auto* box:scope->findChildren<QCheckBox*>()) if(box->text()=="Fit full run") full=box;
                QVERIFY(full);full->setChecked(false);scope->plotView()->setXRange(0,displayEnd);
            }
            capture(scope,stem+"-"+it.key(),true);scope->hide();
        }
    }
    void editTeachingNumber(const std::string& id,const QString& parameter,double value) {
        window_->raise();window_->activateWindow();QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        auto* view=editor()->findChild<QGraphicsView*>();QVERIFY(view);auto node=scene()->elementNode(id);QVERIFY(node);editor()->showItem(node.get());view->setFocus();
        QVERIFY(modalWorkflow([&] {QTest::keyClick(view->viewport(),Qt::Key_F4);},[&](QDialog* dialog) {
            auto* field=dialog->findChild<QLineEdit*>("control."+parameter);auto* buttons=dialog->findChild<QDialogButtonBox*>();
            if(!field || !buttons) return false;field->setText(QString::number(value,'g',17));QTest::mouseClick(buttons->button(QDialogButtonBox::Ok),Qt::LeftButton);return true;
        }));
    }
    struct ControlWave {
        QString name, unit;
        double offset, amplitude, hz;
    };
    struct ModulationProfile {
        int setting;
        QString label;
        ControlWave waves[2];
    };
    void checkAudioModulation(const QString& labId, const std::string& control, const QString& parameter,
                              std::initializer_list<ModulationProfile> profiles) {
        const QDir lab(QStringLiteral(S7_GUI_EDUCATION_DIR "/../mit-audio/") + labId);
        QTemporaryDir work;
        QVERIFY(work.isValid());
        const auto previous = QDir::currentPath();
        const auto restore = qScopeGuard([&] { QDir::setCurrent(previous); });
        QVERIFY(QDir::setCurrent(work.path()));
        QVERIFY(QFile::copy(lab.filePath("input.wav"), "input.wav"));
        QVERIFY(openInWork(lab, "effects.s7diagram"));
        for (const auto& profile : profiles) {
            if (&profile != profiles.begin()) {
                editTeachingNumber(control, parameter, profile.setting);
                QVERIFY(!QTest::currentTestFailed());
                const auto edited = work.filePath("edited.s7diagram");
                QVERIFY(fileAction("action.saveAs", edited));
                QVERIFY(fileAction("action.open", edited));
            }
            TeachingScopes scopes;
            openTeachingScopes({"scope"}, scopes);
            QVERIFY(!QTest::currentTestFailed());
            runTeachingProfile(.25, 48000);
            QVERIFY(!QTest::currentTestFailed());
            auto* scope = scopes.value("scope").data();
            QTRY_VERIFY(scope->source() && scope->source()->status().finished);
            while (scope->refreshSource()) {}
            const auto& traces = scope->recording().series();
            QCOMPARE(traces.size(), 2);
            for (const auto& wave : profile.waves) {
                const auto trace = std::ranges::find_if(traces, [&](const auto& t) { return t.channelName == wave.name; });
                QVERIFY(trace != traces.end());
                QCOMPARE(trace->channelUnit, wave.unit);
                QCOMPARE(trace->value.size(), 12000);
                for (int n = 0; n < 12000; ++n) {
                    const double phase = 2 * std::numbers::pi * wave.hz * n / 48000;
                    const double expected = wave.offset + wave.amplitude * std::sin(phase);
                    QVERIFY(std::abs(trace->value[n] - expected) < 1e-8);
                }
            }
            QProcess oracle;
            oracle.setProcessChannelMode(QProcess::MergedChannels);
            oracle.start(QStringLiteral(S7_GUI_PYTHON), {"-B", lab.filePath("check_effects.py"),
                "--check-output", work.filePath("output.wav"), QString::number(profile.setting)});
            QVERIFY(oracle.waitForFinished(10000));
            QVERIFY2(oracle.exitStatus() == QProcess::NormalExit && oracle.exitCode() == 0, oracle.readAll().constData());
            capture(scope, profile.label, true);
        }
    }
    template<class Reference>
    void checkAudioDynamics(const QString& diagram, const QString& oracleFile,
                           const std::string& element, const QString& parameter,
                           double original, double edited, Reference reference) {
        const QDir lab(QStringLiteral(S7_GUI_EDUCATION_DIR "/../mit-audio/AU07"));
        QTemporaryDir work;
        QVERIFY(work.isValid());
        const auto originalDir = QDir::currentPath();
        const auto restore = qScopeGuard([&] { QDir::setCurrent(originalDir); });
        QVERIFY(QFile::copy(lab.filePath("tone.wav"), work.filePath("tone.wav")));
        QVERIFY(QDir::setCurrent(work.path()));
        QVERIFY(openInWork(lab, diagram));
        TeachingScopes scopes;
        openTeachingScopes({"scope"}, scopes);
        QVERIFY(!QTest::currentTestFailed());
        auto* scope = scopes.value("scope").data();
        auto* runner = window_->findChild<s7studio::LocalSchemaRunner*>();
        QVERIFY(runner);

        for (const double setting : {original, edited}) {
            if (setting == edited) {
                editTeachingNumber(element, parameter, setting);
                QVERIFY(!QTest::currentTestFailed());
            }
            runTeachingProfile(.03, 48000);
            QVERIFY(!QTest::currentTestFailed());
            QTRY_VERIFY(scope->source() && scope->source() == runner->recordedSource() && scope->source()->status().finished);
            while (scope->refreshSource()) {}
            QSet<QString> channels;
            for (const auto& series : scope->recording().series()) {
                channels.insert(series.channelName);
                QCOMPARE(series.value.size(), 1440);
                QCOMPARE(series.time.size(), 1440);
                QCOMPARE(series.channelUnit, series.channelName == "gain" ? QString("1") : QString("FS"));
                for (int n = 0; n < 1440; ++n) {
                    const auto [envelope, gain, output] = reference(n, setting);
                    const double expected = series.channelName == "envelope" ? envelope
                                          : series.channelName == "gain" ? gain : output;
                    QVERIFY(std::abs(series.value[n] - expected) < 1e-12);
                    QVERIFY(std::abs(series.time[n] - (n + 1) / 48000.0) < 1e-12);
                }
            }
            QCOMPARE(channels, (QSet<QString>{"envelope", "gain", "output"}));
            QProcess oracle;
            oracle.setProcessChannelMode(QProcess::MergedChannels);
            oracle.start(QStringLiteral(S7_GUI_PYTHON),
                {QStringLiteral("-B"), lab.filePath("../../../s7io/tests/" + oracleFile),
                 QStringLiteral("--check-output"), work.filePath("output.wav"), QString::number(setting)});
            QVERIFY(oracle.waitForFinished(10000));
            QVERIFY2(oracle.exitStatus() == QProcess::NormalExit && oracle.exitCode() == 0,
                     oracle.readAll().constData());
        }
    }
    template<class Check>
    void checkRadioDetector(const QString& labId, const std::string& element, const QString& parameter,
                            double original, double changed, Check check) {
        const QDir lab(QStringLiteral(S7_GUI_EDUCATION_DIR "/../mit-sdr/") + labId);
        QTemporaryDir work;
        QVERIFY(work.isValid());
        const auto originalDir = QDir::currentPath();
        const auto restore = qScopeGuard([&] { QDir::setCurrent(originalDir); });
        QVERIFY(QDir::setCurrent(work.path()));
        if (QFileInfo::exists(lab.filePath("symbols.wav")))
            QVERIFY(QFile::copy(lab.filePath("symbols.wav"), work.filePath("symbols.wav")));
#if S7_GUI_HAS_RADIO
        QVERIFY(openInWork(lab, "modulate.s7diagram"));
        runTeachingProfile(.016, 48000);
        QVERIFY(!QTest::currentTestFailed());
        QVERIFY(QFile::rename("generated.wav", "carrier.wav"));
#else
        QVERIFY(QFile::copy(lab.filePath("carrier.wav"), work.filePath("carrier.wav")));
#endif
        QVERIFY(openInWork(lab, "detect.s7diagram"));
        auto* runner = window_->findChild<s7studio::LocalSchemaRunner*>();
        QVERIFY(runner);
        for (double setting : {original, changed}) {
            if (setting != original) {
                editTeachingNumber(element, parameter, setting);
                QVERIFY(!QTest::currentTestFailed());
                const auto edited = work.filePath("edited.s7diagram");
                QVERIFY(fileAction("action.saveAs", edited));
                QVERIFY(fileAction("action.open", edited));
            }
            TeachingScopes scopes;
            openTeachingScopes({"scope"}, scopes);
            QVERIFY(!QTest::currentTestFailed());
            auto* scope = scopes.value("scope").data();
            runTeachingProfile(.016, 48000);
            QVERIFY(!QTest::currentTestFailed());
            QTRY_VERIFY(scope->source() && scope->source() == runner->recordedSource() && scope->source()->status().finished);
            while (scope->refreshSource()) {}
            QCOMPARE(scope->recording().series().size(), 2);
            for (const auto& trace : scope->recording().series()) check(trace, setting);
            QVERIFY(!QTest::currentTestFailed());
            capture(scope, labId + (setting == original ? "-baseline" : "-edited"), true);
        }
    }
private slots:
    void initTestCase() {
        QVERIFY(temporary_.isValid());
        artifacts_ = qEnvironmentVariable("S7_GUI_ARTIFACT_DIR", temporary_.path());
        QDir{}.mkpath(artifacts_);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temporary_.path());
        // Lab copies opened from Help never go to the real Documents folder.
        qputenv("S7_LABS_DIR", temporary_.filePath("S7 Labs").toUtf8());
        s7::register_builtin_elements(s7::ElementRegistry::instance());
        QOpenGLContext context;
        if (context.create()) {
            QOffscreenSurface surface;
            surface.setFormat(context.format()); surface.create();
            graphicsAvailable_ = surface.isValid() && context.makeCurrent(&surface);
            if (graphicsAvailable_) context.doneCurrent();
        }
        qInfo() << "Qt" << qVersion() << "platform" << QGuiApplication::platformName()
                << "display" << qEnvironmentVariable("DISPLAY");
    }
    void init() {
        QSettings{}.clear();
        QDir(temporary_.filePath("S7 Labs")).removeRecursively();
        window_ = std::make_unique<TestWindow>();
        window_->resize(qEnvironmentVariableIsSet("S7_README_SCREENSHOTS") ? QSize(2048, 1152) : QSize(1100, 750));
        window_->show();
        QVERIFY(QTest::qWaitForWindowExposed(window_.get()));
    }
    void cleanup() {
        if (QTest::currentTestFailed() && window_) {
            const auto base = artifacts_ + '/' + QString::fromLatin1(QTest::currentTestFunction())
                + '-' + QString::fromLatin1(QTest::currentDataTag() ? QTest::currentDataTag() : "default");
            window_->grab().save(base + "-studio.png");
            QFile objects(base + "-objects.txt");
            if (objects.open(QIODevice::WriteOnly | QIODevice::Text)) {
                QTextStream text(&objects);
                std::function<void(QObject*, int)> dump = [&](QObject* object, int depth) {
                    text << QString(depth * 2, ' ') << object->metaObject()->className()
                         << " name=" << object->objectName();
                    if (auto* widget = qobject_cast<QWidget*>(object))
                        text << " visible=" << widget->isVisible() << " enabled=" << widget->isEnabled();
                    text << '\n';
                    for (auto* child : object->children()) dump(child, depth + 1);
                };
                dump(window_.get(), 0);
            }
            int n = 0;
            for (auto* widget : QApplication::topLevelWidgets()) {
                if (widget->isVisible()) widget->grab().save(base + QString("-window-%1.png").arg(n++));
                for (auto* quick : widget->findChildren<QQuickWidget*>())
                    quick->grabFramebuffer().save(base + QString("-quick-%1.png").arg(n++));
            }
            QFile document(base + "-document.json");
            if (document.open(QIODevice::WriteOnly)) document.write(QByteArray::fromStdString(boost::json::serialize(window_->currentDocument())));
        }
        window_.reset();
    }
    void helpAndAbout() {
        const auto before = window_->currentDocument();
        QVERIFY(action("action.help"));
        QVERIFY(action("action.about"));
        QCOMPARE(action("action.help")->shortcut(), QKeySequence(QKeySequence::HelpContents));
        window_->raise(); window_->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        auto* view = editor()->findChild<QGraphicsView*>();
        QVERIFY(view); view->setFocus();
        QTest::keyClick(view->viewport(), Qt::Key_F1);
        QTRY_VERIFY(window_->findChild<QDialog*>("dialog.help"));
        auto* help = window_->findChild<QDialog*>("dialog.help");
        QTRY_VERIFY(help && help->isVisible());
        auto* browser = help->findChild<QTextBrowser*>("help.browser");
        auto* search = help->findChild<QLineEdit*>("help.search");
        auto* contents = help->findChild<QListWidget*>("help.contents");
        QVERIFY(browser && search && contents);
        QCOMPARE(contents->findItems(QStringLiteral("Live oscilloscope"), Qt::MatchExactly).size(), 1);
        QVERIFY(browser->toPlainText().contains("First simulation"));
        for (int i = 0; i < contents->count(); ++i) {
            contents->setCurrentRow(i);
            QVERIFY2(browser->toPlainText().size() > 100, qPrintable(contents->item(i)->text()));
        }
        search->setText("backpressure");
        int matches = 0;
        for (int i = 0; i < contents->count(); ++i) matches += !contents->item(i)->isHidden();
        QVERIFY(matches > 0 && matches < contents->count());
        search->setText("no-help-topic-matches-this-string");
        for (int i = 0; i < contents->count(); ++i) QVERIFY(contents->item(i)->isHidden());
        search->clear();
        search->setText("Siebert");
        matches = 0;
        for (int i = 0; i < contents->count(); ++i) matches += !contents->item(i)->isHidden();
        QVERIFY(matches >= 2);
        search->clear();
        const auto sweepTopics = contents->findItems("Sweep runs", Qt::MatchExactly);
        QCOMPARE(sweepTopics.size(), 1);
        contents->setCurrentItem(sweepTopics.front());
        QCOMPARE(browser->source(), QUrl(QString::fromLatin1(s7studio::sweepGuidePath)));
        QVERIFY(browser->toPlainText().contains("Visual presets in labs and examples"));
        const auto integratorTopics = contents->findItems("Choosing an integrator", Qt::MatchExactly);
        QCOMPARE(integratorTopics.size(), 1);
        contents->setCurrentItem(integratorTopics.front());
        QCOMPARE(browser->source(), QUrl(QString::fromLatin1(s7studio::integratorGuidePath)));
        if (qEnvironmentVariableIsSet("S7_README_SCREENSHOTS")) help->resize(1120, 1100);
        QVERIFY(browser->toPlainText().contains("BackwardEulerIntegrator"));
        QVERIFY2(browser->toPlainText().contains("frequency warping", Qt::CaseInsensitive),
                 qPrintable(browser->toPlainText().right(4000)));
        capture(help, "integrators", true);
        const auto mapping = browser->document()->find("Exact sampling and numerical s-to-z maps");
        QVERIFY(!mapping.isNull());
        auto position = mapping; position.clearSelection();
        browser->setTextCursor(position);
        browser->ensureCursorVisible();
        browser->verticalScrollBar()->setValue(browser->verticalScrollBar()->value() + browser->cursorRect().top() - 12);
        capture(help, "integrator-mappings", true);
        QVERIFY(QMetaObject::invokeMethod(browser, "anchorClicked", Qt::DirectConnection,
            Q_ARG(QUrl, QUrl("INTEGRATOR_REFERENCES.md"))));
        QVERIFY(browser->toPlainText().contains("Problem 8.7"));
        for (const auto* name : {"euler_delay_realizations", "integrator_mappings", "integrator_oscillators",
                                 "basic_symbols", "basic_symbols_compact"}) {
            QImage image(QStringLiteral(":/s7studio/help/docs/images/%1.png").arg(QString::fromUtf8(name)));
            QVERIFY2(!image.isNull(), name);
        }
        for (int i = 0; i < contents->count(); ++i)
            if (contents->item(i)->text() == "Basic block symbols") contents->setCurrentRow(i);
        browser->setSource(QUrl("qrc:/s7studio/help/docs/DIAGRAM_SYMBOLS.md"), QTextDocument::MarkdownResource);
        QVERIFY(browser->toPlainText().contains("current input"));
        QVERIFY(browser->toPlainText().contains("R/(1−R)"));
        QVERIFY(browser->toPlainText().contains("Editing the blocks"));
        capture(help, "basic-symbols", true);
        browser->setSource(QUrl("qrc:/s7studio/help/docs/STUDIO_USER_GUIDE.md"), QTextDocument::MarkdownResource);
        QVERIFY(QMetaObject::invokeMethod(browser, "anchorClicked", Qt::DirectConnection,
            Q_ARG(QUrl, QUrl("qrc:/s7studio/help/docs/SCOPE_RESULTS.md"))));
        QVERIFY(browser->toPlainText().contains("Saving and comparing Scope results"));
        browser->backward();
        QVERIFY(browser->toPlainText().contains("First simulation"));
        QVERIFY(QMetaObject::invokeMethod(browser, "anchorClicked", Qt::DirectConnection,
            Q_ARG(QUrl, QUrl("qrc:/s7studio/help/docs/LIVE_OSCILLOSCOPE_PROTOTYPE.md"))));
        QVERIFY(browser->toPlainText().contains("Raw samples / channel"));
        QVERIFY(browser->toPlainText().contains("fm_frequency_detection.s7diagram"));
        QVERIFY(QMetaObject::invokeMethod(browser, "anchorClicked", Qt::DirectConnection,
            Q_ARG(QUrl, QUrl("STUDIO_SPECTRUM.md"))));
        QVERIFY(browser->toPlainText().contains("Windows and normalization"));
        QVERIFY(QMetaObject::invokeMethod(browser, "anchorClicked", Qt::DirectConnection,
            Q_ARG(QUrl, QUrl("STUDIO_PAIR_ANALYSIS.md"))));
        QVERIFY(browser->toPlainText().contains("positive lag means B occurs later than A"));
        capture(help, "help");
        help->close();
        action("action.help")->trigger();
        QCOMPARE(window_->findChildren<QDialog*>("dialog.help").size(), 1);
        QVERIFY(help->isVisible());
        help->close();
        action("action.about")->trigger();
        auto* about = window_->findChild<QDialog*>("dialog.about");
        QVERIFY(about && about->isVisible());
        auto* credits = about->findChild<QTextBrowser*>("about.credits");
        auto* build = about->findChild<QTextBrowser*>("about.build");
        QVERIFY(credits && build);
        QVERIFY(credits->toPlainText().contains("Oleksiy Lukin"));
        QVERIFY(credits->toPlainText().contains("teren-ukr"));
        for (const auto* name : {"ChatGPT", "Codex", "Claude Code", "GitHub Copilot"})
            QVERIFY(credits->toPlainText().contains(QString::fromUtf8(name)));
        QVERIFY(build->toPlainText().contains(QStringLiteral("S7 Studio " S7_GUI_VERSION)));
        for (auto* text : about->findChildren<QTextBrowser*>()) QVERIFY(text->toPlainText().size() > 100);
        auto* tabs = about->findChild<QTabWidget*>(); QVERIFY(tabs);
        int legalTabs = 0;
        for (int i = 0; i < tabs->count(); ++i) {
            const auto title = tabs->tabText(i);
            if (title != "Licensing" && title != "Third-party notices") continue;
            auto* text = qobject_cast<QTextBrowser*>(tabs->widget(i)); QVERIFY(text);
            QCOMPARE(text->source(), QUrl(title == "Licensing" ?
                "qrc:/s7studio/legal/LICENSING.md" : "qrc:/s7studio/legal/THIRD_PARTY_NOTICES.md"));
            ++legalTabs;
        }
        QCOMPARE(legalTabs, 2);
        capture(about, "about");
        about->close();
        QCOMPARE(boost::json::serialize(window_->currentDocument()), boost::json::serialize(before));
        QVERIFY(!window_->documentModified());
    }
    // File > Export as PDF (P01/P07): the options offer the nested
    // subsystems and count pages, Save as PDF writes through the file dialog
    // and the diagram stays unchanged; a cancelled file dialog writes nothing.
    // File > Print opens the page preview; closing it prints nothing.
    void printDiagramToPdf() {
        QVERIFY(fileAction("action.open", QString(S7_GUI_EXAMPLES_DIR) + "/double_pendulum_full.s7diagram"));
        for (const char* name : {"action.print", "action.exportPdf", "action.pageSetup"}) QVERIFY2(action(name), name);
        QVERIFY(!action("action.printPreview"));
        QCOMPARE(action("action.print")->shortcut(), QKeySequence(QKeySequence::Print));
        const auto before = window_->currentDocument();
        const auto path = temporary_.filePath("double_pendulum.pdf");
        QString summary;
        const bool exported = dialogAction("action.exportPdf", [&](QDialog* dialog) {
            auto* subsystems = dialog->findChild<QCheckBox*>("print.subsystems");
            auto* pages = dialog->findChild<QLabel*>("print.summary");
            auto* paper = dialog->findChild<QLabel*>("print.paper");
            auto* pdf = dialog->findChild<QPushButton*>("print.pdf");
            auto* print = dialog->findChild<QPushButton*>("print.print");
            auto* preview = dialog->findChild<QWidget*>("print.previewPages");
            if (!subsystems || !pages || !paper || !pdf || !print || !preview || !subsystems->isEnabled()) return false;
            if (pages->text() != "1 page" || !paper->text().contains("diagram sheet") || print->isVisible() || preview->isVisible()) return false;
            subsystems->setChecked(true);
            summary = pages->text();
            capture(dialog, "export-diagram-pdf");
            if (!modalWorkflow([pdf] { pdf->click(); }, [](QDialog* file) { file->reject(); return true; }) || !dialog->isVisible() || QFile::exists(path))
                return false;
            return modalWorkflow([pdf] { pdf->click(); }, [&path](QDialog* file) { return selectFile(file, path); });
        });
        QVERIFY(exported);
        QCOMPARE(summary, QStringLiteral("5 pages"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto pdf = QString::fromLatin1(file.readAll());
        QCOMPARE(pdf.count(QRegularExpression(QStringLiteral("/Type\\s*/Page(?![s\\w])"))), 5);
        if (const auto directory = qEnvironmentVariable("S7_USABILITY_CAPTURE_DIR"); !directory.isEmpty())
            QFile::copy(path, directory + "/double_pendulum.pdf");
        QCOMPARE(window_->currentDocument(), before);
        QVERIFY(!window_->documentModified());
        QVERIFY(window_->statusBar()->currentMessage().contains(path));

        int previewPages = 0;
        const bool previewed = dialogAction("action.print", [&](QDialog* dialog) {
            auto* preview = dialog->findChild<QPrintPreviewWidget*>("print.previewPages");
            auto* subsystems = dialog->findChild<QCheckBox*>("print.subsystems");
            auto* close = dialog->findChild<QPushButton*>("print.close");
            if (!preview || !preview->isVisible() || !subsystems || !close) return false;
            subsystems->setChecked(true);
            previewPages = preview->pageCount();
            capture(dialog, "print-diagram-preview");
            close->click();
            return true;
        });
        QVERIFY(previewed);
        QCOMPARE(previewPages, 5);
        QCOMPARE(window_->currentDocument(), before);
    }
    void fractionalRunDuration() {
        QVERIFY(fileAction("action.open", QString(S7_GUI_EXAMPLES_DIR) + "/linear/rc_charge_euler.s7diagram"));
        QVERIFY(dialogAction("action.runConfiguration", [](QDialog* dialog) {
            auto* duration = dialog->findChild<QDoubleSpinBox*>("run.duration");
            auto* frequency = dialog->findChild<QDoubleSpinBox*>("run.frequency");
            auto* notice = dialog->findChild<QLabel*>("run.durationNotice");
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (!duration || !frequency || !notice || !buttons) return false;
            const auto ok = buttons->button(QDialogButtonBox::Ok);
            frequency->setValue(1000);
            duration->setValue(.099);
            if (!notice->isVisible() || !notice->text().contains("99 steps") || !ok->isEnabled()) return false;
            duration->setValue(.1);
            if (notice->isVisible()) return false;
            frequency->setValue(500);
            if (!notice->isVisible() || !notice->text().contains("50 steps")) return false;
            duration->setValue(-.5);
            if (ok->isEnabled() || !notice->text().contains("Invalid duration")) return false;
            duration->setValue(-1);
            if (notice->isVisible() || !ok->isEnabled()) return false;
            duration->setValue(0);
            if (!notice->isVisible() || !notice->text().contains("0 steps")) return false;
            frequency->setValue(1000);
            duration->setValue(.125);
            capture(dialog, "fractional-run-configuration");
            ok->click();
            return true;
        }));
        QCOMPARE(window_->currentDocument().as_object().at("studio_run").as_object()
            .at("runtime_seconds").to_number<double>(), .125);
        const auto saved = temporary_.filePath("fractional-duration.s7diagram");
        QVERIFY(fileAction("action.saveAs", saved));
        QVERIFY(fileAction("action.open", saved));
        QVERIFY(startRun());
        auto* runner = window_->findChild<s7studio::LocalSchemaRunner*>();
        QVERIFY(runner);
        QTRY_COMPARE(runner->state(), s7studio::RunState::Completed);
        QCOMPARE(runner->completedTicks(), 125L);
        QTRY_VERIFY(action("action.run")->isEnabled());
        QVERIFY(configureAndRun(.099)); // Warning remains non-blocking.
        QTRY_COMPARE(runner->state(), s7studio::RunState::Completed);
        QCOMPARE(runner->completedTicks(), 99L);
    }
    void libraryDragPlacement_data() {
        QTest::addColumn<QString>("type"); QTest::addColumn<bool>("filtered");
        QTest::addColumn<bool>("nested"); QTest::addColumn<int>("zoomSteps");
        QTest::addColumn<bool>("byLibrary");
        QTest::newRow("builtin-unfiltered") << QString("Gain") << false << false << 0 << false;
        QTest::newRow("builtin-filtered-zoom-pan") << QString("Gain") << true << false << 3 << false;
        QTest::newRow("schema-root") << QString("PIController") << true << false << -2 << false;
        QTest::newRow("plugin-nested") << QString("WhiteNoiseGenerator") << true << true << 2 << false;
        QTest::newRow("schema-nested") << QString("FirstOrderLag") << false << true << -1 << false;
        QTest::newRow("scope-root") << QString("StudioObserver:Scope") << true << false << 1 << false;
        QTest::newRow("live-nested") << QString("StudioObserver:LiveOscilloscope") << true << true << 0 << false;
        QTest::newRow("phase-root") << QString("StudioObserver:PhasePortrait") << true << false << -1 << false;
        QTest::newRow("trajectory-nested") << QString("StudioObserver:PhaseTrajectory3D") << true << true << 1 << false;
        QTest::newRow("library-builtin") << QString("Gain") << false << false << 0 << true;
        QTest::newRow("library-schema") << QString("PIDController") << true << true << 0 << true;
        QTest::newRow("library-plugin") << QString("WhiteNoiseGenerator") << true << false << 0 << true;
        QTest::newRow("library-observer") << QString("StudioObserver:Scope") << true << false << 0 << true;
    }
    void libraryDragPlacement() {
        using namespace s7studio;
        if (QStandardPaths::findExecutable("xdotool").isEmpty()) QSKIP("xdotool is required for native X11 drag/drop checks");
        QFETCH(QString, type); QFETCH(bool, filtered); QFETCH(bool, nested); QFETCH(int, zoomSteps); QFETCH(bool, byLibrary);
        window_->raise(); window_->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        auto* target = editor();
        if (nested) {
            QVERIFY(target->addLibraryElement("PIController", QPointF(80,80)));
            auto* tabs = window_->findChild<SchemaTabs*>(); QVERIFY(tabs);
            target = tabs->open(target, "picontroller_1"); QVERIFY(target);
        }
        auto* graph = target->scene();
        if (type == "Gain") {
            graph->addElement({"gain_1", "Gain", {}, {}, {}, {}}, {40,40});
            graph->addTextFrame("gain_2", diagram::TextFrameNode::defaultParams(), {40,200});
        }
        auto* tree = window_->findChild<QTreeWidget*>("elements.tree"); QVERIFY(tree);
        auto* search = window_->findChild<QLineEdit*>("elements.search"); QVERIFY(search);
        auto* grouping = window_->findChild<QRadioButton*>(byLibrary ? "elements.byLibrary" : "elements.byCategory"); QVERIFY(grouping);
        QTest::mouseClick(grouping, Qt::LeftButton);
        search->setText(filtered ? type.section(':', -1) : QString());
        auto* item = libraryItem(tree, type); QVERIFY(item && !item->isHidden());
        QCoreApplication::processEvents();
        auto* view = target->findChild<QGraphicsView*>(); QVERIFY(view);
        const auto canvasWidth = view->viewport()->width();
        tree->setCurrentItem(item); tree->scrollToItem(item);
        QCoreApplication::processEvents();
        QCOMPARE(view->viewport()->width(), canvasWidth);
        if (type == "Gain" && !filtered) capture(window_->findChild<QDockWidget*>("toolWindow.elementLibrary"), byLibrary ? "picker-by-library" : "picker-by-category", true);
        target->resetZoom();
        for (int i = 0; i < std::abs(zoomSteps); ++i) { if (zoomSteps > 0) target->zoomIn(); else target->zoomOut(); }
        view->centerOn(QPointF(460,350));
        QCoreApplication::processEvents();
        const QPoint location = view->viewport()->rect().center() + QPoint(31,-23);
        const auto desired = view->mapToScene(location);
        const auto snapped = QPointF(std::round(desired.x()/diagram::kGridStep)*diagram::kGridStep,
                                     std::round(desired.y()/diagram::kGridStep)*diagram::kGridStep);
        const auto beforeCount = graph->elementNodes().size();
        const auto rootCount = scene()->elementNodes().size();
        const auto beforeIndex = graph->undoStack()->index();
        QSignalSpy added(target, &diagram::DiagramEditor::libraryElementAdded);
        QVERIFY(nativeLibraryDrag(tree, item, view->viewport()->mapToGlobal(location)));
        QTRY_COMPARE_WITH_TIMEOUT(added.count(), 1, 5000);
        QCOMPARE(graph->elementNodes().size(), beforeCount+1);
        QCOMPARE(graph->undoStack()->index(), beforeIndex+1);
        const auto id = added.first()[0].toString();
        auto node = graph->elementNode(id.toStdString()); QVERIFY(node);
        QCOMPARE(node->pos(), snapped); QVERIFY(node->isSelected());
        QVERIFY(view->hasFocus() || view->viewport()->hasFocus());
        const auto actualType = type.startsWith("StudioObserver:") ? type.mid(15) : type;
        QCOMPARE(QString::fromStdString(node->element().type), actualType);
        if (type == "Gain") QCOMPARE(id, QString("gain_3"));
        if (actualType == "Scope" || actualType == "LiveOscilloscope") QCOMPARE(node->element().params.at("channel_count").to_number<int>(), 0);
        if (const auto* descriptor = s7::ElementRegistry::instance().find(actualType.toStdString()); descriptor && descriptor->metadata().schema_definition)
            QCOMPARE(node->element().schema, *descriptor->metadata().schema_definition);
        if (nested) QCOMPARE(scene()->elementNodes().size(), rootCount);
        QCOMPARE(item->data(0, Qt::UserRole).toString(), type); // copy, never remove the library row
        const auto element = node->element();
        graph->undoStack()->undo(); QVERIFY(!graph->elementNode(id.toStdString()));
        QCOMPARE(graph->elementNodes().size(), beforeCount);
        graph->undoStack()->redo(); QCOMPARE(graph->elementNode(id.toStdString())->element(), element);
        // The existing double-click route uses the same defaults and definition.
        tree->scrollToItem(item);
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, tree->visualItemRect(item).center());
        QTest::mouseDClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, tree->visualItemRect(item).center());
        QTest::mouseRelease(tree->viewport(), Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(added.count(), 2, 5000);
        const auto otherId = added.last()[0].toString(); QVERIFY(otherId != id);
        const auto other = graph->elementNode(otherId.toStdString()); QVERIFY(other);
        QCOMPARE(other->element().params, element.params); QCOMPARE(other->element().schema, element.schema);
        const auto path = temporary_.filePath(QString("drag-%1.s7diagram").arg(QString::fromLatin1(QTest::currentDataTag())));
        QVERIFY(fileAction("action.saveAs", path));
        const auto saved = window_->currentDocument();
        action("action.closeDiagram")->trigger(); QVERIFY(fileAction("action.open", path));
        QCOMPARE(window_->currentDocument(), saved);
        capture(window_.get(), "library-drag-" + QString::fromLatin1(QTest::currentDataTag()), true);
    }
    void libraryDragCancellationAndSourceRules() {
        using namespace s7studio;
        if (QStandardPaths::findExecutable("xdotool").isEmpty()) QSKIP("xdotool is required for native X11 drag/drop checks");
        window_->raise(); window_->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        auto* tree = window_->findChild<QTreeWidget*>("elements.tree"); QVERIFY(tree);
        auto* search = window_->findChild<QLineEdit*>("elements.search"); QVERIFY(search);
        auto* item = libraryItem(tree, "Gain"); QVERIFY(item);
        auto* category = item->parent(); QVERIFY(category);
        QVERIFY(!(category->flags() & Qt::ItemIsDragEnabled));
        QVERIFY(item->flags() & Qt::ItemIsDragEnabled);
        std::unique_ptr<QMimeData> categoryData(tree->model()->mimeData({tree->indexFromItem(category)}));
        QVERIFY(!categoryData || !categoryData->hasFormat(ui::libraryElementMimeType));
        std::unique_ptr<QMimeData> leafData(tree->model()->mimeData({tree->indexFromItem(item)})); QVERIFY(leafData);
        QCOMPARE(leafData->formats(), QStringList{QString::fromLatin1(ui::libraryElementMimeType)});
        QCOMPARE(ui::libraryElementFromMimeData(leafData.get()), QString("Gain"));
        auto* view = editor()->findChild<QGraphicsView*>(); QVERIFY(view);
        const auto original = window_->currentDocument(); const auto index = scene()->undoStack()->index();
        QVERIFY(nativeLibraryDrag(tree, item, view->viewport()->mapToGlobal(view->viewport()->rect().center()), true));
        QCOMPARE(window_->currentDocument(), original); QCOMPARE(scene()->undoStack()->index(), index);
        QVERIFY(nativeLibraryDrag(tree, item, search->mapToGlobal(search->rect().center())));
        QCOMPARE(window_->currentDocument(), original); QCOMPARE(scene()->undoStack()->index(), index);
        QVERIFY(nativeLibraryDrag(tree, category, view->viewport()->mapToGlobal(view->viewport()->rect().center())));
        QCOMPARE(window_->currentDocument(), original); QCOMPARE(scene()->undoStack()->index(), index);
    }
    void libraryDropRejectsInvalidPayloads() {
        using namespace s7studio;
        auto* view = editor()->findChild<QGraphicsView*>(); QVERIFY(view);
        const auto original = window_->currentDocument(); const auto index = scene()->undoStack()->index();
        const auto location = view->viewport()->rect().center();
        const auto refused = [&](const QByteArray& format, const QByteArray& bytes, Qt::DropActions actions = Qt::CopyAction) {
            QMimeData data; data.setData(QString::fromLatin1(format), bytes);
            QDragEnterEvent enter(location, actions, &data, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(view->viewport(), &enter);
            QDragMoveEvent move(location, actions, &data, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(view->viewport(), &move);
            QDropEvent drop(location, actions, &data, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(view->viewport(), &drop);
            QDragLeaveEvent leave; QApplication::sendEvent(view->viewport(), &leave);
            return !enter.isAccepted() && !move.isAccepted() && !drop.isAccepted();
        };
        const QByteArray valid = R"({"version":1,"type":"Gain"})";
        QVERIFY(refused("text/plain", "Gain"));
        QVERIFY(refused("application/x-qschematic-item", valid));
        for (const auto& bytes : {QByteArray{}, QByteArray("{"), QByteArray("[]"), QByteArray(R"({"version":2,"type":"Gain"})"),
                                 QByteArray(R"({"version":1})"), QByteArray(R"({"version":1,"type":"UnavailablePlugin"})"),
                                 QByteArray(R"({"version":1,"type":"Gain","node":{}})"), QByteArray(ui::maximumLibraryElementPayload+1,'x')})
            QVERIFY(refused(ui::libraryElementMimeType, bytes));
        QVERIFY(refused(ui::libraryElementMimeType, valid, Qt::MoveAction));
        std::unique_ptr<QMimeData> data(ui::libraryElementMimeData("Gain")); QVERIFY(data);
        QDragEnterEvent enter(location, Qt::CopyAction, data.get(), Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(view->viewport(), &enter); QVERIFY(enter.isAccepted());
        QDropEvent outside(QPointF(-20,-20), Qt::CopyAction, data.get(), Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(view->viewport(), &outside); QVERIFY(!outside.isAccepted());
        QDragLeaveEvent leave; QApplication::sendEvent(view->viewport(), &leave);
        // An entry can disappear after drag-enter (for example after a catalog
        // refresh). Recheck availability at drop rather than accepting old data.
        auto& registry = s7::ElementRegistry::instance();
        auto metadata = registry.find("Gain")->metadata(); metadata.type_name = "TemporaryDragElement";
        registry.register_element(s7::ElementDescriptor(metadata.type_name,
            [](const s7::ElementCreationContext&) -> std::unique_ptr<s7::Element> { return {}; }, metadata));
        const auto unregister = qScopeGuard([&] { registry.unregister({metadata.type_name}); });
        std::unique_ptr<QMimeData> stale(ui::libraryElementMimeData("TemporaryDragElement")); QVERIFY(stale);
        QDragEnterEvent available(location, Qt::CopyAction, stale.get(), Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(view->viewport(), &available); QVERIFY(available.isAccepted());
        registry.unregister({metadata.type_name});
        QDropEvent missing(location, Qt::CopyAction, stale.get(), Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(view->viewport(), &missing); QVERIFY(!missing.isAccepted());
        QApplication::sendEvent(view->viewport(), &leave);
        QCOMPARE(window_->currentDocument(), original); QCOMPARE(scene()->undoStack()->index(), index);
        QVERIFY(!editor()->addLibraryElement("UnavailablePlugin"));
        QVERIFY(!editor()->addLibraryElement("Gain", QPointF(std::numeric_limits<double>::infinity(),0)));
        QCOMPARE(window_->currentDocument(), original);
    }
    void frameElementsLibraryAndPorts() {
        using namespace s7studio;
        auto* tree = window_->findChild<QTreeWidget*>("elements.tree"); QVERIFY(tree);
        auto* search = window_->findChild<QLineEdit*>("elements.search"); QVERIFY(search); search->setText("NetFrame");
        int index = 0;
        for (const auto* type : {"NetFrameSink", "NetFrameSource"}) {
            const bool sink = std::string_view(type) == "NetFrameSink";
            QVERIFY(libraryItem(tree, type));
            QCOMPARE(libraryItem(tree, type)->text(1), sink ? QString("2→0") : QString("0→2"));
            QVERIFY(editor()->addLibraryElement(type, QPointF(80 + 240 * index++,80)));
            const auto ports = diagram::elementPorts(type, {}, {});
            const auto& names = std::string_view(type) == "NetFrameSink" ? ports.inputs : ports.outputs;
            QCOMPARE(names.size(), std::size_t{2}); QCOMPARE(names[0], QString("L")); QCOMPARE(names[1], QString("R"));
            const auto custom = diagram::elementPorts(type, {{"channels", boost::json::array{"front","rear","sub"}}}, {});
            const auto& channels = std::string_view(type) == "NetFrameSink" ? custom.inputs : custom.outputs;
            QCOMPARE(channels.size(), std::size_t{3}); QCOMPARE(channels[2], QString("sub"));
            auto node = scene()->elementNode(sink ? "netframesink_1" : "netframesource_1"); QVERIFY(node);
            auto configured = node->element();
            configured.params["stream_id"] = "197488c5-1100-4000-8000-000000000003";
            configured.params["channels"] = boost::json::array{"front","rear","sub"};
            node->setElement(configured);
            QCOMPARE(sink ? node->inputs().size() : node->outputs().size(), std::size_t{3});
            const auto documentation = ui::elementDocumentation(s7::ElementRegistry::instance(), type);
            for (const auto* field : {"frame_rate", "channels", "encoding", "lz4", "zstd", "latches"})
                QVERIFY2(documentation.contains(field), field);
        }
        const auto saved = window_->currentDocument();
        const auto loaded = diagram::DiagramDocument::fromJson(saved);
        QVERIFY(loaded.toJson() == saved);
        capture(window_.get(), "frame-elements-library", true);
    }
    void elementDocumentationCoverage() {
        using namespace s7studio;
        s7::ElementCatalogService catalog(s7::ElementRegistry::instance());
        for (const auto& entry : catalog.all_elements()) {
            const auto& metadata = s7::ElementRegistry::instance().find(entry.type_name)->metadata();
            const auto documentation = ui::elementDocumentation(metadata);
            QVERIFY2(!metadata.description.empty(), entry.type_name.c_str());
            for (const auto& parameter : metadata.parameters) {
                QVERIFY2(!parameter.description.empty(), parameter.name.c_str());
                QVERIFY(documentation.contains(QString::fromStdString(parameter.name) + QStringLiteral(" — ")));
            }
        }
        const auto docs = [&](const char* type) { return ui::elementDocumentation(s7::ElementRegistry::instance(), type); };
        QVERIFY(docs("Adder").contains("2..64"));
        QVERIFY(docs("Adder").contains("accumulator_type"));
        QVERIFY(docs("Accumulator").contains("cannot alone close a feedback loop"));
        QVERIFY(docs("TrapezoidIntegrator").contains("Sampled mode cannot alone close a feedback loop"));
        QVERIFY(docs("SymplecticIntegrator").contains("not exactly conserved"));
        QVERIFY(docs("PIController").contains("Gains are signals, not JSON parameters"));
        QVERIFY(docs("PIController").contains("Internal element settings"));
        QVERIFY(docs("Convert").contains("required; must be supplied"));
        QVERIFY(docs("RecordedSource").contains("no resampling"));
        QVERIFY(docs("NetSink").contains("[numerator, denominator]"));
        const auto live = docs("LiveOscilloscope");
        for (const auto* key : {"channel_count", "channel_names", "channel_units", "trigger", "mode", "channel", "edge", "level",
                                "hysteresis", "pretrigger_percent", "holdoff_steps", "auto_timeout_steps"})
            QVERIFY2(live.contains(key), key);
        const auto& trigger = viewers::ViewerRegistry::instance().find("LiveOscilloscope")->documentation->parameters.back();
        QCOMPARE(trigger.default_value.at("pretrigger_percent").to_number<int>(), observation::TriggerSettings{}.pretriggerPercent);
        QVERIFY(docs("UnavailablePlugin").contains("Documentation unavailable"));
    }
    void elementInformationAccess() {
        using namespace s7studio;
        auto* tree = window_->findChild<QTreeWidget*>("elements.tree"); QVERIFY(tree);
        QTreeWidgetItem* gain = nullptr; QTreeWidgetItem* delay = nullptr;
        for (int i = 0; i < tree->topLevelItemCount(); ++i)
            for (int j = 0; j < tree->topLevelItem(i)->childCount(); ++j) {
                auto* item = tree->topLevelItem(i)->child(j);
                if (item->data(0, Qt::UserRole).toString() == "Gain") gain = item;
                if (item->data(0, Qt::UserRole).toString() == "Delay") delay = item;
            }
        QVERIFY(gain && delay);
        tree->setCurrentItem(gain); tree->scrollToItem(delay);
        const auto document = window_->currentDocument();
        // Right-click targets Delay even though Gain remains the selected row.
        bool menuSeen = false;
        QTimer menuDriver;
        menuDriver.setInterval(10);
        connect(&menuDriver, &QTimer::timeout, this, [&] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (!menu || menu->objectName() != "elements.contextMenu") return;
            menuSeen = true; menuDriver.stop();
            menu->setActiveAction(menu->actions().first());
            QTest::keyClick(menu, Qt::Key_Return);
        });
        const auto inspect = [&](QDialog* dialog) {
            auto* view = dialog->findChild<QPlainTextEdit*>("element.documentation");
            if (!view || !view->isReadOnly() || !view->toPlainText().contains("Type: Delay")) {
                qWarning() << "Context target" << (view ? view->toPlainText().left(100) : QString("No view"));
                return false;
            }
            capture(dialog, "element-information", true);
            dialog->reject(); return true;
        };
        const auto point = tree->visualItemRect(delay).center();
        menuDriver.start();
        QVERIFY(modalWorkflow([&] {
            // Dispatch the platform context-menu event with a different row
            // selected; Qt Test mouse events alone do not synthesize it.
            QContextMenuEvent context(QContextMenuEvent::Mouse, point, tree->viewport()->mapToGlobal(point));
            QApplication::sendEvent(tree->viewport(), &context);
        }, inspect));
        QVERIFY(menuSeen);
        QCOMPARE(window_->currentDocument(), document);
        // Category and empty-space context requests have no element action.
        tree->scrollToItem(tree->topLevelItem(0));
        auto categoryPoint = tree->visualItemRect(tree->topLevelItem(0)).center();
        QContextMenuEvent category(QContextMenuEvent::Mouse, categoryPoint, tree->viewport()->mapToGlobal(categoryPoint));
        QApplication::sendEvent(tree->viewport(), &category);
        QVERIFY(!QApplication::activePopupWidget());
        QContextMenuEvent blank(QContextMenuEvent::Mouse, {-10,-10}, tree->viewport()->mapToGlobal(QPoint(-10,-10)));
        QApplication::sendEvent(tree->viewport(), &blank);
        QVERIFY(!QApplication::activePopupWidget());
        tree->setCurrentItem(delay); tree->scrollToItem(delay); tree->setFocus();
        menuDriver.start();
        QVERIFY(modalWorkflow([&] {
            QTest::keyClick(tree, Qt::Key_Menu);
        }, inspect));
        menuDriver.start();
        QVERIFY(modalWorkflow([&] { QTest::keyClick(tree, Qt::Key_F10, Qt::ShiftModifier); }, inspect));
        // Edit menu reads the active canvas selection, including schema/observer types.
        for (const auto* type : {"Gain", "PIController", "Scope"}) {
            scene()->clearSelection();
            auto node = scene()->addElement({std::string("info_") + type, type, {}, {}, {}, {}}, {0,0});
            node->setSelected(true);
            QVERIFY(dialogAction("action.elementInformation", [&](QDialog* dialog) {
                auto* view = dialog->findChild<QPlainTextEdit*>("element.documentation");
                if (!view || !view->toPlainText().contains(QString("Type: ") + type)) return false;
                dialog->reject(); return true;
            }));
        }
        auto* tabs = window_->findChild<SchemaTabs*>(); QVERIFY(tabs);
        auto* nested = tabs->open(editor(), "info_PIController"); QVERIFY(nested);
        nested->scene()->clearSelection();
        auto state = nested->scene()->elementNode("i_state"); QVERIFY(state); state->setSelected(true);
        QVERIFY(dialogAction("action.elementInformation", [&](QDialog* dialog) {
            auto* view = dialog->findChild<QPlainTextEdit*>("element.documentation");
            if (!view || !view->toPlainText().contains("Type: EulerIntegrator")) return false;
            dialog->reject(); return true;
        }));
    }
    void integratorGuideLinks() {
        const auto inspect = [](QDialog* dialog) {
            auto* link = dialog->findChild<QLabel*>("element.integratorGuide");
            if (!link || !link->isVisible()) return false;
            QTest::mouseClick(link, Qt::LeftButton, {}, QPoint(10, link->height() / 2));
            auto* help = dialog->findChild<QDialog*>("dialog.help");
            const auto* browser = help ? help->findChild<QTextBrowser*>("help.browser") : nullptr;
            const bool opened = help && help->isVisible() && browser &&
                browser->source() == QUrl(QString::fromLatin1(s7studio::integratorGuidePath)) &&
                browser->toPlainText().contains("Which block should I use?");
            if (help) help->close();
            dialog->reject();
            return opened;
        };
        for (const auto* type : {"EulerIntegrator", "BackwardEulerIntegrator", "TrapezoidIntegrator",
                                "SymplecticIntegrator", "GaussLegendreIntegrator", "ControlledIntegrator", "Accumulator"}) {
            scene()->clearSelection();
            auto node = scene()->addElement({std::string("guide_") + type, type, {}, {}, {}, {}}, {0,0});
            node->setSelected(true);
            QVERIFY2(dialogAction("action.elementInformation", inspect), type);
            QVERIFY2(dialogAction("action.properties", inspect), type);
        }
    }

    void longElementDocumentation() {
        using namespace s7studio;
        auto& registry = s7::ElementRegistry::instance();
        s7::ElementMetadata metadata;
        metadata.type_name = "DocumentationFixture"; metadata.display_name = "Long plugin documentation";
        metadata.category = "Documentation test";
        metadata.description = "<img src=\"https://invalid.example/never-load\">\n";
        for (int i = 0; i < 200; ++i) metadata.description += "Plugin paragraph " + std::to_string(i) + ": selectable documentation with a long explanation.\n";
        metadata.description += "LAST PLUGIN PARAGRAPH";
        metadata.parameters.push_back({"value", "string", "Fixture setting", "example", {}, {}, {}, false});
        registry.register_element(s7::ElementDescriptor(metadata.type_name,
            [](const s7::ElementCreationContext&) -> std::unique_ptr<s7::Element> { return {}; }, metadata));
        scene()->clearSelection();
        auto node = scene()->addElement({"long_docs", metadata.type_name, {}, {}, {}, {}}, {0,0});
        node->setSelected(true);
        const auto expected = ui::elementDocumentation(metadata);
        const auto check = [&](QDialog* dialog, bool properties) {
            dialog->resize(560, 460);
            dialog->raise(); dialog->activateWindow();
            if (!QTest::qWaitForWindowActive(dialog)) return false;
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (!buttons || !buttons->isVisible() || !dialog->rect().contains(buttons->geometry())) return false;
            auto* view = dialog->findChild<QPlainTextEdit*>("element.documentation");
            if (!view || view->toPlainText() != expected || !view->isReadOnly()) {
                qWarning() << "Documentation mismatch" << bool(view) << (view ? view->toPlainText().size() : 0) << expected.size();
                return false;
            }
            if (properties) {
                auto* splitter = dialog->findChild<QSplitter*>("element.propertiesSplitter");
                if (!splitter || splitter->count() != 2) return false;
                auto* parameter = dialog->findChild<QWidget*>("control.value");
                if (!parameter || !parameter->isVisible()) return false;
                capture(dialog, "long-element-properties", true);
            }
            view->setFocus(); QTest::keyClick(view, Qt::Key_End, Qt::ControlModifier);
            QTest::qWait(20);
            if (view->verticalScrollBar()->value() <= 0 || !view->toPlainText().contains("LAST PLUGIN PARAGRAPH")) {
                qWarning() << "Documentation scroll" << view->verticalScrollBar()->value() << view->verticalScrollBar()->maximum() << view->textCursor().position();
                return false;
            }
            view->selectAll(); view->copy();
            if (QApplication::clipboard()->text() != expected) {
                qWarning() << "Clipboard mismatch" << QApplication::clipboard()->text().size() << expected.size();
                return false;
            }
            dialog->reject(); return true;
        };
        const auto before = window_->currentDocument();
        QVERIFY(dialogAction("action.elementInformation", [&](QDialog* d) { return check(d, false); }));
        QVERIFY(dialogAction("action.properties", [&](QDialog* d) { return check(d, true); }));
        QCOMPARE(window_->currentDocument(), before);
    }
    void pidPropertiesFromDiagramMenu() {
        using namespace s7studio;
        QVERIFY(fileAction("action.open", QString(S7_GUI_EXAMPLES_DIR) + "/control/first_order_pid.s7diagram"));
        auto node = scene()->elementNode("controller"); QVERIFY(node);
        editor()->showItem(node.get());
        QTRY_VERIFY(node->inputs().at(5)->toolTip().contains("Derivative filter time constant"));
        auto* view = editor()->findChild<QGraphicsView*>(); QVERIFY(view);
        const auto openMenu = [&] {
            const auto point = view->mapFromScene(node->sceneBoundingRect().center());
            QContextMenuEvent event(QContextMenuEvent::Mouse, point, view->viewport()->mapToGlobal(point));
            QApplication::sendEvent(view->viewport(), &event);
            return qobject_cast<QMenu*>(QApplication::activePopupWidget());
        };
        const auto menuAction = [](const QMenu& menu, const QString& title) -> QAction* {
            for (auto* action : menu.actions())
                if (action->text() == title) return action;
            return nullptr;
        };
        auto* menu = openMenu(); QVERIFY(menu);
        QVERIFY(std::ranges::any_of(menu->actions(), [](const auto* item) {
            return item->text() == QStringLiteral("Add parameter to sweep…");
        }));
        auto* information = menuAction(*menu, QStringLiteral("Element Information…")); QVERIFY(information);
        QVERIFY(modalWorkflow([&] {
            menu->setActiveAction(information);
            QTest::keyClick(menu, Qt::Key_Return);
        }, [](QDialog* dialog) {
            const auto* view = dialog->findChild<QPlainTextEdit*>("element.documentation");
            if (!view || !view->toPlainText().contains("Derivative filter time constant")) return false;
            dialog->reject();
            return true;
        }));
        menu = openMenu(); QVERIFY(menu);
        auto* properties = menuAction(*menu, QStringLiteral("Properties…")); QVERIFY(properties);
        QVERIFY(modalWorkflow([&] {
            menu->setActiveAction(properties);
            QTest::keyClick(menu, Qt::Key_Return);
        }, [](QDialog* dialog) {
            auto* gain = dialog->findChild<QLineEdit*>("control.kp");
            auto* tau = dialog->findChild<QLineEdit*>("control.tau");
            auto* hint = dialog->findChild<QLabel*>("element.fixedInputHelp");
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (!gain || !tau || !buttons || !hint || hint->text().contains("Currently supplied by wires")) return false;
            if (gain->text().toDouble() != 1.2 || tau->text().toDouble() != .03) return false;
            gain->setText("2.5");
            buttons->button(QDialogButtonBox::Ok)->click();
            return !dialog->isVisible();
        }));
        QCOMPARE(node->element().params.at("kp").to_number<double>(), 2.5);
        const auto path = temporary_.filePath("pid-fixed-gain.s7diagram");
        QVERIFY(fileAction("action.saveAs", path));
        QVERIFY(fileAction("action.open", path));
        node = scene()->elementNode("controller"); QVERIFY(node);
        QCOMPARE(node->element().params.at("kp").to_number<double>(), 2.5);
        editor()->showItem(node.get());
        auto* tabs = window_->findChild<SchemaTabs*>(); QVERIFY(tabs);
        menu = openMenu(); QVERIFY(menu);
        auto* subsystem = menuAction(*menu, QStringLiteral("Open subsystem")); QVERIFY(subsystem);
        menu->setActiveAction(subsystem);
        QTest::keyClick(menu, Qt::Key_Return);
        QVERIFY(tabs->activeEditor()->scene()->elementNode("i_state"));
    }
    void editParametersSaveOpen() {
        auto* panel = window_->findChild<s7studio::ui::ElementPickerPanel*>();
        QVERIFY(panel);
        for (QWidget* parent = panel; parent && parent != window_.get(); parent = parent->parentWidget()) parent->show();
        auto* tree = panel->findChild<QTreeWidget*>("elements.tree");
        QVERIFY(tree);
        QTreeWidgetItem* constant = nullptr;
        QTreeWidgetItemIterator it(tree);
        while (*it) { if ((*it)->data(0, Qt::UserRole).toString() == "Constant") { constant = *it; break; } ++it; }
        QVERIFY(constant);
        tree->expandItem(constant->parent());
        tree->scrollToItem(constant);
        QTRY_VERIFY(!tree->visualItemRect(constant).isEmpty());
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, {}, tree->visualItemRect(constant).center());
        QTest::mouseDClick(tree->viewport(), Qt::LeftButton, {}, tree->visualItemRect(constant).center());
        QTRY_VERIFY(scene()->elementNode("constant_1") != nullptr);
        QVERIFY(window_->documentModified());
        // Undo/redo are the same actions as the Edit menu and toolbar.
        auto* undo = action("action.undo"); auto* redo = action("action.redo");
        QVERIFY(undo && redo && undo->isEnabled());
        undo->trigger(); QVERIFY(!scene()->elementNode("constant_1"));
        redo->trigger(); QVERIFY(scene()->elementNode("constant_1"));
        auto node = scene()->elementNode("constant_1");
        auto* view = editor()->findChild<QGraphicsView*>();
        QVERIFY(view);
        view->ensureVisible(node.get());
        bool parametersEdited = false;
        QTimer editDriver;
        connect(&editDriver, &QTimer::timeout, this, [&] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog) return;
            auto* text = dialog->findChild<QPlainTextEdit*>("element.parameters");
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (!text || !buttons) { dialog->reject(); editDriver.stop(); return; }
            auto* tabs = dialog->findChild<QTabWidget*>("element.parameterTabs");
            if (tabs) tabs->setCurrentWidget(text);
            text->setFocus(); QTest::keyClick(text, Qt::Key_A, Qt::ControlModifier);
            QTest::keyClicks(text, "{\"value\":2.5}");
            parametersEdited = true; editDriver.stop();
            capture(dialog, "parameters");
            QTest::mouseClick(buttons->button(QDialogButtonBox::Ok), Qt::LeftButton);
        });
        editDriver.start(10);
        QTest::mouseDClick(view->viewport(), Qt::LeftButton, {}, view->mapFromScene(node->sceneBoundingRect().center()));
        QTRY_VERIFY(parametersEdited);
        QCOMPARE(node->element().params.at("value").to_number<double>(), 2.5);
        QVERIFY(configureDuration(7));
        const auto path = temporary_.filePath("edited.s7diagram");
        QVERIFY(fileAction("action.saveAs", path));
        QVERIFY(QFile::exists(path)); QVERIFY(!window_->documentModified());
        const auto saved = window_->currentDocument();
        QVERIFY(action("action.closeDiagram")); action("action.closeDiagram")->trigger();
        QVERIFY(!scene()->elementNode("constant_1"));
        QVERIFY(fileAction("action.open", path));
        QCOMPARE(window_->currentDocument(), saved);
        QCOMPARE(scene()->elementNode("constant_1")->element().params.at("value").to_number<double>(), 2.5);
    }
    void typedParametersAndKeyboard() {
        QVERIFY(fileAction("action.open", QString(S7_GUI_EXAMPLES_DIR) + "/linear/rlc_step_symplectic.s7diagram"));
        auto node = scene()->elementNode("state"); QVERIFY(node);
        scene()->clearSelection(); node->setSelected(true);
        auto* view = editor()->findChild<QGraphicsView*>(); QVERIFY(view); view->setFocus();
        bool checked = false;
        QVERIFY(modalWorkflow([view] { QTest::keyClick(view->viewport(), Qt::Key_F4); }, [&](QDialog* dialog) {
            auto* initial = dialog->findChild<QLineEdit*>("control.initial_position");
            auto* tabs = dialog->findChild<QTabWidget*>("element.parameterTabs");
            auto* error = dialog->findChild<QLabel*>("element.parameterError");
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (!initial || !tabs || !error || !buttons) return false;
            if (tabs->currentIndex() != 0 || !initial->isVisible() || initial->accessibleName() != "initial_position") return false;
            initial->setFocus(); QTest::keyClick(initial, Qt::Key_A, Qt::ControlModifier);
            QTest::keyClicks(initial, "invalid");
            QTest::mouseClick(buttons->button(QDialogButtonBox::Ok), Qt::LeftButton);
            if (!dialog->isVisible() || error->text().isEmpty()) return false;
            capture(dialog, "parameter-error");
            initial->setText("0.25");
            tabs->setCurrentIndex(1);
            auto* formValue = tabs->currentWidget()->findChild<QLineEdit*>("parameter.initial_position");
            if (!formValue || formValue->text().toDouble() != .25) return false;
            tabs->setCurrentIndex(0);
            auto* control = tabs->currentWidget()->findChild<QLineEdit*>("control.initial_position");
            auto* dial = tabs->currentWidget()->findChild<QDial*>("control.dial.initial_position");
            if (!control || !dial || !dial->isVisible() || !dial->isEnabled() || control->text().toDouble() != .25) return false;
            QTest::keyClick(dial, Qt::Key_Right);
            if (control->text().toDouble() <= .25) return false;
            control->setText("0.5");
            capture(dialog, "integrator-controls");
            auto* json = dialog->findChild<QPlainTextEdit*>("element.parameters");
            if (!json) return false;
            tabs->setCurrentWidget(json);
            if (!json->toPlainText().contains("5E-1")) return false;
            json->setPlainText("{\"initial_position\":0.25}");
            tabs->setCurrentIndex(0);
            if (initial->text().toDouble() != .25) return false;
            QTest::keyClick(initial, Qt::Key_Tab);
            if (QApplication::focusWidget() == initial) return false;
            checked = true;
            QTest::mouseClick(buttons->button(QDialogButtonBox::Ok), Qt::LeftButton);
            return true;
        }));
        QVERIFY(checked); QCOMPARE(node->element().params.at("initial_position").to_number<double>(), .25);
        view->setFocus();
        QVERIFY(modalWorkflow([view] { QTest::keyClick(view->viewport(), Qt::Key_F4); }, [](QDialog* dialog) {
            auto* initial = dialog->findChild<QLineEdit*>("control.initial_position");
            if (!initial) return false;
            initial->setText("0.75"); QTest::keyClick(initial, Qt::Key_Escape); return true;
        }));
        QCOMPARE(node->element().params.at("initial_position").to_number<double>(), .25);
        action("action.undo")->trigger(); QCOMPARE(node->element().params.at("initial_position").to_number<double>(), 0.);
        // Reusable editor preserves exact integer/complex values and metadata bounds.
        s7::ElementMetadata metadata; metadata.type_name = "test";
        metadata.parameters = {{"seed", "int", "Exact seed", 0, 0, {}, {}, false},
            {"mode", "enum", "Mode", "a", {}, {}, {"a", "b"}, false},
            {"enabled", "bool", "Enabled", false, {}, {}, {}, false}};
        s7studio::ui::ParameterEditor parameters(metadata, {{"seed", std::uint64_t(18446744073709551615ULL)}});
        boost::json::object values; QString error;
        auto* advanced = parameters.findChild<QTabWidget*>("element.parameterTabs");
        QCOMPARE(advanced->currentIndex(), 0);
        QVERIFY(parameters.readParameters(values, error));
        QCOMPARE(values.at("seed").as_uint64(), std::uint64_t(18446744073709551615ULL));
        QVERIFY(!parameters.findChild<QDial*>("control.dial.seed"));
        parameters.findChild<QLineEdit*>("control.seed")->setText("-1");
        QVERIFY(!parameters.readParameters(values, error)); QVERIFY(error.contains("at least"));
        parameters.findChild<QLineEdit*>("control.seed")->setText("1");
        parameters.findChild<QComboBox*>("control.mode")->setCurrentText("b");
        parameters.findChild<QComboBox*>("control.enabled")->setCurrentText("true");
        QVERIFY(parameters.readParameters(values, error));
        QCOMPARE(values.at("mode").as_string(), boost::json::string("b")); QVERIFY(values.at("enabled").as_bool());
        auto* json = parameters.findChild<QPlainTextEdit*>("element.parameters");
        advanced->setCurrentIndex(1);
        QCOMPARE(parameters.findChild<QLineEdit*>("parameter.seed")->text(), QStringLiteral("1"));
        advanced->setCurrentWidget(json);
        json->setPlainText("{");
        QVERIFY(!parameters.readParameters(values, error));
        parameters.findChild<QPlainTextEdit*>("element.parameters")->setPlainText("{\"unknown\":true}");
        QVERIFY(!parameters.readParameters(values, error)); QVERIFY(error.contains("unknown parameter"));
        parameters.findChild<QPlainTextEdit*>("element.parameters")->setPlainText("{}");
        advanced->setCurrentIndex(0);
        QCOMPARE(advanced->currentIndex(), 0);
        QVERIFY(parameters.readParameters(values, error));
        QCOMPARE(values.at("seed").to_number<int>(), 0); // defaults restored when returning to form
        s7::ElementMetadata strings; strings.type_name = "strings";
        strings.parameters = {{"label", "string", "Label", "default", {}, {}, {}, false}};
        s7studio::ui::ParameterEditor invalid(strings, {{"label", 123}});
        QCOMPARE(invalid.findChild<QTabWidget*>("element.parameterTabs")->currentWidget(),
                 invalid.findChild<QPlainTextEdit*>("element.parameters"));
        QVERIFY(!invalid.readParameters(values, error)); // never coerced to the string "123"
        // A network boundary's producer_node / consumer_nodes are set by deployment: read-only,
        // showing the Nil UUID until deployed, and neither tab can change them.
        const auto& net = s7::ElementRegistry::instance().find("NetSource")->metadata();
        s7studio::ui::ParameterEditor bound(net, {{"stream_id", "6a5b4c3d-2e1f-4a0b-9c8d-7e6f5a4b3c2d"}, {"type", "F64"}});
        auto* boundTabs = bound.findChild<QTabWidget*>("element.parameterTabs");
        boundTabs->setCurrentIndex(1);
        auto* producer = bound.findChild<QLineEdit*>("parameter.producer_node"); QVERIFY(producer);
        QVERIFY(producer->isReadOnly());
        QCOMPARE(producer->text(), QStringLiteral("00000000-0000-0000-0000-000000000000"));
        QVERIFY(!bound.findChild<QCheckBox*>("parameter.set.producer_node"));
        producer->setText("33333333-4444-5555-6666-777777777777"); // programmatic; the user cannot type here
        QVERIFY(bound.readParameters(values, error));
        QVERIFY(!values.contains("producer_node"));
        boundTabs->setCurrentWidget(bound.findChild<QPlainTextEdit*>("element.parameters"));
        bound.findChild<QPlainTextEdit*>("element.parameters")->setPlainText(
            "{\"stream_id\":\"6a5b4c3d-2e1f-4a0b-9c8d-7e6f5a4b3c2d\",\"type\":\"F64\",\"producer_node\":\"33333333-4444-5555-6666-777777777777\"}");
        QVERIFY(bound.readParameters(values, error));
        QVERIFY(!values.contains("producer_node")); // the JSON tab cannot set it either
    }
    void editingIntegrity() {
        QVERIFY(fileAction("action.open", QString(S7_GUI_EXAMPLES_DIR) + "/linear/rlc_step_symplectic.s7diagram"));
        capture(window_.get(), "diagram");
        qInfo() << "Menu palette" << window_->menuBar()->palette().color(QPalette::WindowText)
                << window_->menuBar()->palette().color(QPalette::Text)
                << window_->menuBar()->palette().color(QPalette::ButtonText)
                << window_->menuBar()->palette().color(QPalette::Window);
        const auto probes = scene()->probes();
        QVERIFY(!probes.empty());
        const auto probe = probes.front();
        auto node = scene()->elementNode(probe.point.element); QVERIFY(node);
        scene()->clearSelection(); node->setSelected(true);
        auto* view = editor()->findChild<QGraphicsView*>(); QVERIFY(view); view->setFocus();
        QTest::keyClick(view->viewport(), Qt::Key_Delete);
        QVERIFY(!scene()->elementNode(probe.point.element));
        for (const auto& remaining : scene()->probes()) QVERIFY(remaining.point.element != probe.point.element);
        action("action.undo")->trigger();
        QCOMPARE(scene()->probes(), probes);
        QVERIFY(scene()->elementNode(probe.point.element));
        action("action.redo")->trigger();
        QVERIFY(!scene()->elementNode(probe.point.element));
        action("action.undo")->trigger();
        QVERIFY(scene()->renameProbe(probe.point, "renamed"));
        action("action.undo")->trigger(); QCOMPARE(scene()->probes(), probes);
        scene()->removeProbe(probe.point);
        action("action.undo")->trigger(); QCOMPARE(scene()->probes(), probes);
        // Real keyboard clipboard operations. Everything internal, including
        // observer links and annotation frames, must survive one undo step.
        const auto nodeCount = scene()->elementNodes().size();
        const auto wireCount = scene()->signalWires().size();
        const auto frameCount = scene()->textFrames().size();
        view->setFocus(); QTest::keyClick(view->viewport(), Qt::Key_A, Qt::ControlModifier);
        QTest::keyClick(view->viewport(), Qt::Key_C, Qt::ControlModifier);
        QTest::keyClick(view->viewport(), Qt::Key_V, Qt::ControlModifier);
        QCOMPARE(scene()->elementNodes().size(), nodeCount * 2);
        QCOMPARE(scene()->signalWires().size(), wireCount * 2);
        QCOMPARE(scene()->textFrames().size(), frameCount * 2);
        QCOMPARE(scene()->probes().size(), probes.size() * 2);
        auto copied = scene()->elementNode("state_copy1"); QVERIFY(copied);
        QCOMPARE(copied->element().params, scene()->elementNode("state")->element().params);
        QCOMPARE(copied->element().title, scene()->elementNode("state")->element().title);
        action("action.undo")->trigger();
        QCOMPARE(scene()->elementNodes().size(), nodeCount);
        QCOMPARE(scene()->probes(), probes);
        action("action.redo")->trigger();
        QCOMPARE(scene()->elementNodes().size(), nodeCount * 2);
        const auto path = temporary_.filePath("clipboard.s7diagram");
        QVERIFY(fileAction("action.saveAs", path));
        const auto saved = window_->currentDocument();
        action("action.closeDiagram")->trigger();
        QVERIFY(fileAction("action.open", path));
        if (window_->currentDocument() != saved) {
            QFile expected(artifacts_ + "/clipboard-expected.json");
            if (expected.open(QIODevice::WriteOnly)) expected.write(QByteArray::fromStdString(boost::json::serialize(saved)));
        }
        QCOMPARE(window_->currentDocument(), saved);
        // Cutting only one selected element never duplicates outside links.
        scene()->clearSelection(); scene()->elementNode("source")->setSelected(true);
        view->setFocus(); QTest::keyClick(view->viewport(), Qt::Key_X, Qt::ControlModifier);
        QVERIFY(!scene()->elementNode("source"));
        action("action.undo")->trigger(); QVERIFY(scene()->elementNode("source"));
        QTest::keyClick(view->viewport(), Qt::Key_V, Qt::ControlModifier);
        QCOMPARE(scene()->elementNodes().size(), nodeCount * 2 + 1);
        QCOMPARE(scene()->signalWires().size(), wireCount * 2);
        capture(window_.get(), "clipboard");
    }
    void clipboardNestedAndBends() {
        using namespace s7studio::diagram;
        DiagramScene graph;
        auto c = graph.addElement({"c", "Constant", {{"value", 2.5}}, {}, {}, "Input"}, {0, 0});
        auto g = graph.addElement({"g", "Gain", {{"factor", .5}}, {}, {}, "Gain"}, {500, 0});
        auto outside = graph.addElement({"outside", "Gain", {{"factor", 1.}}, {}, {}, {}}, {500, 500});
        const QVector<QPointF> bends{{240, 200}, {400, 200}};
        QVERIFY(graph.connectEnds(WireEnd::onPort(c, PortDirection::Output, 0), WireEnd::onPort(g, PortDirection::Input, 0), bends).isEmpty());
        QVERIFY(graph.connectEnds(WireEnd::onPort(c, PortDirection::Output, 0), WireEnd::onPort(outside, PortDirection::Input, 0)).isEmpty());
        const auto* descriptor = s7::ElementRegistry::instance().find("FirstOrderLag");
        QVERIFY(descriptor && descriptor->metadata().schema_definition);
        const auto definition = *descriptor->metadata().schema_definition;
        auto nested = graph.addElement({"nested", "FirstOrderLag", {}, definition, {}, "Plant"}, {1000, 0});
        auto frame = graph.addTextFrame("note", TextFrameNode::defaultParams(), {1000, 500});
        c->setSelected(true); g->setSelected(true); nested->setSelected(true); frame->setSelected(true);
        QVERIFY(graph.addProbe({"c", 0}, "voltage", "V"));
        QVERIFY(graph.copySelection()); QVERIFY(graph.pasteSelection({0, 1000}));
        auto clone = graph.elementNode("nested_copy1"); QVERIFY(clone);
        QCOMPARE(clone->element().schema, definition);
        auto gCopy = graph.elementNode("g_copy1"); QVERIFY(gCopy);
        QCOMPARE(gCopy->element().params, g->element().params);
        QCOMPARE(graph.signalWires().size(), std::size_t(3)); // two original, only one internal copied
        std::shared_ptr<SignalWire> pasted;
        for (const auto& wire : graph.signalWires()) if (wire->downstream.node.lock() == gCopy) pasted = wire;
        QVERIFY(pasted); QCOMPARE(pasted->userBends.size(), bends.size());
        QCOMPARE(pasted->userBends[1] - pasted->userBends[0], bends[1] - bends[0]);
        QCOMPARE(graph.probes().back().unit, QString("V"));
        graph.undoStack()->undo(); QVERIFY(!graph.elementNode("nested_copy1"));
        QCOMPARE(graph.signalWires().size(), std::size_t(2));
        graph.undoStack()->redo(); QVERIFY(graph.elementNode("nested_copy1"));
    }
    void scopeHoverShowsStoredSample() {
        s7studio::ui::ScopeViewWindow viewer(QStringLiteral("hover-check"));
        for (int i = 0; i <= 100; ++i) viewer.appendSample(i * .01, .5);
        viewer.show(); viewer.raise(); viewer.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&viewer));
        auto* plot = viewer.plotView();
        auto* quick = plot->quickWidget(); QVERIFY(quick);
        QTRY_COMPARE(quick->status(), QQuickWidget::Ready);
        QMetaObject::invokeMethod(&viewer, "refreshPlot", Qt::DirectConnection);
        auto* graph = quick->rootObject()->findChild<QQuickItem*>("viewer.graphs"); QVERIFY(graph);
        QTRY_VERIFY(graph->property("plotArea").toRectF().width() > 0);
        const auto area = graph->property("plotArea").toRectF();
        const QPointF onTrace(area.left() + (.5 - plot->xMin()) / (plot->xMax() - plot->xMin()) * area.width(),
            area.top() + (plot->yMax() - .5) / (plot->yMax() - plot->yMin()) * area.height());
        QTest::mouseMove(quick, graph->mapToScene(onTrace).toPoint());
        // Values appear in the readout and in the value box beside the pointer.
        auto* tip = quick->rootObject()->findChild<QQuickItem*>("viewer.hoverTip"); QVERIFY(tip);
        auto* readout = viewer.findChild<QLabel*>(QStringLiteral("scope.hoverReadout")); QVERIFY(readout);
        QTRY_VERIFY(readout->text().contains(QStringLiteral("hover-check = 0.5")));
        QTRY_VERIFY(tip->isVisible());
        QVERIFY(plot->bridge()->hoverTip.front().toMap()["text"].toString().contains(QStringLiteral("hover-check = 0.5")));
        QVERIFY(plot->toolTip().isEmpty());
        QCOMPARE(plot->bridge()->hoverMarkers.size(), 1);
        QVERIFY(plot->bridge()->cursorVisible);
        QTest::mouseMove(quick, QPoint(2, 2));
        QTRY_VERIFY(!tip->isVisible());
        QVERIFY(plot->bridge()->hoverMarkers.isEmpty());
        QVERIFY(readout->text().isEmpty());
    }

    void sweepResultsViews() {
        using namespace s7studio;
        const auto path = temporary_.filePath("grid.s7sweep");
        std::ofstream file(std::filesystem::path(path.toStdU16String()), std::ios::binary);
        const std::vector<s7::ProbePoint> points{{"value", 0}, {"target", 0}};
        const s7::SweepHeader header{"sweep test", 2, 4, {"x:factor", "y:factor"},
            {{"output", points[0], s7::SignalType::F64}, {"reference", points[1], s7::SignalType::F64}}};
        s7::write_sweep_header(file, header);
        const auto rate = s7::Rate::from_hz(4);
        for (int x : {1, 2}) for (int y : {10, 20}) {
            s7::Schema schema("sweep test");
            schema.set_rate(rate);
            schema.add_element("value", [=] { return std::make_unique<s7::Constant>(x + y); });
            schema.add_element("target", [] { return std::make_unique<s7::Constant>(9.0); });
            s7::NodeRuntime runtime(s7::Compiler::compile(schema));
            runtime.set_model_time_rate(rate);
            const auto probes = s7::ObservationService(runtime).compile(points);
            s7::write_sweep_run(file, rate, {x, y});
            for (int step = 0; step < 2; ++step) {
                runtime.step();
                s7::write_sweep_sample(file, probes);
            }
        }
        file.close(); QVERIFY(file);
        std::ifstream raw(std::filesystem::path(path.toStdU16String()), std::ios::binary);
        const auto bytes = std::filesystem::file_size(std::filesystem::path(path.toStdU16String()));
        const auto prefix = s7::SweepResults::read_prefix(raw, bytes - sizeof(double));
        QVERIFY(prefix);
        QCOMPARE(prefix->available_steps(0), std::size_t(2));
        QCOMPARE(prefix->available_steps(3), std::size_t(1));
        QCOMPARE(prefix->display_value(3, 0, 0), 22.0);
        QVERIFY_EXCEPTION_THROWN(static_cast<void>(prefix->display_value(3, 1, 0)), std::out_of_range);
        const auto before = window_->currentDocument();
        QVERIFY(fileAction("action.openSweepResults", path));
        auto* viewer = window_->findChild<viewers::SweepWindow*>(); QVERIFY(viewer);
        auto* tabs = viewer->findChild<QTabWidget*>("sweep.views"); QVERIFY(tabs);
        auto* status = viewer->findChild<QLabel*>("sweep.status"); QVERIFY(status);
        auto* traces = viewer->findChild<viewers::LinePlotView*>("sweep.traces"); QVERIFY(traces);
        QTRY_COMPARE(traces->series().size(), 4);
        QCOMPARE(traces->series().first()->points().first(), QPointF(.25, 11));
        QCOMPARE(window_->currentDocument(), before);

        tabs->setCurrentIndex(1);
        QTRY_VERIFY(status->text().contains("Multiple runs share a plot coordinate"));
        auto* group = viewer->findChild<QComboBox*>("sweep.group"); QVERIFY(group);
        auto* groupedCurves = viewer->findChild<viewers::LinePlotView*>("sweep.curve"); QVERIFY(groupedCurves);
        const int groupIndex = group->findText("y:factor");
        QVERIFY(groupIndex > 0);
        group->setCurrentIndex(groupIndex);
        QTRY_COMPARE(groupedCurves->series().size(), 2);
        QCOMPARE(groupedCurves->series().at(0)->points(), (QList<QPointF>{{1, 11}, {2, 12}}));
        QCOMPARE(groupedCurves->series().at(1)->points(), (QList<QPointF>{{1, 21}, {2, 22}}));
        groupedCurves->pointPicked(1, 21);
        auto* readout2d = viewer->findChild<QLabel*>("sweep.curveReadout"); QVERIFY(readout2d);
        QVERIFY(readout2d->text().contains("Run 2"));
        group->setCurrentIndex(0);
        auto* slice = viewer->findChild<QPushButton*>("sweep.slice"); QVERIFY(slice);
        const auto chooseSlice = [&](const QString& value) {
            return modalWorkflow([&] { slice->click(); }, [&](QDialog* dialog) {
                for (auto* choice : dialog->findChildren<QComboBox*>()) {
                    if (choice->findText("10") < 0) continue;
                    choice->setCurrentText(value);
                    dialog->accept();
                    return true;
                }
                return false;
            });
        };
        QVERIFY(chooseSlice("10"));
        auto* curve = viewer->findChild<viewers::LinePlotView*>("sweep.curve"); QVERIFY(curve);
        QTRY_COMPARE(curve->series().size(), 1);
        QCOMPARE(curve->series().first()->points(), (QList<QPointF>{{1, 11}, {2, 12}}));
        QVERIFY(chooseSlice("All values"));

        tabs->setCurrentIndex(2);
        auto* surface = viewer->findChild<viewers::SurfacePlotView*>("sweep.surface"); QVERIFY(surface);
        QTRY_VERIFY(surface->displayedGrid());
        QVERIFY(surface->displayedGrid()->complete());
        QCOMPARE(surface->displayedGrid()->values.back().real(), 22.0);
        auto* estimator = viewer->findChild<QComboBox*>("sweep.metric"); QVERIFY(estimator);
        estimator->setCurrentText("RMSE");
        QTRY_VERIFY(surface->displayedGrid() && surface->displayedGrid()->values.back().real() == 13.0);
        QVERIFY(status->text().contains("Minimum RMSE"));
        viewer->close();
    }

    void signalStatisticsInElementLibrary() {
        auto* dock = window_->findChild<QDockWidget*>("toolWindow.elementLibrary"); QVERIFY(dock);
        dock->show();
        auto* tree = dock->findChild<QTreeWidget*>("elements.tree"); QVERIFY(tree);
        auto* search = dock->findChild<QLineEdit*>("elements.search"); QVERIFY(search);
        auto* category = dock->findChild<QRadioButton*>("elements.byCategory"); QVERIFY(category);
        auto* library = dock->findChild<QRadioButton*>("elements.byLibrary"); QVERIFY(library);

        const auto findInstrument = [tree]() -> QTreeWidgetItem* {
            for (QTreeWidgetItemIterator item(tree); *item; ++item) {
                if ((*item)->data(0, Qt::UserRole).toString() == QStringLiteral("StudioObserver:SignalStatistics"))
                    return *item;
            }
            return nullptr;
        };
        category->setChecked(true);
        search->setText("measurement instrument");
        auto* item = findInstrument(); QVERIFY(item);
        QCOMPARE(item->text(0), QStringLiteral("Signal Statistics"));
        QCOMPARE(item->parent()->text(0), QStringLiteral("Observers"));
        QVERIFY(!item->isHidden() && !item->parent()->isHidden());

        library->setChecked(true);
        search->setText("multimeter");
        item = findInstrument(); QVERIFY(item);
        QCOMPARE(item->parent()->text(0), QStringLiteral("S7 Studio"));
        QVERIFY(!item->isHidden() && !item->parent()->isHidden());
        tree->scrollToItem(item);
        const auto position = tree->visualItemRect(item).center();
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, position);
        QTest::mouseDClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, position);

        const auto instrument = scene()->elementNode("signalstatistics_1"); QVERIFY(instrument);
        QCOMPARE(instrument->element().type, std::string("SignalStatistics"));
        QCOMPARE(instrument->inputs().size(), std::size_t(1));
        QVERIFY(instrument->outputs().empty());
    }

    void signalStatisticsFromDiagram() {
        using namespace s7studio;
        QVERIFY(fileAction("action.open", QString(S7_GUI_EXAMPLES_DIR) + "/sweeps/rlc.s7diagram"));
        auto* manager = window_->findChild<viewers::ViewerManager*>();
        QVERIFY(manager);
        auto* meter = manager->openObserver("SignalStatistics", "current_statistics");
        QVERIFY(meter);
        auto* peak = meter->widget()->findChild<QLabel*>("statistics.peak");
        auto* rms = meter->widget()->findChild<QLabel*>("statistics.rms");
        QVERIFY(peak && rms);
        QVERIFY(startRun());
        QTRY_COMPARE(window_->findChild<LocalSchemaRunner*>()->state(), RunState::Completed);
        QTRY_VERIFY(peak->text().endsWith(" A"));
        QTRY_VERIFY(rms->text().endsWith(" A"));
        QVERIFY(peak->text().section(' ', 0, 0).toDouble() > rms->text().section(' ', 0, 0).toDouble());
        meter->widget()->close();
    }

    void markSweepRangeFromProperties() {
        QVERIFY(fileAction("action.open", QString(S7_GUI_EXAMPLES_DIR) + "/sweeps/rlc.s7diagram"));
        auto* diagram = editor(); QVERIFY(diagram);
        QVERIFY(modalWorkflow([diagram] { diagram->elementPropertiesRequested("velocity"); }, [this](QDialog* properties) {
            auto* mark = properties->findChild<QToolButton*>("sweep.parameter.initial_value");
            if (!mark) return false;
            const bool configured = modalWorkflow([mark] { mark->click(); }, [](QDialog* range) {
                auto* mode = range->findChild<QComboBox*>();
                auto* start = range->findChild<QLineEdit*>("sweep.start");
                auto* stop = range->findChild<QLineEdit*>("sweep.end");
                auto* step = range->findChild<QLineEdit*>("sweep.step");
                auto* preview = range->findChild<QLabel*>("sweep.preview");
                auto* buttons = range->findChild<QDialogButtonBox*>();
                if (!mode || !start || !stop || !step || !preview || !buttons) return false;
                mode->setCurrentText("Range");
                start->setText("0");
                stop->setText("0.5");
                step->setText("0.25");
                if (!preview->text().startsWith("3 values")) return false;
                buttons->button(QDialogButtonBox::Ok)->click();
                return true;
            });
            properties->reject();
            return configured;
        }));
        QVERIFY(diagram->scene()->elementNode("velocity")->sweepMarked());
        const auto path = temporary_.filePath("marked-sweep.s7diagram");
        QVERIFY(fileAction("action.saveAs", path));
        QVERIFY(fileAction("action.open", path));
        QVERIFY(editor()->scene()->elementNode("velocity")->sweepMarked());
        QVERIFY(dialogAction("action.runSweep", [](QDialog* dialog) {
            const auto* summary = dialog->findChild<QLabel*>("sweep.runSummary");
            const auto* properties = dialog->findChild<QScrollArea*>();
            if (!summary || !summary->text().startsWith("24 runs\n") || !properties) return false;
            dialog->reject();
            return true;
        }));
    }

    void sweepInstrumentCurves() {
        using namespace s7studio;
        QVERIFY(fileAction("action.open", QString(S7_GUI_EXAMPLES_DIR) + "/sweeps/rlc.s7diagram"));
        auto* run = action("action.runSweep"); QVERIFY(run);
        QVERIFY(modalWorkflow([run] { run->trigger(); }, [](QDialog* dialog) {
            auto* summary = dialog->findChild<QLabel*>("sweep.runSummary");
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (!summary || !summary->text().startsWith("8 runs\n") || !buttons) return false;
            buttons->button(QDialogButtonBox::Ok)->click();
            return true;
        }));
        auto* viewer = window_->findChild<viewers::SweepWindow*>(); QVERIFY(viewer);
        auto* progress = viewer->findChild<QLabel*>("sweep.progress"); QVERIFY(progress);
        QTRY_VERIFY_WITH_TIMEOUT(progress->text().contains("Sweep complete"), 12000);
        auto* tabs = viewer->findChild<QTabWidget*>("sweep.views"); QVERIFY(tabs);
        tabs->setCurrentIndex(1);
        auto* add = viewer->findChild<QPushButton*>("sweep.addCurve"); QVERIFY(add && add->isEnabled());
        QVERIFY(modalWorkflow([add] { add->click(); }, [](QDialog* dialog) {
            const auto boxes = dialog->findChildren<QCheckBox*>();
            if (boxes.size() != 2) return false;
            for (auto* box : boxes) box->setChecked(true);
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (!buttons) return false;
            buttons->button(QDialogButtonBox::Ok)->click();
            return true;
        }));
        auto* curve = viewer->findChild<viewers::LinePlotView*>("sweep.curve"); QVERIFY(curve);
        QTRY_COMPARE(curve->series().size(), 2);
        QCOMPARE(curve->series().front()->points().size(), 8);
        QCOMPARE(curve->series().back()->points().size(), 8);
        QVERIFY(curve->series().front()->points().front().y() > curve->series().back()->points().front().y());
        QVERIFY(curve->xTitle().contains("Applied voltage"));
        const auto last = curve->series().front()->points().back();
        curve->pointPicked(last.x(), last.y());
        auto* readout = viewer->findChild<QLabel*>("sweep.curveReadout"); QVERIFY(readout);
        QVERIFY(readout->text().contains("Run 8"));
        QVERIFY(readout->text().contains("0–3 s"));
        const auto path = temporary_.filePath("instrument-results.s7sweep");
        auto* save = viewer->findChild<QPushButton*>("sweep.save");
        QVERIFY(save && save->isEnabled());
        QVERIFY(modalWorkflow([save] { save->click(); }, [&](QDialog* dialog) { return selectFile(dialog, path); }));
        std::ifstream input(std::filesystem::path(path.toStdU16String()), std::ios::binary);
        const auto recording = s7::SweepResults::read(input);
        QCOMPARE(recording.header().instruments.front().label, std::string("Current statistics"));
        QCOMPARE(recording.header().instruments.front().unit, std::string("A"));
        QCOMPARE(recording.runs().back().measurements.front().peak.value(), last.y());
        viewer->close();
    }

    void liveSweepFromDiagram() {
        using namespace s7studio;
        QVERIFY(fileAction("action.open", QString(S7_GUI_EXAMPLES_DIR) + "/sweeps/first-order-pid.s7diagram"));
        const auto before = window_->currentDocument();
        auto* toolbar = window_->findChild<QToolBar*>("toolbar.run"); QVERIFY(toolbar);
        auto* sweepButton = toolbar->widgetForAction(action("action.runSweep")); QVERIFY(sweepButton);
        QVERIFY(modalWorkflow([sweepButton] { QTest::mouseClick(sweepButton, Qt::LeftButton); }, [&](QDialog* dialog) {
            const auto* summary = dialog->findChild<QLabel*>("sweep.runSummary");
            auto* duration = dialog->findChild<QDoubleSpinBox*>("sweep.duration");
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (!summary || !duration || !buttons || duration->value() != 12 || !summary->text().startsWith("9 runs")) return false;
            capture(dialog, "pid-sweep-configuration", true);
            buttons->button(QDialogButtonBox::Ok)->click();
            return true;
        }));
        auto* viewer = window_->findChild<viewers::SweepWindow*>(); QVERIFY(viewer);
        auto* progress = viewer->findChild<QLabel*>("sweep.progress"); QVERIFY(progress);
        QTRY_VERIFY2(progress->text().contains("Sweep complete"), qPrintable(progress->text()));
        auto* traces = viewer->findChild<viewers::LinePlotView*>("sweep.traces"); QVERIFY(traces);
        QTRY_COMPARE(traces->series().size(), 9);
        QCOMPARE(traces->series().front()->points().back().x(), 12.0);
        QCOMPARE(window_->currentDocument(), before);

        const auto path = temporary_.filePath("live-results.s7sweep");
        auto* save = viewer->findChild<QPushButton*>("sweep.save"); QVERIFY(save && save->isEnabled());
        QVERIFY(modalWorkflow([&] { save->click(); }, [&](QDialog* dialog) { return selectFile(dialog, path); }));
        std::ifstream saved(std::filesystem::path(path.toStdU16String()), std::ios::binary);
        const auto results = s7::SweepResults::read(saved);
        QCOMPARE(results.header().runs, std::size_t(9));
        QCOMPARE(results.available_steps(8), std::size_t(12000));
        viewer->close();

        QVERIFY(fileAction("action.openSweepResults", path));
        viewer = window_->findChild<viewers::SweepWindow*>(); QVERIFY(viewer);
        auto* tabs = viewer->findChild<QTabWidget*>("sweep.views"); QVERIFY(tabs);
        auto* signal = viewer->findChild<QComboBox*>("sweep.signal"); QVERIFY(signal);
        auto* metric = viewer->findChild<QComboBox*>("sweep.metric"); QVERIFY(metric);
        auto* reference = viewer->findChild<QComboBox*>("sweep.reference"); QVERIFY(reference);
        auto* start = viewer->findChild<QLineEdit*>("sweep.start"); QVERIFY(start);
        auto* surface = viewer->findChild<viewers::SurfacePlotView*>("sweep.surface"); QVERIFY(surface);
        tabs->setCurrentIndex(2);
        QTRY_VERIFY(signal->findText("output") >= 0 && reference->findText("reference") >= 0);
        signal->setCurrentText("output");
        metric->setCurrentText("RMSE");
        reference->setCurrentText("reference");
        start->setText("6.001");
        Q_EMIT start->editingFinished();
        QTRY_VERIFY(surface->displayedGrid() && surface->displayedGrid()->complete());
        double sum = 0;
        for (std::size_t index = 6000; index < 12000; ++index) {
            const double error = results.display_value(8, index, 1) - results.display_value(8, index, 0);
            sum += error * error;
        }
        const double rmse = std::sqrt(sum / 6000);
        QTRY_VERIFY(std::abs(surface->displayedGrid()->values.back().real() - rmse) < 1e-13);
        capture(viewer, "pid-sweep-reopened-surface", true);
        viewer->close();
    }

    void liveRcSweep() {
        using namespace s7studio;
        QVERIFY(fileAction("action.open", QString(S7_GUI_EXAMPLES_DIR) + "/sweeps/rc.s7diagram"));
        QVERIFY(modalWorkflow([&] { action("action.runSweep")->trigger(); }, [](QDialog* dialog) {
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            const auto* duration = dialog->findChild<QDoubleSpinBox*>("sweep.duration");
            if (!buttons || !duration || duration->value() != 2) return false;
            buttons->button(QDialogButtonBox::Ok)->click();
            return true;
        }));
        auto* viewer = window_->findChild<viewers::SweepWindow*>(); QVERIFY(viewer);
        auto* progress = viewer->findChild<QLabel*>("sweep.progress"); QVERIFY(progress);
        QTRY_VERIFY2(progress->text().contains("Sweep complete"), qPrintable(progress->text()));
        const auto path = temporary_.filePath("rc-sweep.s7sweep");
        auto* save = viewer->findChild<QPushButton*>("sweep.save"); QVERIFY(save && save->isEnabled());
        QVERIFY(modalWorkflow([&] { save->click(); }, [&](QDialog* dialog) { return selectFile(dialog, path); }));
        std::ifstream saved(std::filesystem::path(path.toStdU16String()), std::ios::binary);
        const auto results = s7::SweepResults::read(saved);
        QCOMPARE(results.header().runs, std::size_t(3));
        QCOMPARE(results.available_steps(0), std::size_t(2000));
        QCOMPARE(results.display_value(2, 0, 0), 2.0);
        capture(viewer, "rc-sweep-traces", true);
        viewer->close();
        const auto cliPath = qEnvironmentVariable("S7_SWEEP_EVIDENCE_DIR");
        const auto reopen = cliPath.isEmpty() ? path : QDir(cliPath).filePath("rc.s7sweep");
        QVERIFY(fileAction("action.openSweepResults", reopen));
        viewer = window_->findChild<viewers::SweepWindow*>(); QVERIFY(viewer);
        auto* traces = viewer->findChild<viewers::LinePlotView*>("sweep.traces"); QVERIFY(traces);
        QTRY_COMPARE(traces->series().size(), 3);
        QCOMPARE(traces->series().back()->points().back(),
                 QPointF(2.0, results.display_value(2, 1999, 0)));
        viewer->close();
    }

    void liveSamplingRateSweep() {
        using namespace s7studio;
        QVERIFY(fileAction("action.open", QString(S7_GUI_EXAMPLES_DIR) + "/sweeps/oscillator-rate.s7diagram"));
        QVERIFY(modalWorkflow([&] { action("action.runSweep")->trigger(); }, [&](QDialog* dialog) {
            const auto* summary = dialog->findChild<QLabel*>("sweep.runSummary");
            auto* rates = dialog->findChild<QLineEdit*>("sweep.rates");
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (!summary || !rates || !buttons || !summary->text().startsWith("6 runs") ||
                !summary->text().contains("20–80 steps")) return false;
            rates->setText("[10, 10]");
            if (buttons->button(QDialogButtonBox::Ok)->isEnabled()) return false;
            rates->setText("[10, 20, 40]");
            if (!buttons->button(QDialogButtonBox::Ok)->isEnabled()) return false;
            capture(dialog, "rate-sweep-configuration", true);
            buttons->button(QDialogButtonBox::Ok)->click();
            return true;
        }));
        auto* viewer = window_->findChild<viewers::SweepWindow*>(); QVERIFY(viewer);
        auto* progress = viewer->findChild<QLabel*>("sweep.progress"); QVERIFY(progress);
        QTRY_VERIFY2(progress->text().contains("Sweep complete"), qPrintable(progress->text()));
        auto* save = viewer->findChild<QPushButton*>("sweep.save"); QVERIFY(save && save->isEnabled());
        const auto path = temporary_.filePath("sampling-rates.s7sweep");
        QVERIFY(modalWorkflow([&] { save->click(); }, [&](QDialog* dialog) { return selectFile(dialog, path); }));
        std::ifstream saved(std::filesystem::path(path.toStdU16String()), std::ios::binary);
        const auto results = s7::SweepResults::read(saved);
        QCOMPARE(results.header().runs, std::size_t(6));
        QVERIFY(results.header().rate_axis);
        QCOMPARE(results.header().duration_seconds.value(), 2.0);
        QCOMPARE(results.available_steps(0), std::size_t(20));
        QCOMPARE(results.available_steps(2), std::size_t(40));
        QCOMPARE(results.available_steps(4), std::size_t(80));
        capture(viewer, "rate-sweep-traces", true);
        viewer->close();
        QVERIFY(fileAction("action.openSweepResults", path));
        viewer = window_->findChild<viewers::SweepWindow*>(); QVERIFY(viewer);
        auto* tabs = viewer->findChild<QTabWidget*>("sweep.views"); QVERIFY(tabs);
        tabs->setCurrentIndex(1);
        auto* axis = viewer->findChild<QComboBox*>("sweep.x"); QVERIFY(axis);
        QTRY_COMPARE(axis->currentText(), QStringLiteral("Sampling rate (Hz)"));
        auto* group = viewer->findChild<QComboBox*>("sweep.group"); QVERIFY(group);
        QVERIFY(group->count() > 1);
        group->setCurrentIndex(1);
        auto* curve = viewer->findChild<viewers::LinePlotView*>("sweep.curve"); QVERIFY(curve);
        QTRY_COMPARE(curve->series().size(), 2);
        QCOMPARE(curve->series().front()->points().front().x(), 10.0);
        capture(viewer, "rate-sweep-reopened-response", true);
        auto* logarithmic = viewer->findChild<QCheckBox*>("sweep.logRate"); QVERIFY(logarithmic);
        logarithmic->setChecked(true);
        QTRY_COMPARE(curve->series().front()->points().front().x(), 1.0);
        viewer->close();
    }

    void newSp07Sweep() {
        using namespace s7studio;
        const auto path = s7tests::education_diagram_path(S7_GUI_EDUCATION_DIR, "sp07_filter_transfer.s7diagram");
        QFile source(QString::fromStdString(path.string()));
        QVERIFY(source.open(QIODevice::ReadOnly));
        auto document = QJsonDocument::fromJson(source.readAll()).object();
        auto run = document.value("studio_run").toObject();
        QVERIFY(run.contains("sweep"));
        run.remove("sweep");
        document["studio_run"] = run;
        QFile copy(temporary_.filePath("sp07_without_sweep.s7diagram"));
        QVERIFY(copy.open(QIODevice::WriteOnly));
        QVERIFY(copy.write(QJsonDocument(document).toJson()) > 0);
        copy.close();
        QVERIFY(fileAction("action.open", copy.fileName()));
        auto* diagram = editor(); QVERIFY(diagram);
        QVERIFY(modalWorkflow([diagram] { diagram->elementPropertiesRequested("damping"); }, [this](QDialog* properties) {
            auto* mark = properties->findChild<QToolButton*>("sweep.parameter.factor");
            if (!mark) return false;
            const bool configured = modalWorkflow([mark] { mark->click(); }, [](QDialog* axis) {
                auto* values = axis->findChild<QLineEdit*>("sweep.values");
                auto* buttons = axis->findChild<QDialogButtonBox*>();
                if (!values || !buttons) return false;
                values->setText("1.6, 3.2");
                buttons->button(QDialogButtonBox::Ok)->click();
                return true;
            });
            properties->reject();
            return configured;
        }));
        QVERIFY(modalWorkflow([&] { action("action.runSweep")->trigger(); }, [](QDialog* dialog) {
            auto* duration = dialog->findChild<QDoubleSpinBox*>("sweep.duration");
            auto* enable = dialog->findChild<QCheckBox*>("sweep.enableRates");
            auto* summary = dialog->findChild<QLabel*>("sweep.runSummary");
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (!duration || !enable || !summary || !buttons || enable->isChecked()) return false;
            duration->setValue(.251);
            if (!summary->text().startsWith("2 runs\n64 Hz\n")) return false;
            enable->setChecked(true);
            if (!summary->text().startsWith("6 runs\n64 Hz, 128 Hz, 256 Hz\n")) return false;
            buttons->button(QDialogButtonBox::Ok)->click();
            return true;
        }));
        auto* viewer = window_->findChild<viewers::SweepWindow*>(); QVERIFY(viewer);
        auto* progress = viewer->findChild<QLabel*>("sweep.progress"); QVERIFY(progress);
        QTRY_VERIFY2(progress->text().contains("Sweep complete · 6 runs"), qPrintable(progress->text()));
        viewer->close();

        const auto customSweep = [&](bool adjust) {
            return modalWorkflow([&] { action("action.runSweep")->trigger(); }, [adjust](QDialog* dialog) {
                auto* duration = dialog->findChild<QDoubleSpinBox*>("sweep.duration");
                auto* rates = dialog->findChild<QLineEdit*>("sweep.rates");
                auto* snap = dialog->findChild<QCheckBox*>("sweep.snapTimings");
                auto* buttons = dialog->findChild<QDialogButtonBox*>();
                if (!duration || !rates || !rates->isEnabled() || !snap || snap->isChecked() || !buttons) return false;
                duration->setValue(.251);
                rates->setText("[10,20]");
                snap->setChecked(adjust);
                buttons->button(QDialogButtonBox::Ok)->click();
                return true;
            });
        };
        QVERIFY(customSweep(false));
        viewer = window_->findChild<viewers::SweepWindow*>(); QVERIFY(viewer);
        progress = viewer->findChild<QLabel*>("sweep.progress"); QVERIFY(progress);
        QTRY_VERIFY2(progress->text().contains("1.25 samples"), qPrintable(progress->text()));
        const auto failure = progress->text();
        progress->setFocus();
        progress->setSelection(0, failure.size());
        QTest::keySequence(progress, QKeySequence::Copy);
        QCOMPARE(QApplication::clipboard()->text(), failure);
        viewer->close();

        auto* dock = window_->findChild<QDockWidget*>("toolWindow.problems"); QVERIFY(dock && dock->isVisible());
        auto* problems = dock->findChild<QTreeWidget*>(); QVERIFY(problems);
        const auto rows = problems->findItems(failure, Qt::MatchExactly);
        QCOMPARE(rows.size(), 1);
        problems->setCurrentItem(rows.front());
        problems->setFocus();
        QApplication::clipboard()->clear();
        QTest::keySequence(problems, QKeySequence::Copy);
        QCOMPARE(QApplication::clipboard()->text(), failure);
        QVERIFY(action("action.run")->isEnabled());

        QVERIFY(customSweep(true));
        viewer = window_->findChild<viewers::SweepWindow*>(); QVERIFY(viewer);
        progress = viewer->findChild<QLabel*>("sweep.progress"); QVERIFY(progress);
        QTRY_VERIFY2(progress->text().contains("Sweep complete · 4 runs"), qPrintable(progress->text()));
        auto* timings = viewer->findChild<QPushButton*>("sweep.timingAdjustments");
        QVERIFY(timings && timings->isVisible() && timings->text().contains("(4)"));
        QVERIFY(modalWorkflow([timings] { timings->click(); }, [](QDialog* dialog) {
            auto* warnings = dialog->findChild<QPlainTextEdit*>("sweep.timingWarnings");
            const auto text = warnings ? warnings->toPlainText() : QString();
            dialog->reject();
            return text.contains("from 0.125 s to 0.1 s") && text.contains("from 0.125 s to 0.15 s");
        }));
        QVERIFY(problems->findItems(failure, Qt::MatchExactly).isEmpty());
        QCOMPARE(diagram->scene()->elementNode("input")->element().params.at("start_time").as_double(), .125);
        viewer->close();
    }

    void sweepRunHelp() {
        QVERIFY(fileAction("action.open", QString(S7_GUI_EXAMPLES_DIR) + "/sweeps/oscillator-rate.s7diagram"));
        QVERIFY(dialogAction("action.runSweep", [](QDialog* dialog) {
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            auto* helpButton = buttons ? buttons->button(QDialogButtonBox::Help) : nullptr;
            if (!helpButton) return false;
            helpButton->click();
            auto* help = dialog->findChild<QDialog*>("dialog.help");
            const auto* browser = help ? help->findChild<QTextBrowser*>("help.browser") : nullptr;
            const bool opened = help && help->isVisible() && browser &&
                browser->source() == QUrl(QString::fromLatin1(s7studio::sweepGuidePath)) &&
                browser->toPlainText().contains("If a timing falls between samples");
            if (help) help->close();
            dialog->reject();
            return opened;
        }));
    }

    void visualSweepPresets_data() {
        QTest::addColumn<QString>("path");
        QTest::addColumn<QString>("probe");
        QTest::addColumn<QString>("traceEnd");
        QTest::addColumn<int>("runs");
        const QString labs = QStringLiteral(S7_GUI_EDUCATION_DIR) + '/';
        const QString examples = QStringLiteral(S7_GUI_EXAMPLES_DIR) + '/';
        QTest::newRow("SP03") << labs + "SP03-aliasing/sp03_aliasing.s7diagram" << QString("scope/difference") << QString("0.25") << 3;
        QTest::newRow("SP07") << labs + "SP07-filter-transfer/sp07_filter_transfer.s7diagram" << QString("scope/resonant") << QString("8") << 3;
        QTest::newRow("CT03") << labs + "CT03-sample-time/ct03_sample_time.s7diagram" << QString("scope/state") << QString() << 4;
        QTest::newRow("RLC") << examples + "linear/rlc_resonance_symplectic.s7diagram" << QString("capacitor_voltage") << QString() << 15;
        QTest::newRow("RLC-components") << examples + "frequency_response/rlc.s7diagram" << QString("f_peak_Hz") << QString() << 9;
        QTest::newRow("RLC-sine") << examples + "frequency_response/rlc_sine_sweep.s7diagram" << QString("gain_dB") << QString() << 12;
        QTest::newRow("Lorenz") << examples + "lorenz/lorenz_attractor.s7diagram" << QString("delta_x") << QString() << 3;
        QTest::newRow("predator-prey") << examples + "lotka_volterra/predator_prey.s7diagram" << QString("predator") << QString("18") << 3;
    }

    void visualSweepPresets() {
        using namespace s7studio;
        QFETCH(QString, path);
        QFETCH(QString, probe);
        QFETCH(QString, traceEnd);
        QFETCH(int, runs);
        QVERIFY(fileAction("action.open", path));
        QVERIFY(dialogAction("action.runSweep", [runs](QDialog* dialog) {
            const auto* summary = dialog->findChild<QLabel*>("sweep.runSummary");
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (!summary || !summary->text().startsWith(QStringLiteral("%1 runs\n").arg(runs)) || !buttons) return false;
            auto* run = buttons->button(QDialogButtonBox::Ok);
            if (!run->isEnabled()) return false;
            run->click();
            return true;
        }));
        auto* viewer = window_->findChild<viewers::SweepWindow*>(); QVERIFY(viewer);
        auto* progress = viewer->findChild<QLabel*>("sweep.progress"); QVERIFY(progress);
        QTRY_VERIFY2_WITH_TIMEOUT(progress->text().contains(QStringLiteral("Sweep complete · %1 runs").arg(runs)),
                                  qPrintable(progress->text()), 30000);
        auto* signal = viewer->findChild<QComboBox*>("sweep.signal");
        QVERIFY(signal && signal->findText(probe) >= 0);
        signal->setCurrentText(probe);
        const auto preset = QLatin1StringView(QTest::currentDataTag());
        if (preset == "RLC" || preset == "RLC-components") {
            auto* tabs = viewer->findChild<QTabWidget*>("sweep.views"); QVERIFY(tabs);
            if (preset == "RLC") {
                auto* metric = viewer->findChild<QComboBox*>("sweep.metric"); QVERIFY(metric);
                auto* start = viewer->findChild<QLineEdit*>("sweep.start"); QVERIFY(start);
                start->setText("20");
                metric->setCurrentText("RMS");
            }
            tabs->setCurrentIndex(2);
            auto* surface = viewer->findChild<viewers::SurfacePlotView*>("sweep.surface"); QVERIFY(surface);
            QTRY_VERIFY(surface->displayedGrid() && surface->displayedGrid()->complete());
            QCOMPARE(surface->displayedGrid()->values.size(), std::size_t(runs));
            if (preset == "RLC-components") {
                QCOMPARE(surface->displayedGrid()->values.back().real(), 0.0);
                capture(viewer, "sweep-RLC-capacitor-peak", true);
                QVERIFY(signal->findText("Q") >= 0);
                signal->setCurrentText("Q");
                const double quality = 1.0 / (40 * std::sqrt(.002));
                QTRY_VERIFY(surface->displayedGrid() && surface->displayedGrid()->complete() &&
                            std::abs(surface->displayedGrid()->values.back().real() - quality) < 1e-12);
            }
        } else if (preset == "RLC-sine") {
            auto* tabs = viewer->findChild<QTabWidget*>("sweep.views"); QVERIFY(tabs);
            tabs->setCurrentIndex(1);
            auto* curve = viewer->findChild<viewers::LinePlotView*>("sweep.curve"); QVERIFY(curve);
            QTRY_VERIFY(curve->series().size() == 1 && curve->series().front()->points().size() == runs);
            const auto points = curve->series().front()->points();
            QVERIFY(std::abs(points.front().x() - std::log10(.5)) < 1e-12);
            QVERIFY(std::abs(points.back().y() + 23.52947574419913) < 1e-8);
            capture(viewer, "sweep-RLC-sine-magnitude", true);
            QVERIFY(signal->findText("phase_deg") >= 0);
            signal->setCurrentText("phase_deg");
            QTRY_VERIFY(curve->series().size() == 1 && curve->series().front()->points().size() == runs &&
                        std::abs(curve->series().front()->points().back().y() + 178.32870851675298) < 1e-8);
        } else {
            if (!traceEnd.isEmpty()) {
                auto* end = viewer->findChild<QLineEdit*>("sweep.end"); QVERIFY(end);
                end->setText(traceEnd);
                Q_EMIT end->editingFinished();
            }
            auto* traces = viewer->findChild<viewers::LinePlotView*>("sweep.traces"); QVERIFY(traces);
            QTRY_COMPARE(traces->series().size(), runs);
        }
        capture(viewer, QStringLiteral("sweep-%1").arg(QString::fromLatin1(QTest::currentDataTag())), true);
        viewer->close();
    }

    void scopeTimeNavigation() {
        s7studio::ui::ScopeViewWindow viewer(QStringLiteral("time-range-check"));
        for (int i = 0; i <= 6000; ++i) viewer.appendSample(i * .01, std::sin(i * .01));
        viewer.show(); viewer.raise(); viewer.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&viewer));
        auto* plot = viewer.plotView();
        auto* quick = plot->quickWidget(); QVERIFY(quick);
        QTRY_COMPARE(quick->status(), QQuickWidget::Ready);
        auto* graph = quick->rootObject()->findChild<QQuickItem*>("viewer.graphs"); QVERIFY(graph);
        QTRY_VERIFY(graph->property("plotArea").toRectF().width() > 0);
        auto* fit = viewer.findChild<QCheckBox*>("scope.fitFullRun"); QVERIFY(fit && fit->isChecked());
        QCOMPARE(plot->xMax(), 60.);
        const auto area = graph->property("plotArea").toRectF();
        const auto start = graph->mapToScene({area.left() + .18 * area.width(), area.center().y()}).toPoint();
        const auto end = graph->mapToScene({area.left() + .28 * area.width(), area.center().y()}).toPoint();
        QTest::mousePress(quick, Qt::LeftButton, {}, end);
        QTest::mouseMove(quick, start);
        QTest::mouseRelease(quick, Qt::LeftButton, {}, start);
        QTRY_VERIFY(!fit->isChecked());
        QVERIFY(std::abs(plot->xMin() - 10.8) < .2);
        QVERIFY(std::abs(plot->xMax() - 16.8) < .2);
        const auto openMenu = [&] {
            QContextMenuEvent context(QContextMenuEvent::Mouse, start, quick->mapToGlobal(start));
            QApplication::sendEvent(quick, &context);
            return qobject_cast<QMenu*>(QApplication::activePopupWidget());
        };
        auto* menu = openMenu(); QVERIFY(menu);
        QCOMPARE(menu->actions().size(), 2);
        QVERIFY(modalWorkflow([&] {
            menu->setActiveAction(menu->actions().first());
            QTest::keyClick(menu, Qt::Key_Return);
        }, [](QDialog* dialog) {
            auto* lower = dialog->findChild<QLineEdit*>("scope.rangeStart");
            auto* upper = dialog->findChild<QLineEdit*>("scope.rangeEnd");
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (!lower || !upper || !buttons) return false;
            lower->setText("10"); upper->setText("11");
            buttons->button(QDialogButtonBox::Ok)->click();
            return !dialog->isVisible();
        }));
        QCOMPARE(plot->xMin(), 10.);
        QCOMPARE(plot->xMax(), 11.);
        viewer.appendSample(60.01, 0);
        QMetaObject::invokeMethod(&viewer, "refreshPlot", Qt::DirectConnection);
        QCOMPARE(plot->xMin(), 10.);
        QCOMPARE(plot->xMax(), 11.);
        menu = openMenu(); QVERIFY(menu);
        menu->setActiveAction(menu->actions().last());
        QTest::keyClick(menu, Qt::Key_Return);
        QVERIFY(fit->isChecked());
        QCOMPARE(plot->xMax(), 60.01);
    }

    void scopeAnalysisWorkspace() {
        using namespace s7studio;
        auto source = std::make_shared<observation::ObservationSource>(42);
        source->setProvenance({{"dt_seconds", 1./1024},
            {"rate", QJsonObject{{"numerator", "1024"}, {"denominator", "1"}}}});
        const auto a = source->channel(QStringLiteral("analysis/a"));
        const auto b = source->channel(QStringLiteral("analysis/b"));
        const auto c = source->channel(QStringLiteral("analysis/c"));
        for (int step = 0; step < 1024; ++step) {
            const double time = static_cast<double>(step)/1024;
            const double phase = 2*std::numbers::pi*25*time;
            QVERIFY(source->append({a, step, time, std::sin(phase)}));
            QVERIFY(source->append({b, step, time, std::cos(phase)}));
            QVERIFY(source->append({c, step, time, .5*std::sin(3*phase)}));
        }
        QVERIFY(source->finish());
        ui::ScopeViewWindow viewer(QStringLiteral("analysis"));
        viewer.attachSource(source, {{QStringLiteral("a"), a}, {QStringLiteral("b"), b}, {QStringLiteral("c"), c}});
        while (viewer.refreshSource()) {}
        viewer.resize(1250, 720);
        viewer.show(); viewer.raise(); viewer.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&viewer));
        auto* tabs = viewer.findChild<QTabWidget*>(QStringLiteral("scope.analysisTabs")); QVERIFY(tabs);
        auto* save = viewer.findChild<QPushButton*>(QStringLiteral("scope.saveRun")); QVERIFY(save);
        QVERIFY(save->width() <= 30 && !save->icon().isNull() && !save->toolTip().isEmpty());
        QVERIFY(tabs->y() < viewer.height()/4);
        auto* full = viewer.findChild<QPushButton*>(QStringLiteral("scope.fullAnalysisRange")); QVERIFY(full);
        auto* analyze = viewer.findChild<QPushButton*>(QStringLiteral("scope.analyze")); QVERIFY(analyze);
        QVERIFY(!full->icon().isNull() && !full->toolTip().isEmpty());
        auto* intervalStart = viewer.findChild<QDoubleSpinBox*>(QStringLiteral("scope.analysisStart")); QVERIFY(intervalStart);
        auto* intervalEnd = viewer.findChild<QDoubleSpinBox*>(QStringLiteral("scope.analysisEnd")); QVERIFY(intervalEnd);
        QCOMPARE(intervalStart->value(), 0.);
        QCOMPARE(intervalEnd->value(), 1023./1024);
        QCOMPARE(intervalEnd->findChild<QLabel*>("control.numberReadout")->text(),
            QString::number(intervalEnd->value(), 'g', 5) + QStringLiteral(" s"));
        auto* status = viewer.findChild<QLabel*>(QStringLiteral("scope.analysisStatus")); QVERIFY(status);
        analyze->click();
        QTRY_VERIFY(status->text().contains(QStringLiteral("1024 exact positions")));
        intervalEnd->setValue(.5);
        viewer.refreshSource();
        QCOMPARE(intervalEnd->value(), .5);
        analyze->click();
        QTRY_VERIFY(status->text().contains(QStringLiteral("513 exact positions")));
        full->click(); analyze->click();
        QTRY_VERIFY(status->text().contains(QStringLiteral("1024 exact positions")));
        tabs->setCurrentIndex(1);
        auto* spectrum = viewer.findChild<viewers::SpectrumView*>(); QVERIFY(spectrum);
        QTRY_VERIFY(spectrum->result().has_value());
        QCOMPARE(spectrum->result()->state, analysis::SpectrumResult::State::Ready);
        QTRY_COMPARE(spectrum->result()->traces.size(), std::size_t(3));
        auto* offset = spectrum->findChild<QDoubleSpinBox*>("spectrum.frequencyOffset");
        auto* marker = spectrum->findChild<QLabel*>("spectrum.markerText");
        QVERIFY(offset && marker);
        offset->setValue(1000);
        QVERIFY(marker->text().contains("a peak • 1025 Hz"));
        QVERIFY(marker->text().contains("[unit unspecified]"));
        offset->setValue(0);
        auto* allInputs = spectrum->findChild<QCheckBox*>(QStringLiteral("spectrum.allInputs"));
        QVERIFY(allInputs && allInputs->isChecked());
        QVERIFY(!spectrum->plotView()->bridge()->instrumentTheme);
        QVERIFY(std::abs(spectrum->result()->traces[0].values[25]-1.) < 1e-10);
        QVERIFY(std::abs(spectrum->result()->traces[2].values[75]-.5) < 1e-10);
        auto* frequencyRange = spectrum->findChild<QComboBox*>(QStringLiteral("spectrum.frequencyRange")); QVERIFY(frequencyRange);
        QCOMPARE(frequencyRange->currentIndex(), 0);
        QVERIFY(spectrum->plotView()->xMax() > 75 && spectrum->plotView()->xMax() < 150);
        frequencyRange->setCurrentIndex(1);
        QCOMPARE(spectrum->plotView()->xMax(), 512.);
        frequencyRange->setCurrentIndex(0);
        QVERIFY(spectrum->plotView()->series().size() >= 6);
        for (int i = 0; i < 3; ++i) {
            auto* line = spectrum->plotView()->series()[i == 0 ? 0 : i*2];
            QVERIFY(line->isVisible() && !line->points().isEmpty());
            QVERIFY(line->name().startsWith(QString(QChar('a' + i))));
        }
        allInputs->setChecked(false);
        QTRY_VERIFY(spectrum->result().has_value() && spectrum->result()->state == analysis::SpectrumResult::State::Ready
            && spectrum->result()->traces.empty());
        allInputs->setChecked(true);
        QTRY_VERIFY(spectrum->result().has_value() && spectrum->result()->traces.size() == 3);
        QVERIFY(spectrum->controlPanel()->width() <= 275);
        QVERIFY(spectrum->plotView()->width() >= tabs->width()*2/3);
        capture(&viewer, "scope-analysis-spectrum", true);
        auto* toggleControls = viewer.findChild<QToolButton*>(QStringLiteral("scope.toggleAnalysisControls"));
        QVERIFY(toggleControls && toggleControls->isVisible() && !toggleControls->toolTip().isEmpty());
        const int plotWidth = spectrum->plotView()->width();
        toggleControls->click();
        QTRY_VERIFY(!spectrum->controlPanel()->isVisible());
        QTRY_VERIFY(spectrum->plotView()->width() > plotWidth + 200);
        capture(&viewer, "scope-analysis-spectrum-full-width", true);
        toggleControls->click();
        QTRY_VERIFY(spectrum->controlPanel()->isVisible());
        tabs->setCurrentIndex(2);
        auto* correlation = tabs->widget(2)->findChild<viewers::PairAnalysisView*>();
        if (!correlation) correlation = qobject_cast<viewers::PairAnalysisView*>(tabs->widget(2));
        QVERIFY(correlation);
        QTRY_VERIFY(correlation->result().has_value());
        QCOMPARE(correlation->result()->state, analysis::PairResult::State::Ready);
        QVERIFY(!correlation->plotView()->bridge()->instrumentTheme);
        QVERIFY(correlation->controlPanel()->width() <= 275);
        QVERIFY(correlation->plotView()->width() >= tabs->width()*2/3);
        capture(&viewer, "scope-analysis-correlation", true);
        auto* correlationMode = correlation->findChild<QComboBox*>(QStringLiteral("pair.mode")); QVERIFY(correlationMode);
        correlationMode->setCurrentIndex(1);
        QTRY_VERIFY(correlation->result().has_value());
        QCOMPARE(correlation->result()->state, analysis::PairResult::State::Ready);
        QCOMPARE(correlation->result()->lags[correlation->result()->peakIndex], 0);
        capture(&viewer, "scope-analysis-autocorrelation", true);
        tabs->setCurrentIndex(3);
        auto* trajectory = qobject_cast<viewers::PairAnalysisView*>(tabs->widget(3)); QVERIFY(trajectory);
        QTRY_VERIFY(trajectory->result().has_value());
        QCOMPARE(trajectory->result()->state, analysis::PairResult::State::Ready);
        QVERIFY(!trajectory->plotView()->bridge()->instrumentTheme);
        QVERIFY(trajectory->controlPanel()->width() <= 275);
        QVERIFY(trajectory->plotView()->width() >= tabs->width()*2/3);
        capture(&viewer, "scope-analysis-trajectory", true);
        tabs->setCurrentIndex(0);
        capture(&viewer, "scope-analysis-time", true);
        auto* setting = window_->findChild<QAction*>(QStringLiteral("settings.scopeAnalysisLimit")); QVERIFY(setting);
        QVERIFY(modalWorkflow([&] { setting->trigger(); }, [](QDialog* dialog) {
            auto* limit = dialog->findChild<QComboBox*>(QStringLiteral("scope.analysisSampleLimit"));
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (!limit || !buttons) return false;
            limit->setCurrentIndex(limit->findData(4096));
            QTest::mouseClick(buttons->button(QDialogButtonBox::Ok), Qt::LeftButton);
            return true;
        }));
        QCOMPARE(QSettings{}.value(QStringLiteral("scope/analysisSampleLimit")).toInt(), 4096);
        QSettings{}.setValue(QStringLiteral("scope/analysisSampleLimit"), 64);
        analyze->click();
        QTRY_VERIFY(status->text().contains(QStringLiteral("64 exact positions"))
            && status->text().contains(QStringLiteral("newest samples")));
        tabs->setCurrentIndex(1);
        QTRY_VERIFY(spectrum->result().has_value());
        QCOMPARE(spectrum->result()->firstStep, std::int64_t(960));
        viewer.resize(900, 520);
        QTRY_VERIFY(spectrum->plotView()->width() >= 550);
        auto* runSelector = viewer.findChild<QComboBox*>("scope.analysisRun");
        QVERIFY(runSelector);
        auto* fromLabel = viewer.findChild<QLabel*>("scope.analysisFromLabel");
        QVERIFY(fromLabel);
        QVERIFY(runSelector->geometry().right() < fromLabel->geometry().left());
        QVERIFY(fromLabel->geometry().right() < intervalStart->geometry().left());
        capture(&viewer, "scope-analysis-compact-900", true);
        auto nextRun = std::make_shared<observation::ObservationSource>(43);
        const auto nextChannel = nextRun->channel(QStringLiteral("analysis/a"));
        for (int step = 1; step <= 1024; ++step)
            QVERIFY(nextRun->append({nextChannel, step, step/1024., std::sin(2*std::numbers::pi*32*step/1024.)}));
        QVERIFY(nextRun->finish());
        viewer.attachSource(nextRun, {{QStringLiteral("a"), nextChannel}});
        while (viewer.refreshSource()) {}
        QCOMPARE(intervalStart->value(), 1./1024);
        QCOMPARE(intervalEnd->value(), 1.);
    }

    // Viewer printing (P02/P05): Scope saves the visible range or the whole
    // run as a PDF without a preview; the Live Oscilloscope's print button
    // opens the preview of the current tab; freeze buttons exist.
    void printViewers() {
        QVERIFY(fileAction("action.open", QString(S7_GUI_EXAMPLES_DIR) + "/spectrum/two_tone_sum.s7diagram"));
        auto* manager = window_->findChild<s7studio::viewers::ViewerManager*>(); QVERIFY(manager);
        auto* scope = dynamic_cast<s7studio::ui::ScopeViewWindow*>(manager->openObserver("Scope", "scope")); QVERIFY(scope);
        auto* live = dynamic_cast<s7studio::ui::LiveOscilloscopeWindow*>(manager->openObserver("LiveOscilloscope", "live")); QVERIFY(live);
        scope->resize(1100, 640); live->resize(1100, 640);
        auto* runner = window_->findChild<s7studio::LocalSchemaRunner*>(); QVERIFY(runner);
        QSignalSpy completed(runner, &s7studio::LocalSchemaRunner::runCompleted);
        QVERIFY(configureAndRun(4, 1024));
        QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 15000);
        QTRY_VERIFY(scope->source() && scope->source()->status().finished);
        while (scope->refreshSource()) {}
        QVERIFY(scope->findChild<QToolButton*>("scope.freeze"));
        scope->show();
        capture(scope, "scope-with-print-buttons");
        auto* scopePrint = scope->findChild<QToolButton*>("scope.print"); QVERIFY(scopePrint && scopePrint->text().isEmpty() == !scopePrint->icon().isNull());
        auto* savePdf = scope->findChild<QAction*>("scope.savePdf"); QVERIFY(savePdf);
        auto* wholeRun = scope->findChild<QAction*>("scope.printWholeRun"); QVERIFY(wholeRun && wholeRun->isCheckable());
        const auto pdfText = [](const QString& path) {
            QProcess process;
            const auto tool = QStandardPaths::findExecutable("pdftotext");
            if (tool.isEmpty()) return QString();
            process.start(tool, {"-enc", "UTF-8", path, "-"});
            process.waitForFinished(20000);
            return QString::fromUtf8(process.readAllStandardOutput());
        };
        for (const bool whole : {false, true}) {
            wholeRun->setChecked(whole);
            const auto path = temporary_.filePath(whole ? "scope-whole.pdf" : "scope-visible.pdf");
            QVERIFY(modalWorkflow([savePdf] { savePdf->trigger(); }, [&path](QDialog* file) { return selectFile(file, path); }));
            QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(QString::fromLatin1(file.readAll()).count(QRegularExpression(QStringLiteral("/Type\\s*/Page(?![s\\w])"))), 1);
            if (const auto text = pdfText(path); !text.isEmpty()) {
                QVERIFY2(text.contains("Scope \u00B7 scope"), qPrintable(text.left(400)));
                QVERIFY(text.contains(whole ? "Whole run: model time" : "Visible range: model time"));
                QVERIFY(text.contains("model time (s)"));
            }
            if (const auto directory = qEnvironmentVariable("S7_USABILITY_CAPTURE_DIR"); !directory.isEmpty())
                QFile::copy(path, directory + '/' + QFileInfo(path).fileName());
        }
        live->show();
        auto* livePrint = live->findChild<QToolButton*>("live.print"); QVERIFY(livePrint);
        QVERIFY(live->findChild<QPushButton*>("live.freeze"));
        int pages = 0;
        QVERIFY(modalWorkflow([livePrint] { livePrint->click(); }, [&pages](QDialog* dialog) {
            auto* preview = dialog->findChild<QPrintPreviewWidget*>("print.previewPages");
            auto* close = dialog->findChild<QPushButton*>("print.close");
            if (!preview || !close) return false;
            pages = preview->pageCount();
            capture(dialog, "print-live-oscilloscope");
            close->click();
            return true;
        }));
        QCOMPARE(pages, 1);
    }

    // 3D printing (P04): the trajectory view prints as an embedded image
    // captured from the Qt Quick 3D scene, stating its pixel size.
    void print3DTrajectory() {
        if (!graphicsAvailable_) QSKIP("OpenGL unavailable: Qt Quick 3D printing was not tested");
        QVERIFY(fileAction("action.open", QString(S7_GUI_EXAMPLES_DIR) + "/3int_helix_phase_trajectory.s7diagram"));
        QString observerId;
        for (const auto& node : scene()->elementNodes())
            if (node->element().type == "PhaseTrajectory3D") observerId = QString::fromStdString(node->element().id);
        QVERIFY(!observerId.isEmpty());
        auto* manager = window_->findChild<s7studio::viewers::ViewerManager*>(); QVERIFY(manager);
        auto* viewer = manager->openObserver("PhaseTrajectory3D", observerId); QVERIFY(viewer);
        viewer->widget()->resize(900, 700); viewer->widget()->show();
        auto* runner = window_->findChild<s7studio::LocalSchemaRunner*>(); QVERIFY(runner);
        QSignalSpy completed(runner, &s7studio::LocalSchemaRunner::runCompleted);
        QVERIFY(configureAndRun(2));
        QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 20000);
        for (auto* quick : viewer->widget()->findChildren<QQuickWidget*>()) QTRY_COMPARE(quick->status(), QQuickWidget::Ready);
        QTest::qWait(300);
        QVERIFY(viewer->widget()->findChild<QToolButton*>("trajectory.freeze"));
        auto* savePdf = viewer->widget()->findChild<QAction*>("trajectory.savePdf"); QVERIFY(savePdf);
        const auto path = temporary_.filePath("trajectory.pdf");
        QVERIFY(modalWorkflow([savePdf] { savePdf->trigger(); }, [&path](QDialog* file) { return selectFile(file, path); }));
        QFile file(path); QVERIFY2(file.open(QIODevice::ReadOnly), "the 3D view was not printed");
        const auto pdf = QString::fromLatin1(file.readAll());
        QCOMPARE(pdf.count(QRegularExpression(QStringLiteral("/Type\\s*/Page(?![s\\w])"))), 1);
        QVERIFY(pdf.contains(QRegularExpression(QStringLiteral("/Subtype\\s*/Image"))));
        const auto tool = QStandardPaths::findExecutable("pdftotext");
        if (!tool.isEmpty()) {
            QProcess process; process.start(tool, {"-enc", "UTF-8", path, "-"}); process.waitForFinished(20000);
            QVERIFY(QString::fromUtf8(process.readAllStandardOutput()).contains("3D view printed as a"));
        }
        if (const auto directory = qEnvironmentVariable("S7_USABILITY_CAPTURE_DIR"); !directory.isEmpty())
            QFile::copy(path, directory + "/trajectory.pdf");
    }

    void spectrumReferenceExamples_data() {
        QTest::addColumn<QString>("example");
        QTest::newRow("three-bin-tones") << QStringLiteral("three_bin_tones");
        QTest::newRow("two-tone-sum") << QStringLiteral("two_tone_sum");
        QTest::newRow("off-bin-tone") << QStringLiteral("off_bin_tone");
    }
    void spectrumReferenceExamples() {
        QFETCH(QString, example);
        QVERIFY(fileAction("action.open", QString(S7_GUI_EXAMPLES_DIR) + "/spectrum/" + example + ".s7diagram"));
        auto* manager = window_->findChild<s7studio::viewers::ViewerManager*>(); QVERIFY(manager);
        auto* scope = dynamic_cast<s7studio::ui::ScopeViewWindow*>(manager->openObserver("Scope", "scope")); QVERIFY(scope);
        auto* live = dynamic_cast<s7studio::ui::LiveOscilloscopeWindow*>(manager->openObserver("LiveOscilloscope", "live")); QVERIFY(live);
        scope->resize(1250, 720); live->resize(1250, 720);
        auto* runner = window_->findChild<s7studio::LocalSchemaRunner*>(); QVERIFY(runner);
        QSignalSpy completed(runner, &s7studio::LocalSchemaRunner::runCompleted);
        QVERIFY(configureAndRun(4, 1024));
        QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 15000);
        QVERIFY(completed.last()[0].toBool());
        QTRY_VERIFY(scope->source() && scope->source()->status().finished);
        while (scope->refreshSource()) {}
        auto* start = scope->findChild<QDoubleSpinBox*>("scope.analysisStart"); QVERIFY(start);
        auto* end = scope->findChild<QDoubleSpinBox*>("scope.analysisEnd"); QVERIFY(end);
        QTRY_COMPARE(start->value(), 1. / 1024);
        QTRY_COMPARE(end->value(), 4.);
        QCOMPARE(end->findChild<QLabel*>("control.numberReadout")->text(),
            QString::number(end->value(), 'g', 5) + QStringLiteral(" s"));
        auto* analyze = scope->findChild<QPushButton*>("scope.analyze"); QVERIFY(analyze);
        analyze->click();
        auto* tabs = scope->findChild<QTabWidget*>("scope.analysisTabs"); QVERIFY(tabs);
        tabs->setCurrentIndex(1);
        auto* spectrum = scope->findChild<s7studio::viewers::SpectrumView*>(); QVERIFY(spectrum);
        QTRY_VERIFY(spectrum->result() && spectrum->result()->state == s7studio::analysis::SpectrumResult::State::Ready);
        const auto& result = *spectrum->result();
        QCOMPARE(result.size, std::size_t(4096));
        QVERIFY(std::abs(result.binSpacing-.25) < 1e-12);
        const auto near = [&](std::size_t channel, std::size_t bin, double expected, double tolerance) {
            QVERIFY(channel < result.traces.size());
            QVERIFY(std::abs(result.traces[channel].values[bin]-expected) < tolerance);
        };
        if (example == "three_bin_tones") {
            QCOMPARE(result.traces.size(), std::size_t(3));
            near(0, 128, 1., 1e-9); near(1, 384, .5, 1e-9); near(2, 640, .25, 1e-9);
            QVERIFY(spectrum->plotView()->xMax() > 160 && spectrum->plotView()->xMax() < 220);
        } else if (example == "two_tone_sum") {
            QCOMPARE(result.traces.size(), std::size_t(1));
            near(0, 0, .1, 1e-9); near(0, 128, 1., 1e-9); near(0, 384, .25, 1e-9);
            QVERIFY(spectrum->plotView()->xMax() > 96 && spectrum->plotView()->xMax() < 140);
        } else {
            QCOMPARE(result.traces.size(), std::size_t(1));
            near(0, 130, 1., 1e-9);
            QVERIFY(spectrum->plotView()->xMax() > 32.5 && spectrum->plotView()->xMax() < 70);
        }
        auto* range = spectrum->findChild<QComboBox*>("spectrum.frequencyRange"); QVERIFY(range);
        range->setCurrentIndex(1);
        QCOMPARE(spectrum->plotView()->xMax(), 512.);
        range->setCurrentIndex(0);
        scope->raise(); scope->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(scope));
        capture(scope, "spectrum-example-" + example, true);
        QTRY_VERIFY(!live->displayedFrame().steps.empty());
        const auto& frame = live->displayedFrame();
        QCOMPARE(frame.channels.size(), result.traces.size());
        QCOMPARE(frame.rateNumerator, std::uint64_t(1024));
        for (qsizetype channel = 0; channel < frame.channels.size(); ++channel) {
            double minimum = std::numeric_limits<double>::infinity();
            double maximum = -minimum;
            double sum = 0;
            for (std::size_t step = 0; step < frame.steps.size(); ++step) {
                const auto value = frame.values[step*static_cast<std::size_t>(frame.channels.size())+static_cast<std::size_t>(channel)];
                minimum = std::min(minimum, value); maximum = std::max(maximum, value); sum += value;
            }
            if (example == "three_bin_tones") {
                const double amplitude = channel == 0 ? 1. : channel == 1 ? .5 : .25;
                QVERIFY(std::abs(maximum-amplitude) < 1e-9 && std::abs(minimum+amplitude) < 1e-9);
            } else if (example == "two_tone_sum") {
                QVERIFY(std::abs(sum/frame.steps.size()-.1) < 1e-9);
            } else {
                QVERIFY(maximum > .999 && minimum < -.999);
            }
        }
        auto* timeScale = live->findChild<QDoubleSpinBox*>("live.timeScale"); QVERIFY(timeScale);
        timeScale->setValue(.02);
        QTRY_VERIFY(std::abs((live->plotView()->xMax()-live->plotView()->xMin())-.2) < .002);
        if (example == "three_bin_tones") QVERIFY(live->plotView()->yMin() < -1. && live->plotView()->yMax() > 1.);
        live->raise(); live->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(live));
        auto* liveControls = live->findChild<QWidget*>("live.controls"); QVERIFY(liveControls);
        auto* freeze = live->findChild<QPushButton*>("live.freeze"); QVERIFY(freeze);
        auto* follow = live->findChild<QPushButton*>("live.follow"); QVERIFY(follow);
        auto* toggle = live->findChild<QToolButton*>("live.controlsToggle"); QVERIFY(toggle);
        QVERIFY2(liveControls->width() <= 285 && live->plotView()->width() >= 900,
            qPrintable(QStringLiteral("controls=%1 plot=%2 window=%3")
                .arg(liveControls->width()).arg(live->plotView()->width()).arg(live->width())));
        QVERIFY(freeze->width() <= 30 && follow->width() <= 30 && toggle->width() <= 30);
        QVERIFY(!freeze->toolTip().isEmpty() && !follow->toolTip().isEmpty() && !toggle->toolTip().isEmpty());
        QTest::mouseMove(freeze, freeze->rect().center()); QCoreApplication::processEvents();
        capture(live, "live-spectrum-example-" + example, true);
        if (example == "three_bin_tones") {
            live->resize(900, 520);
            QTRY_VERIFY(live->plotView()->width() >= 580 && liveControls->width() <= 285);
            capture(live, "live-spectrum-example-compact-900", true);
        }
        auto* liveTabs = live->findChild<QTabWidget*>("live.views"); QVERIFY(liveTabs);
        liveTabs->setCurrentIndex(1);
        auto* liveSpectrum = live->findChild<s7studio::viewers::SpectrumView*>(); QVERIFY(liveSpectrum);
        QTRY_VERIFY(liveSpectrum->result() && liveSpectrum->result()->state == s7studio::analysis::SpectrumResult::State::Ready);
        QCOMPARE(liveSpectrum->result()->size, std::size_t(4096));
        QVERIFY(std::abs(liveSpectrum->result()->binSpacing-.25) < 1e-12);
        auto* liveRange = liveSpectrum->controlPanel()->findChild<QComboBox*>("spectrum.frequencyRange"); QVERIFY(liveRange);
        QCOMPARE(liveRange->currentIndex(), 0);
        QVERIFY(liveSpectrum->plotView()->xMax() < 512.);
        liveRange->setCurrentIndex(1);
        QCOMPARE(liveSpectrum->plotView()->xMax(), 512.);
        liveRange->setCurrentIndex(0);
        if (example == "off_bin_tone") {
            QVERIFY(std::abs(liveSpectrum->result()->values[130]-1.) < 1e-9);
            QVERIFY(liveSpectrum->plotView()->xMax() > 32.5 && liveSpectrum->plotView()->xMax() < 70);
        } else {
            QVERIFY(std::abs(liveSpectrum->result()->values[128]-1.) < 1e-9);
            if (example == "three_bin_tones") {
                auto* channel = liveSpectrum->controlPanel()->findChild<QComboBox*>("spectrum.channel"); QVERIFY(channel);
                channel->setCurrentIndex(1);
                QTRY_VERIFY(liveSpectrum->result() && liveSpectrum->result()->state == s7studio::analysis::SpectrumResult::State::Ready);
                QVERIFY(std::abs(liveSpectrum->result()->values[384]-.5) < 1e-9);
                channel->setCurrentIndex(2);
                QTRY_VERIFY(liveSpectrum->result() && liveSpectrum->result()->state == s7studio::analysis::SpectrumResult::State::Ready);
                QVERIFY(std::abs(liveSpectrum->result()->values[640]-.25) < 1e-9);
                channel->setCurrentIndex(0);
                QTRY_VERIFY(liveSpectrum->result() && liveSpectrum->result()->state == s7studio::analysis::SpectrumResult::State::Ready);
            } else {
                QVERIFY(std::abs(liveSpectrum->result()->values[384]-.25) < 1e-9);
                QVERIFY(std::abs(liveSpectrum->result()->values[0]-.1) < 1e-9);
            }
        }
        QTest::mouseMove(freeze, freeze->rect().center()); QCoreApplication::processEvents();
        capture(live, "live-fft-example-" + example, true);
        if (example == "off_bin_tone") {
            end->setValue(1.);
            analyze->click();
            QTRY_VERIFY(spectrum->result() && spectrum->result()->state == s7studio::analysis::SpectrumResult::State::Ready
                && spectrum->result()->size == 1024);
            const auto& shorter = *spectrum->result();
            QCOMPARE(shorter.binSpacing, 1.);
            QVERIFY(std::abs(shorter.traces.front().values[32] - .8488) < .001);
            QVERIFY(std::abs(shorter.traces.front().values[33] - .8488) < .001);
        }
    }

    void liveOscilloscopePrototype() {
        QVERIFY(fileAction("action.open", QString(S7_GUI_EXAMPLES_DIR) + "/2int_osc.s7diagram"));
        auto* runner = window_->findChild<s7studio::LocalSchemaRunner*>(); QVERIFY(runner);
        auto* manager = window_->findChild<s7studio::viewers::ViewerManager*>(); QVERIFY(manager);
        QVERIFY(QMetaObject::invokeMethod(editor(), "elementNodeDoubleClicked", Qt::DirectConnection,
            Q_ARG(QString, "live_1"), Q_ARG(QString, "LiveOscilloscope"), Q_ARG(int, 1)));
        auto* viewer = dynamic_cast<s7studio::ui::LiveOscilloscopeWindow*>(manager->find("LiveOscilloscope", "live_1")); QVERIFY(viewer);
        QSignalSpy completed(runner, &s7studio::LocalSchemaRunner::runCompleted);
        QVERIFY(configureAndRun(2)); QTRY_COMPARE(completed.count(), 1);
        QVERIFY(completed.last()[0].toBool()); QVERIFY(runner->recordedSource()); // scope_1 records beside live_1
        QTRY_VERIFY(!viewer->displayedFrame().steps.empty());
        QTRY_COMPARE(viewer->displayedFrame().steps.back(), std::int64_t(2000));
        auto* quick = viewer->plotView()->quickWidget(); QVERIFY(quick); QTRY_COMPARE(quick->status(), QQuickWidget::Ready);
        viewer->raise(); viewer->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(viewer));
        auto* count = viewer->findChild<QSpinBox*>("live.samples"); QVERIFY(count);
        // A pointer left over the plot by an earlier test holds the frame for inspection.
        QTest::mouseMove(count, count->rect().center());
        count->setValue(1001); QCOMPARE(runner->liveSources()["live_1"]->capacity(), std::size_t(1001));
        auto* seconds = viewer->findChild<QLineEdit*>("live.seconds"); QVERIFY(seconds);
        seconds->setFocus(); seconds->selectAll(); QTest::keyClicks(seconds, "0.5"); QTest::keyClick(seconds, Qt::Key_Return);
        QTRY_COMPARE(count->value(), 501);
        viewer->findChild<QDoubleSpinBox*>("live.timeScale")->setValue(.05);
        QTRY_COMPARE(viewer->plotView()->xMin(), 1.5);
        auto* graph = quick->rootObject()->findChild<QQuickItem*>("viewer.graphs"); QVERIFY(graph);
        const auto area = graph->property("plotArea").toRectF(); QVERIFY(area.width() > 0);
        const auto center = graph->mapToScene(area.center()).toPoint();
        // Without a window manager another top-level window can end up stacked
        // over the viewer, which then never sees the pointer; raise it first.
        viewer->raise(); viewer->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(viewer));
        QTRY_COMPARE(QApplication::topLevelAt(quick->mapToGlobal(center)), viewer);
        QVERIFY(hoverUntil(quick, [center] { return center; }, [&] { return viewer->plotView()->bridge()->cursorVisible; }));
        auto* readout = viewer->findChild<QLabel*>("live.readout"); QVERIFY(readout);
        QTRY_VERIFY(readout->text().contains("Stored sample")); QVERIFY(readout->text().contains("step"));
        const auto index = viewer->displayedFrame().nearest(viewer->plotView()->bridge()->cursorX); QVERIFY(index);
        QVERIFY(readout->text().contains(QString::number(viewer->displayedFrame().values[*index], 'g', 5)));
        capture(viewer, "live-oscilloscope-hover");
        // Pointer on the trace: a ring marks the nearest stored sample. The frame
        // and y range can still change after the time-scale edit, so each attempt
        // re-reads them instead of holding a reference to one frame.
        auto* view = viewer->plotView();
        double hoveredTime = 0;
        const auto onTrace = [&] {
            const auto& shown = viewer->displayedFrame();
            const auto sample = *shown.nearest((view->xMin()+view->xMax())/2);
            hoveredTime = shown.plottedTime(sample);
            return graph->mapToScene(QPointF(area.left()+(hoveredTime-view->xMin())/(view->xMax()-view->xMin())*area.width(),
                area.top()+(view->yMax()-shown.values[sample*static_cast<std::size_t>(shown.channels.size())])/(view->yMax()-view->yMin())*area.height())).toPoint();
        };
        auto* tip = quick->rootObject()->findChild<QQuickItem*>("viewer.hoverTip"); QVERIFY(tip);
        QVERIFY(hoverUntil(quick, onTrace, [&] { return view->bridge()->hoverMarkers.size() == 1 && tip->isVisible(); }));
        QVERIFY(view->bridge()->hoverTip.last().toMap()["text"].toString().startsWith(viewer->displayedFrame().channels.front().name + " = "));
        // The one-pixel nudge may pick a neighbouring sample.
        QVERIFY(std::abs(view->bridge()->hoverMarkers.front().toMap()["x"].toDouble() - hoveredTime)
                <= 2*(view->xMax()-view->xMin())/area.width());
        capture(viewer, "live-oscilloscope-hover-tip", true);
        QTest::mouseMove(quick, center);
        auto* cursor = quick->rootObject()->findChild<QQuickItem*>("viewer.sampleCursor"); QVERIFY(cursor);
        QVERIFY(cursor->isVisible());
        const auto lower = viewer->plotView()->xMin(), upper = viewer->plotView()->xMax();
        viewer->plotView()->setXRange(upper + .1, upper + .2);
        QTRY_VERIFY(!cursor->isVisible());
        viewer->plotView()->setXRange(lower, upper);
        QTRY_VERIFY(cursor->isVisible());
        auto* freeze = viewer->findChild<QPushButton*>("live.freeze"); QTest::mouseClick(freeze, Qt::LeftButton); QVERIFY(freeze->isChecked());
        const auto frameEnd = viewer->displayedFrame().steps.back();
        count->setValue(128); manager->refreshViews(); QCOMPARE(viewer->displayedFrame().steps.back(), frameEnd);
        capture(viewer, "live-oscilloscope-frozen");
        auto* follow = viewer->findChild<QPushButton*>("live.follow"); QVERIFY(follow);
        QTest::mouseMove(follow, follow->rect().center()); QTest::mouseClick(follow, Qt::LeftButton);
        QTRY_COMPARE(runner->liveSources()["live_1"]->capacity(), std::size_t(128));
        viewer->close(); QVERIFY(!viewer->isVisible());
        manager->openObserver("LiveOscilloscope", "live_1"); QTRY_VERIFY(viewer->isVisible());
        action("action.reset")->trigger(); QVERIFY(viewer->displayedFrame().steps.empty());
    }
    void liveOscilloscopeTwoChannels600Seconds() {
        using namespace s7studio;
        QVERIFY(fileAction("action.open", QString(S7_GUI_EXAMPLES_DIR) + "/symplectic_osc_live.s7diagram"));
        auto* runner = window_->findChild<LocalSchemaRunner*>(); QVERIFY(runner);
        auto* manager = window_->findChild<viewers::ViewerManager*>(); QVERIFY(manager);
        auto* viewer = dynamic_cast<ui::LiveOscilloscopeWindow*>(manager->openObserver("LiveOscilloscope", "live_1")); QVERIFY(viewer);
        QSignalSpy complete(runner, &LocalSchemaRunner::runCompleted);
        QVERIFY(configureAndRun(600)); QTRY_COMPARE_WITH_TIMEOUT(complete.count(), 1, 30000);
        QVERIFY(complete.last()[0].toBool());
        QTRY_VERIFY(!viewer->displayedFrame().steps.empty());
        QTRY_COMPARE(viewer->displayedFrame().steps.back(), std::int64_t(600000));
        QCOMPARE(viewer->displayedFrame().channels.size(), 2);
        auto* plot = viewer->plotView();
        QTRY_COMPARE(plot->xMax(), 600.); QCOMPARE(plot->xMin(), 580.);
        QTRY_VERIFY(!plot->series()[0]->points().isEmpty() && !plot->series()[1]->points().isEmpty());
        const auto frame = viewer->displayedFrame();
        // Independent closed form for the symplectic update, observed one causal step later.
        const double theta = 2*std::asin(.001/2), n = 599999;
        const double position = std::sin(n*theta)/std::cos(theta/2);
        const double velocity = std::cos((n-.5)*theta)/std::cos(theta/2);
        QVERIFY(std::abs(frame.values.back()-velocity) < 1e-9);
        QVERIFY(std::abs(frame.values[frame.values.size()-2]-position) < 1e-9);
        capture(viewer, "live-two-channels-600s", true);
        viewer->findChild<QPushButton*>("live.freeze")->setChecked(true);
        viewer->findChild<QDoubleSpinBox*>("live.channel.0.offset")->setValue(.4);
        QTRY_COMPARE(plot->series()[0]->points().back().y(), frame.values[frame.values.size()-2]+.4);
        const auto geometry = plot->geometry();
        auto* graph = plot->quickWidget()->rootObject()->findChild<QQuickItem*>("viewer.graphs"); QVERIFY(graph);
        auto* entry = visualItem(plot->quickWidget()->rootObject(), "viewer.legend.channel.1"); QVERIFY(entry);
        QTest::mouseClick(plot->quickWidget(), Qt::LeftButton, Qt::NoModifier, entry->mapToScene(QPointF(7,7)).toPoint());
        QTRY_VERIFY(!viewer->findChild<QCheckBox*>("live.channel.1.visible")->isChecked());
        entry = visualItem(plot->quickWidget()->rootObject(), "viewer.legend.channel.1"); QVERIFY(entry);
        QTest::mouseClick(plot->quickWidget(), Qt::LeftButton, Qt::NoModifier, entry->mapToScene(QPointF(7,7)).toPoint());
        QTRY_VERIFY(viewer->findChild<QCheckBox*>("live.channel.1.visible")->isChecked());
        for (const auto t : {595.905, 598., 600.}) { viewer->inspect(t); QCoreApplication::processEvents(); QCOMPARE(plot->geometry(), geometry); }
        viewer->inspect(0, false); QCoreApplication::processEvents(); QCOMPARE(plot->geometry(), geometry);
        capture(viewer, "live-two-channels-adjusted-600s", true);
    }
    void liveMeasurementExamples_data() {
        QTest::addColumn<QString>("filename"); QTest::addColumn<QString>("observer"); QTest::addColumn<QString>("unit");
        QTest::newRow("am") << "am_coherent_detection" << "carrier_live" << "V";
        QTest::newRow("fm") << "fm_frequency_detection" << "frequency_live" << "Hz";
    }
    void liveSpectrumAnalysis() {
        using namespace s7studio;
        QVERIFY(fileAction("action.open", QString(S7_GUI_EXAMPLES_DIR) + "/signal_measurement/am_coherent_detection.s7diagram"));
        auto* runner = window_->findChild<LocalSchemaRunner*>(); QVERIFY(runner);
        QSignalSpy complete(runner, &LocalSchemaRunner::runCompleted);
        QVERIFY(configureAndRun([](QDialog* dialog) {
            auto* duration = dialog->findChild<QDoubleSpinBox*>("run.duration");
            auto* rate = dialog->findChild<QDoubleSpinBox*>("run.frequency");
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (!duration || !rate || !buttons) return false;
            duration->setValue(2); rate->setValue(12800);
            QTest::mouseClick(buttons->button(QDialogButtonBox::Ok), Qt::LeftButton); return true;
        }));
        QTRY_COMPARE(complete.count(), 1); QVERIFY(complete.last()[0].toBool());
        auto* manager = window_->findChild<viewers::ViewerManager*>(); QVERIFY(manager);
        auto* viewer = dynamic_cast<ui::LiveOscilloscopeWindow*>(manager->openObserver("LiveOscilloscope", "carrier_live")); QVERIFY(viewer);
        viewer->resize(1280, 720); viewer->raise(); viewer->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(viewer));
        auto* tabs = viewer->findChild<QTabWidget*>("live.views"); QVERIFY(tabs);
        QTest::mouseClick(tabs->tabBar(), Qt::LeftButton, Qt::NoModifier, tabs->tabBar()->tabRect(1).center());
        auto* spectrum = viewer->findChild<viewers::SpectrumView*>(); QVERIFY(spectrum);
        auto* source = spectrum->controlPanel()->findChild<QComboBox*>("spectrum.channel"); QVERIFY(source);
        QTRY_VERIFY(source->count() == 3);
        const auto carrier = source->findText("/carrier [", Qt::MatchContains); QVERIFY(carrier >= 0); source->setCurrentIndex(carrier);
        QTRY_VERIFY(spectrum->result() && spectrum->result()->state == analysis::SpectrumResult::State::Ready);
        const auto& initial = *spectrum->result();
        const auto peak = static_cast<std::size_t>(std::max_element(initial.values.begin(), initial.values.end())-initial.values.begin());
        QCOMPARE(initial.frequencies[peak], 100.); QVERIFY(std::abs(initial.values[peak]-1) < 1e-10);
        QCOMPARE(initial.lastStep, std::int64_t(25600)); QCOMPARE(initial.size, std::size_t(4096));
        auto* quick = spectrum->plotView()->quickWidget(); QVERIFY(quick); QTRY_COMPARE(quick->status(), QQuickWidget::Ready);
        auto* graph = quick->rootObject()->findChild<QQuickItem*>("viewer.graphs"); QVERIFY(graph);
        // Zoom so a pixel is much narrower than the 3.125 Hz bin spacing at any plot width.
        spectrum->plotView()->setXRange(50, 150);
        QTRY_VERIFY(graph->property("plotArea").toRectF().width() > 100);
        const auto area = graph->property("plotArea").toRectF();
        const auto position = graph->mapToScene(area.center()).toPoint();
        // The spectrum may finish computing after the first hover.
        QVERIFY(hoverUntil(quick, [position] { return position; }, [&] {
            return spectrum->controlPanel()->findChild<QLabel*>("spectrum.readout")->text().contains("Computed spectrum"); }));
        QVERIFY(spectrum->controlPanel()->findChild<QLabel*>("spectrum.readout")->text().contains("100 Hz baseband"));
        const auto spectrumGeometry = spectrum->plotView()->geometry();
        spectrum->inspect(-1); QCoreApplication::processEvents();
        spectrum->inspect(100); QCoreApplication::processEvents();
        QCOMPARE(spectrum->plotView()->geometry(), spectrumGeometry);
        QVERIFY(spectrum->controlPanel()->findChild<QScrollArea*>("spectrum.readoutScroll")->height() >
                spectrum->controlPanel()->findChild<QScrollArea*>("spectrum.statusScroll")->height()*2);
        capture(viewer, "live-spectrum-am-carrier", true);
        // Follow leaves the zoom and refits the significant peaks around the carrier.
        viewer->findChild<QPushButton*>("live.follow")->click();
        QTRY_VERIFY(spectrum->plotView()->xMin() < 50 && spectrum->plotView()->xMax() > 100 && spectrum->plotView()->xMax() != 150);
        QTest::mouseMove(tabs->tabBar(), tabs->tabBar()->tabRect(1).center());
        auto* size = spectrum->controlPanel()->findChild<QComboBox*>("spectrum.size"); QVERIFY(size); size->setCurrentIndex(size->findData(65536));
        QTRY_VERIFY(spectrum->result() && spectrum->result()->state == analysis::SpectrumResult::State::Unavailable);
        QVERIFY(spectrum->result()->message.contains("Run finished"));
        QVERIFY(spectrum->plotView()->series().first()->points().isEmpty());
        size->setCurrentIndex(size->findData(1024));
        QTRY_VERIFY(spectrum->result() && spectrum->result()->state == analysis::SpectrumResult::State::Ready);
        auto* scale = spectrum->controlPanel()->findChild<QComboBox*>("spectrum.scale"); scale->setCurrentIndex(1);
        QVERIFY(spectrum->plotView()->yTitle().contains("dB re 1"));
        capture(viewer, "live-spectrum-db", true);
        auto* freeze = viewer->findChild<QPushButton*>("live.freeze"); freeze->setChecked(true);
        const auto end = spectrum->result()->lastStep;
        viewer->findChild<QSpinBox*>("live.samples")->setValue(128);
        QCOMPARE(spectrum->result()->lastStep, end);
        spectrum->controlPanel()->findChild<QComboBox*>("spectrum.window")->setCurrentIndex(0);
        QTRY_VERIFY(spectrum->result() && spectrum->result()->state == analysis::SpectrumResult::State::Ready);
        QCOMPARE(spectrum->result()->lastStep, end); QCOMPARE(spectrum->result()->size, std::size_t(1024));
        action("action.reset")->trigger(); QVERIFY(!spectrum->result());
        QVERIFY(spectrum->plotView()->series().first()->points().isEmpty());
    }
    void liveConstellationCorrelationAndInactiveViews() {
        using namespace s7studio;
        QVERIFY(fileAction("action.open", QString(S7_GUI_EXAMPLES_DIR) + "/signal_measurement/iq_correlation_live.s7diagram"));
        auto* runner = window_->findChild<LocalSchemaRunner*>(); QVERIFY(runner);
        QSignalSpy completed(runner, &LocalSchemaRunner::runCompleted);
        QVERIFY(configureAndRun([](QDialog* dialog) {
            auto* duration = dialog->findChild<QDoubleSpinBox*>("run.duration");
            auto* rate = dialog->findChild<QDoubleSpinBox*>("run.frequency");
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (!duration || !rate || !buttons) return false;
            duration->setValue(8); rate->setValue(1024);
            QTest::mouseClick(buttons->button(QDialogButtonBox::Ok), Qt::LeftButton); return true;
        }));
        QTRY_COMPARE(completed.count(), 1); QVERIFY(completed.last()[0].toBool()); QVERIFY(!runner->recordedSource());
        auto* manager = window_->findChild<viewers::ViewerManager*>(); QVERIFY(manager);
        auto* viewer = dynamic_cast<ui::LiveOscilloscopeWindow*>(manager->openObserver("LiveOscilloscope", "iq_scope")); QVERIFY(viewer);
        viewer->resize(1280, 800); viewer->raise(); viewer->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(viewer));
        auto* tabs = viewer->findChild<QTabWidget*>("live.views"); QVERIFY(tabs);
        auto* spectrum = viewer->findChild<viewers::SpectrumView*>(); QVERIFY(spectrum);
        auto* xy = viewer->findChild<viewers::PairAnalysisView*>("live.constellation"); QVERIFY(xy);
        auto* correlation = viewer->findChild<viewers::PairAnalysisView*>("live.correlation"); QVERIFY(correlation);
        QCOMPARE(spectrum->analysisRequestCount(), std::uint64_t(0));
        QCOMPARE(xy->analysisRequestCount(), std::uint64_t(0)); QCOMPARE(correlation->analysisRequestCount(), std::uint64_t(0));
        tabs->setCurrentIndex(2);
        QTRY_VERIFY(xy->result() && xy->result()->state == analysis::PairResult::State::Ready);
        QCOMPARE(xy->result()->points.size(), std::size_t(4096));
        for (const auto& p : xy->result()->points) QVERIFY(std::abs(p.x*p.x+p.y*p.y-1) < 1e-12);
        auto* quick = xy->plotView()->quickWidget(); QVERIFY(quick); QTRY_COMPARE(quick->status(), QQuickWidget::Ready);
        auto* graph = quick->rootObject()->findChild<QQuickItem*>("viewer.graphs"); QVERIFY(graph);
        QTRY_VERIFY(graph->property("plotArea").toRectF().width() > 100);
        QTest::mouseClick(xy->controlPanel()->findChild<QPushButton*>("pair.fit"), Qt::LeftButton);
        const auto area = graph->property("plotArea").toRectF();
        const double sx = (xy->plotView()->xMax()-xy->plotView()->xMin())/area.width();
        const double sy = (xy->plotView()->yMax()-xy->plotView()->yMin())/area.height();
        QVERIFY(std::abs(sx/sy-1) < .05);
        const auto point = xy->result()->points.back();
        // Fit and wrapped controls can change geometry on the next Quick frame.
        // Derive the gesture again while the real layout settles.
        QTRY_VERIFY(([&] {
            const auto currentArea = graph->property("plotArea").toRectF();
            const auto position = graph->mapToScene(QPointF(currentArea.left()+(point.x-xy->plotView()->xMin())/(xy->plotView()->xMax()-xy->plotView()->xMin())*currentArea.width(),
                currentArea.bottom()-(point.y-xy->plotView()->yMin())/(xy->plotView()->yMax()-xy->plotView()->yMin())*currentArea.height())).toPoint();
            viewer->raise(); viewer->activateWindow();
            QTest::mouseMove(tabs->tabBar(), tabs->tabBar()->tabRect(2).center());
            QTest::mouseMove(quick, position);
            return xy->controlPanel()->findChild<QLabel*>("pair.readout")->text().contains("Raw pair");
        })());
        capture(viewer, "live-constellation-circle", true);
        xy->inspect(0, 0, false);
        xy->controlPanel()->findChild<QComboBox*>("pair.mode")->setCurrentIndex(1);
        QVERIFY(!xy->plotView()->series().first()->points().empty());
        xy->controlPanel()->findChild<QComboBox*>("pair.mode")->setCurrentIndex(2);
        QVERIFY(xy->plotView()->bridge()->densityVisible);
        auto* image = quick->rootObject()->findChild<QQuickItem*>("viewer.density"); QVERIFY(image);
        QTRY_COMPARE(image->property("status").toInt(), 1); // Image.Ready, decoded by QML image provider.
        QVERIFY(xy->inspect(point.x, point.y).contains("Density aggregate")); xy->inspect(0, 0, false);
        capture(viewer, "live-constellation-density", true);
        tabs->setCurrentIndex(3);
        correlation->controlPanel()->findChild<QComboBox*>("pair.second")->setCurrentIndex(2);
        correlation->controlPanel()->findChild<QSpinBox*>("pair.maxLag")->setValue(16);
        QTRY_VERIFY(correlation->result() && correlation->result()->state == analysis::PairResult::State::Ready);
        const auto& result = *correlation->result(); QCOMPARE(result.lags[result.peakIndex], 6);
        QVERIFY(correlation->inspect(6./1024, 0).contains("Lag 6 samples"));
        QVERIFY(correlation->controlPanel()->findChild<QLabel*>("pair.marker")->text().contains("overlap 4090/4096"));
        correlation->inspect(0, 0, false); capture(viewer, "live-correlation-delay", true);
        const auto hiddenXY = xy->analysisRequestCount();
        xy->controlPanel()->findChild<QSpinBox*>("pair.persistence")->setValue(8192); // Hidden settings must not queue work.
        QCOMPARE(xy->analysisRequestCount(), hiddenXY);
        QCOMPARE(spectrum->analysisRequestCount(), std::uint64_t(0));
        viewer->showMinimized(); QTRY_VERIFY(viewer->isMinimized());
        const auto minimized = correlation->analysisRequestCount();
        correlation->controlPanel()->findChild<QCheckBox*>("pair.removeMean")->setChecked(true);
        viewer->refreshSource(); QCOMPARE(correlation->analysisRequestCount(), minimized);
        viewer->showNormal(); viewer->raise(); viewer->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(viewer));
        QTRY_VERIFY(correlation->result() && correlation->result()->state == analysis::PairResult::State::Ready);
        auto* freeze = viewer->findChild<QPushButton*>("live.freeze"); freeze->setChecked(true);
        const auto end = correlation->result()->lastStep;
        viewer->findChild<QSpinBox*>("live.samples")->setValue(128);
        correlation->controlPanel()->findChild<QComboBox*>("pair.size")->setCurrentIndex(0);
        QTRY_VERIFY(correlation->result() && correlation->result()->settings.size == 64);
        QCOMPARE(correlation->result()->lastStep, end);
        tabs->setCurrentIndex(1); QTRY_VERIFY(spectrum->analysisRequestCount() > 0);
        tabs->setCurrentIndex(0);
        const auto hiddenFFT = spectrum->analysisRequestCount(); const auto hiddenCorrelation = correlation->analysisRequestCount();
        spectrum->controlPanel()->findChild<QComboBox*>("spectrum.window")->setCurrentIndex(0);
        correlation->controlPanel()->findChild<QSpinBox*>("pair.maxLag")->setValue(8);
        QCOMPARE(spectrum->analysisRequestCount(), hiddenFFT); QCOMPARE(correlation->analysisRequestCount(), hiddenCorrelation);
        viewer->close(); QVERIFY(!viewer->isVisible());
        manager->openObserver("LiveOscilloscope", "iq_scope"); QTRY_VERIFY(viewer->isVisible());
        tabs->setCurrentIndex(2); QTRY_VERIFY(xy->result());
        action("action.reset")->trigger(); QVERIFY(!xy->result()); QVERIFY(!correlation->result());
    }
    void observersDefaultToFirstThreeAndRememberManualChoice() {
        using namespace s7studio;
        QVERIFY(fileAction("action.open", QString(S7_GUI_EXAMPLES_DIR) + "/symplectic_osc_live.s7diagram"));
        auto* panel = window_->findChild<ui::ObserversPanel*>(); QVERIFY(panel);
        QCOMPARE(panel->selection().size(), std::size_t(1));
        for (int i = 1; i <= 5; ++i) scene()->addElement({"auto_"+std::to_string(i), "Scope", {}, {}}, {i*100., 0});
        QCOMPARE(panel->selection().size(), std::size_t(3));
        for (int i = 0; i < 3; ++i) QCOMPARE(std::string(panel->selection()[i].as_object().at("element_id").as_string()), "auto_"+std::to_string(i+1));
        scene()->setObserversPanel({boost::json::object{{"element_id","auto_5"},{"type","Scope"},{"collapsed",false}}}, true);
        scene()->addElement({"auto_0", "Scope", {}, {}}, {0,0});
        QCOMPARE(panel->selection().size(), std::size_t(1));
        QCOMPARE(std::string(panel->selection()[0].as_object().at("element_id").as_string()), std::string("auto_5"));
        scene()->setObserversPanel({}, true); QVERIFY(panel->selection().empty());
        const auto path = temporary_.filePath("manual-empty-previews.s7diagram"); QVERIFY(fileAction("action.saveAs", path));
        QVERIFY(fileAction("action.open", path)); QVERIFY(panel->selection().empty()); QVERIFY(scene()->observersPanelManual());
    }
    void observersDockSelectionLifecycleAndPersistence() {
        using namespace s7studio;
        QVERIFY(fileAction("action.open", QString(S7_GUI_EXAMPLES_DIR) + "/signal_measurement/iq_correlation_live.s7diagram"));
        auto* panel = window_->findChild<ui::ObserversPanel*>("observers.panel"); QVERIFY(panel);
        auto* dock = window_->findChild<QDockWidget*>("toolWindow.observers"); QVERIFY(dock);
        auto* tools = window_->findChild<ui::ToolWindows*>(); QVERIFY(tools); tools->show(dock);
        QCOMPARE(panel->selection().size(), std::size_t(1)); QVERIFY(!panel->findChild<QLabel*>("observers.empty")->isVisible());
        QVERIFY(modalWorkflow([&] { panel->findChild<QPushButton*>("observers.choose")->click(); }, [&](QDialog* dialog) {
            auto* list = dialog->findChild<QListWidget*>("observers.choices"); if (!list || list->count()!=1) return false;
            list->item(0)->setCheckState(Qt::Checked); dialog->reject(); return true;
        }));
        QCOMPARE(scene()->observersPanel().size(), std::size_t(1));
        QVERIFY(modalWorkflow([&] { panel->findChild<QPushButton*>("observers.choose")->click(); }, [&](QDialog* dialog) {
            auto* list = dialog->findChild<QListWidget*>("observers.choices"); if (!list) return false;
            list->item(0)->setCheckState(Qt::Checked); dialog->accept(); return true;
        }));
        QCOMPARE(scene()->observersPanel().size(), std::size_t(1)); QCOMPARE(panel->activePresentations(), 0);
        auto* runner = window_->findChild<LocalSchemaRunner*>(); auto* manager = window_->findChild<viewers::ViewerManager*>(); QVERIFY(runner && manager);
        QVERIFY(configureAndRun([](QDialog* dialog) {
            dialog->findChild<QDoubleSpinBox*>("run.duration")->setValue(-1); dialog->findChild<QDoubleSpinBox*>("run.frequency")->setValue(1024);
            dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click(); return true;
        }));
        QTRY_COMPARE(runner->state(), RunState::Running); QTRY_VERIFY(panel->activePresentations() == 1);
        QTRY_VERIFY(panel->findChild<QLabel*>("observer.status.iq_scope")->text().contains("Rolling"));
        QVERIFY(!manager->find("LiveOscilloscope", "iq_scope")); // Rendering a card never opens a full window.
        auto* preview = panel->findChild<viewers::ObserverPresentation*>(); QVERIFY(preview);
        QTRY_VERIFY(!preview->linePlot()->series().empty() && !preview->linePlot()->series().front()->points().empty());
        auto* previewCard = panel->findChild<QWidget*>("observer.card.iq_scope"); QVERIFY(previewCard);
        auto* previewGraph = previewCard->findChild<QWidget*>("observer.graph.iq_scope"); QVERIFY(previewGraph);
        QVERIFY(previewGraph->height() > previewCard->height()*.6);
        auto* previewStatus = previewCard->findChild<QLabel*>("observer.status.iq_scope");
        QVERIFY(previewStatus->height() <= previewStatus->fontMetrics().lineSpacing()+4);
        capture(panel, "observers-compact-live", true);
        const auto capacity = runner->liveSources()["iq_scope"]->capacity();
        auto* quick = preview->linePlot()->quickWidget(); QVERIFY(quick);
        const auto point = quick->rect().center();
        QContextMenuEvent context(QContextMenuEvent::Mouse, point, quick->mapToGlobal(point));
        QApplication::sendEvent(quick, &context);
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget()); QVERIFY(menu);
        QCOMPARE(menu->actions().first()->objectName(), QString("observer.openFullViewer.iq_scope"));
        menu->setActiveAction(menu->actions().first());
        QTest::keyClick(menu, Qt::Key_Return);
        auto* full = dynamic_cast<ui::LiveOscilloscopeWindow*>(manager->find("LiveOscilloscope", "iq_scope")); QVERIFY(full && full->isVisible());
        QCOMPARE(full->windowTitle(), QStringLiteral("Live oscilloscope — iq_scope"));
        QCOMPARE(runner->liveSources()["iq_scope"]->capacity(), capacity);
        full->findChild<QPushButton*>("live.freeze")->setChecked(true); QVERIFY(!panel->findChild<QToolButton*>("observer.freeze.iq_scope")->isChecked());
        full->close(); window_->raise(); window_->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        action("action.pause")->trigger(); QTRY_COMPARE(runner->state(), RunState::Paused);
        QTRY_VERIFY(panel->findChild<QLabel*>("observers.state")->text().contains("paused"));
        auto* libraryDock = window_->findChild<QDockWidget*>("toolWindow.elementLibrary");
        QVERIFY(libraryDock); tools->show(libraryDock); QTRY_COMPARE(panel->activePresentations(), 0);
        auto* libraryTree = libraryDock->findChild<QTreeWidget*>("elements.tree"); QVERIFY(libraryTree);
        const auto scopes = libraryTree->findItems(QStringLiteral("Live oscilloscope"), Qt::MatchExactly | Qt::MatchRecursive);
        QCOMPARE(scopes.size(), 1);
        QCOMPARE(scopes.front()->data(0, Qt::UserRole).toString(), QStringLiteral("StudioObserver:LiveOscilloscope"));
        const auto submitted = panel->submittedRequests(); QTest::qWait(250); QCOMPARE(panel->submittedRequests(), submitted); QVERIFY(!dock->isVisible());
        action("action.resume")->trigger(); QTRY_COMPARE(runner->state(), RunState::Running); QTest::qWait(150); QVERIFY(!dock->isVisible());
        tools->show(dock); QTRY_VERIFY(panel->activePresentations() == 1);
        // Editing the next run must not replace this card's running source.
        auto node = scene()->elementNode("iq_scope"); QVERIFY(node); auto element = node->element(); element.params["channel_names"] = boost::json::array{"new_I", "Q", "I_delayed_6"}; scene()->changeElement(node, element);
        const auto details = panel->findChild<QPlainTextEdit*>("observer.details.iq_scope");
        panel->findChild<QAction*>("observer.showDetails.iq_scope")->setChecked(true);
        QTRY_VERIFY(details->toPlainText().contains("iq_scope/I")); QVERIFY(!details->toPlainText().contains("new_I"));
        auto* collapse = panel->findChild<QToolButton*>("observer.collapse.iq_scope"); collapse->setChecked(false); QTRY_COMPARE(panel->activePresentations(), 0);
        QVERIFY(scene()->observersPanel()[0].as_object().at("collapsed").as_bool());
        action("action.stop")->trigger(); QTRY_COMPARE(runner->state(), RunState::Stopped); QVERIFY(dock->isVisible());
        const auto saved = temporary_.filePath("observer-panel.s7diagram"); QVERIFY(fileAction("action.saveAs", saved));
        action("action.reset")->trigger(); QCOMPARE(panel->activePresentations(), 0);
        QVERIFY(fileAction("action.open", saved)); QVERIFY(scene()->observersPanel()[0].as_object().at("collapsed").as_bool());
        capture(window_.get(), "observers-dock-selected-collapsed", true);
        panel->findChild<QPushButton*>("observers.recordedSignals")->click(); auto* signalsDialog = window_->findChild<QDialog*>("observers.recordedSignalsDialog"); QVERIFY(signalsDialog && signalsDialog->isVisible()); signalsDialog->close();
    }
    void observersDockAllPresentationTypes() {
        using namespace s7studio; using namespace diagram;
        QVERIFY(fileAction("action.open", QString(S7_GUI_EXAMPLES_DIR) + "/signal_measurement/iq_correlation_live.s7diagram"));
        const auto source = scene()->elementNode("i"), quadrature = scene()->elementNode("q"); QVERIFY(source && quadrature);
        auto liveNode = scene()->elementNode("iq_scope"); auto configuredLive = liveNode->element();
        configuredLive.params["trigger"] = boost::json::object{{"mode", "single"}, {"level", .2}, {"pretrigger_percent", 0}}; scene()->changeElement(liveNode, configuredLive);
        boost::json::array selection;
        for (const auto& type : {"Scope", "PhasePortrait", "PhaseTrajectory3D"}) {
            const std::string id = std::string("preview_")+type;
            auto observer = scene()->addElement({id, type, {}, {}}, {100,100});
            const int count = std::string(type)=="Scope" ? 1 : std::string(type)=="PhasePortrait" ? 2 : 3;
            for (int axis=0;axis<count;++axis) QVERIFY(scene()->connectEnds(WireEnd::onPort(axis==1 ? quadrature : source, PortDirection::Output,0), WireEnd::onPort(observer,PortDirection::Input,axis)).isEmpty());
            selection.push_back(boost::json::object{{"element_id",id},{"type",type},{"collapsed",false}});
        }
        selection.push_back(boost::json::object{{"element_id","iq_scope"},{"type","LiveOscilloscope"},{"collapsed",false}}); scene()->setObserversPanel(selection,true);
        auto* panel = window_->findChild<ui::ObserversPanel*>(); auto* runner = window_->findChild<LocalSchemaRunner*>(); QVERIFY(panel && runner);
        QVERIFY(configureAndRun([](QDialog* dialog) {
            dialog->findChild<QDoubleSpinBox*>("run.duration")->setValue(1); dialog->findChild<QDoubleSpinBox*>("run.frequency")->setValue(1024); dialog->accept(); return true;
        }));
        QTRY_COMPARE(runner->state(), RunState::Completed);
        const auto held = runner->liveSources()["iq_scope"]->triggerSnapshot(); QVERIFY(held && held->trigger && held->trigger->triggered);
        QVERIFY(held->trigger->step < 100); QCOMPARE(held->trigger->settings.mode, observation::TriggerMode::Single);
        auto* scroll = panel->findChild<QScrollArea*>("observers.scroll"); QVERIFY(scroll);
        for (const auto* id : {"preview_Scope", "preview_PhasePortrait", "preview_PhaseTrajectory3D", "iq_scope"}) {
            auto* card = panel->findChild<QWidget*>(QString("observer.card.%1").arg(id)); QVERIFY(card); scroll->ensureWidgetVisible(card);
            QTRY_VERIFY(card->findChild<viewers::ObserverPresentation*>());
            auto* status = card->findChild<QLabel*>(QString("observer.status.%1").arg(id));
            QVERIFY(status);
            const auto expected = QString(id) == "preview_Scope" ? "Model-time overview" : "Recent";
            QTRY_VERIFY(status->toolTip().contains(expected));
            QVERIFY(panel->activePresentations() <= 4); capture(card, QString("observers-preview-")+id,true);
        }
        // Deletion keeps the active binding/card; undo restores the selection.
        auto live = scene()->elementNode("iq_scope"); scene()->clearSelection(); live->setSelected(true); scene()->deleteSelection();
        QVERIFY(panel->findChild<QWidget*>("observer.card.iq_scope"));
        action("action.undo")->trigger(); QVERIFY(scene()->elementNode("iq_scope"));
        action("action.reset")->trigger(); QTRY_COMPARE(panel->activePresentations(), 0);
    }
    void instrumentControls_data() {
        QTest::addColumn<bool>("dark"); QTest::newRow("light") << false; QTest::newRow("dark") << true;
    }
    void instrumentControls() {
        using namespace s7studio;
        QFETCH(bool, dark);
        const auto previous = QApplication::palette(); const auto restore = qScopeGuard([previous] { QApplication::setPalette(previous); });
        auto palette = previous;
        for (auto role : {QPalette::Window, QPalette::Button}) palette.setColor(role, QColor(dark ? "#242424" : "#eeeeee"));
        palette.setColor(QPalette::Base, QColor(dark ? "#202020" : "#ffffff"));
        for (auto role : {QPalette::WindowText, QPalette::ButtonText, QPalette::Text}) {
            palette.setColor(role, QColor(dark ? "#eeeeee" : "#101010"));
            palette.setColor(QPalette::Disabled, role, QColor(dark ? "#888888" : "#777777"));
        }
        QApplication::setPalette(palette);
        QVector<observation::LiveChannel> channels;
        for (int i = 0; i < 8; ++i) channels.push_back({QStringLiteral("Signal %1 — a long descriptive channel name").arg(i+1), "V", "f64"});
        auto source = std::make_shared<observation::LiveAcquisition>(1, .001, channels);
        for (int step = 1; step <= 1024; ++step) {
            double values[8]; for (int i = 0; i < 8; ++i) values[i] = std::sin(step*.02+i)*.1+i;
            source->append(step, step*.001, values);
        }
        ui::LiveOscilloscopeWindow viewer("instrument controls"); viewer.attachLiveSource(source); viewer.resize(1024, 768); viewer.show(); viewer.raise(); viewer.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&viewer)); QTRY_VERIFY(!viewer.displayedFrame().steps.empty());
        QCOMPARE(viewer.size(), QSize(1024, 768));
        auto* scroll = viewer.findChild<QScrollArea*>("live.controlsScroll"); QVERIFY(scroll);
        auto* selected = viewer.findChild<QToolButton*>("live.channel.7.select"); QVERIFY(selected && selected->isVisible());
        for (int i = 0; i < 8; ++i) {
            auto* selector = viewer.findChild<QToolButton*>(QStringLiteral("live.channel.%1.select").arg(i)); QVERIFY(selector);
            const auto right = selector->mapTo(scroll->widget(), QPoint(selector->width()-1, 0)).x();
            QVERIFY2(right < scroll->widget()->width(), qPrintable(selector->objectName()));
        }
        auto* timeFine = viewer.findChild<QToolButton*>("live.timeScale.fine"); QVERIFY(timeFine);
        QVERIFY(timeFine->mapTo(scroll->widget(), QPoint(timeFine->width()-1, 0)).x() < scroll->widget()->width());
        QTest::mouseClick(selected, Qt::LeftButton); QVERIFY(selected->isChecked());
        auto* gain = viewer.findChild<QDoubleSpinBox*>("live.channel.7.gain"); auto* dial = viewer.findChild<QDial*>("live.channel.7.scale.dial"); QVERIFY(gain && dial && dial->isVisible());
        const auto before = dial->value(); dial->setFocus(); QTest::keyClick(dial, Qt::Key_Right); QVERIFY(dial->value() != before); QVERIFY(gain->value() != 1.);
        auto* gainEdit = gain->findChild<QLineEdit*>(); QVERIFY(gainEdit);
        QVERIFY(gain->width() < 150); // Compact editor scrolls for full precision; tooltip retains the value.
        QCOMPARE(source->snapshot()->values.back(), std::sin(1024*.02+7)*.1+7); // Display adjustment is non-invasive.
        capture(&viewer, dark ? "instrument-controls-dark-1024" : "instrument-controls-light-1024");
        for (const auto* name : {"acquisition", "trigger", "inspection"}) {
            auto* toggle = viewer.findChild<QToolButton*>(QString("live.section.%1.toggle").arg(name)); QVERIFY(toggle);
            scroll->ensureWidgetVisible(toggle); if (!toggle->isChecked()) QTest::mouseClick(toggle, Qt::LeftButton); QVERIFY(toggle->isChecked());
        }
        auto* pre = viewer.findChild<QSlider*>("trigger.pre.slider"); scroll->ensureWidgetVisible(pre); QTest::mouseClick(pre, Qt::LeftButton, Qt::NoModifier, QPoint(pre->width()*3/4, pre->height()/2));
        QCOMPARE(pre->value(), viewer.findChild<QSpinBox*>("trigger.pre")->value());
        // Expanding a section lays it out on a later event-loop pass.
        auto* falling = viewer.findChild<QToolButton*>("trigger.edge.1"); QTRY_VERIFY(falling->height() > 0); scroll->ensureWidgetVisible(falling); QTest::mouseClick(falling, Qt::LeftButton); QVERIFY(!viewer.triggerSettings().rising);
        auto* panel = viewer.findChild<viewers::WindowInspectionPanel*>(); QTRY_VERIFY(panel->pin());
        auto* a = panel->findChild<QSlider*>("inspection.a.slider"); auto* b = panel->findChild<QSlider*>("inspection.b.slider"); const int targetA = std::min(1000, a->maximum()); a->setValue(targetA); b->setValue(3);
        panel->findChild<QToolButton*>("inspection.active.1")->click(); QCoreApplication::processEvents(); scroll->ensureWidgetVisible(b); b->setFocus(); QTest::keyClick(b, Qt::Key_Right, Qt::AltModifier);
        QCOMPARE(b->value(), 4); QCOMPARE(a->value(), targetA);
        for (auto* field : viewer.findChildren<QAbstractSpinBox*>()) {
            if (!field->isVisible() || !scroll->widget()->isAncestorOf(field)) continue;
            const auto rect = QRect(field->mapTo(scroll->widget(), QPoint()), field->size());
            QVERIFY2(rect.left() >= 0 && rect.right() < scroll->widget()->width(), qPrintable(field->objectName()));
        }
        scroll->ensureWidgetVisible(panel->findChild<QToolButton*>("inspection.export"));
        capture(&viewer, dark ? "instrument-inspection-dark-1024" : "instrument-inspection-light-1024");
        viewer.resize(1440, 900); QCOMPARE(viewer.size(), QSize(1440, 900));
        auto* tabs = viewer.findChild<QTabWidget*>("live.views");
        for (int i = 1; i < tabs->count(); ++i) {
            tabs->setCurrentIndex(i); QCoreApplication::processEvents(); QCOMPARE(viewer.width(), 1440);
            viewer.resize(1024, 768); QCoreApplication::processEvents(); QCOMPARE(viewer.size(), QSize(1024, 768));
            auto* plot = tabs->currentWidget()->findChild<viewers::LinePlotView*>(); QVERIFY(plot); QVERIFY(plot->height() > viewer.height()*.75);
            QVERIFY(plot->bridge()->instrumentTheme);
            const int widthWithControls = plot->width();
            auto* toggle = viewer.findChild<QToolButton*>("live.controlsToggle"); toggle->click(); QCoreApplication::processEvents();
            QVERIFY(plot->width() > widthWithControls); toggle->click(); QCoreApplication::processEvents();
            capture(&viewer, QString("instrument-analysis-%1-%2").arg(i).arg(dark ? "dark" : "light")); viewer.resize(1440, 900);
        }
    }
    void finiteAndContinuousProgress() {
        s7studio::ui::RunPanel panel({});
        auto* progress = panel.findChild<QProgressBar*>("run.progress"); QVERIFY(progress);
        panel.setProgress(25, 100, .025); QVERIFY(!progress->isHidden()); QCOMPARE(progress->value(), 250);
        panel.setProgress(100, 100, .1); QCOMPARE(progress->value(), 1000);
        panel.setProgress(12345, -1, 12.345); QVERIFY(progress->isHidden());
        const auto text = panel.findChild<QLabel*>("run.steps")->text(); QVERIFY(text.contains("continuous")); QVERIFY(text.contains("12.345 s")); QVERIFY(!text.contains('%'));
    }
    void liveCursorsMeasurementsAndWindowExport() {
        using namespace s7studio;
        QVERIFY(fileAction("action.open", QString(S7_GUI_EXAMPLES_DIR) + "/signal_measurement/iq_correlation_live.s7diagram"));
        auto* runner = window_->findChild<LocalSchemaRunner*>(); QVERIFY(runner);
        QSignalSpy completed(runner, &LocalSchemaRunner::runCompleted);
        QVERIFY(configureAndRun([](QDialog* dialog) {
            auto* duration = dialog->findChild<QDoubleSpinBox*>("run.duration");
            auto* rate = dialog->findChild<QDoubleSpinBox*>("run.frequency");
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (!duration || !rate || !buttons) return false;
            duration->setValue(8); rate->setValue(1024); buttons->button(QDialogButtonBox::Ok)->click(); return true;
        }));
        QTRY_COMPARE(completed.count(), 1); QVERIFY(completed.last()[0].toBool());
        auto* manager = window_->findChild<viewers::ViewerManager*>(); QVERIFY(manager);
        auto* viewer = dynamic_cast<ui::LiveOscilloscopeWindow*>(manager->openObserver("LiveOscilloscope", "iq_scope")); QVERIFY(viewer);
        viewer->resize(1450, 1000); viewer->raise(); viewer->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(viewer));
        auto* panel = viewer->findChild<viewers::WindowInspectionPanel*>(); QVERIFY(panel);
        viewer->findChild<QToolButton*>("live.section.inspection.toggle")->setChecked(true);
        auto* tabs = viewer->findChild<QTabWidget*>("live.views"); QVERIFY(tabs);
        auto* a = panel->findChild<QSpinBox*>("inspection.a"); auto* b = panel->findChild<QSpinBox*>("inspection.b"); QVERIFY(a && b);
        auto* active = panel->findChild<ui::ChoiceButtons*>("inspection.active"); QVERIFY(active);
        QTRY_VERIFY(!viewer->displayedFrame().steps.empty() && viewer->displayedFrame().steps.size() <= 4096);
        viewer->findChild<QDoubleSpinBox*>("live.timeScale")->setValue(.8);
        auto* quick = viewer->plotView()->quickWidget(); QVERIFY(quick);
        QTRY_COMPARE(quick->status(), QQuickWidget::Ready);
        auto* graph = quick->rootObject()->findChild<QQuickItem*>("viewer.graphs"); QVERIFY(graph);
        QTRY_VERIFY(graph->property("plotArea").toRectF().width() > 100);
        auto area = graph->property("plotArea").toRectF();
        QTest::mouseClick(quick, Qt::LeftButton, Qt::NoModifier, graph->mapToScene(QPointF(area.left()+area.width()*.4, area.center().y())).toPoint());
        QTRY_VERIFY(panel->snapshot()); QVERIFY(viewer->findChild<QPushButton*>("live.freeze")->isChecked());
        QVERIFY(a->value() > 0); QCOMPARE(viewer->plotView()->bridge()->selectionMarkers.size(), 2);
        const auto oldA = a->value(); a->setFocus(); QTest::keyClick(a, Qt::Key_Right, Qt::AltModifier); QCOMPARE(a->value(), oldA+1);
        a->setValue(0); b->setValue(b->maximum());
        QTRY_VERIFY(visualItem(quick->rootObject(), "viewer.cursor.B"));
        const auto* rightCursor = visualItem(quick->rootObject(), "viewer.cursor.B");
        QVERIFY(rightCursor->property("px").toDouble() < rightCursor->width());
        viewer->findChild<QDoubleSpinBox*>("live.channel.0.gain")->setValue(10);
        viewer->findChild<QDoubleSpinBox*>("live.channel.0.offset")->setValue(500);
        QTest::mouseClick(panel->findChild<QPushButton*>("inspection.measure"), Qt::LeftButton);
        QVERIFY(panel->readout().contains("not full-rate signal measurements"));
        QVERIFY(panel->readout().contains("step 1")); QVERIFY(panel->readout().contains("step 8192"));
        QTest::mouseClick(panel->findChild<QPushButton*>("inspection.copy"), Qt::LeftButton);
        QCOMPARE(QApplication::clipboard()->text(), panel->readout());
        capture(viewer, "live-time-cursors-measurements");
        const auto selectedCount = panel->snapshot()->steps.size();
        const auto acquisition = runner->liveSources()["iq_scope"]->snapshot();
        QVERIFY(acquisition && acquisition->steps.size() > selectedCount);
        const auto saved = temporary_.filePath("frozen-window.s7window");
        QSignalSpy exported(panel, &viewers::WindowInspectionPanel::exportFinished);
        viewer->findChild<QSpinBox*>("live.samples")->setValue(128);
        QVERIFY(modalWorkflow([&] { panel->findChild<QToolButton*>("inspection.export")->click(); },
            [&](QDialog* dialog) { return selectFile(dialog, saved); }));
        QTRY_COMPARE(exported.count(), 1); QVERIFY(exported.last()[0].toBool());
        QCOMPARE(panel->findChild<QProgressBar*>("inspection.progress")->value(), 100);
        QVERIFY(!panel->findChild<QPushButton*>("inspection.cancel")->isEnabled());
        auto* exportButton = panel->findChild<QToolButton*>("inspection.export"); QVERIFY(exportButton->isEnabled());
        exportButton->menu()->actions()[2]->trigger(); QVERIFY(exportButton->text().contains("Displayed data CSV"));
        exportButton->menu()->actions()[0]->trigger(); QVERIFY(exportButton->text().contains("Window JSON"));
        QFile file(saved); QVERIFY(file.open(QIODevice::ReadOnly)); const auto document = QJsonDocument::fromJson(file.readAll());
        const auto rawRows = document["raw_samples"].toArray();
        QCOMPARE(rawRows.size(), static_cast<qsizetype>(acquisition->steps.size()));
        for (qsizetype i = 0; i < rawRows.size(); ++i)
            QCOMPARE(rawRows.at(i).toObject()["step"].toString(), QString::number(acquisition->steps[std::size_t(i)]));
        QCOMPARE(document["displayed_rows"].toArray().size(), static_cast<qsizetype>(selectedCount));
        QVERIFY(!document["metadata"].toObject()["raw"].toObject()["time_envelope_selection"].toBool(true));
        QVERIFY(document["metadata"].toObject()["analysis"].toObject()["time_envelope_selection"].toBool());
        QVERIFY(!document["metadata"].toObject()["complete_run"].toBool());
        QCOMPARE(document["metadata"].toObject()["raw"].toObject()["channels"].toArray()[0].toObject()["unit"].toString(), QString("V"));
        viewer->findChild<QPushButton*>("live.follow")->click(); QVERIFY(!panel->snapshot());
        QTRY_VERIFY(viewer->displayedFrame().timeEnvelope);
        QCOMPARE(runner->liveSources()["iq_scope"]->capacity(), std::size_t(128));
        tabs->setCurrentIndex(1);
        auto* spectrum = viewer->findChild<viewers::SpectrumView*>(); QVERIFY(spectrum);
        auto* spectrumSize=spectrum->controlPanel()->findChild<QComboBox*>("spectrum.size");QVERIFY(spectrumSize);
        spectrumSize->setCurrentIndex(spectrumSize->findData(64));
        spectrum->controlPanel()->findChild<QComboBox*>("spectrum.scale")->setCurrentIndex(1);
        spectrum->controlPanel()->findChild<QDoubleSpinBox*>("spectrum.frequencyOffset")->setValue(1000);
        QTRY_VERIFY(spectrum->result() && spectrum->result()->state == analysis::SpectrumResult::State::Ready);
        QVERIFY(panel->pin()); a->setValue(1); b->setValue(2);
        QCOMPARE(spectrum->plotView()->bridge()->selectionMarkers[0].toMap()["x"].toDouble(), 1016.);
        QVERIFY(panel->readout().contains("Δfrequency=16 Hz"));
        QVERIFY(panel->readout().contains("frequency_axis=1016 Hz"));
        panel->findChild<QPushButton*>("inspection.measure")->click(); QVERIFY(panel->readout().contains("not time-domain signal RMS"));
        QVERIFY(panel->readout().contains("Raw latest-transform input")); capture(viewer, "live-spectrum-cursors");
        const auto csv = temporary_.filePath("spectrum.csv"); exported.clear();
        QVERIFY(panel->exportTo(csv, analysis::WindowExportFormat::DisplayedCsv)); QTRY_COMPARE(exported.count(), 1); QVERIFY(exported.last()[0].toBool());
        QFile csvFile(csv); QVERIFY(csvFile.open(QIODevice::ReadOnly)); const auto bytes = csvFile.readAll();
        QVERIFY(bytes.startsWith("# {")); QVERIFY(bytes.contains("frequency_offset_hz")); QVERIFY(bytes.contains("\n1,,,16,"));
        const auto* pinnedValues = spectrum->result()->values.data();
        tabs->setCurrentIndex(0);
        QSemaphore entered, release;
        for (int i = 0; i < 2; ++i) analysis::analysisPool().start([&] { entered.release(); release.acquire(); });
        entered.acquire(2);
        tabs->setCurrentIndex(1); // Queue reanalysis behind both held workers.
        const bool processingVisible = !spectrum->controlPanel()->findChild<QProgressBar*>("spectrum.processing")->isHidden();
        const bool repinned = panel->pin(); // Freeze is already checked.
        release.release(2);
        QVERIFY(repinned); QVERIFY(processingVisible); QVERIFY(analysis::analysisPool().waitForDone(5000));
        QTest::qWait(50);
        QTRY_VERIFY(spectrum->controlPanel()->findChild<QProgressBar*>("spectrum.processing")->isHidden());
        QCOMPARE(spectrum->result()->values.data(), pinnedValues); // Queued result cannot replace the cursor owner.
        spectrum->controlPanel()->findChild<QComboBox*>("spectrum.window")->setCurrentIndex(0); QVERIFY(!panel->snapshot());
        tabs->setCurrentIndex(2);
        auto* xy = viewer->findChild<viewers::PairAnalysisView*>("live.constellation"); QVERIFY(xy);
        QTRY_VERIFY(xy->result() && xy->result()->state == analysis::PairResult::State::Ready);
        xy->controlPanel()->findChild<QComboBox*>("pair.mode")->setCurrentIndex(2); QVERIFY(panel->pin());
        const auto pair = panel->snapshot()->columns[1].values[20]; panel->pick(panel->snapshot()->displayX[20], pair);
        QVERIFY(panel->readout().contains("step ")); QVERIFY(!panel->readout().contains("Density aggregate"));
        QCOMPARE(xy->plotView()->bridge()->selectionMarkers[0].toMap()["vertical"].toBool(), false);
        b->setValue(100); panel->findChild<QPushButton*>("inspection.measure")->click(); capture(viewer, "live-xy-cursors");
        tabs->setCurrentIndex(3);
        auto* correlation = viewer->findChild<viewers::PairAnalysisView*>("live.correlation"); QVERIFY(correlation);
        correlation->controlPanel()->findChild<QComboBox*>("pair.size")->setCurrentIndex(0);
        correlation->controlPanel()->findChild<QComboBox*>("pair.second")->setCurrentIndex(2);
        correlation->controlPanel()->findChild<QSpinBox*>("pair.maxLag")->setValue(16);
        QTRY_VERIFY(correlation->result() && correlation->result()->state == analysis::PairResult::State::Ready);
        QVERIFY(panel->pin()); a->setValue(16); b->setValue(22);
        QVERIFY(panel->readout().contains("Δlag_time=0.005859375 s"));
        panel->findChild<QPushButton*>("inspection.measure")->click(); capture(viewer, "live-correlation-cursors");
        action("action.reset")->trigger(); QVERIFY(!panel->snapshot()); QVERIFY(correlation->plotView()->bridge()->selectionMarkers.isEmpty());
        viewer->close();
    }
    void liveEdgeTriggerSynchronization() {
        using namespace s7studio;
        QVERIFY(fileAction("action.open", QString(S7_GUI_EXAMPLES_DIR) + "/signal_measurement/iq_correlation_live.s7diagram"));
        auto* manager = window_->findChild<viewers::ViewerManager*>(); QVERIFY(manager);
        auto* viewer = dynamic_cast<ui::LiveOscilloscopeWindow*>(manager->openObserver("LiveOscilloscope", "iq_scope")); QVERIFY(viewer);
        viewer->resize(1400, 1050); viewer->raise(); viewer->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(viewer));
        viewer->findChild<QSpinBox*>("live.samples")->setValue(128);
        auto* mode = viewer->findChild<QComboBox*>("trigger.mode"); QVERIFY(mode); mode->setCurrentIndex(3);
        QTest::mouseMove(mode, mode->rect().center()); // keep a stray pointer from holding the frame for inspection
        auto* level = viewer->findChild<QLineEdit*>("trigger.level"); auto* hyst = viewer->findChild<QLineEdit*>("trigger.hysteresis"); QVERIFY(level && hyst);
        level->setText("0.25"); QVERIFY(QMetaObject::invokeMethod(level, "editingFinished", Qt::DirectConnection));
        hyst->setText("0.02"); QVERIFY(QMetaObject::invokeMethod(hyst, "editingFinished", Qt::DirectConnection));
        auto* runner = window_->findChild<LocalSchemaRunner*>(); QVERIFY(runner); QSignalSpy completed(runner, &LocalSchemaRunner::runCompleted);
        auto run = [&] { return configureAndRun([](QDialog* dialog) {
            auto* duration = dialog->findChild<QDoubleSpinBox*>("run.duration"); auto* rate = dialog->findChild<QDoubleSpinBox*>("run.frequency");
            auto* buttons = dialog->findChild<QDialogButtonBox*>(); if (!duration || !rate || !buttons) return false;
            duration->setValue(8); rate->setValue(1024); buttons->button(QDialogButtonBox::Ok)->click(); return true;
        }); };
        QVERIFY(run()); QTRY_COMPARE(completed.count(), 1); QVERIFY(completed.last()[0].toBool());
        QTRY_VERIFY(viewer->displayedFrame().trigger.has_value());
        const auto first = viewer->displayedFrame();
        QVERIFY(first.trigger->triggered); QVERIFY(!first.trigger->partial); QCOMPARE(first.steps.size(), std::size_t(128));
        QCOMPARE(first.steps[31], first.trigger->step); QCOMPARE(first.plottedTime(31), 0.);
        QVERIFY(first.trigger->step < 200); // Configured before stepping, rather than after the finite run finished.
        QVERIFY(viewer->plotView()->bridge()->triggerVisible); QVERIFY(viewer->plotView()->xTitle().contains("Time from sampled trigger"));
        QVERIFY(viewer->findChild<QLabel*>("trigger.status")->text().contains("Held single capture"));
        QVERIFY(viewer->inspect(0).contains("Trigger-relative time = 0 s")); viewer->inspect(0, false);
        capture(viewer, "live-single-trigger", true);
        mode->setCurrentIndex(2); QTRY_VERIFY(action("action.run")->isEnabled()); QVERIFY(run());
        QTRY_COMPARE(completed.count(), 2); QVERIFY(completed.last()[0].toBool());
        QTRY_VERIFY(viewer->displayedFrame().trigger && viewer->displayedFrame().runId != first.runId && viewer->displayedFrame().finished);
        const auto normal = viewer->displayedFrame(); QVERIFY(normal.trigger->triggered); QVERIFY(normal.trigger->partial);
        QVERIFY(normal.trigger->step > first.trigger->step+1000); QCOMPARE(normal.plottedTime(31), 0.);
        QCOMPARE(normal.trigger->step%64, first.trigger->step%64);
        for (std::size_t i = 0; i < normal.steps.size(); ++i) {
            QCOMPARE(normal.plottedTime(i), first.plottedTime(i));
            QVERIFY(std::abs(normal.values[i*3]-first.values[i*3]) < 1e-10);
        }
        QVERIFY(viewer->findChild<QLabel*>("trigger.status")->text().contains("PARTIAL"));
        auto* panel = viewer->findChild<viewers::WindowInspectionPanel*>(); QVERIFY(panel); QVERIFY(panel->pin());
        QCOMPARE(panel->snapshot()->displayX[31], 0.); QCOMPARE(panel->snapshot()->axis[31], normal.times[31]);
        viewer->findChild<QSpinBox*>("inspection.a")->setValue(31);
        QVERIFY(panel->readout().contains("trigger_time=0 s"));
        const auto path = temporary_.filePath("triggered.s7window"); QSignalSpy exported(panel, &viewers::WindowInspectionPanel::exportFinished);
        QVERIFY(panel->exportTo(path, analysis::WindowExportFormat::WindowJson)); QTRY_COMPARE(exported.count(), 1); QVERIFY(exported.last()[0].toBool());
        QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); const auto json = QJsonDocument::fromJson(file.readAll());
        const auto trigger = json["metadata"].toObject()["raw"].toObject()["trigger"].toObject();
        QVERIFY(trigger["triggered"].toBool()); QVERIFY(trigger["partial"].toBool());
        QCOMPARE(trigger["sampled_trigger_step"].toString(), QString::number(normal.trigger->step));
        QCOMPARE(json["displayed_rows"].toArray()[31].toObject()["display_axis"].toString(), QString("0"));
        capture(viewer, "live-normal-trigger-cursors", true);
        mode->setCurrentIndex(0); QTRY_VERIFY(!viewer->displayedFrame().steps.empty());
        QVERIFY(!viewer->plotView()->bridge()->triggerVisible); QVERIFY(!viewer->displayedFrame().trigger);
        level->setText("nan"); QVERIFY(QMetaObject::invokeMethod(level, "editingFinished", Qt::DirectConnection));
        viewer->refreshSource(); QVERIFY(viewer->findChild<QLabel*>("trigger.status")->text().contains("Invalid trigger"));
        action("action.reset")->trigger(); QVERIFY(viewer->displayedFrame().steps.empty());
    }
    void liveTriggerPresetFromDiagram() {
        using namespace s7studio;
        // A plugin-free copy of the two-integrator oscillator with a saved trigger preset.
        QFile source(QString(S7_GUI_EXAMPLES_DIR) + "/2int_osc.s7diagram"); QVERIFY(source.open(QIODevice::ReadOnly));
        auto document = QJsonDocument::fromJson(source.readAll()).object();
        auto diagram = document["diagram"].toObject(); auto nodes = diagram["nodes"].toArray();
        for (auto&& value : nodes) {
            auto node = value.toObject(); if (node["id"] != "live_1") continue;
            auto params = node["params"].toObject();
            params["trigger"] = QJsonObject{{"mode", "normal"}, {"edge", "rising"}, {"level", 0}, {"hysteresis", .2}};
            node["params"] = params; value = node;
        }
        diagram["nodes"] = nodes; document["diagram"] = diagram;
        const auto path = temporary_.filePath("triggered_oscillator.s7diagram");
        QFile copy(path); QVERIFY(copy.open(QIODevice::WriteOnly)); copy.write(QJsonDocument(document).toJson()); copy.close();
        QVERIFY(fileAction("action.open", path));
        auto* manager = window_->findChild<viewers::ViewerManager*>(); QVERIFY(manager);
        QVERIFY(QMetaObject::invokeMethod(editor(), "elementNodeDoubleClicked", Qt::DirectConnection,
            Q_ARG(QString, "live_1"), Q_ARG(QString, "LiveOscilloscope"), Q_ARG(int, 1)));
        auto* viewer = dynamic_cast<ui::LiveOscilloscopeWindow*>(manager->find("LiveOscilloscope", "live_1")); QVERIFY(viewer);
        // The saved preset is active before the run; omitted keys keep their defaults.
        QCOMPARE(viewer->triggerSettings().mode, observation::TriggerMode::Normal); QCOMPARE(viewer->triggerSettings().hysteresis, .2);
        QCOMPARE(viewer->triggerSettings().pretriggerPercent, 25);
        auto* hysteresis = viewer->findChild<QLineEdit*>("trigger.hysteresis"); QVERIFY(hysteresis);
        QCOMPARE(hysteresis->text(), QString("0.2"));
        auto* runner = window_->findChild<LocalSchemaRunner*>(); QVERIFY(runner);
        QSignalSpy completed(runner, &LocalSchemaRunner::runCompleted);
        QVERIFY(configureAndRun(20)); QTRY_COMPARE(completed.count(), 1); QVERIFY(completed.last()[0].toBool());
        QTRY_VERIFY(viewer->displayedFrame().trigger && viewer->displayedFrame().trigger->triggered);
        // Fired on the rising flank: first sample at/above level+H/2 after one below it.
        const auto& frame = viewer->displayedFrame();
        const auto k = static_cast<std::size_t>(frame.trigger->step-frame.steps.front()); QVERIFY(k > 0);
        QVERIFY(frame.values[k] >= .1); QVERIFY(frame.values[k-1] < .1); QCOMPARE(frame.plottedTime(k), 0.);
        capture(viewer, "live-trigger-preset", true);
        // Applying a change in the window updates the diagram parameter, undoably.
        auto stored = [&] { return scene()->elementNode("live_1")->element().params.at("trigger").at("hysteresis").to_number<double>(); };
        const bool modifiedBefore = window_->documentModified();
        hysteresis->setText("0.3"); QVERIFY(QMetaObject::invokeMethod(hysteresis, "editingFinished", Qt::DirectConnection));
        QCOMPARE(stored(), .3); QTRY_VERIFY(window_->documentModified());
        scene()->undoStack()->undo();
        QCOMPARE(stored(), .2); QCOMPARE(viewer->triggerSettings().hysteresis, .2); QCOMPARE(hysteresis->text(), QString("0.2"));
        QTRY_COMPARE(window_->documentModified(), modifiedBefore);
        viewer->close();
    }
    void liveOscilloscopeWorkerKeepsUiResponsive() {
        using namespace s7studio;
        QVector<observation::LiveChannel> channels;
        for (int i = 0; i < 8; ++i) channels.push_back({QStringLiteral("channel_%1").arg(i), "V", "f64"});
        auto source = std::make_shared<observation::LiveAcquisition>(77, 1e-5, channels, QJsonObject{}, 100000, 1);
        ui::LiveOscilloscopeWindow viewer("worker-stress"); viewer.resize(1400, 900); viewer.attachLiveSource(source); viewer.show();
        auto* triggerMode = viewer.findChild<QComboBox*>("trigger.mode"); QVERIFY(triggerMode); triggerMode->setCurrentIndex(2);
        std::unique_ptr<viewers::ViewerManager> previewManager;
        std::unique_ptr<ui::ObserversPanel> previewPanel;
        if (qEnvironmentVariableIsSet("S7_OBSERVER_STRESS_PREVIEW")) {
            previewManager = std::make_unique<viewers::ViewerManager>(viewers::ViewerRegistry::instance());
            QVERIFY(previewManager->setObserverTrigger("worker-stress", viewer.triggerSettings())); previewManager->presentLive({{"worker-stress", source}});
            viewers::ObserverDescriptor descriptor{"worker-stress", "LiveOscilloscope", {}};
            for (int i=0;i<8;++i) descriptor.inputs.push_back({channels[i].name, "V", "stress", i});
            previewPanel = std::make_unique<ui::ObserversPanel>(previewManager.get()); previewPanel->resize(500,800);
            previewPanel->setDocument("Eight-channel stress", {descriptor}, {boost::json::object{{"element_id","worker-stress"},{"type","LiveOscilloscope"},{"collapsed",false}}});
            previewPanel->bindRun(77,{descriptor}); previewPanel->show(); QTRY_COMPARE(previewPanel->activePresentations(),1);
        }
        QElapsedTimer pulseClock; pulseClock.start();
        qint64 previousPulse = 0, maximumGapMs = 0; int pulses = 0;
        QTimer pulse; pulse.setInterval(10); connect(&pulse, &QTimer::timeout, &viewer, [&] {
            const auto now = pulseClock.elapsed(); if (previousPulse) maximumGapMs = std::max(maximumGapMs, now-previousPulse);
            previousPulse = now; ++pulses;
        }); pulse.start();
        std::atomic<bool> done{false};
        std::jthread producer([&] {
            const auto start = std::chrono::steady_clock::now();
            std::array<double, 8> values{};
            auto appendStep = [&](std::int64_t step) {
                values[0] = static_cast<double>(step%100-50)/50.0;
                for (std::size_t channel = 1; channel < values.size(); ++channel)
                    values[channel] = static_cast<double>((static_cast<std::uint64_t>(step)*(channel+3))%2048)/1024.0-1.0;
                source->append(step, static_cast<double>(step)*1e-5, values);
            };
            for (std::int64_t step = 1; step <= 3000000; ++step) {
                appendStep(step);
                if (step%1000 == 0) std::this_thread::sleep_until(start+std::chrono::microseconds(step*10));
            }
            const auto overloadUntil = std::chrono::steady_clock::now()+std::chrono::seconds(5);
            for (std::int64_t step = 3000001; std::chrono::steady_clock::now() < overloadUntil; ++step) appendStep(step);
            source->finish(); done.store(true, std::memory_order_release);
        });
        QTRY_VERIFY_WITH_TIMEOUT(done.load(std::memory_order_acquire), 45000);
        producer.join();
        QTRY_VERIFY_WITH_TIMEOUT(viewer.displayedFrame().trigger.has_value(), 2000);
        QTest::qWait(100); pulse.stop();
        qInfo() << "Live Time stress: 8 channels, 100 ksample/s paced plus 5 s unthrottled; preview" << bool(previewPanel) << "UI timer pulses" << pulses << "max gap" << maximumGapMs << "ms";
        QVERIFY(pulses > 0); QVERIFY2(maximumGapMs < 250, "UI event loop stalled for at least 250 ms during live Time updates");
    }
    void liveMeasurementExamples() {
        QFETCH(QString, filename); QFETCH(QString, observer); QFETCH(QString, unit);
        const auto directory = QString(S7_GUI_EXAMPLES_DIR) + "/signal_measurement/";
        QVERIFY(fileAction("action.open", directory + filename + ".s7diagram"));
        auto* runner = window_->findChild<s7studio::LocalSchemaRunner*>(); QVERIFY(runner);
        QSignalSpy completed(runner, &s7studio::LocalSchemaRunner::runCompleted);
        QVERIFY(configureAndRun([](QDialog* dialog) {
            auto* duration = dialog->findChild<QDoubleSpinBox*>("run.duration");
            auto* rate = dialog->findChild<QDoubleSpinBox*>("run.frequency");
            auto* summary = dialog->findChild<QLabel*>("run.captureSummary");
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (!duration || !rate || !summary || !buttons) return false;
            if (!summary->text().contains("Live acquisition: 7 channels") || summary->text().contains("Full-run recording: 0 channels")) return false;
            duration->setValue(2); rate->setValue(10000);
            QTest::mouseClick(buttons->button(QDialogButtonBox::Ok), Qt::LeftButton); return true;
        }));
        QTRY_COMPARE(completed.count(), 1); QVERIFY(completed.last()[0].toBool());
        QVERIFY(runner->recordedSource()); // the Scopes record beside the live observers
        int channels = 0;
        for (const auto& source : runner->liveSources()) {
            const auto frame = source->snapshot(); QVERIFY(frame); QVERIFY(frame->finished);
            QCOMPARE(frame->steps.back(), std::int64_t(20000)); QCOMPARE(frame->steps.size(), std::size_t(4096));
            channels += static_cast<int>(frame->channels.size());
            for (const auto& channel : frame->channels) QVERIFY(!channel.unit.isEmpty());
        }
        QCOMPARE(channels, 7);
        auto* manager = window_->findChild<s7studio::viewers::ViewerManager*>(); QVERIFY(manager);
        auto* viewer = dynamic_cast<s7studio::ui::LiveOscilloscopeWindow*>(manager->openObserver("LiveOscilloscope", observer)); QVERIFY(viewer);
        QTRY_VERIFY(!viewer->displayedFrame().steps.empty());
        const auto readout = viewer->inspect(viewer->displayedFrame().times.back()); QVERIFY(readout.contains(unit));
        capture(viewer, filename + "-live");
    }
    void helpExternalBrowserLinks() {
        BrowserUrlCapture captureUrl;
        QDesktopServices::setUrlHandler("https", &captureUrl, "open");
        QDesktopServices::setUrlHandler("http", &captureUrl, "open");
        const auto restore = qScopeGuard([] {
            QDesktopServices::unsetUrlHandler("https"); QDesktopServices::unsetUrlHandler("http");
        });
        action("action.help")->trigger();
        auto* help = window_->findChild<QDialog*>("dialog.help"); QVERIFY(help);
        auto* browser = help->findChild<QTextBrowser*>("help.browser"); QVERIFY(browser);
        browser->setHtml("<p><a href='https://ocw.mit.edu/'>MIT reading</a></p>"
                         "<p><a href='http://example.org/reading?a=1&b=2#lesson'>HTTP reading</a></p>");
        const auto source = browser->source();
        const auto linkPoint = [&](const QString& label) {
            auto cursor = browser->document()->find(label);
            cursor.setPosition(cursor.selectionStart()+2);
            browser->setTextCursor(cursor); browser->ensureCursorVisible();
            return browser->cursorRect(cursor).center();
        };
        QTest::mouseClick(browser->viewport(), Qt::LeftButton, {}, linkPoint("MIT reading"));
        QCOMPARE(captureUrl.urls, QList<QUrl>{QUrl("https://ocw.mit.edu/")});
        QCOMPARE(browser->source(), source);
        QTest::mouseClick(browser->viewport(), Qt::LeftButton, {}, linkPoint("HTTP reading"));
        QCOMPARE(captureUrl.urls.last(), QUrl("http://example.org/reading?a=1&b=2#lesson"));
        QCOMPARE(browser->source(), source);
        const auto point = linkPoint("MIT reading");
        bool menuAction = false;
        QTimer::singleShot(0, browser, [&] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (!menu) return;
            for (auto* item : menu->actions()) if (item->objectName() == "help.openExternalLink") {
                menuAction = true;
                QTest::mouseClick(menu, Qt::LeftButton, {}, menu->actionGeometry(item).center());
                return;
            }
            menu->close();
        });
        QVERIFY(QMetaObject::invokeMethod(browser, "customContextMenuRequested", Qt::DirectConnection, Q_ARG(QPoint, point)));
        QVERIFY(menuAction); QCOMPARE(captureUrl.urls.size(), 3);
        QCOMPARE(captureUrl.urls.last(), QUrl("https://ocw.mit.edu/"));
        QCOMPARE(browser->source(), source);
        // A bundled page need not be a top-level topic to be navigable.
        QVERIFY(QMetaObject::invokeMethod(browser, "anchorClicked", Qt::DirectConnection,
            Q_ARG(QUrl, QUrl("qrc:/s7studio/help/education/index.md"))));
        QVERIFY(browser->toPlainText().contains("S7 teaching labs"));
        QVERIFY(QMetaObject::invokeMethod(browser, "anchorClicked", Qt::DirectConnection,
            Q_ARG(QUrl, QUrl("labs/SP06-three-tap-fir/README.md#predict"))));
        QVERIFY(browser->toPlainText().contains("Build and test a three-tap FIR filter"));
        capture(help, "education-sp06-help", true);

        const QUrl mediaHelp("qrc:/s7studio/help/docs/RELEASE_0.3.0_GSTREAMER.md");
        browser->setSource(mediaHelp, QTextDocument::MarkdownResource);
        QSet<QUrl> articles;
        for (auto block = browser->document()->begin(); block.isValid(); block = block.next()) {
            for (auto fragment = block.begin(); !fragment.atEnd(); ++fragment) {
                const QUrl link(fragment.fragment().charFormat().anchorHref());
                if (link.isRelative() && link.path().endsWith(".md")) articles.insert(link);
            }
        }
        QVERIFY(!articles.isEmpty());
        for (const auto& link : articles) {
            browser->setSource(mediaHelp, QTextDocument::MarkdownResource);
            const auto target = mediaHelp.resolved(link).adjusted(QUrl::NormalizePathSegments);
            QVERIFY2(QFile::exists(":" + target.path()), qPrintable(target.toString()));
            QVERIFY(QMetaObject::invokeMethod(browser, "anchorClicked", Qt::DirectConnection, Q_ARG(QUrl, link)));
            QCOMPARE(browser->source(), target);
        }

        const auto internal = browser->source();
        QVERIFY(QMetaObject::invokeMethod(browser, "anchorClicked", Qt::DirectConnection,
            Q_ARG(QUrl, QUrl("file:///tmp/not-a-help-article"))));
        QCOMPARE(browser->source(), internal); QCOMPARE(captureUrl.urls.size(), 3);
        QVERIFY(help->findChild<QLabel*>("help.linkStatus")->isVisible());
    }
    void helpExampleLinks() {
        const auto input = QString(S7_GUI_EDUCATION_DIR)+"/SP14-coherent-am/sp14_coherent_am.s7diagram";
        QFile original(input); QVERIFY(original.open(QIODevice::ReadOnly));
        const auto bytes = original.readAll(); original.close();
        const auto current = window_->currentDocument();
        auto* menu = window_->findChild<QMenu*>("menu.file"); QVERIFY(menu);
        QVERIFY(menu->actions().contains(action("action.openLabs")));
        activateMenu("menu.file", action("action.openLabs"));
        auto* help = window_->findChild<QDialog*>("dialog.help"); QVERIFY(help);
        QVERIFY(help->isVisible()); QVERIFY(!help->isModal());
        QCOMPARE(window_->currentDocument(), current);
        auto* browser = help->findChild<QTextBrowser*>("help.browser"); QVERIFY(browser);
        QCOMPARE(browser->source(), QUrl("qrc:/s7studio/help/education/index.md"));
        QVERIFY(browser->toPlainText().contains("S7 teaching labs"));
        const QUrl guide("qrc:/s7studio/help/education/labs/SP14-coherent-am/README.md");
        browser->setSource(guide, QTextDocument::MarkdownResource);
        const auto linkPoint = [&] {
            auto cursor = browser->document()->find("sp14_coherent_am.s7diagram");
            if (cursor.isNull()) return QPoint(-1, -1);
            cursor.setPosition(cursor.selectionStart() + 3);
            browser->setTextCursor(cursor); browser->ensureCursorVisible();
            return browser->cursorRect(cursor).center();
        };
        auto point = linkPoint(); QVERIFY(browser->viewport()->rect().contains(point));
        QVERIFY(browser->anchorAt(point).endsWith("sp14_coherent_am.s7diagram"));
        capture(help, "education-open-example", true);
        QTest::mouseClick(browser->viewport(), Qt::LeftButton, {}, point);
        QVERIFY(!help->isVisible()); QVERIFY(scene()->elementNode("recovered"));
        QVERIFY(scene()->elementNode("message"));
        // The student's copy is a saved document in the labs folder.
        const QDir labs(temporary_.filePath("S7 Labs"));
        const auto labCopy = labs.filePath("SP14-coherent-am/sp14_coherent_am.s7diagram");
        QVERIFY(QFileInfo::exists(labCopy));
        QVERIFY(QFileInfo::exists(labs.filePath("SP14-coherent-am/README.md")));
        QVERIFY(QFileInfo(labCopy).isWritable());
        // A later click asks first: open the copy or start over. Both prompts honor Cancel,
        // including the unsaved-changes prompt with a running/paused capture.
        QVERIFY(scene()->addElement({"unsaved_help", "Constant", {}, {}, {}, "Unsaved"}, {0, 0}));
        const auto pending = window_->currentDocument();
        auto* runner = window_->findChild<s7studio::LocalSchemaRunner*>(); QVERIFY(runner);
        const boost::json::object running{{"name", "help-cancel-run"},
            {"elements", boost::json::array{boost::json::object{{"id", "source"}, {"type", "Constant"}}}},
            {"connections", boost::json::array{}}};
        runner->run(running, .001, -1, {});
        QTRY_VERIFY(runner->isRunning()); runner->pause(); QTRY_VERIFY(runner->isPaused());
        const auto clickLink = [&] { QTest::mouseClick(browser->viewport(), Qt::LeftButton, {}, point); };
        action("action.help")->trigger(); point = linkPoint();
        QCOMPARE(modalSequence(clickLink, {clickStandard(QMessageBox::Cancel)}), 1);
        QCOMPARE(window_->currentDocument(), pending); QVERIFY(runner->isPaused());
        QVERIFY(help->isVisible()); QVERIFY(help->findChild<QLabel*>("help.linkStatus")->isVisible());
        QCOMPARE(modalSequence(clickLink, {clickButton("openLab.openCopy"), clickStandard(QMessageBox::Cancel)}), 2);
        QCOMPARE(window_->currentDocument(), pending); QVERIFY(runner->isPaused());
        QVERIFY(help->isVisible()); QVERIFY(help->findChild<QLabel*>("help.linkStatus")->isVisible());
        // Local files, traversal, remote qrc authorities and parameterized paths
        // must not trigger document replacement or the external browser.
        BrowserUrlCapture captureUrl;
        QDesktopServices::setUrlHandler("file", &captureUrl, "open");
        const auto restore = qScopeGuard([] { QDesktopServices::unsetUrlHandler("file"); });
        for (const auto& link : {"file:///tmp/other.s7diagram",
                 "qrc:/s7studio/help/examples/../../other.s7diagram",
                 "qrc://other/s7studio/help/education/labs/SP14-coherent-am/sp14_coherent_am.s7diagram",
                 "sp14_coherent_am.s7diagram?run=1",
                 "sp14_coherent_am.s7diagram#run",
                 "missing.s7diagram"}) {
            Q_EMIT browser->anchorClicked(QUrl(link));
            QCOMPARE(window_->currentDocument(), pending); QVERIFY(runner->isPaused());
            QVERIFY(help->isVisible()); QVERIFY(help->findChild<QLabel*>("help.linkStatus")->isVisible());
        }
        QVERIFY(captureUrl.urls.isEmpty());
        point = linkPoint();
        QCOMPARE(modalSequence(clickLink, {clickButton("openLab.openCopy"), clickStandard(QMessageBox::Discard)}), 2);
        QVERIFY(!help->isVisible()); QVERIFY(!scene()->elementNode("unsaved_help"));
        QCOMPARE(runner->state(), s7studio::RunState::Idle);
        // Save writes the student's copy in place; the bundled lab never changes.
        QVERIFY(scene()->addElement({"student_note", "Constant", {}, {}, {}, "Mine"}, {40, 40}));
        action("action.save")->trigger();
        QFile saved(labCopy); QVERIFY(saved.open(QIODevice::ReadOnly));
        QVERIFY(saved.readAll().contains("student_note")); saved.close();
        QVERIFY(original.open(QIODevice::ReadOnly)); QCOMPARE(original.readAll(), bytes);
        original.close();
        // Opening the copy again keeps the student's work.
        action("action.help")->trigger(); point = linkPoint();
        QCOMPARE(modalSequence(clickLink, {clickButton("openLab.openCopy")}), 1);
        QVERIFY(scene()->elementNode("student_note"));
        // Starting over gives a fresh copy and keeps the old one, renamed.
        action("action.help")->trigger(); point = linkPoint();
        QCOMPARE(modalSequence(clickLink, {clickButton("openLab.startOver")}), 1);
        QVERIFY(!scene()->elementNode("student_note")); QVERIFY(scene()->elementNode("recovered"));
        QVERIFY(QFile(labCopy).open(QIODevice::ReadOnly));
        QCOMPARE(QFile(labCopy).size(), bytes.size());
        const auto previous = labs.entryList({"SP14-coherent-am (previous *"}, QDir::Dirs);
        QCOMPARE(previous.size(), 1);
        QFile kept(labs.filePath(previous.front() + "/sp14_coherent_am.s7diagram"));
        QVERIFY(kept.open(QIODevice::ReadOnly)); QVERIFY(kept.readAll().contains("student_note"));
        // Every row in the real navigator (24 core and 24 later labs) must open its working copy.
        QDirIterator bundled(QString(S7_GUI_EDUCATION_DIR), {"*.s7diagram"}, QDir::Files, QDirIterator::Subdirectories);
        QStringList diagrams;
        while (bundled.hasNext()) diagrams << bundled.next();
        diagrams.sort();
        QCOMPARE(diagrams.size(), 48);
        // Click the first mention of a diagram in a help page and check that Studio opened it.
        const auto openFrom = [&](const QUrl& page, const QString& path) {
            const auto name = QFileInfo(path).fileName();
            action("action.help")->trigger();
            browser->setSource(page, QTextDocument::MarkdownResource);
            // The first anchor to the diagram, whatever its link text.
            int position = -1;
            for (auto block = browser->document()->begin(); block.isValid() && position < 0; block = block.next())
                for (auto fragment = block.begin(); !fragment.atEnd(); ++fragment) {
                    const auto format = fragment.fragment().charFormat();
                    if (format.isAnchor() && format.anchorHref().endsWith(name)) {
                        position = fragment.fragment().position() + std::min(2, fragment.fragment().length() - 1);
                        break;
                    }
                }
            if (position < 0) return QString("%1 does not link %2").arg(page.toString(), name);
            QTextCursor cursor(browser->document()); cursor.setPosition(position);
            browser->setTextCursor(cursor); browser->ensureCursorVisible();
            const auto at = browser->cursorRect(cursor).center();
            if (!browser->viewport()->rect().contains(at) || !browser->anchorAt(at).endsWith(name))
                return QString("%1 names %2 without a link").arg(page.toString(), name);
            modalSequence([&] { QTest::mouseClick(browser->viewport(), Qt::LeftButton, {}, at); },
                          {clickButton("openLab.openCopy")});
            if (help->isVisible()) return QString("%1 did not open %2").arg(page.toString(), name);
            QFile diagram(path);
            if (!diagram.open(QIODevice::ReadOnly)) return QString("cannot read %1").arg(path);
            const auto expected = QJsonDocument::fromJson(diagram.readAll()).object().value("schema").toObject().value("elements").toArray();
            if (expected.isEmpty()) return QString("%1 has no elements").arg(path);
            for (const auto element : expected)
                if (!scene()->elementNode(element.toObject().value("id").toString().toStdString()))
                    return QString("%1 opened without element %2").arg(name, element.toObject().value("id").toString());
            return QString{};
        };
        for (const auto& path : diagrams) {
            const auto failure = openFrom(QUrl("qrc:/s7studio/help/education/index.md"), path);
            QVERIFY2(failure.isEmpty(), qPrintable(failure));
            // Each student guide links its diagram where the text first names it.
            const auto guide = QUrl("qrc:/s7studio/help/education/labs/" + QFileInfo(path).dir().dirName() + "/README.md");
            const auto fromGuide = openFrom(guide, path);
            QVERIFY2(fromGuide.isEmpty(), qPrintable(fromGuide));
        }
        // Course tracks outside education/labs open the same way.
        const auto sdr = QString(S7_GUI_EDUCATION_DIR) + "/../mit-sdr/SDR01/iq_rotation.s7diagram";
        const auto fromTrack = openFrom(QUrl("qrc:/s7studio/help/education/mit-sdr/SDR01/README.md"), sdr);
        QVERIFY2(fromTrack.isEmpty(), qPrintable(fromTrack));
        // Its run reads iq.wav and writes output.wav in the student's copy, not where Studio started.
        QVERIFY(QFileInfo::exists(labs.filePath("SDR01/iq.wav")));
        QVERIFY(!QFileInfo::exists(labs.filePath("SDR01/output.wav")));
        const auto launch = QDir::currentPath();
        QSignalSpy complete(runner, &s7studio::LocalSchemaRunner::runCompleted);
        QVERIFY(startRun());
        QTRY_COMPARE_WITH_TIMEOUT(complete.size(), 1, 10000);
        QVERIFY(QFileInfo(labs.filePath("SDR01/output.wav")).size() > 44);
        const auto note = QStringLiteral("Files with relative paths are read and written in %1.")
                              .arg(QDir::toNativeSeparators(QFileInfo(labs.filePath("SDR01")).absoluteFilePath()));
        bool reported = false;
        for (const auto* output : window_->findChildren<QPlainTextEdit*>()) reported |= output->toPlainText().contains(note);
        QVERIFY2(reported, qPrintable(note));
        QDir::setCurrent(launch);
    }
    void labWorkspaceCopies() {
        // An installed lab may be read-only; the student's copy must be writable,
        // and student files are never replaced or deleted.
        const QDir root(temporary_.filePath("lab-workspace"));
        QVERIFY(QDir{}.mkpath(root.filePath("share/AU03")));
        for (const auto& [name, text] : {std::pair{"tone_eq.s7diagram", "{}"}, std::pair{"impulse.wav", "RIFF"}}) {
            QFile file(root.filePath(QString("share/AU03/") + name)); QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(text); file.close();
            QVERIFY(file.setPermissions(QFileDevice::ReadOwner | QFileDevice::ReadGroup));
        }
        const auto bundled = root.filePath("share/AU03/tone_eq.s7diagram");
        auto copy = s7studio::labCopyFor(bundled, root.filePath("labs"));
        QCOMPARE(copy.folder, root.filePath("labs/AU03"));
        QCOMPARE(copy.diagram, root.filePath("labs/AU03/tone_eq.s7diagram"));
        QVERIFY(!copy.exists);
        QVERIFY(!QFileInfo::exists(copy.folder));
        QCOMPARE(s7studio::copyLabFiles(bundled, copy), QString{});
        QVERIFY(QFileInfo(copy.diagram).isWritable());
        QVERIFY(QFileInfo(copy.folder + "/impulse.wav").isWritable());
        QFile edited(copy.diagram); QVERIFY(edited.open(QIODevice::WriteOnly)); edited.write("{\"mine\":1}"); edited.close();
        QFile::remove(copy.folder + "/impulse.wav");
        copy = s7studio::labCopyFor(bundled, root.filePath("labs"));
        QVERIFY(copy.exists);
        QCOMPARE(s7studio::copyLabFiles(bundled, copy), QString{});
        QVERIFY(QFileInfo::exists(copy.folder + "/impulse.wav"));  // Missing files come back.
        QVERIFY(edited.open(QIODevice::ReadOnly)); QCOMPARE(edited.readAll(), QByteArray("{\"mine\":1}")); edited.close();
        QString error;
        const QDateTime now(QDate(2026, 12, 5), QTime(8, 30, 0));
        const auto previous = s7studio::setAsideLabCopy(copy, error, now);
        QCOMPARE(previous, root.filePath("labs/AU03 (previous 2026-12-05 08.30.00)"));
        QVERIFY(QFileInfo::exists(previous + "/tone_eq.s7diagram"));
        QVERIFY(!QFileInfo::exists(copy.folder));
        QCOMPARE(s7studio::copyLabFiles(bundled, copy), QString{});
        QCOMPARE(s7studio::setAsideLabCopy(copy, error, now), previous + " 2");
        // A copy that cannot be renamed is reported, not deleted.
        QVERIFY(error.isEmpty());
        QVERIFY(s7studio::setAsideLabCopy(copy, error, now).isEmpty());
        QVERIFY(error.contains("Cannot rename"));
        qputenv("S7_LABS_DIR", root.filePath("override").toUtf8());
        QCOMPARE(s7studio::labsDirectory(), root.filePath("override"));
        qputenv("S7_LABS_DIR", temporary_.filePath("S7 Labs").toUtf8());
    }
    void helpExamplePathContainment() {
        const auto root = temporary_.filePath("example-paths");
        QVERIFY(QDir{}.mkpath(root + "/education"));
        const auto outside = temporary_.filePath("outside.s7diagram");
        QFile file(outside); QVERIFY(file.open(QIODevice::WriteOnly)); file.write("{}"); file.close();
        const auto inside = root + "/education/local.s7diagram";
        QVERIFY(QFile::copy(outside, inside));
        QCOMPARE(s7studio::resolveHelpExample(root, "education/local.s7diagram"), QFileInfo(inside).canonicalFilePath());
        for (const auto& path : {QString("../outside.s7diagram"), outside, QString("education/missing.s7diagram"), QString("education")})
            QVERIFY(s7studio::resolveHelpExample(root, path).isEmpty());
#if defined(Q_OS_UNIX)
        QVERIFY(QFile::link(outside, root + "/education/escape.s7diagram"));
        QVERIFY(s7studio::resolveHelpExample(root, "education/escape.s7diagram").isEmpty());
        QVERIFY(QFile::link(inside, root + "/education/alias.s7diagram"));
        QCOMPARE(s7studio::resolveHelpExample(root, "education/alias.s7diagram"), QFileInfo(inside).canonicalFilePath());
#endif
    }
    void diagramFrameLinks() {
        BrowserUrlCapture captureUrl;
        QDesktopServices::setUrlHandler("https", &captureUrl, "open");
        const auto restore = qScopeGuard([] { QDesktopServices::unsetUrlHandler("https"); });
        auto frame = scene()->addTextFrame("lesson", {{"text_format", "markdown"},
            {"text", "[Student lab](qrc:/s7studio/help/education/labs/SP06-three-tap-fir/README.md)  \n"
                     "[MIT teaching material](https://ocw.mit.edu/)"},
            {"width", 500}, {"height", 140}}, {100, 100});
        auto* view = editor()->findChild<QGraphicsView*>(); QVERIFY(view);
        editor()->showItem(frame.get());
        auto linkPoint = [&](const QString& scheme) {
            for (int y = 8; y < 130; y += 2) for (int x = 10; x < 480; x += 2)
                if (frame->linkAt(QPointF(x, y)).scheme() == scheme)
                    return view->mapFromScene(frame->mapToScene(QPointF(x, y)));
            return QPoint(-1, -1);
        };
        const auto before = frame->params(); const auto position = frame->pos();
        const auto web = linkPoint("https"); QVERIFY(web.x() >= 0);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, web);
        QCOMPARE(captureUrl.urls, QList<QUrl>{QUrl("https://ocw.mit.edu/")});
        QCOMPARE(frame->pos(), position); QCOMPARE(frame->params(), before);
        const auto internal = linkPoint("qrc"); QVERIFY(internal.x() >= 0);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, internal);
        auto* help = window_->findChild<QDialog*>("dialog.help"); QVERIFY(help);
        QVERIFY(help->findChild<QTextBrowser*>("help.browser")->toPlainText().contains("Build and test a three-tap FIR filter"));
        help->close(); window_->raise(); window_->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        // Press/drag/release over a link is not an activation.
        QTest::mousePress(view->viewport(), Qt::LeftButton, {}, web);
        QTest::mouseMove(view->viewport(), web+QPoint(40, 0));
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, {}, web);
        QCOMPARE(captureUrl.urls.size(), 1); QCOMPARE(frame->pos(), position);
        // The border retains normal frame selection and keyboard editing.
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, view->mapFromScene(frame->mapToScene(QPointF(3, 3))));
        QVERIFY(frame->isSelected()); view->setFocus();
        QVERIFY(modalWorkflow([view] { QTest::keyClick(view->viewport(), Qt::Key_F4); }, [](QDialog* dialog) {
            auto* format = dialog->findChild<QComboBox*>("frame.textFormat");
            auto* text = dialog->findChild<QPlainTextEdit*>("frame.text");
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (!format || !text || !buttons || format->currentData().toString() != "markdown") return false;
            format->setCurrentIndex(0); text->setPlainText("Read https://ocw.mit.edu/ today.");
            QTest::mouseClick(buttons->button(QDialogButtonBox::Ok), Qt::LeftButton);
            return true;
        }));
        QCOMPARE(frame->params().at("text_format").as_string(), "plain");
        const auto plain = linkPoint("https"); QVERIFY(plain.x() >= 0);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, plain);
        QCOMPARE(captureUrl.urls.size(), 2);
        const auto saved = temporary_.filePath("notes-with-links.s7diagram");
        QVERIFY(fileAction("action.saveAs", saved)); QVERIFY(fileAction("action.open", saved));
        const auto reopened = scene()->textFrames(); QCOMPARE(reopened.size(), std::size_t(1));
        QCOMPARE(reopened.front()->params().at("text").as_string(), "Read https://ocw.mit.edu/ today.");
    }
    void educationFirEditAndRerun() {
        QVERIFY(fileAction("action.open", QString(S7_GUI_EDUCATION_DIR)+"/SP06-three-tap-fir/sp06_three_tap_fir.s7diagram"));
        const auto notes = scene()->textFrames(); QCOMPARE(notes.size(), std::size_t(1));
        QSet<QString> visibleLinks;
        for (int y = 8; y < notes.front()->height()-8; y += 3)
            for (int x = 10; x < notes.front()->width()-10; x += 3) {
                const auto url = notes.front()->linkAt(QPointF(x, y));
                if (!url.isEmpty()) visibleLinks.insert(url.toString());
            }
        // Links must actually be visible inside the frame, not clipped below it.
        QCOMPARE(visibleLinks.size(), qsizetype(3));
        QVERIFY(visibleLinks.contains("qrc:/s7studio/help/education/labs/SP06-three-tap-fir/README.md"));
        auto* manager = window_->findChild<s7studio::viewers::ViewerManager*>(); QVERIFY(manager);
        QVERIFY(QMetaObject::invokeMethod(editor(), "elementNodeDoubleClicked", Qt::DirectConnection,
            Q_ARG(QString, "scope"), Q_ARG(QString, "Scope"), Q_ARG(int, 1)));
        QPointer<s7studio::ui::ScopeViewWindow> scope = dynamic_cast<s7studio::ui::ScopeViewWindow*>(manager->find("Scope", "scope"));
        QVERIFY(scope); QTRY_VERIFY(scope->isVisible());
        auto* runner = window_->findChild<s7studio::LocalSchemaRunner*>(); QVERIFY(runner);
        QSignalSpy completed(runner, &s7studio::LocalSchemaRunner::runCompleted);
        const auto referenceInput = [](qint64 n) {
            if (n < 0) return 0.;
            const double t = double(n)/300, pi = std::acos(-1.);
            return .25 + std::sin(2*pi*10*t+.2) + .5*std::sin(2*pi*100*t+.7);
        };
        auto checkCapture = [&](bool missingTap) {
            QVERIFY(scope);
            const auto source = runner->recordedSource();
            QVERIFY(source && source->status().finished && !source->status().incomplete());
            std::optional<s7studio::observation::ChannelId> input, filtered;
            for (const auto& channel : source->channels()) {
                if (channel.name == "scope/input") input = channel.id;
                if (channel.name == "scope/filtered") filtered = channel.id;
            }
            QVERIFY(input && filtered);
            const auto page=readRecording(*source); QVERIFY(page.error.isEmpty());
            std::size_t inputCount = 0, outputCount = 0;
            for (const auto& sample : page.samples) {
                if (sample.channel != *input && sample.channel != *filtered) continue;
                QVERIFY(sample.step >= 1 && sample.step <= 1200);
                QCOMPARE(sample.timeSeconds, double(sample.step)/300);
                const auto n = sample.step-1;
                const double expected = sample.channel == *input ? referenceInput(n) :
                    (referenceInput(n) + (missingTap ? 0 : referenceInput(n-1)) + referenceInput(n-2))/3;
                QVERIFY(std::abs(sample.value-expected) < 1e-10);
                (sample.channel == *input ? inputCount : outputCount)++;
            }
            QCOMPARE(inputCount, std::size_t(1200)); QCOMPARE(outputCount, std::size_t(1200));
            QTRY_VERIFY(scope->source() && scope->source()->status().finished);
            while (scope->refreshSource()) {}
            std::size_t liveChannels = 0;
            for (const auto& series : scope->recording().series()) {
                if (series.isComparison()) continue;
                QCOMPARE(series.channelUnit, QString("V"));
                QCOMPARE(series.receivedSamples, std::uint64_t(1200));
                ++liveChannels;
            }
            QCOMPARE(liveChannels, std::size_t(2));
        };
        QVERIFY(configureAndRun(4, 300));
        QTRY_VERIFY_WITH_TIMEOUT(completed.count() > 0, 10000);
        QVERIFY2(completed.last()[0].toBool(), qPrintable(completed.last()[1].toString()));
        QCOMPARE(runner->completedTicks(), 1200L);
        checkCapture(false);
        const auto firstRun = runner->recordedSource()->runId();
        for (auto* check : scope->findChildren<QCheckBox*>())
            if (check->text() == "Fit full run") check->setChecked(false);
        scope->plotView()->setXRange(0, .2);
        capture(scope, "education-sp06-correct", true);
        capture(window_.get(), "education-sp06-diagram", true);
        scope->hide(); window_->raise(); window_->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        auto tap = scene()->elementNode("tap1"); QVERIFY(tap);
        scene()->clearSelection(); tap->setSelected(true);
        auto* view = editor()->findChild<QGraphicsView*>(); QVERIFY(view); view->setFocus();
        QVERIFY(modalWorkflow([view] { QTest::keyClick(view->viewport(), Qt::Key_F4); }, [](QDialog* dialog) {
            auto* factor = dialog->findChild<QLineEdit*>("control.factor");
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (!factor || !buttons) return false;
            factor->setText("0");
            QTest::mouseClick(buttons->button(QDialogButtonBox::Ok), Qt::LeftButton);
            return true;
        }));
        QCOMPARE(tap->element().params.at("factor").to_number<double>(), 0.);
        const auto copy = temporary_.filePath("sp06-missing-tap.s7diagram");
        QVERIFY(fileAction("action.saveAs", copy));
        QVERIFY(fileAction("action.open", copy));
        QCOMPARE(scene()->elementNode("tap1")->element().params.at("factor").to_number<double>(), 0.);
        // Reopening a diagram replaces its observer windows; use the new binding.
        manager = window_->findChild<s7studio::viewers::ViewerManager*>(); QVERIFY(manager);
        scope = dynamic_cast<s7studio::ui::ScopeViewWindow*>(manager->openObserver("Scope", "scope"));
        QVERIFY(scope);
        completed.clear();
        QVERIFY(configureAndRun(4, 300));
        QTRY_VERIFY_WITH_TIMEOUT(completed.count() > 0, 10000);
        QVERIFY2(completed.last()[0].toBool(), qPrintable(completed.last()[1].toString()));
        QVERIFY(runner->recordedSource()->runId() != firstRun);
        checkCapture(true);
        for (auto* check : scope->findChildren<QCheckBox*>())
            if (check->text() == "Fit full run") check->setChecked(false);
        scope->plotView()->setXRange(0, .2);
        scope->show(); capture(scope, "education-sp06-missing-tap", true);
    }
    void educationAudioToneEq() {
        const QDir lab(QStringLiteral(S7_GUI_EDUCATION_DIR "/../mit-audio/AU03"));
        QTemporaryDir work;
        QVERIFY(work.isValid());
        const auto originalDir = QDir::currentPath();
        const auto restore = qScopeGuard([&] { QDir::setCurrent(originalDir); });
        QVERIFY(QFile::copy(lab.filePath("impulse.wav"), work.filePath("impulse.wav")));
        QVERIFY(QDir::setCurrent(work.path()));
        QVERIFY(openInWork(lab, "tone_eq.s7diagram"));

        auto* runner = window_->findChild<s7studio::LocalSchemaRunner*>();
        QVERIFY(runner);
        QSignalSpy complete(runner, &s7studio::LocalSchemaRunner::runCompleted);
        TeachingScopes scopes;
        openTeachingScopes({"output_scope"}, scopes);
        QVERIFY(!QTest::currentTestFailed());
        auto* scope = scopes.value("output_scope").data();
        auto checkRun = [&](const QString& midGain, int firstPcm) {
            QTRY_COMPARE_WITH_TIMEOUT(complete.count(), 1, 10000);
            QVERIFY2(complete.last()[0].toBool(), qPrintable(complete.last()[1].toString()));
            QCOMPARE(runner->completedTicks(), 1024L);
            QTRY_VERIFY(scope->source() && scope->source()->status().finished);
            while (scope->refreshSource()) {}
            const auto& series = scope->recording().series();
            QCOMPARE(series.size(), 1);
            const auto trace = series.cbegin();
            QCOMPARE(trace->channelUnit, QString("FS"));
            QCOMPARE(trace->value.size(), 1024);
            QCOMPARE(std::lround(trace->value.front() * 32768), long(firstPcm));
            QCOMPARE(trace->time.back(), 1024.0 / 48000);
            QProcess oracle;
            oracle.setProcessChannelMode(QProcess::MergedChannels);
            oracle.start(QStringLiteral(S7_GUI_PYTHON),
                {QStringLiteral("-B"), lab.filePath("../../../s7io/tests/wav_tone_eq.py"),
                 QStringLiteral("--check-output"), work.filePath("output.wav"), midGain});
            QVERIFY(oracle.waitForFinished(10000));
            QVERIFY2(oracle.exitStatus() == QProcess::NormalExit && oracle.exitCode() == 0,
                     oracle.readAll().constData());
            complete.clear();
        };

        // A 1,024-frame offline run can finish before the next UI event.
        // Pause at startup to edit the document with a live run configuration.
        auto pause = connect(runner, &s7studio::LocalSchemaRunner::stateChanged, this,
            [&](s7studio::RunState state) {
                if (state == s7studio::RunState::Running) runner->pause();
            });
        QVERIFY(startRun());
        disconnect(pause);
        QTRY_VERIFY(runner->isPaused());
        editTeachingNumber("mid_db", "value", 6);
        QCOMPARE(scene()->elementNode("mid_db")->element().params.at("value").to_number<double>(), 6.0);
        const auto* summary = window_->findChild<QLabel*>("run.activeConfiguration");
        QVERIFY(summary && summary->text().contains("next run", Qt::CaseInsensitive));
        action("action.resume")->trigger();
        checkRun("-9", 4671);
        QVERIFY(!QTest::currentTestFailed());
        QVERIFY(startRun());
        checkRun("6", 5439);
    }
    void educationAudioEcho() {
        const QDir lab(QStringLiteral(S7_GUI_EDUCATION_DIR "/../mit-audio/AU04"));
        QTemporaryDir work;
        QVERIFY(work.isValid());
        const auto originalDir = QDir::currentPath();
        const auto restore = qScopeGuard([&] { QDir::setCurrent(originalDir); });
        QVERIFY(QFile::copy(lab.filePath("impulse.wav"), work.filePath("impulse.wav")));
        QVERIFY(QDir::setCurrent(work.path()));
        QVERIFY(openInWork(lab, "echo.s7diagram"));
        TeachingScopes scopes;
        openTeachingScopes({"output_scope"}, scopes);
        QVERIFY(!QTest::currentTestFailed());
        auto* scope = scopes.value("output_scope").data();
        auto* runner = window_->findChild<s7studio::LocalSchemaRunner*>();
        QVERIFY(runner);

        for (const double feedback : {0.5, 0.0}) {
            if (feedback == 0.0) {
                editTeachingNumber("feedback", "factor", 0);
                QVERIFY(!QTest::currentTestFailed());
            }
            runTeachingProfile(.04, 48000);
            QVERIFY(!QTest::currentTestFailed());
            QTRY_VERIFY(scope->source() && scope->source() == runner->recordedSource() && scope->source()->status().finished);
            while (scope->refreshSource()) {}
            const auto& series = scope->recording().series();
            QCOMPARE(series.size(), 1);
            const auto trace = series.cbegin();
            QCOMPARE(trace->channelUnit, QString("FS"));
            QCOMPARE(trace->value.size(), 1920);
            QCOMPARE(trace->time.size(), 1920);
            for (int n = 0; n < 1920; ++n) {
                double expected = 0;
                if (n == 0 || n == 480) expected = .5;
                if (n == 960) expected = .5 * feedback;
                if (n == 1440) expected = .5 * feedback * feedback;
                QCOMPARE(trace->value[n], expected);
                QVERIFY(std::abs(trace->time[n] - (n + 1) / 48000.0) < 1e-12);
            }
            QProcess oracle;
            oracle.setProcessChannelMode(QProcess::MergedChannels);
            oracle.start(QStringLiteral(S7_GUI_PYTHON),
                {QStringLiteral("-B"), lab.filePath("../../../s7io/tests/wav_echo.py"),
                 QStringLiteral("--check-output"), work.filePath("output.wav"), QString::number(feedback)});
            QVERIFY(oracle.waitForFinished(10000));
            QVERIFY2(oracle.exitStatus() == QProcess::NormalExit && oracle.exitCode() == 0,
                     oracle.readAll().constData());
        }
    }
    void educationAudioReverb() {
        const QDir lab(QStringLiteral(S7_GUI_EDUCATION_DIR "/../mit-audio/AU05"));
        QTemporaryDir work;
        QVERIFY(work.isValid());
        const auto previous = QDir::currentPath();
        const auto restore = qScopeGuard([&] { QDir::setCurrent(previous); });
        QVERIFY(QDir::setCurrent(work.path()));
        QVERIFY(QFile::copy(lab.filePath("impulse.wav"), "impulse.wav"));
        QVERIFY(openInWork(lab, "reverb.s7diagram"));
        for (const double gain : {.75, .25}) {
            if (gain == .25) {
                editTeachingNumber("gain_a", "factor", gain);
                QVERIFY(!QTest::currentTestFailed());
                const auto edited = work.filePath("shorter-decay.s7diagram");
                QVERIFY(fileAction("action.saveAs", edited));
                QVERIFY(fileAction("action.open", edited));
            }
            TeachingScopes scopes;
            openTeachingScopes({"scope"}, scopes);
            QVERIFY(!QTest::currentTestFailed());
            runTeachingProfile(.2, 48000);
            QVERIFY(!QTest::currentTestFailed());
            auto* scope = scopes.value("scope").data();
            QTRY_VERIFY(scope->source() && scope->source()->status().finished);
            while (scope->refreshSource()) {}
            const auto& traces = scope->recording().series();
            QCOMPARE(traces.size(), 2);
            for (const auto& trace : traces) {
                const bool comb = trace.channelName == "comb wet";
                QVERIFY(comb || trace.channelName == "diffused wet");
                QCOMPARE(trace.channelUnit, QString("FS"));
                QCOMPARE(trace.value.size(), 9600);
                QCOMPARE(trace.value[148], 0.);
                QCOMPARE(trace.value[149], comb ? .25 : -.125);
                QCOMPARE(trace.value[202], comb ? 0. : .1875);
                QCOMPARE(trace.value[298], (comb ? .25 : -.125) * gain);
            }
            QProcess oracle;
            oracle.setProcessChannelMode(QProcess::MergedChannels);
            oracle.start(QStringLiteral(S7_GUI_PYTHON), {"-B", lab.filePath("check_reverb.py"),
                "--check-output", work.filePath("output.wav"), QString::number(gain)});
            QVERIFY(oracle.waitForFinished(10000));
            QVERIFY2(oracle.exitStatus() == QProcess::NormalExit && oracle.exitCode() == 0, oracle.readAll().constData());
            capture(scope, gain == .75 ? "AU05-reverb" : "AU05-short-decay", true);
        }
    }
    void gstreamerAudioProvider() {
        const auto provider = qgetenv("S7_HARDWARE_PROVIDER_PATH");
        if (!QFileInfo(QString::fromLocal8Bit(provider)).isFile())
            QSKIP("The optional GStreamer provider module is unavailable");
        QTemporaryDir work;
        QVERIFY(work.isValid());
        const auto previous = QDir::currentPath();
        const auto restore = qScopeGuard([&] {
            qputenv("S7_HARDWARE_PROVIDER_PATH", provider);
            QDir::setCurrent(previous);
        });
        QVERIFY(QDir::setCurrent(work.path()));
        QFile fixture(QStringLiteral(S7_GUI_EXAMPLES_DIR "/../s7gstreamer/examples/gs_a1_identity.s7diagram"));
        QVERIFY(fixture.open(QIODevice::ReadOnly));
        auto diagram = QJsonDocument::fromJson(fixture.readAll()).object();
        diagram["studio_run"] = QJsonObject{{"runtime_seconds", .01}};
        const auto path = work.filePath("gstreamer.s7diagram");
        QFile model(path);
        QVERIFY(model.open(QIODevice::WriteOnly));
        QVERIFY(model.write(QJsonDocument(diagram).toJson()) > 0);
        model.close();
        const auto pcm = QByteArray::fromHex("0080ff7f0100feff").repeated(240);
        QFile input("gs_a1_input.s16");
        QVERIFY(input.open(QIODevice::WriteOnly));
        QCOMPARE(input.write(pcm), qint64(pcm.size()));
        input.close();
        qunsetenv("S7_HARDWARE_PROVIDER_PATH");
        QVERIFY(fileAction("action.open", path));
        QVERIFY(!QFile::exists("gs_a1_output.s16"));
        auto* runner = window_->findChild<s7studio::LocalSchemaRunner*>();
        QVERIFY(runner);
        QSignalSpy complete(runner, &s7studio::LocalSchemaRunner::runCompleted);
        QVERIFY(startRun());
        QTRY_VERIFY_WITH_TIMEOUT(!complete.empty(), 10000);
        QVERIFY(!complete.last()[0].toBool());
        QVERIFY(complete.last()[1].toString().contains("S7_HARDWARE_PROVIDER_PATH"));
        QVERIFY(!QFile::exists("gs_a1_output.s16"));
        qputenv("S7_HARDWARE_PROVIDER_PATH", provider);
        runTeachingProfile(.01, 48000);
        QVERIFY(!QTest::currentTestFailed());
        QFile output("gs_a1_output.s16");
        QVERIFY(output.open(QIODevice::ReadOnly));
        QCOMPARE(output.readAll(), pcm);
    }
    // AU06: hard and soft clipping of the same driven tone; drive 4, then 16 through F4.
    void educationAudioOverdrive() {
        const QDir lab(QStringLiteral(S7_GUI_EDUCATION_DIR "/../mit-audio/AU06"));
        QTemporaryDir work;
        QVERIFY(work.isValid());
        const auto previous = QDir::currentPath();
        const auto restore = qScopeGuard([&] { QDir::setCurrent(previous); });
        QVERIFY(QDir::setCurrent(work.path()));
        QVERIFY(QFile::copy(lab.filePath("input.wav"), "input.wav"));
        QVERIFY(openInWork(lab, "overdrive.s7diagram"));
        for (const double drive : {4., 16.}) {
            if (drive == 16.) {
                editTeachingNumber("drive", "factor", drive);
                QVERIFY(!QTest::currentTestFailed());
                const auto edited = work.filePath("heavy-drive.s7diagram");
                QVERIFY(fileAction("action.saveAs", edited));
                QVERIFY(fileAction("action.open", edited));
            }
            TeachingScopes scopes;
            openTeachingScopes({"scope"}, scopes);
            QVERIFY(!QTest::currentTestFailed());
            runTeachingProfile(.25, 48000);
            QVERIFY(!QTest::currentTestFailed());
            auto* scope = scopes.value("scope").data();
            QTRY_VERIFY(scope->source() && scope->source()->status().finished);
            while (scope->refreshSource()) {}
            const auto& traces = scope->recording().series();
            QCOMPARE(traces.size(), 2);
            for (const auto& trace : traces) {
                const bool hard = trace.channelName == "hard clip";
                QVERIFY(hard || trace.channelName == "soft clip");
                QCOMPARE(trace.channelUnit, QString("FS"));
                QCOMPARE(trace.value.size(), 12000);
                for (int n = 0; n < 12000; ++n) {
                    // The input is the PCM tone of the lab's WAV; the shapes are 0.5 clamp(u) and 0.5 tanh(u).
                    const double code = std::round(16384 * std::sin(2 * std::numbers::pi * 1320 * n / 48000));
                    const double u = drive * code / 32768;
                    const double expected = .5 * (hard ? std::clamp(u, -1., 1.) : std::tanh(u));
                    QVERIFY2(std::abs(trace.value[n] - expected) < 1e-12, qPrintable(QString::number(n)));
                }
            }
            QProcess oracle;
            oracle.setProcessChannelMode(QProcess::MergedChannels);
            oracle.start(QStringLiteral(S7_GUI_PYTHON), {"-B", lab.filePath("check_overdrive.py"),
                "--check-output", work.filePath("output.wav"), QString::number(drive)});
            QVERIFY(oracle.waitForFinished(20000));
            QVERIFY2(oracle.exitStatus() == QProcess::NormalExit && oracle.exitCode() == 0, oracle.readAll().constData());
            capture(scope, drive == 4. ? "AU06-drive-4" : "AU06-drive-16", true);
        }
        // The same hard clip at 48 kHz and between Resamplers at 192 kHz (ADR-033).
        QVERIFY(openInWork(lab, "oversampled.s7diagram"));
        TeachingScopes scopes;
        openTeachingScopes({"scope"}, scopes);
        QVERIFY(!QTest::currentTestFailed());
        runTeachingProfile(.25, 48000);
        QVERIFY(!QTest::currentTestFailed());
        auto* scope = scopes.value("scope").data();
        QTRY_VERIFY(scope->source() && scope->source()->status().finished);
        while (scope->refreshSource()) {}
        QProcess oracle;
        oracle.setProcessChannelMode(QProcess::MergedChannels);
        oracle.start(QStringLiteral(S7_GUI_PYTHON), {"-B", lab.filePath("check_overdrive.py"),
            "--check-oversampled", work.filePath("oversampled.wav"), "4"});
        QVERIFY(oracle.waitForFinished(60000));
        QVERIFY2(oracle.exitStatus() == QProcess::NormalExit && oracle.exitCode() == 0, oracle.readAll().constData());
        // The verifier checked the WAV sample by sample; the Scope shows the same values before the converter.
        QFile wav(work.filePath("oversampled.wav"));
        QVERIFY(wav.open(QIODevice::ReadOnly));
        const auto bytes = wav.readAll();
        std::vector<std::int16_t> codes;
        for (qsizetype at = 12; at + 8 <= bytes.size();) {
            quint32 size = 0;
            std::memcpy(&size, bytes.constData() + at + 4, 4);
            if (bytes.mid(at, 4) == "data") {
                codes.resize(std::min<qsizetype>(size, bytes.size() - at - 8) / 2);
                std::memcpy(codes.data(), bytes.constData() + at + 8, codes.size() * 2);
                break;
            }
            at += 8 + size + (size & 1);
        }
        QCOMPARE(codes.size(), std::size_t{24000});
        const auto& traces = scope->recording().series();
        QCOMPARE(traces.size(), 2);
        for (const auto& trace : traces) {
            const bool direct = trace.channelName == "48 kHz";
            QVERIFY(direct || trace.channelName == "192 kHz");
            QCOMPARE(trace.channelUnit, QString("FS"));
            QCOMPARE(trace.value.size(), 12000);
            for (int n = 0; n < 12000; ++n) {
                const double code = std::round(16384 * std::sin(2 * std::numbers::pi * 1320 * n / 48000));
                const double value = trace.value[n];
                if (direct)
                    QVERIFY2(std::abs(value - .5 * std::clamp(4 * code / 32768, -1., 1.)) < 1e-12, qPrintable(QString::number(n)));
                else
                    QVERIFY2(std::abs(value * 32768 - codes[2 * n + 1]) <= .5 + 1e-9, qPrintable(QString::number(n)));
            }
        }
        capture(scope, "AU06-oversampled", true);
    }
    void educationAudioModulatedDelay() {
        checkAudioModulation("AU08", "flanger_lfo", "amplitude", {
            {24, "AU08-swept", {{"chorus delay", "samples", 720, 180, 2}, {"flanger delay", "samples", 48, 24, 4}}},
            {0, "AU08-fixed", {{"chorus delay", "samples", 720, 180, 2}, {"flanger delay", "samples", 48, 0, 4}}}
        });
    }
    void educationAudioTremoloVibrato() {
        checkAudioModulation("AU09", "lfo", "frequency_hz", {
            {4, "AU09-saved", {{"tremolo gain", "1", .625, .375, 4}, {"vibrato delay", "samples", 96, 48, 4}}},
            {8, "AU09-fast", {{"tremolo gain", "1", .625, .375, 8}, {"vibrato delay", "samples", 96, 48, 8}}}
        });
    }
    void educationAudioPedalboard() {
        const QDir lab(QStringLiteral(S7_GUI_EDUCATION_DIR "/../mit-audio/AU12"));
        QTemporaryDir work;
        QVERIFY(work.isValid());
        const auto previous = QDir::currentPath();
        const auto restore = qScopeGuard([&] { QDir::setCurrent(previous); });
        QVERIFY(QDir::setCurrent(work.path()));
        QVERIFY(QFile::copy(lab.filePath("input.wav"), "input.wav"));
        QVERIFY(openInWork(lab, "pedalboard.s7diagram"));
        for (int wet : {1, 0}) {
            if (wet == 0) {
                editTeachingNumber("out_mix", "value", wet);
                QVERIFY(!QTest::currentTestFailed());
                const auto edited = work.filePath("bypass.s7diagram");
                QVERIFY(fileAction("action.saveAs", edited));
                QVERIFY(fileAction("action.open", edited));
            }
            TeachingScopes scopes;
            openTeachingScopes({"scope"}, scopes);
            QVERIFY(!QTest::currentTestFailed());
            runTeachingProfile(.1, 48000);
            QVERIFY(!QTest::currentTestFailed());
            auto* scope = scopes.value("scope").data();
            QTRY_VERIFY(scope->source() && scope->source()->status().finished);
            while (scope->refreshSource()) {}
            const auto& traces = scope->recording().series();
            QCOMPARE(traces.size(), 2);
            for (const auto& trace : traces) {
                QCOMPARE(trace.value.size(), 4800);
                QVERIFY(trace.channelName == "dry" || trace.channelName == "pedalboard");
                const bool hasEcho = wet && trace.channelName == "pedalboard";
                QVERIFY(std::abs(trace.value[1249] - (hasEcho ? .0625 : 0.)) < 1e-5);
            }
            QProcess oracle;
            oracle.setProcessChannelMode(QProcess::MergedChannels);
            oracle.start(QStringLiteral(S7_GUI_PYTHON), {"-B", lab.filePath("check_pedalboard.py"),
                "--check-output", work.filePath("output.wav"), wet ? "combined" : "bypass"});
            QVERIFY(oracle.waitForFinished(10000));
            QVERIFY2(oracle.exitStatus() == QProcess::NormalExit && oracle.exitCode() == 0, oracle.readAll().constData());
        }
    }
    void educationAudioPitchTime() {
        const QDir lab(QStringLiteral(S7_GUI_EDUCATION_DIR "/../mit-audio/AU10"));
        QTemporaryDir work;
        QVERIFY(work.isValid());
        const auto previous = QDir::currentPath();
        const auto restore = qScopeGuard([&] { QDir::setCurrent(previous); });
        QVERIFY(QDir::setCurrent(work.path()));
        QVERIFY(QFile::copy(lab.filePath("input.wav"), "input.wav"));
        QVERIFY(openInWork(lab, "transform.s7diagram"));
        for (double pitch : {1., 1.5}) {
            if (pitch == 1.5) {
                editTeachingNumber("pitch", "value", pitch);
                QVERIFY(!QTest::currentTestFailed());
                const auto edited = work.filePath("higher-pitch.s7diagram");
                QVERIFY(fileAction("action.saveAs", edited));
                QVERIFY(fileAction("action.open", edited));
            }
            TeachingScopes scopes;
            openTeachingScopes({"scope"}, scopes);
            QVERIFY(!QTest::currentTestFailed());
            runTeachingProfile(.25, 48000);
            QVERIFY(!QTest::currentTestFailed());
            auto* scope = scopes.value("scope").data();
            QTRY_VERIFY(scope->source() && scope->source()->status().finished);
            while (scope->refreshSource()) {}
            const auto& traces = scope->recording().series();
            QCOMPARE(traces.size(), 2);
            for (const auto& trace : traces) {
                const bool playback = trace.channelName == "playback";
                QVERIFY(playback || trace.channelName == "overlap-add");
                QCOMPARE(trace.channelUnit, QString("FS"));
                QCOMPARE(trace.value.size(), 12000);
                int crossings = 0;
                for (int n = 2304; n < 4224; ++n)
                    if (trace.value[n] <= 0 && trace.value[n+1] > 0) ++crossings;
                QCOMPARE(crossings, playback ? 30 : int(60*pitch));
            }
            QProcess oracle;
            oracle.setProcessChannelMode(QProcess::MergedChannels);
            oracle.start(QStringLiteral(S7_GUI_PYTHON), {"-B", lab.filePath("check_transform.py"),
                "--check-output", work.filePath("output.wav"), QString::number(pitch)});
            QVERIFY(oracle.waitForFinished(10000));
            QVERIFY2(oracle.exitStatus() == QProcess::NormalExit && oracle.exitCode() == 0, oracle.readAll().constData());
            capture(scope, pitch == 1. ? "AU10-stretched" : "AU10-higher", true);
        }
    }
    void educationAudioNoiseGate() {
        checkAudioDynamics("noise_gate.s7diagram", "wav_noise_gate.py", "release", "factor", .99, .995,
            [](int n, double release) {
                const double amplitude = n >= 480 && n < 960 ? .5 : .0625;
                const double envelope = n < 960 ? amplitude : std::max(amplitude, .5 * std::pow(release, n - 959));
                const double gain = n >= 480 && envelope > .125 ? 1 : 0;
                return std::array{envelope, gain, gain * amplitude * (n % 48 < 24 ? 1 : -1)};
            });
    }
    void educationAudioCompressor() {
        checkAudioDynamics("compressor.s7diagram", "wav_compressor.py", "gain", "exponent", -.75, -.5,
            [](int n, double exponent) {
                // Closed-form response to each constant-magnitude section of the fixture.
                const auto level = [](double start, double target, double pole, int steps) {
                    return target + (start - target) * std::pow(pole, steps);
                };
                constexpr double attack = 15.0 / 16, release = 63.0 / 64;
                const double quietEnd = level(0, .0625, attack, 480);
                const double loudEnd = level(quietEnd, .5, attack, 480);
                const double envelope = n < 480 ? level(0, .0625, attack, n + 1)
                                      : n < 960 ? level(quietEnd, .5, attack, n - 479)
                                                : level(loudEnd, .0625, release, n - 959);
                const double gain = std::pow(std::max(1.0, envelope / .125), exponent);
                const double amplitude = n >= 480 && n < 960 ? .5 : .0625;
                return std::array{envelope, gain, gain * amplitude * (n % 48 < 24 ? 1 : -1)};
            });
    }
    void educationAudioLimiter() {
        checkAudioDynamics("limiter.s7diagram", "wav_limiter.py", "ceiling", "value", .25, .125,
            [](int n, double ceiling) {
                const double amplitude = n >= 480 && n < 960 ? .5 : .0625;
                const double envelope = n < 960 ? amplitude : std::max(amplitude, .5 * std::pow(.99, n - 959));
                const double gain = envelope <= ceiling ? 1 : ceiling / envelope;
                return std::array{envelope, gain, gain * amplitude * (n % 48 < 24 ? 1 : -1)};
            });
    }
    void educationSdrAm() {
        checkRadioDetector("SDR08", "lo", "phase", 0., std::numbers::pi / 3, [](const auto& trace, double phase) {
            const bool coherent = trace.channelName == "coherent";
            QVERIFY(coherent || trace.channelName == "envelope");
            QCOMPARE(trace.value.size(), 768);
            QCOMPARE(trace.channelUnit, QString("FS"));
            for (int n = 0; n < 768; ++n) {
                double sum = 0;
                for (int k = 0; k < 8 && k <= n; ++k)
                    sum += (1 + .375 * std::cos(2 * std::numbers::pi * (n-k) / 64)) / 1.5;
                const double expected = sum / 8 * (coherent ? std::cos(phase) : 1.);
                QVERIFY(std::abs(trace.value[n] - expected) < .000025);
            }
        });
    }
    void educationSdrFm() {
#if S7_GUI_HAS_RADIO
        checkRadioDetector("SDR09", "rx", "deviation_hz", 12000., 18000., [](const auto& trace, double deviation) {
            const bool raw = trace.channelName == "phase increment";
            QVERIFY(raw || trace.channelName == "filtered message");
            QCOMPARE(trace.channelUnit, raw ? QString("rad/sample") : QString("1"));
            QCOMPARE(trace.value.size(), 768);
            const auto message = [](int n) {
                return n <= 0 ? 0. : .125 + .75 * std::cos(2 * std::numbers::pi * n / 64);
            };
            for (int n = 0; n < 768; ++n) {
                const double expected = raw ? std::numbers::pi / 2 * message(n)
                    : 12000 / deviation * (.25 * message(n) + .5 * message(n-1) + .25 * message(n-2));
                QVERIFY(std::abs(trace.value[n] - expected) < .000065);
            }
        });
#else
        QSKIP("SDR09 requires the s7radio plugin");
#endif
    }
    void educationSdrPam() {
        using namespace s7studio;
        const QDir lab(QStringLiteral(S7_GUI_EDUCATION_DIR "/../mit-sdr/SDR12"));
        QTemporaryDir work;
        QVERIFY(work.isValid());
        const auto previous = QDir::currentPath();
        const auto restore = qScopeGuard([&] { QDir::setCurrent(previous); });
        QVERIFY(QDir::setCurrent(work.path()));
        QVERIFY(QFile::copy(lab.filePath("symbols.wav"), "symbols.wav"));
        QVERIFY(openInWork(lab, "modulate.s7diagram"));
        runTeachingProfile(.016, 48000);
        QVERIFY(!QTest::currentTestFailed());
        QVERIFY(QFile::rename("generated.wav", "carrier.wav"));
        QVERIFY(openInWork(lab, "detect.s7diagram"));
        for (int sign : {1, -1}) {
            if (sign < 0) {
                editTeachingNumber("lo", "phase", std::numbers::pi);
                QVERIFY(!QTest::currentTestFailed());
                const auto saved = work.filePath("reversed.s7diagram");
                QVERIFY(fileAction("action.saveAs", saved));
                QVERIFY(fileAction("action.open", saved));
            }
            runTeachingProfile(.016, 48000);
            QVERIFY(!QTest::currentTestFailed());
            auto* manager = window_->findChild<viewers::ViewerManager*>();
            QVERIFY(manager);
            auto* viewer = dynamic_cast<ui::LiveOscilloscopeWindow*>(manager->openObserver("LiveOscilloscope", "scope"));
            QVERIFY(viewer);
            auto* tabs = viewer->findChild<QTabWidget*>("live.views");
            auto* xy = viewer->findChild<viewers::PairAnalysisView*>("live.constellation");
            QVERIFY(tabs && xy);
            tabs->setCurrentIndex(2);
            QTRY_VERIFY(xy->result() && xy->result()->state == analysis::PairResult::State::Ready);
            const auto& points = xy->result()->points;
            QVERIFY(points.size() >= 128 && points.size() <= 768);
            const int levels[] = {-1,1,1,-1,1,-1,-1,1,-3,-1,3,1,-1,-3,1,3};
            for (std::size_t i = 0; i < points.size(); ++i) {
                const auto level = levels[((768 - points.size() + i) / 8) % 16];
                QVERIFY(std::abs(points[i].x - sign * level / 16.) < .00002);
                QVERIFY(std::abs(points[i].y) < .00002);
            }
            capture(viewer, sign > 0 ? "SDR12-constellation" : "SDR12-reversed", true);
            viewer->close();
        }
    }
    void educationSdrQam() {
        using namespace s7studio;
        const QDir lab(QStringLiteral(S7_GUI_EDUCATION_DIR "/../mit-sdr/SDR13"));
        QTemporaryDir work;
        QVERIFY(work.isValid());
        const auto previous = QDir::currentPath();
        const auto restore = qScopeGuard([&] { QDir::setCurrent(previous); });
        QVERIFY(QDir::setCurrent(work.path()));
        for (const auto name : {"sign.wav", "inner.wav", "reference.wav"})
            QVERIFY(QFile::copy(lab.filePath(name), name));
        QVERIFY(openInWork(lab, "map.s7diagram"));
        runTeachingProfile(.016, 48000);
        QVERIFY(!QTest::currentTestFailed());
        QVERIFY(QFile::rename("generated.wav", "received.wav"));
        QVERIFY(openInWork(lab, "receive.s7diagram"));
        for (bool rotated : {false, true}) {
            if (rotated) {
                editTeachingNumber("phase", "phase", std::numbers::pi / 2);
                QVERIFY(!QTest::currentTestFailed());
                const auto saved = work.filePath("rotated.s7diagram");
                QVERIFY(fileAction("action.saveAs", saved));
                QVERIFY(fileAction("action.open", saved));
            }
            TeachingScopes scopes;
            openTeachingScopes({"evm_scope"}, scopes);
            QVERIFY(!QTest::currentTestFailed());
            runTeachingProfile(.016, 48000);
            QVERIFY(!QTest::currentTestFailed());
            auto* scope = scopes.value("evm_scope").data();
            QTRY_VERIFY(scope->source() && scope->source()->status().finished);
            while (scope->refreshSource()) {}
            QCOMPARE(scope->recording().series().size(), 1);
            const auto& trace = scope->recording().series().first();
            QCOMPARE(trace.channelUnit, QString("ratio"));
            QCOMPARE(trace.value.size(), 768);
            const auto reference = [](qint64 k) {
                const int levels[] = {-3, -1, 3, 1};
                const auto label = (5 * (k % 16) + 3 * (k / 16)) % 16;
                return std::complex<double>(levels[label / 4], levels[label % 4]) / (4 * std::sqrt(10.));
            };
            for (int i = 15; i < 768; ++i) {
                double power = 0;
                for (int k = i - 15; k <= i; ++k) power += std::norm(reference(k));
                const double evm = rotated ? std::sqrt(2 * power) : 0.;
                QVERIFY(std::abs(trace.value[i] - evm) < .0001);
            }
            capture(scope, rotated ? "SDR13-rotated-EVM" : "SDR13-EVM", true);

            auto* manager = window_->findChild<viewers::ViewerManager*>();
            QVERIFY(manager);
            auto* viewer = dynamic_cast<ui::LiveOscilloscopeWindow*>(manager->openObserver("LiveOscilloscope", "scope"));
            QVERIFY(viewer);
            auto* tabs = viewer->findChild<QTabWidget*>("live.views");
            auto* xy = viewer->findChild<viewers::PairAnalysisView*>("live.constellation");
            QVERIFY(tabs && xy);
            tabs->setCurrentIndex(2);
            QTRY_VERIFY(xy->result() && xy->result()->state == analysis::PairResult::State::Ready);
            const auto& points = xy->result()->points;
            QVERIFY(points.size() >= 16);
            for (const auto& point : points) {
                const auto symbol = reference(point.step - 1);
                const double x = symbol.real();
                const double y = symbol.imag();
                QVERIFY(std::abs(point.x - (rotated ? -y : x)) < .00002);
                QVERIFY(std::abs(point.y - (rotated ? x : y)) < .00002);
            }
            capture(viewer, rotated ? "SDR13-rotated-grid" : "SDR13-grid", true);
            viewer->close();
        }
    }
    void educationSdrErrorRates() {
        const QDir lab(QStringLiteral(S7_GUI_EDUCATION_DIR "/../mit-sdr/SDR15"));
        QTemporaryDir work;
        QVERIFY(work.isValid());
        const auto previous = QDir::currentPath();
        const auto restore = qScopeGuard([&] { QDir::setCurrent(previous); });
        QVERIFY(QDir::setCurrent(work.path()));
        for (const auto name : {"symbols.wav", "noise.wav"})
            QVERIFY(QFile::copy(lab.filePath(name), name));
        QVERIFY(openInWork(lab, "count.s7diagram"));
        for (int shifted : {0, 1}) {
            if (shifted) {
                editTeachingNumber("shift", "value", 1);
                QVERIFY(!QTest::currentTestFailed());
                const auto saved = work.filePath("shifted.s7diagram");
                QVERIFY(fileAction("action.saveAs", saved));
                QVERIFY(fileAction("action.open", saved));
            }
            TeachingScopes scopes;
            openTeachingScopes({"scope"}, scopes);
            QVERIFY(!QTest::currentTestFailed());
            runTeachingProfile(.016, 48000);
            QVERIFY(!QTest::currentTestFailed());
            auto* scope = scopes.value("scope").data();
            QTRY_VERIFY(scope->source() && scope->source()->status().finished);
            while (scope->refreshSource()) {}
            const auto& traces = scope->recording().series();
            QCOMPARE(traces.size(), 2);
            const int bitErrors[2][3] = {{11,38,56}, {271,525,788}};
            const int symbolErrors[2][3] = {{11,36,54}, {202,398,591}};
            for (const auto& trace : traces) {
                const bool bits = trace.channelName == "BER";
                QVERIFY(bits || trace.channelName == "SER");
                QCOMPARE(trace.channelUnit, QString("ratio"));
                QCOMPARE(trace.value.size(), 768);
                for (int j = 0; j < 3; ++j) {
                    const int symbols = 256*(j+1);
                    const double expected = bits ? double(bitErrors[shifted][j])/(2*symbols)
                                                 : double(symbolErrors[shifted][j])/symbols;
                    QVERIFY(std::abs(trace.value[symbols-1] - expected) < 1e-12);
                }
            }
            capture(scope, shifted ? "SDR15-shifted" : "SDR15-aligned", true);
        }
    }
    void educationSdrPilots() {
        const auto plugin = qEnvironmentVariable("S7_EDUCATION_SPECTRAL_PLUGIN");
        if (!QFileInfo::exists(plugin)) QSKIP("SDR21 requires the optional s7spectral SDK plugin");
        const auto priorPath = qgetenv("S7_PLUGIN_PATH");
        const auto previous = QDir::currentPath();
        QTemporaryDir work;
        QVERIFY(work.isValid());
        const auto restore = qScopeGuard([&] {
            QDir::setCurrent(previous);
            if (priorPath.isNull()) qunsetenv("S7_PLUGIN_PATH");
            else qputenv("S7_PLUGIN_PATH", priorPath);
        });
        qputenv("S7_PLUGIN_PATH", QFileInfo(plugin).absolutePath().toLocal8Bit());
        const QDir lab(QStringLiteral(S7_GUI_EDUCATION_DIR "/../mit-sdr/SDR21"));
        QVERIFY(QDir::setCurrent(work.path()));
        for (const auto name : {"received.wav","reference1.wav"})
            QVERIFY(QFile::copy(lab.filePath(name), name));
        QVERIFY(openInWork(lab, "track.s7diagram"));
        for (bool swapped : {false,true}) {
            if (swapped) {
                editTeachingNumber("swap", "value", 1);
                QVERIFY(!QTest::currentTestFailed());
                const auto edited = work.filePath("pilot-swap.s7diagram");
                QVERIFY(fileAction("action.saveAs", edited));
                QVERIFY(fileAction("action.open", edited));
            }
            TeachingScopes scopes;
            openTeachingScopes({"scope"}, scopes);
            QVERIFY(!QTest::currentTestFailed());
            runTeachingProfile(.020, 48000);
            QVERIFY(!QTest::currentTestFailed());
            auto* scope = scopes.value("scope").data();
            QTRY_VERIFY(scope->source() && scope->source()->status().finished);
            while (scope->refreshSource()) {}
            const auto& traces = scope->recording().series();
            QCOMPARE(traces.size(), 2);
            for (const auto& trace : traces) {
                const bool valid = trace.channelName == "valid";
                QVERIFY(valid || trace.channelName == "bin 1 EVM");
                QCOMPARE(trace.channelUnit, valid ? QString("1") : QString("ratio"));
                QCOMPARE(trace.value.size(), 960);
                int frames = 0;
                for (int n = 0; n < 960; ++n) {
                    const bool event = n >= 14 && (n-14)%6 == 0;
                    frames += event;
                    if (valid) QCOMPARE(trace.value[n], double(event));
                    else if (event) QVERIFY(std::abs(trace.value[n] - (swapped ? 2. : 0.)) < .002);
                    else if (n > 0) QCOMPARE(trace.value[n], trace.value[n-1]);
                }
                QCOMPARE(frames, 158);
            }
            capture(scope, swapped ? "SDR21-swapped" : "SDR21-tracking", true);
        }
    }
    void educationAudioFftConvolution() {
        const auto plugin = qEnvironmentVariable("S7_EDUCATION_SPECTRAL_PLUGIN");
        if (!QFileInfo::exists(plugin)) QSKIP("AU11 requires the optional s7spectral SDK plugin");
        const auto priorPath = qgetenv("S7_PLUGIN_PATH");
        const auto previous = QDir::currentPath();
        QTemporaryDir work;
        QVERIFY(work.isValid());
        const auto restore = qScopeGuard([&] {
            QDir::setCurrent(previous);
            if (priorPath.isNull()) qunsetenv("S7_PLUGIN_PATH");
            else qputenv("S7_PLUGIN_PATH", priorPath);
        });
        qputenv("S7_PLUGIN_PATH", QFileInfo(plugin).absolutePath().toLocal8Bit());
        const QDir lab(QStringLiteral(S7_GUI_EDUCATION_DIR "/../mit-audio/AU11"));
        QVERIFY(QDir::setCurrent(work.path()));
        QVERIFY(QFile::copy(lab.filePath("input.wav"), "input.wav"));
        QVERIFY(openInWork(lab, "convolve.s7diagram"));
        for (int block : {8, 4}) {
            if (block == 4) {
                editTeachingNumber("fft", "block_size", block);
                QVERIFY(!QTest::currentTestFailed());
                const auto edited = work.filePath("short-block.s7diagram");
                QVERIFY(fileAction("action.saveAs", edited));
                QVERIFY(fileAction("action.open", edited));
            }
            TeachingScopes scopes;
            openTeachingScopes({"scope"}, scopes);
            runTeachingProfile(.020, 48000);
            QVERIFY(!QTest::currentTestFailed());
            auto* scope = scopes.value("scope").data();
            QTRY_VERIFY(scope->source() && scope->source()->status().finished);
            while (scope->refreshSource()) {}
            const auto& traces = scope->recording().series();
            QCOMPARE(traces.size(), 2);
            for (const auto& trace : traces) {
                QCOMPARE(trace.value.size(), 960);
                if (trace.channelName == "block ready") {
                    for (int n = 0; n < 960; ++n)
                        QCOMPARE(trace.value[n], double((n+1)%block == 0));
                } else {
                    QCOMPARE(trace.channelName, QString("filtered"));
                    QVERIFY(std::abs(trace.value[7+block-1]-7000./32768.) < 1e-5);
                    QVERIFY(std::abs(trace.value[929+block-1]+6000./32768.) < 1e-5);
                }
            }
        }
    }
    void educationSdrOfdm() {
        const auto plugin = qEnvironmentVariable("S7_EDUCATION_SPECTRAL_PLUGIN");
        if (!QFileInfo::exists(plugin)) QSKIP("SDR20 requires the optional s7spectral SDK plugin");
        const auto priorPath = qgetenv("S7_PLUGIN_PATH");
        const auto previous = QDir::currentPath();
        QTemporaryDir work;
        QVERIFY(work.isValid());
        const auto restore = qScopeGuard([&] {
            QDir::setCurrent(previous);
            if (priorPath.isNull()) qunsetenv("S7_PLUGIN_PATH");
            else qputenv("S7_PLUGIN_PATH", priorPath);
        });
        qputenv("S7_PLUGIN_PATH", QFileInfo(plugin).absolutePath().toLocal8Bit());
        const QDir lab(QStringLiteral(S7_GUI_EDUCATION_DIR "/../mit-sdr/SDR20"));
        QVERIFY(QDir::setCurrent(work.path()));
        QVERIFY(QFile::copy(lab.filePath("bins.wav"), "bins.wav"));
        QVERIFY(openInWork(lab, "transmit.s7diagram"));
        runTeachingProfile(.020, 48000);
        QVERIFY(!QTest::currentTestFailed());
        QVERIFY(QFile::rename("transmitted.wav", "prefix.wav"));
        QVERIFY(openInWork(lab, "receive.s7diagram"));
        for (bool excess : {false,true}) {
            if (excess) {
                editTeachingNumber("long", "value", 1);
                QVERIFY(!QTest::currentTestFailed());
                const auto edited = work.filePath("short-prefix.s7diagram");
                QVERIFY(fileAction("action.saveAs", edited));
                QVERIFY(fileAction("action.open", edited));
            }
            TeachingScopes scopes;
            openTeachingScopes({"scope"}, scopes);
            QVERIFY(!QTest::currentTestFailed());
            runTeachingProfile(.020, 48000);
            QVERIFY(!QTest::currentTestFailed());
            auto* scope = scopes.value("scope").data();
            QTRY_VERIFY(scope->source() && scope->source()->status().finished);
            while (scope->refreshSource()) {}
            const auto& traces = scope->recording().series();
            QCOMPARE(traces.size(), 2);
            for (const auto& trace : traces) {
                const bool occupied = trace.channelName == "active bin 1";
                QVERIFY(occupied || trace.channelName == "null bin 0");
                QCOMPARE(trace.channelUnit, QString("FS"));
                QCOMPARE(trace.value.size(), 960);
                double peak = 0.;
                for (int n = 7; n < 960; ++n) {
                    peak = std::max(peak, trace.value[n]);
                    if ((n-7)%5) QCOMPARE(trace.value[n], trace.value[n-1]);
                    if (!excess) {
                        const double expected = occupied ? std::sqrt(2.5)/16. : 0.;
                        QVERIFY(std::abs(trace.value[n]-expected) < 1e-6);
                    }
                }
                if (excess && !occupied) QVERIFY(std::abs(peak-std::sqrt(2.)/32.) < 1e-6);
            }
            capture(scope, excess ? "SDR20-short-prefix" : "SDR20-sufficient-prefix", true);
        }
    }
    void educationSdrEqualization() {
        const QDir lab(QStringLiteral(S7_GUI_EDUCATION_DIR "/../mit-sdr/SDR19"));
        QTemporaryDir work;
        QVERIFY(work.isValid());
        const auto previous = QDir::currentPath();
        const auto restore = qScopeGuard([&] { QDir::setCurrent(previous); });
        QVERIFY(QDir::setCurrent(work.path()));
        for (const auto name : {"received.wav","pilot.wav"})
            QVERIFY(QFile::copy(lab.filePath(name), name));
        QVERIFY(openInWork(lab, "equalize.s7diagram"));
        for (bool enabled : {true,false}) {
            if (!enabled) {
                editTeachingNumber("enabled", "value", 0);
                QVERIFY(!QTest::currentTestFailed());
                const auto edited = work.filePath("bypass.s7diagram");
                QVERIFY(fileAction("action.saveAs", edited));
                QVERIFY(fileAction("action.open", edited));
            }
            TeachingScopes scopes;
            openTeachingScopes({"scope"}, scopes);
            QVERIFY(!QTest::currentTestFailed());
            runTeachingProfile(.016, 48000);
            QVERIFY(!QTest::currentTestFailed());
            auto* scope = scopes.value("scope").data();
            QTRY_VERIFY(scope->source() && scope->source()->status().finished);
            while (scope->refreshSource()) {}
            const auto& traces = scope->recording().series();
            QCOMPARE(traces.size(), 2);
            for (const auto& trace : traces) {
                const bool corrected = trace.channelName == "output I" && enabled;
                QVERIFY(trace.channelName == "output I" || trace.channelName == "received I");
                QCOMPARE(trace.channelUnit, QString("FS"));
                QCOMPARE(trace.value.size(), 768);
                for (int n = 256; n < 768; ++n) {
                    const double amplitudeError = std::abs(std::abs(trace.value[n]) - .125);
                    QVERIFY(std::abs(amplitudeError - (corrected ? 0. : .078125)) < 1e-12);
                }
            }
            capture(scope, enabled ? "SDR19-equalized" : "SDR19-bypassed", true);
        }
    }
    void educationSdrAdsb() {
        const QDir lab(QStringLiteral(S7_GUI_EDUCATION_DIR "/../mit-sdr/SDR23"));
        QTemporaryDir work;
        QVERIFY(work.isValid());
        const auto previous = QDir::currentPath();
        const auto restore = qScopeGuard([&] { QDir::setCurrent(previous); });
        QVERIFY(QDir::setCurrent(work.path()));
        for (const auto name : {"capture.wav", "valid.wav"})
            QVERIFY(QFile::copy(lab.filePath(name), name));
        QVERIFY(openInWork(lab, "receive.s7diagram"));
        for (const bool suppress : {false, true}) {
            if (suppress) {
                editTeachingNumber("threshold", "value", 1);
                QVERIFY(!QTest::currentTestFailed());
                const auto copy = work.filePath("high-threshold.s7diagram");
                QVERIFY(fileAction("action.saveAs", copy));
                QVERIFY(fileAction("action.open", copy));
            }
            TeachingScopes scopes;
            openTeachingScopes({"scope"}, scopes);
            QVERIFY(!QTest::currentTestFailed());
            runTeachingProfile(.001, 2000000);
            QVERIFY(!QTest::currentTestFailed());
            auto* scope = scopes.value("scope").data();
            QTRY_VERIFY(scope->source() && scope->source()->status().finished);
            while (scope->refreshSource()) {}
            const auto& traces = scope->recording().series();
            QCOMPARE(traces.size(), 2);
            bool sawEvent = false;
            for (const auto& trace : traces) {
                QCOMPARE(trace.value.size(), 2000);
                if (trace.channelName == "event") {
                    sawEvent = true;
                    QCOMPARE(trace.channelUnit, QString("code"));
                    QList<int> accepted;
                    for (int i = 0; i < 2000; ++i) {
                        if (trace.value[i] == 2) accepted.append(i);
                        if (suppress) QCOMPARE(trace.value[i], 0.);
                    }
                    QCOMPARE(accepted, suppress ? QList<int>{} : QList<int>({247, 487, 1719}));
                } else {
                    QCOMPARE(trace.channelName, QString("pulse"));
                    QCOMPARE(trace.value[8], suppress ? 0. : 1.);
                }
            }
            QVERIFY(sawEvent);
            capture(scope, suppress ? "SDR23-suppressed" : "SDR23-frames", true);
        }
    }
    void educationSdrFrameAcquisition() {
        const QDir lab(QStringLiteral(S7_GUI_EDUCATION_DIR "/../mit-sdr/SDR18"));
        QTemporaryDir work;
        QVERIFY(work.isValid());
        const auto previous = QDir::currentPath();
        const auto restore = qScopeGuard([&] { QDir::setCurrent(previous); });
        QVERIFY(QDir::setCurrent(work.path()));
        for (const auto name : {"capture.wav","valid.wav"})
            QVERIFY(QFile::copy(lab.filePath(name), name));
        QVERIFY(openInWork(lab, "acquire.s7diagram"));
        for (int threshold : {13,11}) {
            if (threshold == 11) {
                editTeachingNumber("threshold", "value", threshold);
                QVERIFY(!QTest::currentTestFailed());
                const auto edited = work.filePath("relaxed.s7diagram");
                QVERIFY(fileAction("action.saveAs", edited));
                QVERIFY(fileAction("action.open", edited));
            }
            TeachingScopes scopes;
            openTeachingScopes({"scope"}, scopes);
            QVERIFY(!QTest::currentTestFailed());
            runTeachingProfile(.016, 48000);
            QVERIFY(!QTest::currentTestFailed());
            auto* scope = scopes.value("scope").data();
            QTRY_VERIFY(scope->source() && scope->source()->status().finished);
            while (scope->refreshSource()) {}
            const auto& traces = scope->recording().series();
            QCOMPARE(traces.size(), 3);
            const QList<int> origins = threshold == 13 ? QList<int>{42,188,399,547,751}
                : QList<int>{16,42,103,188,399,475,547,627,656,693,751};
            for (const auto& trace : traces) {
                QCOMPARE(trace.value.size(), 768);
                if (trace.channelName == "score") {
                    QCOMPARE(trace.channelUnit, QString("chips"));
                    QCOMPARE(trace.value[54], 13.);
                    QCOMPARE(trace.value[115], 11.);
                    QCOMPARE(trace.value[487], 11.);
                } else {
                    const bool start = trace.channelName == "start";
                    QVERIFY(start || trace.channelName == "status");
                    QCOMPARE(trace.channelUnit, QString("1"));
                    for (int n = 0; n < 768; ++n) {
                        const bool complete = origins.contains(n-20) && n-20 != 188;
                        const int expected = start ? int(origins.contains(n-12)) : int(complete) - int(n==203);
                        QCOMPARE(trace.value[n], double(expected));
                    }
                }
            }
            capture(scope, threshold == 13 ? "SDR18-exact" : "SDR18-relaxed", true);
        }
    }
    void educationSdrClocks() {
        const QDir lab(QStringLiteral(S7_GUI_EDUCATION_DIR "/../mit-sdr/SDR24"));
        QTemporaryDir work;
        QVERIFY(work.isValid());
        const auto previous = QDir::currentPath();
        const auto restore = qScopeGuard([&] { QDir::setCurrent(previous); });
        QVERIFY(QDir::setCurrent(work.path()));
        for (const auto name : {"a.wav", "b.wav"})
            QVERIFY(QFile::copy(lab.filePath(name), name));
        QVERIFY(openInWork(lab, "compare.s7diagram"));
        double alignedRms = 0;
        for (int delay : {12, 32}) {
            if (delay == 32) {
                editTeachingNumber("align", "samples", delay);
                QVERIFY(!QTest::currentTestFailed());
                const auto edited = work.filePath("misaligned.s7diagram");
                QVERIFY(fileAction("action.saveAs", edited));
                QVERIFY(fileAction("action.open", edited));
            }
            TeachingScopes scopes;
            openTeachingScopes({"scope"}, scopes);
            QVERIFY(!QTest::currentTestFailed());
            runTeachingProfile(.2, 48000);
            QVERIFY(!QTest::currentTestFailed());
            auto* scope = scopes.value("scope").data();
            QTRY_VERIFY(scope->source() && scope->source()->status().finished);
            while (scope->refreshSource()) {}
            const auto& traces = scope->recording().series();
            QCOMPARE(traces.size(), 2);
            bool sawError = false;
            for (const auto& trace : traces) {
                QCOMPARE(trace.value.size(), 9600);
                if (trace.channelName != "power error") continue;
                sawError = true;
                double energy = 0;
                for (int n = 40; n < 9600; ++n) energy += trace.value[n] * trace.value[n];
                const double rms = std::sqrt(energy / 9560);
                if (delay == 12) {
                    QVERIFY(rms > 0 && rms < .04);
                    alignedRms = rms;
                } else {
                    QVERIFY(rms > 3 * alignedRms);
                }
            }
            QVERIFY(sawError);
            capture(scope, delay == 12 ? "SDR24-aligned" : "SDR24-misaligned", true);
        }
    }
    void educationSdrSymbolTiming() {
        const QDir lab(QStringLiteral(S7_GUI_EDUCATION_DIR "/../mit-sdr/SDR17"));
        QTemporaryDir work;
        QVERIFY(work.isValid());
        const auto previous = QDir::currentPath();
        const auto restore = qScopeGuard([&] { QDir::setCurrent(previous); });
        QVERIFY(QDir::setCurrent(work.path()));
        QVERIFY(QFile::copy(lab.filePath("timing.wav"), "timing.wav"));
        QVERIFY(openInWork(lab, "recover.s7diagram"));
        for (bool tracking : {true, false}) {
            if (!tracking) {
                editTeachingNumber("tracking", "value", 0);
                QVERIFY(!QTest::currentTestFailed());
                const auto edited = work.filePath("free-running.s7diagram");
                QVERIFY(fileAction("action.saveAs", edited));
                QVERIFY(fileAction("action.open", edited));
            }
            TeachingScopes scopes;
            openTeachingScopes({"scope"}, scopes);
            QVERIFY(!QTest::currentTestFailed());
            runTeachingProfile(.032, 48000);
            QVERIFY(!QTest::currentTestFailed());
            auto* scope = scopes.value("scope").data();
            QTRY_VERIFY(scope->source() && scope->source()->status().finished);
            while (scope->refreshSource()) {}
            const auto& traces = scope->recording().series();
            QCOMPARE(traces.size(), 2);
            for (const auto& trace : traces) {
                QCOMPARE(trace.value.size(), 1536);
                if (trace.channelName == "period") {
                    QCOMPARE(trace.channelUnit, QString("samples/symbol"));
                    for (int n = 1280; n < 1536; ++n)
                        QVERIFY(std::abs(trace.value[n] - (tracking ? 8.04 : 8.)) < (tracking ? .03 : 1e-12));
                } else {
                    QCOMPARE(trace.channelName, QString("strobe"));
                    QCOMPARE(trace.channelUnit, QString("1"));
                    int events = 0;
                    for (int n = 0; n < 1536; ++n) {
                        if (!tracking) QCOMPARE(trace.value[n], double(n % 8 == 4));
                        if (trace.value[n] == 0.) continue;
                        QCOMPARE(trace.value[n], 1.);
                        if (tracking && events >= 143)
                            QVERIFY(std::abs(n - (1.8 + events*8.04)) < 1.35);
                        ++events;
                    }
                    QCOMPARE(events, tracking ? 191 : 192);
                }
            }
            capture(scope, tracking ? "SDR17-tracking" : "SDR17-free-running", true);
        }
    }
    void educationSdrCarrierRecovery() {
        const QDir lab(QStringLiteral(S7_GUI_EDUCATION_DIR "/../mit-sdr/SDR16"));
        QTemporaryDir work;
        QVERIFY(work.isValid());
        const auto previous = QDir::currentPath();
        const auto restore = qScopeGuard([&] { QDir::setCurrent(previous); });
        QVERIFY(QDir::setCurrent(work.path()));
        QVERIFY(QFile::copy(lab.filePath("carrier.wav"), "carrier.wav"));
        QVERIFY(openInWork(lab, "recover.s7diagram"));
        for (int extra : {0, 2320}) {
            if (extra) {
                editTeachingNumber("offset", "shift_hz", extra);
                QVERIFY(!QTest::currentTestFailed());
                const auto edited = work.filePath("unlocked.s7diagram");
                QVERIFY(fileAction("action.saveAs", edited));
                QVERIFY(fileAction("action.open", edited));
            }
            TeachingScopes scopes;
            openTeachingScopes({"scope"}, scopes);
            QVERIFY(!QTest::currentTestFailed());
            runTeachingProfile(.016, 48000);
            QVERIFY(!QTest::currentTestFailed());
            auto* scope = scopes.value("scope").data();
            QTRY_VERIFY(scope->source() && scope->source()->status().finished);
            while (scope->refreshSource()) {}
            const auto& traces = scope->recording().series();
            QCOMPARE(traces.size(), 2);
            for (const auto& trace : traces) {
                const bool frequency = trace.channelName == "estimate";
                QVERIFY(frequency || trace.channelName == "phase error");
                QCOMPARE(trace.channelUnit, frequency ? QString("Hz") : QString("rad"));
                QCOMPARE(trace.value.size(), 768);
                double peakResidual = 0.;
                for (int n = 704; n < 768; ++n) {
                    const double target = frequency ? 180 + extra : 0;
                    peakResidual = std::max(peakResidual, std::abs(trace.value[n] - target));
                }
                if (extra) QVERIFY(peakResidual > (frequency ? 2000. : 1.));
                else QVERIFY(peakResidual < (frequency ? .1 : .001));
            }
            capture(scope, extra ? "SDR16-unlocked" : "SDR16-locked", true);
        }
    }
    void educationSdrRrc() {
        checkRadioDetector("SDR14", "clock", "phase", 0., .5, [](const auto& trace, double phase) {
            QCOMPARE(trace.channelUnit, QString("FS"));
            QCOMPARE(trace.value.size(), 768);
            const bool inPhase = trace.channelName == "I";
            QVERIFY(inPhase || trace.channelName == "Q");
            const QString word = inPhase ? QStringLiteral("0110100111000101") : QStringLiteral("1011010001110010");
            double squaredError = 0.;
            const int offset = phase == 0. ? 0 : 4;
            for (int k = 0; k < 80; ++k) {
                const int tick = 64 + 8*k + offset;
                const double value = trace.value[tick];
                for (int j = 1; j < 8; ++j) QCOMPARE(trace.value[tick+j], value);
                const double expected = word[k % 16] == '1' ? .125 : -.125;
                squaredError += (value-expected)*(value-expected);
                if (offset == 0) QVERIFY(std::abs(value-expected) < .0022);
            }
            if (offset == 4) QVERIFY(std::sqrt(squaredError/80) > .06);
        });
    }
    void educationSdrFsk() {
        checkRadioDetector("SDR11", "mark", "shift_hz", -4500., -1500., [](const auto& trace, double shift) {
            const bool mark = trace.channelName == "mark";
            QVERIFY(mark || trace.channelName == "space");
            QCOMPARE(trace.channelUnit, QString("FS"));
            QCOMPARE(trace.value.size(), 768);
            const QString word = QStringLiteral("0110100111000101");
            for (int symbol = 0; symbol < 96; ++symbol) {
                const double sent = word[symbol % word.size()] == '1' ? 4500 : -1500;
                const double offset = sent + (mark ? shift : 1500.);
                const double angle = std::numbers::pi * offset / 48000;
                const double magnitude = offset == 0 ? .125 : .125 * std::abs(std::sin(8*angle)/(8*std::sin(angle)));
                QVERIFY(std::abs(trace.value[8*symbol + 7] - magnitude) < .000025);
            }
        });
    }
    void educationSdrOok() {
        const QDir lab(QStringLiteral(S7_GUI_EDUCATION_DIR "/../mit-sdr/SDR10"));
        QTemporaryDir work;
        QVERIFY(work.isValid());
        const auto originalDir = QDir::currentPath();
        const auto restore = qScopeGuard([&] { QDir::setCurrent(originalDir); });
        QVERIFY(QDir::setCurrent(work.path()));
        QVERIFY(QFile::copy(lab.filePath("symbols.wav"), work.filePath("symbols.wav")));
        QVERIFY(openInWork(lab, "modulate.s7diagram"));
        runTeachingProfile(.016, 48000);
        QVERIFY(!QTest::currentTestFailed());
        QVERIFY(QFile::rename("generated.wav", "carrier.wav"));
        QVERIFY(openInWork(lab, "detect.s7diagram"));
        auto* runner = window_->findChild<s7studio::LocalSchemaRunner*>();
        QVERIFY(runner);
        for (int slope : {0, 8}) {
            if (slope) {
                editTeachingNumber("slope", "value", slope);
                QVERIFY(!QTest::currentTestFailed());
                const auto file = work.filePath("drift.s7diagram");
                QVERIFY(fileAction("action.saveAs", file));
                QVERIFY(fileAction("action.open", file));
            }
            TeachingScopes scopes;
            openTeachingScopes({"scope"}, scopes);
            QVERIFY(!QTest::currentTestFailed());
            auto* scope = scopes.value("scope").data();
            runTeachingProfile(.016, 48000);
            QVERIFY(!QTest::currentTestFailed());
            QTRY_VERIFY(scope->source() && scope->source() == runner->recordedSource() && scope->source()->status().finished);
            while (scope->refreshSource()) {}
            const auto& traces = scope->recording().series();
            QCOMPARE(traces.size(), 3);
            const QString frame = QStringLiteral("000000001111100110101001101011001010101101001101");
            for (const auto& trace : traces) {
                QCOMPARE(trace.value.size(), 768);
                const bool marker = trace.channelName == "marker";
                QCOMPARE(trace.channelUnit, marker ? QString("1") : QString("FS"));
                for (int n = 0; n < 768; ++n) {
                    double expected = 0;
                    if (marker) expected = n % 192 == 83 && (!slope || n < 375);
                    else if (trace.channelName == "threshold") expected = .062502 + slope * n / 48000.;
                    else {
                        QCOMPARE(trace.channelName, QString("sample"));
                        for (int k = 0; k < 4 && k <= n; ++k)
                            if (frame[((n-k)/4) % frame.size()] == '1') expected += .125 / 4;
                    }
                    QVERIFY(std::abs(trace.value[n] - expected) < 1e-10);
                }
            }
            capture(scope, slope ? "SDR10-drift" : "SDR10-fixed", true);
        }
    }
    void educationSdrGainControl() {
        const QDir lab(QStringLiteral(S7_GUI_EDUCATION_DIR "/../mit-sdr/SDR07"));
        QTemporaryDir work;
        QVERIFY(work.isValid());
        const auto originalDir = QDir::currentPath();
        const auto restore = qScopeGuard([&] { QDir::setCurrent(originalDir); });
        QVERIFY(QFile::copy(lab.filePath("levels.wav"), work.filePath("levels.wav")));
        QVERIFY(QDir::setCurrent(work.path()));
        QVERIFY(openInWork(lab, "gain_control.s7diagram"));
        auto* runner = window_->findChild<s7studio::LocalSchemaRunner*>();
        QVERIFY(runner);
        for (double target : {.46, .32}) {
            if (target == .32) {
                editTeachingNumber("target", "value", target);
                QVERIFY(!QTest::currentTestFailed());
                const auto edited = work.filePath("edited.s7diagram");
                QVERIFY(fileAction("action.saveAs", edited));
                QVERIFY(fileAction("action.open", edited));
            }
            TeachingScopes scopes;
            openTeachingScopes({"scope"}, scopes);
            QVERIFY(!QTest::currentTestFailed());
            auto* scope = scopes.value("scope").data();
            runTeachingProfile(.03, 48000);
            QVERIFY(!QTest::currentTestFailed());
            QTRY_VERIFY(scope->source() && scope->source() == runner->recordedSource() && scope->source()->status().finished);
            while (scope->refreshSource()) {}
            const auto& series = scope->recording().series();
            QCOMPARE(series.size(), 2);
            for (const auto& trace : series) {
                const bool gain = trace.channelName == "gain";
                QVERIFY(gain || trace.channelName == "detected");
                QCOMPARE(trace.channelUnit, gain ? QString("1") : QString("FS"));
                QCOMPARE(trace.value.size(), 1440);
                const double atJump = target * 16 + (1 - target * 16) * std::pow(63. / 64, 480);
                QVERIFY(std::abs(trace.value[480] - atJump * (gain ? 1 : .75)) < 1e-12);
                QCOMPARE(trace.value[1088], gain ? 8. : .5);
            }
            capture(scope, QString("SDR07-target-%1").arg(target), true);
            QProcess oracle;
            oracle.setProcessChannelMode(QProcess::MergedChannels);
            oracle.start(QStringLiteral(S7_GUI_PYTHON), {"-B", lab.filePath("check_agc.py"), "--check-output",
                         work.path(), QString::number(target)});
            QVERIFY(oracle.waitForFinished(10000));
            QVERIFY2(oracle.exitStatus() == QProcess::NormalExit && oracle.exitCode() == 0, oracle.readAll().constData());
        }
    }
    void educationSdrPeriodogram() {
        const auto plugin = qEnvironmentVariable("S7_EDUCATION_SPECTRAL_PLUGIN");
        if (!QFileInfo::exists(plugin)) QSKIP("SDR03 requires the optional s7spectral SDK plugin");
        const auto priorPath = qgetenv("S7_PLUGIN_PATH");
        const auto restore = qScopeGuard([&] {
            if (priorPath.isNull()) qunsetenv("S7_PLUGIN_PATH");
            else qputenv("S7_PLUGIN_PATH", priorPath);
        });
        qputenv("S7_PLUGIN_PATH", QFileInfo(plugin).absolutePath().toLocal8Bit());
        const QString file = QStringLiteral(S7_GUI_EDUCATION_DIR "/../mit-sdr/SDR03/periodogram.s7diagram");
        QVERIFY(fileAction("action.open", file));
        auto* manager = window_->findChild<s7studio::viewers::ViewerManager*>();
        QVERIFY(manager);
        auto* viewer = manager->openObserver("Waterfall", "waterfall");
        QVERIFY(viewer && viewer->widget()->isVisible());
        auto* plot = viewer->widget()->findChild<QWidget*>("waterfall.plot");
        QVERIFY(plot);
        auto* waterfall = dynamic_cast<s7studio::viewers::WaterfallView*>(plot->parentWidget());
        QVERIFY(waterfall);
        auto* status = viewer->widget()->findChild<QLabel*>("arrayViewer.status");
        QVERIFY(status);
        for (const int rate : {64000, 128000}) {
            if (rate == 128000) {
                editTeachingNumber("psd", "sample_rate_hz", rate);
                QVERIFY(!QTest::currentTestFailed());
            }
            runTeachingProfile(.128, 1000);
            QVERIFY(!QTest::currentTestFailed());
            manager->refreshViews();
            QTRY_VERIFY2(status->text().contains("Committed domain step 128"), qPrintable(status->text()));
            const auto printed = waterfall->printSnapshot();
            QVERIFY(printed);
            const auto notes = printed->notes.join(" ");
            QVERIFY2(notes.contains("64 bins") && notes.contains("power/Hz") &&
                     notes.contains(QString("Physical sample rate %1").arg(rate)), qPrintable(notes));
            capture(viewer->widget(), QString("SDR03-%1").arg(rate), true);
        }
    }
    void educationSdrReceiver_data() {
        QTest::addColumn<QString>("labId");
        QTest::addColumn<QString>("fixture");
        QTest::addColumn<QString>("diagram");
        QTest::addColumn<QString>("control");
        QTest::addColumn<QString>("parameter");
        QTest::addColumn<int>("initial");
        QTest::addColumn<int>("changed");
        QTest::addColumn<double>("duration");
        QTest::addColumn<QString>("script");
        QTest::newRow("SDR04") << "SDR04" << "receiver.wav" << "receiver.s7diagram" << "gain" << "factor"
            << 2 << 8 << 0.021333334 << "check_receiver.py";
        QTest::newRow("SDR05") << "SDR05" << "two_tone.wav" << "heterodyne.s7diagram" << "lo" << "shift_hz"
            << -9000 << 9000 << 0.016 << "check_heterodyne.py";
        QTest::newRow("SDR22") << "SDR22" << "tx.wav" << "bench.s7diagram" << "lo" << "shift_hz"
            << 750 << -1500 << .032 << "check_bench.py";
        QTest::newRow("SDR06") << "SDR06" << "channels.wav" << "decimate.s7diagram" << "rotate" << "shift_hz"
            << -6000 << -16500 << 0.064 << "check_decimation.py";
    }
    void educationSdrReceiver() {
        QFETCH(QString, labId); QFETCH(QString, fixture); QFETCH(QString, diagram);
        QFETCH(QString, control); QFETCH(QString, parameter); QFETCH(int, initial);
        QFETCH(int, changed); QFETCH(double, duration); QFETCH(QString, script);
        const QDir lab(QStringLiteral(S7_GUI_EDUCATION_DIR "/../mit-sdr/") + labId);
        QTemporaryDir work;
        QVERIFY(work.isValid());
        const auto originalDir = QDir::currentPath();
        const auto restore = qScopeGuard([&] { QDir::setCurrent(originalDir); });
        QVERIFY(QFile::copy(lab.filePath(fixture), work.filePath(fixture)));
        QVERIFY(QDir::setCurrent(work.path()));
        QVERIFY(openInWork(lab, diagram));
        for (const int setting : {initial, changed}) {
            if (setting == changed) {
                editTeachingNumber(control.toStdString(), parameter, setting);
                QVERIFY(!QTest::currentTestFailed());
                const auto file = work.filePath("edited.s7diagram");
                QVERIFY(fileAction("action.saveAs", file));
                QVERIFY(fileAction("action.open", file));
            }
            auto* manager = window_->findChild<s7studio::viewers::ViewerManager*>();
            QVERIFY(manager);
            auto* viewer = dynamic_cast<s7studio::viewers::LiveSpectrumWindow*>(manager->openObserver("LiveSpectrum", "spectrum"));
            QVERIFY(viewer && viewer->isVisible());
            runTeachingProfile(duration, labId == "SDR06" ? 12000 : 48000);
            QVERIFY(!QTest::currentTestFailed());
            viewer->updateSpectrum();
            const auto& display = viewer->display();
            QVERIFY(display.iq);
            const auto& spectrum = display.spectrum;
            QCOMPARE(spectrum.frequencies.size(), std::size_t(512));
            QCOMPARE(spectrum.decibels.size(), spectrum.frequencies.size());
            if (labId == "SDR04") {
                QCOMPARE(spectrum.frequencies[192], -6000.0);
                QCOMPARE(spectrum.frequencies[320], 6000.0);
                const double expected = setting == 2 ? 9.54 : 3.65;
                QVERIFY(std::abs(spectrum.decibels[320] - spectrum.decibels[192] - expected) < .03);
            } else if (labId == "SDR22") {
                const int bin = setting == initial ? 296 : 272;
                QCOMPARE(spectrum.frequencies[bin], double(3000 + setting));
                QVERIFY(std::abs(spectrum.decibels[bin] - 20 * std::log10(.0625)) < .03);
            } else if (labId == "SDR06") {
                QCOMPARE(spectrum.sampleRate, 12000.0);
                QCOMPARE(spectrum.frequencies[320], 1500.0);
                const double amplitude = setting == initial ? .125 : .25;
                QVERIFY(std::abs(spectrum.decibels[320] - 20 * std::log10(amplitude)) < .05);
                QVERIFY(spectrum.decibels[setting == initial ? 256 : 384] < -72.);
            } else {
                const int carrier = setting == initial ? 256 : 448;
                QCOMPARE(spectrum.frequencies[carrier], double(9000 + setting));
                QCOMPARE(spectrum.frequencies[carrier + 16], double(10500 + setting));
                QVERIFY(std::abs(spectrum.decibels[carrier] - 20 * std::log10(std::hypot(6144., 4096.) / 32768)) < .015);
                QVERIFY(std::abs(spectrum.decibels[carrier + 16] - 20 * std::log10(.0625)) < .015);
            }
            capture(viewer, QString("%1-%2-%3").arg(labId, parameter).arg(setting), true);
            QProcess oracle;
            oracle.setProcessChannelMode(QProcess::MergedChannels);
            oracle.start(QStringLiteral(S7_GUI_PYTHON), {"-B", lab.filePath(script),
                "--check-output", work.filePath("output.wav"), QString::number(setting)});
            QVERIFY(oracle.waitForFinished(10000));
            QVERIFY2(oracle.exitStatus() == QProcess::NormalExit && oracle.exitCode() == 0, oracle.readAll().constData());
        }
    }
    void educationSdrSpectrum_data() {
        QTest::addColumn<QString>("labId");
        QTest::addColumn<int>("rate");
        QTest::newRow("SDR01") << QString("SDR01") << 48000;
        QTest::newRow("SDR02-high") << QString("SDR02") << 48000;
        QTest::newRow("SDR02-low") << QString("SDR02") << 24000;
    }
    void educationSdrSpectrum() {
        QFETCH(QString, labId);
        QFETCH(int, rate);
        const bool rotation = labId == "SDR01";
        const auto fixture = rotation ? QString("iq.wav") : QString("iq_%1.wav").arg(rate);
        const auto diagram = rotation ? QString("iq_rotation.s7diagram") : QString("sampling_%1.s7diagram").arg(rate);
        const QDir lab(QStringLiteral(S7_GUI_EDUCATION_DIR "/../mit-sdr/") + labId);
        QTemporaryDir work;
        QVERIFY(work.isValid());
        const auto originalDir = QDir::currentPath();
        const auto restore = qScopeGuard([&] { QDir::setCurrent(originalDir); });
        QVERIFY(QFile::copy(lab.filePath(fixture), work.filePath(fixture)));
        QVERIFY(QDir::setCurrent(work.path()));
        QVERIFY(openInWork(lab, diagram));
        auto* manager = window_->findChild<s7studio::viewers::ViewerManager*>();
        QVERIFY(manager);
        auto* viewer = dynamic_cast<s7studio::viewers::LiveSpectrumWindow*>(manager->openObserver("LiveSpectrum", "spectrum"));
        QVERIFY(viewer && viewer->isVisible());
        for (const bool edited : {false, true}) {
            const int sign = edited ? -1 : 1;
            const int shift = edited ? 0 : -3000;
            if (edited) {
                if (rotation) editTeachingNumber("q_sign", "factor", sign);
                else editTeachingNumber("rotate", "shift_hz", shift);
                QVERIFY(!QTest::currentTestFailed());
            }
            runTeachingProfile(768.0 / rate, rate);
            QVERIFY(!QTest::currentTestFailed());
            viewer->updateSpectrum();
            const auto& display = viewer->display();
            QVERIFY(display.iq);
            const auto& spectrum = display.spectrum;
            QCOMPARE(spectrum.frequencies.size(), std::size_t(512));
            QCOMPARE(spectrum.decibels.size(), spectrum.frequencies.size());
            const auto peak = std::max_element(spectrum.decibels.begin(), spectrum.decibels.end());
            QCOMPARE(spectrum.frequencies[peak - spectrum.decibels.begin()], double(rotation ? 3000 + sign * 6000 : (rate == 48000 ? 18000 : -6000) + shift));
            QVERIFY(std::abs(*peak - 20 * std::log10(.25)) < .001);
            capture(viewer, QString("%1-%2-%3").arg(labId).arg(rate).arg(edited ? "edited" : "saved"), true);
            QProcess oracle;
            oracle.setProcessChannelMode(QProcess::MergedChannels);
            const auto script = rotation ? "sdr_iq_rotation.py" : "sdr_sampling.py";
            QStringList args{"-B", lab.filePath(QString("../../../s7io/tests/") + script),
                             "--check-output", work.filePath("output.wav")};
            if (rotation) args << QString::number(sign);
            else args << QString::number(rate) << QString::number(shift);
            oracle.start(QStringLiteral(S7_GUI_PYTHON), args);
            QVERIFY(oracle.waitForFinished(10000));
            QVERIFY2(oracle.exitStatus() == QProcess::NormalExit && oracle.exitCode() == 0,
                     oracle.readAll().constData());
        }
    }
    void educationFoundations_data() {
        QTest::addColumn<QString>("lab"); QTest::addColumn<QString>("file");
        QTest::addColumn<QString>("slug"); QTest::addColumn<QString>("editedId");
        QTest::addColumn<QString>("parameter"); QTest::addColumn<QString>("newValue");
        QTest::newRow("FN01") << "FN01" << "fn01_unit_delay" << "FN01-unit-delay"
            << "output_gain" << "factor" << "1.25";
        QTest::newRow("FN02") << "FN02" << "fn02_natural_forced" << "FN02-natural-forced"
            << "step" << "final_value" << "2";
        QTest::newRow("FN03") << "FN03" << "fn03_initial_conditions" << "FN03-initial-conditions"
            << "total_memory" << "initial_value" << "0";
    }
    void educationFoundations() {
        QFETCH(QString, lab); QFETCH(QString, file); QFETCH(QString, slug);
        QFETCH(QString, editedId); QFETCH(QString, parameter); QFETCH(QString, newValue);
        QVERIFY(fileAction("action.open", QString::fromStdString(s7tests::education_diagram_path(S7_GUI_EDUCATION_DIR, (file+".s7diagram").toStdString()).string())));
        auto* view = editor()->findChild<QGraphicsView*>(); QVERIFY(view);
        const auto notes = scene()->textFrames(); QCOMPARE(notes.size(), std::size_t(1));
        const auto frame = notes.front();
        QSet<QString> links;
        QPoint guidePoint(-1, -1);
        for (int y = 8; y < frame->height()-8; y += 3) for (int x = 10; x < frame->width()-10; x += 3) {
            const auto url = frame->linkAt(QPointF(x, y));
            if (!url.isEmpty()) links.insert(url.toString());
            if (url.scheme() == "qrc" && guidePoint.x() < 0)
                guidePoint = view->mapFromScene(frame->mapToScene(QPointF(x+2, y+2)));
        }
        QCOMPARE(links.size(), qsizetype(3));
        QVERIFY(links.contains("qrc:/s7studio/help/education/labs/"+slug+"/README.md"));
        QVERIFY(view->viewport()->rect().contains(guidePoint));
        // Follow the actual visible instruction-frame link as a student would.
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, guidePoint);
        auto* help = window_->findChild<QDialog*>("dialog.help"); QVERIFY(help && help->isVisible());
        auto* browser = help->findChild<QTextBrowser*>("help.browser"); QVERIFY(browser);
        QVERIFY(browser->source().path().contains(slug));
        QVERIFY(browser->toPlainText().contains("Predict", Qt::CaseInsensitive));
        capture(help, lab+"-student-guide", true);
        help->close(); window_->raise(); window_->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(window_.get()));

        auto* manager = window_->findChild<s7studio::viewers::ViewerManager*>(); QVERIFY(manager);
        QPointer<s7studio::ui::ScopeViewWindow> scope = dynamic_cast<s7studio::ui::ScopeViewWindow*>(manager->openObserver("Scope", "scope"));
        QVERIFY(scope);
        auto* runner = window_->findChild<s7studio::LocalSchemaRunner*>(); QVERIFY(runner);
        QSignalSpy completed(runner, &s7studio::LocalSchemaRunner::runCompleted);
        const auto expected = [&](QString channel, int n, bool edited) -> double {
            if (lab == "FN01") {
                const double a = edited ? 1.25 : .5;
                if (channel == "input") return 1;
                if (channel == "output") return (1-std::pow(a, n+1))/(1-a);
                if (channel == "previous") return n == 0 ? 0 : (1-std::pow(a, n))/(1-a);
            }
            const double natural = std::pow(.5, n);
            const double forced = n < 5 ? 0 : 2*(1-std::pow(.5, n-4));
            if (channel == "natural") return natural;
            if (lab == "FN02") {
                if (channel == "impulse response") return n < 5 ? 0 : std::pow(.5, n-5);
                if (channel == "step response") return forced*(edited ? 2 : 1);
            } else {
                if (channel == "total") return forced+(edited ? 0 : natural);
                if (channel == "forced") return forced;
                if (channel == "residual") return edited ? -natural : 0;
            }
            return std::numeric_limits<double>::quiet_NaN();
        };
        auto checkCapture = [&](bool edited) {
            QVERIFY(scope);
            const auto source = runner->recordedSource(); QVERIFY(source);
            QVERIFY(source->status().finished && !source->status().incomplete());
            const auto channels = source->channels();
            QCOMPARE(channels.size(), lab == "FN03" ? qsizetype(4) : qsizetype(3));
            const auto page = source->read(0, 200); QVERIFY(page.error.isEmpty());
            QMap<s7studio::observation::ChannelId, int> counts;
            for (const auto& sample : page.samples) {
                QCOMPARE(sample.step, qint64(++counts[sample.channel]));
                QCOMPARE(sample.timeSeconds, double(sample.step)/10);
                QString name;
                for (const auto& channel : channels) if (channel.id == sample.channel) name = channel.name;
                QVERIFY(name.startsWith("scope/"));
                const double reference = expected(name.mid(6), int(sample.step)-1, edited);
                QVERIFY(std::isfinite(reference));
                QVERIFY(std::abs(sample.value-reference) < (lab == "FN01" && edited ? 1e-10 : 1e-12));
            }
            QCOMPARE(counts.size(), channels.size());
            for (const auto count : counts) QCOMPARE(count, 20);
            QCOMPARE(runner->completedTicks(), 20L);
            QTRY_VERIFY(scope->source() && scope->source()->status().finished);
            while (scope->refreshSource()) {}
            QCOMPARE(scope->recording().series().size(), channels.size());
            for (const auto& series : scope->recording().series()) {
                QCOMPARE(series.channelUnit, QString("V"));
                QCOMPARE(series.receivedSamples, std::uint64_t(20));
                QVERIFY(!series.isComparison());
            }
        };
        // Do not repair settings in the test: the saved file must be ready to run.
        const auto acceptSavedRun = [](QDialog* dialog) {
            auto* duration = dialog->findChild<QDoubleSpinBox*>("run.duration");
            auto* rate = dialog->findChild<QDoubleSpinBox*>("run.frequency");
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (!duration || !rate || !buttons || duration->value() != 2 || rate->value() != 10) return false;
            QTest::mouseClick(buttons->button(QDialogButtonBox::Ok), Qt::LeftButton);
            return true;
        };
        QVERIFY(configureAndRun(acceptSavedRun));
        QTRY_VERIFY_WITH_TIMEOUT(!completed.isEmpty(), 10000);
        QVERIFY2(completed.last()[0].toBool(), qPrintable(completed.last()[1].toString()));
        checkCapture(false);
        capture(scope, lab+"-baseline-scope", true);
        capture(window_.get(), lab+"-diagram", true);
        scope->hide(); window_->raise(); window_->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        auto node = scene()->elementNode(editedId.toStdString()); QVERIFY(node);
        scene()->clearSelection(); node->setSelected(true); view->setFocus();
        QVERIFY(modalWorkflow([view] {QTest::keyClick(view->viewport(), Qt::Key_F4);}, [&](QDialog* dialog) {
            auto* field = dialog->findChild<QLineEdit*>("control."+parameter);
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (!field || !buttons) return false;
            field->setText(newValue);
            QTest::mouseClick(buttons->button(QDialogButtonBox::Ok), Qt::LeftButton);
            return true;
        }));
        const auto copy = temporary_.filePath(file+"-edited.s7diagram");
        QVERIFY(fileAction("action.saveAs", copy)); QVERIFY(fileAction("action.open", copy));
        node = scene()->elementNode(editedId.toStdString()); QVERIFY(node);
        QCOMPARE(node->element().params.at(parameter.toStdString()).to_number<double>(), newValue.toDouble());
        manager = window_->findChild<s7studio::viewers::ViewerManager*>(); QVERIFY(manager);
        scope = dynamic_cast<s7studio::ui::ScopeViewWindow*>(manager->openObserver("Scope", "scope")); QVERIFY(scope);
        completed.clear();
        QVERIFY(configureAndRun(acceptSavedRun));
        QTRY_VERIFY_WITH_TIMEOUT(!completed.isEmpty(), 10000);
        QVERIFY2(completed.last()[0].toBool(), qPrintable(completed.last()[1].toString()));
        checkCapture(true);
        capture(scope, lab+"-edited-scope", true);
    }
    void educationLinear_data() {
        QTest::addColumn<int>("index");
        int index = 0;
        for (const auto& lab : s7tests::education::linear_labs)
            QTest::newRow(lab.id.c_str()) << index++;
    }
    void educationLinear() {
        QFETCH(int, index);
        const auto& lab = s7tests::education::linear_labs.at(index);
        const auto id = QString::fromStdString(lab.id), file = QString::fromStdString(lab.file);
        QVERIFY(fileAction("action.open", QString::fromStdString(s7tests::education_diagram_path(S7_GUI_EDUCATION_DIR, (file+".s7diagram").toStdString()).string())));
        auto* view = editor()->findChild<QGraphicsView*>(); QVERIFY(view);
        const auto frames = scene()->textFrames(); QCOMPARE(frames.size(), std::size_t(1));
        const auto frame = frames.front();
        QSet<QString> links; QPoint guidePoint(-1, -1);
        for (int y=8; y<frame->height()-8; y+=3) for (int x=10; x<frame->width()-10; x+=3) {
            const auto url=frame->linkAt(QPointF(x,y));
            if (!url.isEmpty()) links.insert(url.toString());
            if (url.path().contains("/labs/") && guidePoint.x()<0)
                guidePoint=view->mapFromScene(frame->mapToScene(QPointF(x+2,y+2)));
        }
        QCOMPARE(links.size(), qsizetype(3));
        QVERIFY(links.contains("qrc:/s7studio/help/education/labs/"+QString::fromStdString(lab.slug)+"/README.md"));
        QVERIFY(view->viewport()->rect().contains(guidePoint));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, guidePoint);
        auto* help=window_->findChild<QDialog*>("dialog.help"); QVERIFY(help && help->isVisible());
        auto* browser=help->findChild<QTextBrowser*>("help.browser"); QVERIFY(browser);
        QVERIFY(browser->source().path().contains(QString::fromStdString(lab.slug)));
        QVERIFY(browser->toPlainText().contains("Predict", Qt::CaseInsensitive));
        capture(help,id+"-student-guide",true); help->close();
        window_->raise(); window_->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        capture(window_.get(),id+"-diagram",true);

        QList<QPointer<s7studio::ui::ScopeViewWindow>> scopes;
        QPointer<s7studio::viewers::ResponseWindow> response;
        auto openViewers = [&] {
            scopes.clear(); response.clear();
            auto* manager=window_->findChild<s7studio::viewers::ViewerManager*>(); QVERIFY(manager);
            for (const auto& name : QStringList{"scope", lab.id=="FN06" ? "stable_scope" : lab.id=="CT02" ? "velocity_scope" : ""}) {
                if (name.isEmpty()) continue;
                auto* scope=dynamic_cast<s7studio::ui::ScopeViewWindow*>(manager->openObserver("Scope",name));
                QVERIFY(scope); scopes.push_back(scope);
            }
            if (lab.id=="FN04") {
                response=dynamic_cast<s7studio::viewers::ResponseWindow*>(manager->openObserver("FrequencyResponse","response"));
                QVERIFY(response);
            }
        };
        openViewers();
        auto* runner=window_->findChild<s7studio::LocalSchemaRunner*>(); QVERIFY(runner);
        QSignalSpy completed(runner,&s7studio::LocalSchemaRunner::runCompleted);
        auto acceptRun = [&](bool edited, bool changeRate=false) {
            return configureAndRun([&](QDialog* dialog) {
                auto* duration=dialog->findChild<QDoubleSpinBox*>("run.duration");
                auto* rate=dialog->findChild<QDoubleSpinBox*>("run.frequency");
                auto* buttons=dialog->findChild<QDialogButtonBox*>();
                if (!duration || !rate || !buttons || duration->value()!=lab.seconds) return false;
                const double expected=edited && lab.id=="CT03" ? .4 : 1/lab.h;
                if (changeRate) rate->setValue(expected);
                if (std::abs(rate->value()-expected)>1e-6) return false;
                QTest::mouseClick(buttons->button(QDialogButtonBox::Ok),Qt::LeftButton);
                return true;
            });
        };
        auto checkCapture = [&](bool edited) {
            const double h=edited && lab.id=="CT03" ? 2.5 : lab.h;
            const auto count=int(std::floor(lab.seconds/h+1e-10));
            const auto config=runner->activeConfiguration(); QVERIFY(config);
            QVERIFY(std::abs(config->dt-h)<1e-14);
            const auto source=runner->recordedSource(); QVERIFY(source);
            QVERIFY(source->status().finished && !source->status().incomplete());
            const auto channels=source->channels();
            QCOMPARE(channels.size(), qsizetype(lab.outputs.size()+(lab.id=="FN04" ? 2 : 0)));
            const auto page=readRecording(*source); QVERIFY(page.error.isEmpty());
            QMap<s7studio::observation::ChannelId,int> counts;
            QSet<QString> observed;
            for (const auto& sample : page.samples) {
                QCOMPARE(sample.step,qint64(++counts[sample.channel]));
                QVERIFY(std::abs(sample.timeSeconds-sample.step*h)<1e-12);
                QString name; for (const auto& c : channels) if (c.id==sample.channel) name=c.name;
                std::string element;
                for (const auto& probe : config->probes) if (QString::fromStdString(probe.name)==name) element=probe.element;
                QVERIFY(std::find(lab.outputs.begin(),lab.outputs.end(),element)!=lab.outputs.end());
                observed.insert(QString::fromStdString(element));
                const auto reference=s7tests::education::discrete(lab.id,element,int(sample.step)-1,h,edited);
                QVERIFY(std::abs(sample.value-reference)<1e-10*std::max(1.,std::abs(reference)));
            }
            QCOMPARE(observed.size(),qsizetype(lab.outputs.size()));
            QCOMPARE(counts.size(),channels.size()); for (const auto n : counts) QCOMPARE(n,count);
            QCOMPARE(runner->completedTicks(),long(count));
            for (auto scope : scopes) {
                QVERIFY(scope);
                QTRY_VERIFY(scope->source() && scope->source()->status().finished);
                while (scope->refreshSource()) {}
                QVERIFY(!scope->recording().series().isEmpty());
                for (const auto& series : scope->recording().series()) {
                    QCOMPARE(series.receivedSamples,std::uint64_t(count));
                    QCOMPARE(series.channelUnit,lab.id=="CT02" ? (scope==scopes.front() ? QString("m") : QString("m/s")) : QString("V"));
                    QVERIFY(!series.isComparison());
                }
                if (lab.id=="FN04") scope->plotView()->setXRange(0,1);
                if (lab.id=="FN06" && scope!=scopes.front()) scope->plotView()->setXRange(0,12);
                capture(scope,id+(edited ? "-edited-" : "-baseline-")+scope->probeName().replace('/','-'),true);
                scope->hide();
            }
            if (response) {
                while (response->refreshSource()) {}
                QTRY_VERIFY_WITH_TIMEOUT(response->hasResult() || !response->error().isEmpty(),10000);
                QVERIFY2(response->hasResult(),qPrintable(response->error()));
                QTRY_VERIFY_WITH_TIMEOUT(!response->isPreparingDisplay(),10000);
                // Check the viewer's measured complex result, not only its ability to draw.
                const auto resultPath=temporary_.filePath(edited ? "FN04-edited.s7analysis" : "FN04-baseline.s7analysis");
                response->saveResult(resultPath);
                const auto result=s7studio::analysis::ResultFile::open(resultPath);
                QCOMPARE(result.kind,QString("frequency_response"));
                QCOMPARE(result.metadata["pulse_index"].toInt(),4);
                QCOMPARE(result.metadata["pulse_height"].toDouble(),1.);
                QCOMPARE(result.metadata["input_unit"].toString(),QString("V"));
                QCOMPARE(result.metadata["output_unit"].toString(),QString("V"));
                QVERIFY(result.x.size()>4); QCOMPARE(result.values.size(),result.x.size());
                QCOMPARE(result.x.front(),0.); QCOMPARE(result.x.back(),10.);
                for (std::size_t i=0; i<result.x.size(); ++i) {
                    const auto exact=.5/(1.-(edited ? .8 : .5)*std::polar(1.,-2*std::acos(-1.)*result.x[i]/20));
                    QVERIFY(result.valid[i]);
                    QVERIFY(std::abs(result.values[i]-exact)<1e-10);
                }
                capture(response,id+(edited ? "-edited-response" : "-baseline-response"),true);
                response->hide();
            }
        };
        QVERIFY(acceptRun(false)); QTRY_VERIFY_WITH_TIMEOUT(!completed.isEmpty(),10000);
        QVERIFY2(completed.last()[0].toBool(),qPrintable(completed.last()[1].toString()));
        checkCapture(false);
        window_->raise(); window_->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        if (lab.id=="CT03") {
            completed.clear(); QVERIFY(acceptRun(true,true));
            QTRY_VERIFY_WITH_TIMEOUT(!completed.isEmpty(),10000);
            QVERIFY(completed.last()[0].toBool());
        } else {
            auto node=scene()->elementNode(lab.edit_id); QVERIFY(node);
            scene()->clearSelection(); node->setSelected(true); view->setFocus();
            QVERIFY(modalWorkflow([view]{QTest::keyClick(view->viewport(),Qt::Key_F4);},[&](QDialog* dialog) {
                auto* field=dialog->findChild<QLineEdit*>("control."+QString::fromStdString(lab.parameter));
                auto* buttons=dialog->findChild<QDialogButtonBox*>(); if (!field || !buttons) return false;
                field->setText(QString::number(lab.edited_value,'g',16));
                QTest::mouseClick(buttons->button(QDialogButtonBox::Ok),Qt::LeftButton); return true;
            }));
        }
        const auto copy=temporary_.filePath(file+"-edited.s7diagram");
        QVERIFY(fileAction("action.saveAs",copy)); QVERIFY(fileAction("action.open",copy));
        if (!lab.edit_id.empty()) {
            auto node=scene()->elementNode(lab.edit_id); QVERIFY(node);
            QCOMPARE(node->element().params.at(lab.parameter).to_number<double>(),lab.edited_value);
        }
        openViewers(); completed.clear(); QVERIFY(acceptRun(true));
        QTRY_VERIFY_WITH_TIMEOUT(!completed.isEmpty(),10000);
        QVERIFY2(completed.last()[0].toBool(),qPrintable(completed.last()[1].toString()));
        checkCapture(true);
    }
    // FN07–FN10: the saved graph's recorded samples against the independent
    // closed forms, Scope units, one F4 edit, save/reopen and rerun.
    void educationPhysics_data() {
        QTest::addColumn<int>("index");
        int index = 0;
        for (const auto& lab : s7tests::education::physics_labs) QTest::newRow(lab.id.c_str()) << index++;
    }
    void educationPhysics() {
        QFETCH(int, index);
        const auto& lab = s7tests::education::physics_labs.at(index);
        const auto id = QString::fromStdString(lab.id), file = QString::fromStdString(lab.file);
        QVERIFY(fileAction("action.open", QString::fromStdString(s7tests::education_diagram_path(S7_GUI_EDUCATION_DIR, (file+".s7diagram").toStdString()).string())));
        auto* view = editor()->findChild<QGraphicsView*>(); QVERIFY(view);
        const auto frames = scene()->textFrames(); QCOMPARE(frames.size(), std::size_t(1));
        const auto frame = frames.front();
        QSet<QString> links; QPoint guidePoint(-1, -1);
        for (int y=8; y<frame->height()-8; y+=3) for (int x=10; x<frame->width()-10; x+=3) {
            const auto url=frame->linkAt(QPointF(x,y));
            if (!url.isEmpty()) links.insert(url.toString());
            if (url.path().contains("/labs/") && guidePoint.x()<0) guidePoint=view->mapFromScene(frame->mapToScene(QPointF(x+2,y+2)));
        }
        QCOMPARE(links.size(), qsizetype(3));
        QVERIFY(links.contains("qrc:/s7studio/help/education/labs/"+QString::fromStdString(lab.slug)+"/README.md"));
        QVERIFY(view->viewport()->rect().contains(guidePoint));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, guidePoint);
        auto* help=window_->findChild<QDialog*>("dialog.help"); QVERIFY(help && help->isVisible());
        auto* browser=help->findChild<QTextBrowser*>("help.browser"); QVERIFY(browser);
        QVERIFY(browser->source().path().contains(QString::fromStdString(lab.slug)));
        QVERIFY(browser->toPlainText().contains("Predict", Qt::CaseInsensitive));
        capture(help,id+"-student-guide",true); help->close();
        window_->raise(); window_->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        capture(window_.get(),id+"-diagram",true);

        const QMap<QString, QStringList> scopeIds{{"FN07", {"circuit_scope", "spring_scope"}}, {"FN08", {"energy_scope"}},
                                                  {"FN09", {"scope"}}, {"FN10", {"scope"}}};
        QList<QPointer<s7studio::ui::ScopeViewWindow>> scopes;
        auto openViewers = [&] {
            scopes.clear();
            auto* manager=window_->findChild<s7studio::viewers::ViewerManager*>(); QVERIFY(manager);
            for (const auto& name : scopeIds.value(id)) {
                auto* scope=dynamic_cast<s7studio::ui::ScopeViewWindow*>(manager->openObserver("Scope",name));
                QVERIFY(scope); scopes.push_back(scope);
            }
        };
        openViewers();
        auto* runner=window_->findChild<s7studio::LocalSchemaRunner*>(); QVERIFY(runner);
        QSignalSpy completed(runner,&s7studio::LocalSchemaRunner::runCompleted);
        auto acceptRun = [&] {
            return configureAndRun([&](QDialog* dialog) {
                auto* duration=dialog->findChild<QDoubleSpinBox*>("run.duration");
                auto* rate=dialog->findChild<QDoubleSpinBox*>("run.frequency");
                auto* buttons=dialog->findChild<QDialogButtonBox*>();
                if (!duration || !rate || !buttons || duration->value()!=lab.seconds || std::abs(rate->value()-1/lab.h)>1e-6) return false;
                QTest::mouseClick(buttons->button(QDialogButtonBox::Ok),Qt::LeftButton);
                return true;
            });
        };
        auto checkCapture = [&](bool edited) {
            const auto count=int(std::floor(lab.seconds/lab.h+1e-10));
            const auto config=runner->activeConfiguration(); QVERIFY(config);
            const auto source=runner->recordedSource(); QVERIFY(source);
            QVERIFY(source->status().finished && !source->status().incomplete());
            const auto channels=source->channels();
            const auto page=readRecording(*source); QVERIFY(page.error.isEmpty());
            QMap<s7studio::observation::ChannelId,int> counts;
            for (const auto& sample : page.samples) {
                QCOMPARE(sample.step,qint64(++counts[sample.channel]));
                QVERIFY(std::abs(sample.timeSeconds-sample.step*lab.h)<1e-12);
                QString name; for (const auto& c : channels) if (c.id==sample.channel) name=c.name;
                const s7studio::RunProbe* probe=nullptr;
                for (const auto& p : config->probes) if (QString::fromStdString(p.name)==name) probe=&p;
                QVERIFY(probe);
                const auto reference=s7tests::education::physics_reference(lab.id,probe->element,std::size_t(probe->port),
                                                                          int(sample.step)-1,lab.h,edited);
                QVERIFY2(std::abs(sample.value-reference)<1e-9*std::max(1.,std::abs(reference)),
                         qPrintable(QString("%1 %2 step %3: %4 vs %5").arg(id,name).arg(sample.step).arg(sample.value).arg(reference)));
            }
            QCOMPARE(counts.size(),channels.size()); for (const auto n : counts) QCOMPARE(n,count);
            for (auto scope : scopes) {
                QVERIFY(scope);
                QTRY_VERIFY(scope->source() && scope->source()->status().finished);
                while (scope->refreshSource()) {}
                QVERIFY(!scope->recording().series().isEmpty());
                for (const auto& series : scope->recording().series()) {
                    QCOMPARE(series.receivedSamples,std::uint64_t(count));
                    QVERIFY(!series.channelUnit.isEmpty());
                }
                capture(scope,id+(edited ? "-edited-" : "-baseline-")+scope->probeName().replace('/','-'),true);
                scope->hide();
            }
        };
        QVERIFY(acceptRun()); QTRY_VERIFY_WITH_TIMEOUT(!completed.isEmpty(),20000);
        QVERIFY2(completed.last()[0].toBool(),qPrintable(completed.last()[1].toString()));
        checkCapture(false);
        window_->raise(); window_->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        const auto edit=s7tests::education::physics_edit(lab.id);
        auto node=scene()->elementNode(edit.element); QVERIFY(node);
        scene()->clearSelection(); node->setSelected(true); view->setFocus();
        QVERIFY(modalWorkflow([view]{QTest::keyClick(view->viewport(),Qt::Key_F4);},[&](QDialog* dialog) {
            auto* field=dialog->findChild<QLineEdit*>("control."+QString::fromStdString(edit.parameter));
            if (!field) field=dialog->findChild<QLineEdit*>("parameter."+QString::fromStdString(edit.parameter));
            auto* buttons=dialog->findChild<QDialogButtonBox*>(); if (!field || !buttons) return false;
            field->setText(QString::number(edit.value,'g',16));
            QTest::mouseClick(buttons->button(QDialogButtonBox::Ok),Qt::LeftButton); return true;
        }));
        const auto copy=temporary_.filePath(file+"-edited.s7diagram");
        QVERIFY(fileAction("action.saveAs",copy)); QVERIFY(fileAction("action.open",copy));
        node=scene()->elementNode(edit.element); QVERIFY(node);
        QCOMPARE(node->element().params.at(edit.parameter).to_number<double>(),edit.value);
        openViewers(); completed.clear(); QVERIFY(acceptRun());
        QTRY_VERIFY_WITH_TIMEOUT(!completed.isEmpty(),20000);
        QVERIFY2(completed.last()[0].toBool(),qPrintable(completed.last()[1].toString()));
        checkCapture(true);
    }
    // SP02, SP04, SP13 and (with its plugins) SP12: guide link, run, every
    // journal sample against the independent references, Scope units, the
    // lesson's F4 edit(s), save/reopen and rerun.
    void educationSignalsLater_data() {
        QTest::addColumn<int>("index");
        int index = 0;
        for (const auto& lab : s7tests::education::signals_later_labs) QTest::newRow(lab.id.c_str()) << index++;
    }
    void educationSignalsLater() {
        QFETCH(int, index);
        const auto& lab = s7tests::education::signals_later_labs.at(index);
        const auto id = QString::fromStdString(lab.id), file = QString::fromStdString(lab.file);
        if (lab.plugins) {
            // Studio finds plugins in S7_PLUGIN_PATH when the diagram's "requires" are missing.
            const auto spectral = qEnvironmentVariable("S7_EDUCATION_SPECTRAL_PLUGIN"), wavelet = qEnvironmentVariable("S7_EDUCATION_WAVELET_PLUGIN");
            if (spectral.isEmpty() || wavelet.isEmpty() || !QFileInfo::exists(spectral) || !QFileInfo::exists(wavelet))
                QSKIP("Optional analysis plugins are not built (s7spectral_sdk_smoke); SP12 was not tested");
            const auto directory = temporary_.filePath("sp12-plugins");
            QVERIFY(QDir().mkpath(directory));
            for (const auto& plugin : {spectral, wavelet}) {
                const auto target = QDir(directory).filePath(QFileInfo(plugin).fileName());
                QVERIFY(QFileInfo::exists(target) || QFile::copy(plugin, target));
            }
            qputenv("S7_PLUGIN_PATH", directory.toLocal8Bit());
        }
        QVERIFY(fileAction("action.open", QString::fromStdString(s7tests::education_diagram_path(S7_GUI_EDUCATION_DIR, (file+".s7diagram").toStdString()).string())));
        if (lab.plugins) {
            QVERIFY2(s7::ElementRegistry::instance().find("WaveletCoefficient") && s7::ElementRegistry::instance().find("FourierCoefficient"),
                     "Opening SP12 loads its required plugins from S7_PLUGIN_PATH");
        }
        auto* view = editor()->findChild<QGraphicsView*>(); QVERIFY(view);
        const auto frames = scene()->textFrames(); QCOMPARE(frames.size(), std::size_t(1));
        const auto frame = frames.front();
        QSet<QString> links; QPoint guidePoint(-1, -1);
        for (int y=8; y<frame->height()-8; y+=3) for (int x=10; x<frame->width()-10; x+=3) {
            const auto url=frame->linkAt(QPointF(x,y));
            if (!url.isEmpty()) links.insert(url.toString());
            if (url.path().contains("/labs/") && guidePoint.x()<0) guidePoint=view->mapFromScene(frame->mapToScene(QPointF(x+2,y+2)));
        }
        QCOMPARE(links.size(), qsizetype(3));
        QVERIFY(links.contains("qrc:/s7studio/help/education/labs/"+QString::fromStdString(lab.slug)+"/README.md"));
        QVERIFY(view->viewport()->rect().contains(guidePoint));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, guidePoint);
        auto* help=window_->findChild<QDialog*>("dialog.help"); QVERIFY(help && help->isVisible());
        auto* browser=help->findChild<QTextBrowser*>("help.browser"); QVERIFY(browser);
        QVERIFY(browser->source().path().contains(QString::fromStdString(lab.slug)));
        QVERIFY(browser->toPlainText().contains("Predict", Qt::CaseInsensitive));
        capture(help,id+"-student-guide",true); help->close();
        window_->raise(); window_->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        capture(window_.get(),id+"-diagram",true);

        QList<QPointer<s7studio::ui::ScopeViewWindow>> scopes;
        auto openViewers = [&] {
            scopes.clear();
            auto* manager=window_->findChild<s7studio::viewers::ViewerManager*>(); QVERIFY(manager);
            for (const auto& name : lab.scopes) {
                auto* scope=dynamic_cast<s7studio::ui::ScopeViewWindow*>(manager->openObserver("Scope",QString::fromStdString(name)));
                QVERIFY(scope); scopes.push_back(scope);
            }
        };
        openViewers();
        auto* runner=window_->findChild<s7studio::LocalSchemaRunner*>(); QVERIFY(runner);
        QSignalSpy completed(runner,&s7studio::LocalSchemaRunner::runCompleted);
        auto acceptRun = [&] {
            return configureAndRun([&](QDialog* dialog) {
                auto* duration=dialog->findChild<QDoubleSpinBox*>("run.duration");
                auto* rate=dialog->findChild<QDoubleSpinBox*>("run.frequency");
                auto* buttons=dialog->findChild<QDialogButtonBox*>();
                if (!duration || !rate || !buttons || duration->value()!=lab.seconds || std::abs(rate->value()-lab.rate)>1e-6) return false;
                QTest::mouseClick(buttons->button(QDialogButtonBox::Ok),Qt::LeftButton);
                return true;
            });
        };
        auto checkCapture = [&](bool edited) {
            const auto count=std::size_t(std::llround(lab.seconds*lab.rate));
            const auto reference=s7tests::education::later_traces(lab.id,count,edited);
            const auto tolerance=s7tests::education::later_tolerance(lab.id);
            const auto config=runner->activeConfiguration(); QVERIFY(config);
            const auto source=runner->recordedSource(); QVERIFY(source);
            QVERIFY(source->status().finished && !source->status().incomplete());
            const auto channels=source->channels();
            QMap<s7studio::observation::ChannelId,int> counts;
            for (std::uint64_t cursor=0;;) {
                const auto page=source->read(cursor,20000); QVERIFY(page.error.isEmpty());
                if (page.samples.isEmpty()) break;
                cursor=page.next;
                for (const auto& sample : page.samples) {
                    QCOMPARE(sample.step,qint64(++counts[sample.channel]));
                    QVERIFY(std::abs(sample.timeSeconds-sample.step/lab.rate)<1e-9);
                    QString name; for (const auto& c : channels) if (c.id==sample.channel) name=c.name;
                    const s7studio::RunProbe* probe=nullptr;
                    for (const auto& p : config->probes) if (QString::fromStdString(p.name)==name) probe=&p;
                    QVERIFY(probe);
                    const auto key=s7tests::education::later_key(probe->element,std::size_t(probe->port));
                    QVERIFY2(reference.contains(key),qPrintable(QString::fromStdString(key)));
                    const auto expected=reference.at(key).at(std::size_t(sample.step)-1);
                    QVERIFY2(std::abs(sample.value-expected)<=tolerance*std::max(1.,std::abs(expected)),
                             qPrintable(QString("%1 %2 step %3: %4 vs %5").arg(id,name).arg(sample.step).arg(sample.value).arg(expected)));
                }
            }
            QCOMPARE(counts.size(),channels.size()); for (const auto n : counts) QCOMPARE(n,int(count));
            for (auto scope : scopes) {
                QVERIFY(scope);
                QTRY_VERIFY(scope->source() && scope->source()->status().finished);
                while (scope->refreshSource()) {}
                QVERIFY(!scope->recording().series().isEmpty());
                for (const auto& series : scope->recording().series()) {
                    QCOMPARE(series.receivedSamples,std::uint64_t(count));
                    QVERIFY(!series.channelUnit.isEmpty());
                }
                capture(scope,id+(edited ? "-edited-" : "-baseline-")+scope->probeName().replace('/','-'),true);
                scope->hide();
            }
        };
        QVERIFY(acceptRun()); QTRY_VERIFY_WITH_TIMEOUT(!completed.isEmpty(),30000);
        QVERIFY2(completed.last()[0].toBool(),qPrintable(completed.last()[1].toString()));
        checkCapture(false);
        window_->raise(); window_->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        for (const auto& edit : lab.edits) {
            auto node=scene()->elementNode(edit.element); QVERIFY(node);
            scene()->clearSelection(); node->setSelected(true); view->setFocus();
            QVERIFY(modalWorkflow([view]{QTest::keyClick(view->viewport(),Qt::Key_F4);},[&](QDialog* dialog) {
                auto* field=dialog->findChild<QLineEdit*>("control."+QString::fromStdString(edit.parameter));
                if (!field) field=dialog->findChild<QLineEdit*>("parameter."+QString::fromStdString(edit.parameter));
                auto* buttons=dialog->findChild<QDialogButtonBox*>(); if (!field || !buttons) return false;
                field->setText(QString::number(edit.value,'g',17));
                QTest::mouseClick(buttons->button(QDialogButtonBox::Ok),Qt::LeftButton); return true;
            }));
        }
        const auto copy=temporary_.filePath(file+"-edited.s7diagram");
        QVERIFY(fileAction("action.saveAs",copy)); QVERIFY(fileAction("action.open",copy));
        for (const auto& edit : lab.edits) {
            auto node=scene()->elementNode(edit.element); QVERIFY(node);
            QCOMPARE(node->element().params.at(edit.parameter).to_number<double>(),edit.value);
        }
        openViewers(); completed.clear(); QVERIFY(acceptRun());
        QTRY_VERIFY_WITH_TIMEOUT(!completed.isEmpty(),30000);
        QVERIFY2(completed.last()[0].toBool(),qPrintable(completed.last()[1].toString()));
        checkCapture(true);
        if (lab.plugins) qunsetenv("S7_PLUGIN_PATH");
    }
    // SP15, IN01–IN05: guide link, run, the exact relations between the
    // recorded noise channels, one F4 edit, save/reopen and rerun.
    void educationStochastic_data() {
        QTest::addColumn<int>("index");
        int index = 0;
        for (const auto& lab : s7tests::education::stochastic::stochastic_labs) QTest::newRow(lab.id.c_str()) << index++;
    }
    void educationStochastic() {
        namespace st = s7tests::education::stochastic;
        QFETCH(int, index);
        const auto& lab = st::stochastic_labs.at(index);
        // IN02 needs the out-of-tree s7spectral plugin, found through S7_PLUGIN_PATH.
        if (lab.spectral) {
            const auto plugin = qEnvironmentVariable("S7_GUI_SPECTRAL_PLUGIN");
            if (plugin.isEmpty() || !QFileInfo::exists(plugin)) QSKIP("IN02 needs the s7spectral plugin (S7_GUI_SPECTRAL_PLUGIN)");
        }
        const auto id = QString::fromStdString(lab.id), file = QString::fromStdString(lab.file);
        QVERIFY(fileAction("action.open", QString::fromStdString(s7tests::education_diagram_path(S7_GUI_EDUCATION_DIR, (file+".s7diagram").toStdString()).string())));
        auto* view = editor()->findChild<QGraphicsView*>(); QVERIFY(view);
        const auto frames = scene()->textFrames(); QCOMPARE(frames.size(), std::size_t(1));
        const auto frame = frames.front();
        QSet<QString> links; QPoint guidePoint(-1, -1);
        for (int y=8; y<frame->height()-8; y+=3) for (int x=10; x<frame->width()-10; x+=3) {
            const auto url=frame->linkAt(QPointF(x,y));
            if (!url.isEmpty()) links.insert(url.toString());
            if (url.path().contains("/labs/") && guidePoint.x()<0) guidePoint=view->mapFromScene(frame->mapToScene(QPointF(x+2,y+2)));
        }
        QCOMPARE(links.size(), qsizetype(3));
        QVERIFY(links.contains("qrc:/s7studio/help/education/labs/"+QString::fromStdString(lab.slug)+"/README.md"));
        QVERIFY(view->viewport()->rect().contains(guidePoint));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, guidePoint);
        auto* help=window_->findChild<QDialog*>("dialog.help"); QVERIFY(help && help->isVisible());
        auto* browser=help->findChild<QTextBrowser*>("help.browser"); QVERIFY(browser);
        QVERIFY(browser->source().path().contains(QString::fromStdString(lab.slug)));
        QVERIFY(browser->toPlainText().contains("Predict", Qt::CaseInsensitive));
        capture(help,id+"-student-guide",true); help->close();
        window_->raise(); window_->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        capture(window_.get(),id+"-diagram",true);

        const QStringList scopeIds = id == "SP15" ? QStringList{"signals", "statistics"} : QStringList{"scope"};
        QList<QPointer<s7studio::ui::ScopeViewWindow>> scopes;
        auto openViewers = [&] {
            scopes.clear();
            auto* manager=window_->findChild<s7studio::viewers::ViewerManager*>(); QVERIFY(manager);
            for (const auto& name : scopeIds) {
                auto* scope=dynamic_cast<s7studio::ui::ScopeViewWindow*>(manager->openObserver("Scope",name));
                QVERIFY(scope); scopes.push_back(scope);
            }
        };
        openViewers();
        auto* runner=window_->findChild<s7studio::LocalSchemaRunner*>(); QVERIFY(runner);
        QSignalSpy completed(runner,&s7studio::LocalSchemaRunner::runCompleted);
        auto acceptRun = [&] {
            return configureAndRun([&](QDialog* dialog) {
                auto* duration=dialog->findChild<QDoubleSpinBox*>("run.duration");
                auto* rate=dialog->findChild<QDoubleSpinBox*>("run.frequency");
                auto* buttons=dialog->findChild<QDialogButtonBox*>();
                if (!duration || !rate || !buttons || duration->value()!=lab.seconds || std::abs(rate->value()-1/lab.h)>1e-6) return false;
                QTest::mouseClick(buttons->button(QDialogButtonBox::Ok),Qt::LeftButton);
                return true;
            });
        };
        // The recorded channels, keyed element:port as in the reference. Noise values
        // are not portable, so the check is the graph's exact relations between them.
        st::Series baseline;
        auto checkCapture = [&](bool edited) {
            const auto count=int(std::lround(lab.seconds/lab.h));
            const auto config=runner->activeConfiguration(); QVERIFY(config);
            const auto source=runner->recordedSource(); QVERIFY(source);
            QVERIFY(source->status().finished && !source->status().incomplete());
            const auto channels=source->channels();
            const auto page=readRecording(*source); QVERIFY(page.error.isEmpty());
            st::Series series;
            QMap<s7studio::observation::ChannelId,int> counts;
            for (const auto& sample : page.samples) {
                QCOMPARE(sample.step,qint64(++counts[sample.channel]));
                QVERIFY(std::abs(sample.timeSeconds-sample.step*lab.h)<1e-12);
                QString name; for (const auto& c : channels) if (c.id==sample.channel) name=c.name;
                const s7studio::RunProbe* probe=nullptr;
                for (const auto& p : config->probes) if (QString::fromStdString(p.name)==name) probe=&p;
                QVERIFY(probe);
                series[st::probe_key(probe->element,std::size_t(probe->port))].push_back(sample.value);
            }
            QCOMPARE(counts.size(),channels.size()); for (const auto n : counts) QCOMPARE(n,count);
            QCOMPARE(series.size(),lab.probes.size());
            const auto violation=st::stochastic_relations(lab.id,series,{.edited=edited});
            QVERIFY2(violation.worst<=1e-11,qPrintable(id+" "+QString::fromStdString(violation.where)));
            // The edit changes what it should: a new realization or a new parameter.
            const auto edit=st::stochastic_edit(lab.id);
            if (!edited) baseline=series;
            else if (edit.parameter=="seed") {
                QVERIFY(series.at(st::probe_key(edit.element,0))!=baseline.at(st::probe_key(edit.element,0)));
                if (id=="SP15") QCOMPARE(series.at("prbs:0"),baseline.at("prbs:0"));
            }
            for (auto scope : scopes) {
                QVERIFY(scope);
                QTRY_VERIFY(scope->source() && scope->source()->status().finished);
                while (scope->refreshSource()) {}
                QVERIFY(!scope->recording().series().isEmpty());
                for (const auto& s : scope->recording().series()) QCOMPARE(s.receivedSamples,std::uint64_t(count));
                capture(scope,id+(edited ? "-edited-" : "-baseline-")+scope->probeName().replace('/','-'),true);
                scope->hide();
            }
        };
        QVERIFY(acceptRun()); QTRY_VERIFY_WITH_TIMEOUT(!completed.isEmpty(),30000);
        QVERIFY2(completed.last()[0].toBool(),qPrintable(completed.last()[1].toString()));
        checkCapture(false);
        window_->raise(); window_->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        const auto edit=st::stochastic_edit(lab.id);
        auto node=scene()->elementNode(edit.element); QVERIFY(node);
        scene()->clearSelection(); node->setSelected(true); view->setFocus();
        QVERIFY(modalWorkflow([view]{QTest::keyClick(view->viewport(),Qt::Key_F4);},[&](QDialog* dialog) {
            auto* field=dialog->findChild<QLineEdit*>("control."+QString::fromStdString(edit.parameter));
            if (!field) field=dialog->findChild<QLineEdit*>("parameter."+QString::fromStdString(edit.parameter));
            auto* buttons=dialog->findChild<QDialogButtonBox*>(); if (!field || !buttons) return false;
            field->setText(QString::number(edit.value,'g',16));
            QTest::mouseClick(buttons->button(QDialogButtonBox::Ok),Qt::LeftButton); return true;
        }));
        const auto copy=temporary_.filePath(file+"-edited.s7diagram");
        QVERIFY(fileAction("action.saveAs",copy)); QVERIFY(fileAction("action.open",copy));
        node=scene()->elementNode(edit.element); QVERIFY(node);
        QCOMPARE(node->element().params.at(edit.parameter).to_number<double>(),edit.value);
        openViewers(); completed.clear(); QVERIFY(acceptRun());
        QTRY_VERIFY_WITH_TIMEOUT(!completed.isEmpty(),30000);
        QVERIFY2(completed.last()[0].toBool(),qPrintable(completed.last()[1].toString()));
        checkCapture(true);
    }
    // CT09–CT14: the saved graph's recorded samples against the independent
    // state-space records, Scope units, one F4 edit, save/reopen and rerun.
    void educationStateSpace_data() {
        QTest::addColumn<int>("index");
        int index = 0;
        for (const auto& lab : s7tests::education::state_space_labs) QTest::newRow(lab.id.c_str()) << index++;
    }
    void educationStateSpace() {
        QFETCH(int, index);
        const auto& lab = s7tests::education::state_space_labs.at(index);
        const auto id = QString::fromStdString(lab.id), file = QString::fromStdString(lab.file);
        QVERIFY(fileAction("action.open", QString::fromStdString(s7tests::education_diagram_path(S7_GUI_EDUCATION_DIR, (file+".s7diagram").toStdString()).string())));
        auto* view = editor()->findChild<QGraphicsView*>(); QVERIFY(view);
        const auto frames = scene()->textFrames(); QCOMPARE(frames.size(), std::size_t(1));
        const auto frame = frames.front();
        QSet<QString> links; QPoint guidePoint(-1, -1);
        for (int y=8; y<frame->height()-8; y+=3) for (int x=10; x<frame->width()-10; x+=3) {
            const auto url=frame->linkAt(QPointF(x,y));
            if (!url.isEmpty()) links.insert(url.toString());
            if (url.path().contains("/labs/") && guidePoint.x()<0) guidePoint=view->mapFromScene(frame->mapToScene(QPointF(x+2,y+2)));
        }
        QCOMPARE(links.size(), qsizetype(3));
        QVERIFY(links.contains("qrc:/s7studio/help/education/labs/"+QString::fromStdString(lab.slug)+"/README.md"));
        QVERIFY(view->viewport()->rect().contains(guidePoint));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, guidePoint);
        auto* help=window_->findChild<QDialog*>("dialog.help"); QVERIFY(help && help->isVisible());
        auto* browser=help->findChild<QTextBrowser*>("help.browser"); QVERIFY(browser);
        QVERIFY(browser->source().path().contains(QString::fromStdString(lab.slug)));
        QVERIFY(browser->toPlainText().contains("Predict", Qt::CaseInsensitive));
        capture(help,id+"-student-guide",true); help->close();
        window_->raise(); window_->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        capture(window_.get(),id+"-diagram",true);

        QList<QPointer<s7studio::ui::ScopeViewWindow>> scopes;
        auto openViewers = [&] {
            scopes.clear();
            auto* manager=window_->findChild<s7studio::viewers::ViewerManager*>(); QVERIFY(manager);
            for (const auto& scopeName : lab.scopes) {
                const auto name = QString::fromStdString(scopeName);
                auto* scope=dynamic_cast<s7studio::ui::ScopeViewWindow*>(manager->openObserver("Scope",name));
                QVERIFY(scope); scopes.push_back(scope);
            }
        };
        openViewers();
        auto* runner=window_->findChild<s7studio::LocalSchemaRunner*>(); QVERIFY(runner);
        QSignalSpy completed(runner,&s7studio::LocalSchemaRunner::runCompleted);
        auto acceptRun = [&] {
            return configureAndRun([&](QDialog* dialog) {
                auto* duration=dialog->findChild<QDoubleSpinBox*>("run.duration");
                auto* rate=dialog->findChild<QDoubleSpinBox*>("run.frequency");
                auto* buttons=dialog->findChild<QDialogButtonBox*>();
                if (!duration || !rate || !buttons || duration->value()!=lab.seconds || std::abs(rate->value()-1/lab.h)>1e-6) return false;
                QTest::mouseClick(buttons->button(QDialogButtonBox::Ok),Qt::LeftButton);
                return true;
            });
        };
        auto checkCapture = [&](bool edited) {
            const auto count=s7tests::education::state_space_steps(lab);
            const auto config=runner->activeConfiguration(); QVERIFY(config);
            const auto source=runner->recordedSource(); QVERIFY(source);
            QVERIFY(source->status().finished && !source->status().incomplete());
            const auto channels=source->channels();
            const auto page=readRecording(*source); QVERIFY(page.error.isEmpty());
            QMap<s7studio::observation::ChannelId,int> counts;
            for (const auto& sample : page.samples) {
                QCOMPARE(sample.step,qint64(++counts[sample.channel]));
                QVERIFY(std::abs(sample.timeSeconds-sample.step*lab.h)<1e-12);
                QString name; for (const auto& c : channels) if (c.id==sample.channel) name=c.name;
                const s7studio::RunProbe* probe=nullptr;
                for (const auto& p : config->probes) if (QString::fromStdString(p.name)==name) probe=&p;
                QVERIFY(probe);
                const auto reference=s7tests::education::state_space_reference(lab.id,probe->element,std::size_t(probe->port),
                                                                              int(sample.step)-1,edited);
                QVERIFY2(std::abs(sample.value-reference)<1e-9*std::max(1.,std::abs(reference)),
                         qPrintable(QString("%1 %2 step %3: %4 vs %5").arg(id,name).arg(sample.step).arg(sample.value).arg(reference)));
            }
            QCOMPARE(counts.size(),channels.size()); for (const auto n : counts) QCOMPARE(n,count);
            for (auto scope : scopes) {
                QVERIFY(scope);
                QTRY_VERIFY(scope->source() && scope->source()->status().finished);
                while (scope->refreshSource()) {}
                QVERIFY(!scope->recording().series().isEmpty());
                for (const auto& series : scope->recording().series()) {
                    QCOMPARE(series.receivedSamples,std::uint64_t(count));
                    QVERIFY(!series.channelUnit.isEmpty());
                }
                capture(scope,id+(edited ? "-edited-" : "-baseline-")+scope->probeName().replace('/','-'),true);
                scope->hide();
            }
        };
        QVERIFY(acceptRun()); QTRY_VERIFY_WITH_TIMEOUT(!completed.isEmpty(),20000);
        QVERIFY2(completed.last()[0].toBool(),qPrintable(completed.last()[1].toString()));
        checkCapture(false);
        window_->raise(); window_->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        const auto edit=s7tests::education::state_space_edit(lab.id);
        auto node=scene()->elementNode(edit.element); QVERIFY(node);
        scene()->clearSelection(); node->setSelected(true); view->setFocus();
        QVERIFY(modalWorkflow([view]{QTest::keyClick(view->viewport(),Qt::Key_F4);},[&](QDialog* dialog) {
            auto* field=dialog->findChild<QLineEdit*>("control."+QString::fromStdString(edit.parameter));
            if (!field) field=dialog->findChild<QLineEdit*>("parameter."+QString::fromStdString(edit.parameter));
            auto* buttons=dialog->findChild<QDialogButtonBox*>(); if (!field || !buttons) return false;
            field->setText(QString::number(edit.value,'g',16));
            QTest::mouseClick(buttons->button(QDialogButtonBox::Ok),Qt::LeftButton); return true;
        }));
        const auto copy=temporary_.filePath(file+"-edited.s7diagram");
        QVERIFY(fileAction("action.saveAs",copy)); QVERIFY(fileAction("action.open",copy));
        node=scene()->elementNode(edit.element); QVERIFY(node);
        QCOMPARE(node->element().params.at(edit.parameter).to_number<double>(),edit.value);
        openViewers(); completed.clear(); QVERIFY(acceptRun());
        QTRY_VERIFY_WITH_TIMEOUT(!completed.isEmpty(),20000);
        QVERIFY2(completed.last()[0].toBool(),qPrintable(completed.last()[1].toString()));
        checkCapture(true);
    }
    // IN06–IN08 and SP16: the saved graph's recorded samples (or last frames)
    // against the exact relations of education_estimation_reference.hpp, one
    // F4 edit, save/reopen and rerun. Noise values are not portable, so only
    // relations between recorded channels and loose sample statistics are
    // checked. IN08/SP16 need s7spectral (S7_EDUCATION_SPECTRAL_PLUGIN).
    void educationEstimation_data() {
        QTest::addColumn<int>("index");
        int index = 0;
        for (const auto& lab : s7tests::education::estimation_labs) QTest::newRow(lab.id.c_str()) << index++;
    }
    void educationEstimation() {
        using namespace s7tests::education;
        QFETCH(int, index);
        const auto& lab = estimation_labs.at(index);
        if (lab.spectral) {
            // As a student's Studio does: the diagram's "requires" name s7spectral,
            // found through S7_PLUGIN_PATH. A registry preload does not satisfy them.
            const auto plugin = qEnvironmentVariable("S7_EDUCATION_SPECTRAL_PLUGIN");
            if (plugin.isEmpty() || !QFileInfo::exists(plugin)) QSKIP("The s7spectral plugin is not built; IN08 and SP16 need it");
            qputenv("S7_PLUGIN_PATH", QFileInfo(plugin).absolutePath().toLocal8Bit());
        }
        const auto id = QString::fromStdString(lab.id), file = QString::fromStdString(lab.file);
        QVERIFY(fileAction("action.open", QString::fromStdString(s7tests::education_diagram_path(S7_GUI_EDUCATION_DIR, (file+".s7diagram").toStdString()).string())));
        auto* view = editor()->findChild<QGraphicsView*>(); QVERIFY(view);
        const auto frames = scene()->textFrames(); QCOMPARE(frames.size(), std::size_t(1));
        const auto frame = frames.front();
        QSet<QString> links; QPoint guidePoint(-1, -1);
        for (int y=8; y<frame->height()-8; y+=3) for (int x=10; x<frame->width()-10; x+=3) {
            const auto url=frame->linkAt(QPointF(x,y));
            if (!url.isEmpty()) links.insert(url.toString());
            if (url.path().contains("/labs/") && guidePoint.x()<0) guidePoint=view->mapFromScene(frame->mapToScene(QPointF(x+2,y+2)));
        }
        QCOMPARE(links.size(), qsizetype(3));
        QVERIFY(links.contains("qrc:/s7studio/help/education/labs/"+QString::fromStdString(lab.slug)+"/README.md"));
        QVERIFY(view->viewport()->rect().contains(guidePoint));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, guidePoint);
        auto* help=window_->findChild<QDialog*>("dialog.help"); QVERIFY(help && help->isVisible());
        auto* browser=help->findChild<QTextBrowser*>("help.browser"); QVERIFY(browser);
        QVERIFY(browser->source().path().contains(QString::fromStdString(lab.slug)));
        QVERIFY(browser->toPlainText().contains("Predict", Qt::CaseInsensitive));
        capture(help,id+"-student-guide",true); help->close();
        window_->raise(); window_->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        capture(window_.get(),id+"-diagram",true);

        const QMap<QString, QStringList> scopeIds{{"IN06", {"signal_scope", "mse_scope"}}, {"IN07", {"track_scope", "variance_scope"}},
                                                  {"IN08", {"microphone_scope", "delay_scope"}}, {"SP16", {}}};
        const QStringList videoIds = lab.id == "SP16" ? QStringList{"pattern_view", "blur_view", "edges_view", "spectrum_view"} : QStringList{};
        QList<QPointer<s7studio::ui::ScopeViewWindow>> scopes;
        QList<s7studio::viewers::ObservationViewer*> videos;
        auto openViewers = [&] {
            scopes.clear(); videos.clear();
            auto* manager=window_->findChild<s7studio::viewers::ViewerManager*>(); QVERIFY(manager);
            for (const auto& name : scopeIds.value(id)) {
                auto* scope=dynamic_cast<s7studio::ui::ScopeViewWindow*>(manager->openObserver("Scope",name));
                QVERIFY(scope); scopes.push_back(scope);
            }
            for (const auto& name : videoIds) { auto* video=manager->openObserver("VideoPlayer",name); QVERIFY(video); videos.push_back(video); }
        };
        openViewers();
        auto* runner=window_->findChild<s7studio::LocalSchemaRunner*>(); QVERIFY(runner);
        QSignalSpy completed(runner,&s7studio::LocalSchemaRunner::runCompleted);
        auto acceptRun = [&] {
            return configureAndRun([&](QDialog* dialog) {
                auto* duration=dialog->findChild<QDoubleSpinBox*>("run.duration");
                auto* rate=dialog->findChild<QDoubleSpinBox*>("run.frequency");
                auto* buttons=dialog->findChild<QDialogButtonBox*>();
                if (!duration || !rate || !buttons || std::abs(duration->value()-lab.seconds)>1e-9 || std::abs(rate->value()-1/lab.h)>1e-6) return false;
                QTest::mouseClick(buttons->button(QDialogButtonBox::Ok),Qt::LeftButton);
                return true;
            });
        };
        const auto count=int(std::floor(lab.seconds/lab.h+1e-9));
        auto checkCapture = [&](bool edited) {
            const auto edit=estimation_edit(lab.id);
            if (lab.id == "SP16") {
                const auto sources=runner->arraySources();
                auto pixels = [&](const QString& viewer) {
                    auto sample=sources.value(viewer+"/frame").mailbox->latest();
                    std::vector<double> out;
                    if (!sample || sample->domain_step != std::uint64_t(count)) return out;
                    for (const auto v : sample->value.lease.values<s7::SignalType::U8>()) out.push_back(v);
                    return out;
                };
                const auto f=test_pattern(std::size_t(count), 32, 32);
                auto blur=convolve_same(f, {{1./16,2./16,1./16},{2./16,4./16,2./16},{1./16,2./16,1./16}}, Border::Fill, edited ? edit.value : 0);
                auto edges=convolve_same(f, {{0,-1,0},{-1,4,-1},{0,-1,0}}, Border::Symmetric);
                std::vector<double> input, low, high, magnitude;
                for (std::size_t r=0;r<32;++r) for (std::size_t c=0;c<32;++c) {
                    input.push_back(f[r][c]); low.push_back(to_u8(blur[r][c])); high.push_back(to_u8(edges[r][c]));
                }
                for (const auto& row : dft2_magnitude_shifted(f)) magnitude.insert(magnitude.end(), row.begin(), row.end());
                const double largest=*std::max_element(magnitude.begin(), magnitude.end());
                QVERIFY(pixels("pattern_view")==input);
                QVERIFY(pixels("blur_view")==low);
                QVERIFY(pixels("edges_view")==high);
                const auto display=pixels("spectrum_view"); QCOMPARE(display.size(), magnitude.size());
                for (std::size_t i=0;i<display.size();++i) QVERIFY(std::abs(display[i]-to_u8(log_display(magnitude[i],largest)))<=1);
                QCOMPARE(low[0], edited ? 70. : 18.);
                for (auto* video : videos) { video->widget()->resize(500, 500); capture(video->widget(), id+(edited ? "-edited-" : "-baseline-")+videoIds.value(videos.indexOf(video)), true); }
                return;
            }
            const auto config=runner->activeConfiguration(); QVERIFY(config);
            const auto source=runner->recordedSource(); QVERIFY(source);
            QVERIFY(source->status().finished && !source->status().incomplete());
            const auto channels=source->channels();
            const auto page=readRecording(*source); QVERIFY(page.error.isEmpty());
            QMap<QString, std::vector<double>> series; // "element:port"
            QMap<s7studio::observation::ChannelId,int> counts;
            for (const auto& sample : page.samples) {
                QCOMPARE(sample.step,qint64(++counts[sample.channel]));
                QVERIFY(std::abs(sample.timeSeconds-sample.step*lab.h)<1e-9);
                QString name; for (const auto& c : channels) if (c.id==sample.channel) name=c.name;
                const s7studio::RunProbe* probe=nullptr;
                for (const auto& p : config->probes) if (QString::fromStdString(p.name)==name) probe=&p;
                QVERIFY(probe);
                series[QString::fromStdString(probe->element)+":"+QString::number(probe->port)].push_back(sample.value);
            }
            QCOMPARE(counts.size(),channels.size()); for (const auto n : counts) QCOMPARE(n,count);
            const auto near=[](double a, double b){ return std::abs(a-b)<=1e-9*std::max(1.,std::abs(b)); };
            auto difference=[&](const QString& a, const QString& b) {
                std::vector<double> d; for (std::size_t n=0;n<series[a].size();++n) d.push_back(series[a][n]-series[b][n]); return d;
            };
            auto sd=[](const std::vector<double>& v) { double m=0,s=0; for (double x:v) m+=x; m/=v.size(); for (double x:v) s+=(x-m)*(x-m); return std::sqrt(s/(v.size()-1)); };
            if (lab.id == "IN06") {
                const auto wiener=scene()->elementNode("wiener"); QVERIFY(wiener);
                std::vector<double> taps; for (const auto& t : wiener->element().params.at("taps").as_array()) taps.push_back(t.to_number<double>());
                const auto& x=series["observed:0"]; const auto& y=series["wiener:0"];
                for (std::size_t n=0;n<x.size();++n) QVERIFY2(near(y[n],fir_output(taps,x,n)),qPrintable(QString("IN06 FIR n=%1").arg(n)));
                const auto raw=squared_meter(difference("observed:0","signal:0"),.002), est=squared_meter(difference("signal:0","wiener:0"),.002);
                for (std::size_t n=0;n<x.size();++n) QVERIFY(near(series["raw_meter:0"][n],raw[n]) && near(series["wiener_meter:0"][n],est[n]));
                const double noise=sd(difference("observed:0","signal:0")), sigma=edited ? edit.value : 1;
                QVERIFY2(noise>.85*sigma && noise<1.15*sigma,qPrintable(QString("IN06 sensor noise sd %1").arg(noise)));
            } else if (lab.id == "IN07") {
                constexpr double q=.015625, r=.25;
                const auto& z=series["measurement:0"]; const auto est=kalman_estimates(z,q,r,q); const auto var=riccati_variances(z.size(),q,r,q);
                const auto meter=squared_meter(difference("position:0","kalman:0"),.02);
                for (std::size_t n=0;n<z.size();++n) {
                    QVERIFY2(near(series["kalman:0"][n],est[n]),qPrintable(QString("IN07 estimate n=%1").arg(n)));
                    QVERIFY2(near(series["kalman:1"][n],var[n]),qPrintable(QString("IN07 variance is the model's, edited or not, n=%1").arg(n)));
                    QVERIFY(near(series["error_meter:0"][n],meter[n]));
                }
                const double noise=sd(difference("measurement:0","position:0")), sigma=edited ? edit.value : .5;
                QVERIFY2(noise>.85*sigma && noise<1.15*sigma,qPrintable(QString("IN07 sensor noise sd %1").arg(noise)));
            } else {
                const auto& a=series["mic_a:0"]; const auto& b=series["mic_b:0"]; const auto& lag=series["peak:0"];
                int updates=0, correct=0;
                for (std::size_t n=0;n<a.size();++n) {
                    const long update=last_update(n,256,32);
                    QCOMPARE(series["xcorr:1"][n], update<0 ? 0. : 1.);
                    QVERIFY(near(series["path_difference:0"][n],.042875*lag[n]));
                    if (update<0) { QCOMPARE(lag[n],-16.); continue; }
                    const auto rr=xcorr_coeff(b,a,std::size_t(update),256,16);
                    const auto best=std::size_t(std::max_element(rr.begin(),rr.end())-rr.begin()), chosen=std::size_t(lag[n]+16);
                    QVERIFY2(chosen<rr.size() && (chosen==best || std::abs(rr[chosen]-rr[best])<=1e-12),qPrintable(QString("IN08 peak n=%1").arg(n)));
                    QVERIFY(near(series["peak:1"][n],rr[chosen]));
                    if (std::size_t(update)==n) { ++updates; correct+=lag[n]==7; }
                }
                QCOMPARE(updates,55);
                if (edited) QVERIFY2(correct<55,"IN08 at −18 dB some windows miss the 7-sample lag");
                else QCOMPARE(correct,55);
            }
            for (auto scope : scopes) {
                QVERIFY(scope);
                QTRY_VERIFY(scope->source() && scope->source()->status().finished);
                while (scope->refreshSource()) {}
                QVERIFY(!scope->recording().series().isEmpty());
                for (const auto& s : scope->recording().series()) { QCOMPARE(s.receivedSamples,std::uint64_t(count)); QVERIFY(!s.channelUnit.isEmpty()); }
                capture(scope,id+(edited ? "-edited-" : "-baseline-")+scope->probeName().replace('/','-'),true);
                scope->hide();
            }
        };
        QVERIFY(acceptRun()); QTRY_VERIFY_WITH_TIMEOUT(!completed.isEmpty(),60000);
        QVERIFY2(completed.last()[0].toBool(),qPrintable(completed.last()[1].toString()));
        checkCapture(false);
        window_->raise(); window_->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        const auto edit=estimation_edit(lab.id);
        auto node=scene()->elementNode(edit.element); QVERIFY(node);
        scene()->clearSelection(); node->setSelected(true); view->setFocus();
        QVERIFY(modalWorkflow([view]{QTest::keyClick(view->viewport(),Qt::Key_F4);},[&](QDialog* dialog) {
            auto* field=dialog->findChild<QLineEdit*>("control."+QString::fromStdString(edit.parameter));
            if (!field) field=dialog->findChild<QLineEdit*>("parameter."+QString::fromStdString(edit.parameter));
            auto* buttons=dialog->findChild<QDialogButtonBox*>(); if (!field || !buttons) return false;
            field->setText(QString::number(edit.value,'g',16));
            QTest::mouseClick(buttons->button(QDialogButtonBox::Ok),Qt::LeftButton); return true;
        }));
        const auto copy=temporary_.filePath(file+"-edited.s7diagram");
        QVERIFY(fileAction("action.saveAs",copy)); QVERIFY(fileAction("action.open",copy));
        node=scene()->elementNode(edit.element); QVERIFY(node);
        QCOMPARE(node->element().params.at(edit.parameter).to_number<double>(),edit.value);
        openViewers(); completed.clear(); QVERIFY(acceptRun());
        QTRY_VERIFY_WITH_TIMEOUT(!completed.isEmpty(),60000);
        QVERIFY2(completed.last()[0].toBool(),qPrintable(completed.last()[1].toString()));
        checkCapture(true);
    }
    void educationSignals_data() {
        QTest::addColumn<QString>("lab");
        QTest::newRow("SP01") << "SP01"; QTest::newRow("SP03") << "SP03";
    }
    void educationSignals() {
        QFETCH(QString, lab);
        const bool synthesis=lab=="SP01";
        const auto file=synthesis ? QString("sp01_fourier_synthesis") : QString("sp03_aliasing");
        const auto slug=synthesis ? QString("SP01-fourier-synthesis") : QString("SP03-aliasing");
        const double savedRate=synthesis ? 128 : 64;
        QVERIFY(fileAction("action.open",QString::fromStdString(s7tests::education_diagram_path(S7_GUI_EDUCATION_DIR, (file+".s7diagram").toStdString()).string())));
        auto* view=editor()->findChild<QGraphicsView*>(); QVERIFY(view);
        const auto frames=scene()->textFrames(); QCOMPARE(frames.size(),std::size_t(1));
        const auto frame=frames.front(); QPoint guidePoint(-1,-1); QSet<QString> links;
        for (int y=8;y<frame->height()-8;y+=3) for (int x=10;x<frame->width()-10;x+=3) {
            const auto url=frame->linkAt(QPointF(x,y)); if (!url.isEmpty()) links.insert(url.toString());
            if (url.path().contains("/labs/") && guidePoint.x()<0)
                guidePoint=view->mapFromScene(frame->mapToScene(QPointF(x+2,y+2)));
        }
        QCOMPARE(links.size(),qsizetype(3));
        QVERIFY(links.contains("qrc:/s7studio/help/education/labs/"+slug+"/README.md"));
        QVERIFY(QFile::exists(":/s7studio/help/docs/SIGNAL_SOURCES.md"));
        QVERIFY(view->viewport()->rect().contains(guidePoint));
        QTest::mouseClick(view->viewport(),Qt::LeftButton,{},guidePoint);
        auto* help=window_->findChild<QDialog*>("dialog.help"); QVERIFY(help && help->isVisible());
        auto* browser=help->findChild<QTextBrowser*>("help.browser"); QVERIFY(browser);
        QVERIFY(browser->source().path().contains(slug));
        QVERIFY(browser->toPlainText().contains("Predict",Qt::CaseInsensitive));
        capture(help,lab+"-student-guide",true);help->close();
        capture(window_.get(),lab+"-diagram",true);
        QPointer<s7studio::ui::ScopeViewWindow> scope;
        auto openScope=[&] {
            auto* manager=window_->findChild<s7studio::viewers::ViewerManager*>(); QVERIFY(manager);
            scope=dynamic_cast<s7studio::ui::ScopeViewWindow*>(manager->openObserver("Scope","scope")); QVERIFY(scope);
        };
        openScope();
        auto* runner=window_->findChild<s7studio::LocalSchemaRunner*>(); QVERIFY(runner);
        QSignalSpy completed(runner,&s7studio::LocalSchemaRunner::runCompleted);
        auto run=[&](double rate,bool changeRate=false) {
            completed.clear();
            QVERIFY(configureAndRun([&](QDialog* dialog) {
                auto* duration=dialog->findChild<QDoubleSpinBox*>("run.duration");
                auto* frequency=dialog->findChild<QDoubleSpinBox*>("run.frequency");
                auto* buttons=dialog->findChild<QDialogButtonBox*>();
                if (!duration || !frequency || !buttons || duration->value()!=2) return false;
                if (changeRate) frequency->setValue(rate);
                if (frequency->value()!=rate) return false;
                QTest::mouseClick(buttons->button(QDialogButtonBox::Ok),Qt::LeftButton);return true;
            }));
            QTRY_VERIFY_WITH_TIMEOUT(!completed.isEmpty(),10000);
            QVERIFY2(completed.last()[0].toBool(),qPrintable(completed.last()[1].toString()));
        };
        auto checkViewers=[&](double rate,bool edited,const QString& label) {
            QVERIFY(scope);
            const auto source=runner->recordedSource(); QVERIFY(source);
            QVERIFY(source->status().finished && !source->status().incomplete());
            const auto config=runner->activeConfiguration(); QVERIFY(config);
            const auto channels=source->channels(); QCOMPARE(channels.size(),qsizetype(4));
            const auto page=source->read(0,4096); QVERIFY(page.error.isEmpty());
            const int count=int(2*rate);
            QCOMPARE(page.samples.size(),qsizetype(4*count)); QCOMPARE(runner->completedTicks(),long(count));
            QMap<s7studio::observation::ChannelId,int> counts;
            for (const auto& sample:page.samples) {
                QCOMPARE(sample.step,qint64(++counts[sample.channel]));
                QVERIFY(std::abs(sample.timeSeconds-sample.step/rate)<1e-12);
                QString name;for (const auto& c:channels) if (c.id==sample.channel) name=c.name;
                std::string element;
                for (const auto& probe:config->probes) if (QString::fromStdString(probe.name)==name) element=probe.element;
                QVERIFY(!element.empty());
                const auto expected=s7tests::education::signal_reference(lab.toStdString(),element,int(sample.step)-1,rate,edited);
                QVERIFY(std::abs(sample.value-expected)<1e-10);
            }
            QCOMPARE(counts.size(),qsizetype(4));for (auto n:counts) QCOMPARE(n,count);
            QTRY_VERIFY(scope->source() && scope->source()->status().finished);
            while (scope->refreshSource()) {}
            QTRY_COMPARE(scope->recording().series().size(),qsizetype(4));
            for (auto it=scope->recording().series().cbegin();it!=scope->recording().series().cend();++it) {
                const auto& series=it.value();
                QCOMPARE(series.receivedSamples,std::uint64_t(count));QCOMPARE(series.channelUnit,QString("V"));
                QVERIFY(!series.isComparison());
                auto* line=scope->plottedSeries(it.key()); QVERIFY(line);
                QTRY_COMPARE(line->points().size(),qsizetype(count));
                QCOMPARE(line->name(),series.displayName());
                const auto points=line->points();
                std::string element;
                for (const auto& probe:config->probes)
                    if (probe.name==("scope/"+series.channelName).toStdString()) element=probe.element;
                QVERIFY(!element.empty());
                for (int n=0;n<count;++n) {
                    QCOMPARE(points[n].x(),series.time[n]);QCOMPARE(points[n].y(),series.value[n]);
                    QVERIFY(std::abs(points[n].x()-(n+1)/rate)<1e-12);
                    const auto expected=s7tests::education::signal_reference(lab.toStdString(),element,n,rate,edited);
                    QVERIFY(std::abs(points[n].y()-expected)<1e-10);
                }
            }
            QCOMPARE(scope->plotView()->xTitle(),QString("model time (s)"));
            QCOMPARE(scope->plotView()->yTitle(),QString("value (V)"));
            QCOMPARE(scope->plotView()->xMin(),0.);QCOMPARE(scope->plotView()->xMax(),2.);
            capture(scope,lab+'-'+label+"-time",true);

            auto* start=scope->findChild<QDoubleSpinBox*>("scope.analysisStart"); QVERIFY(start);
            auto* end=scope->findChild<QDoubleSpinBox*>("scope.analysisEnd"); QVERIFY(end);
            auto* analyze=scope->findChild<QPushButton*>("scope.analyze"); QVERIFY(analyze);
            auto* tabs=scope->findChild<QTabWidget*>("scope.analysisTabs"); QVERIFY(tabs);
            auto* spectrum=scope->findChild<s7studio::viewers::SpectrumView*>(); QVERIFY(spectrum);
            auto* window=spectrum->controlPanel()->findChild<QComboBox*>("spectrum.window"); QVERIFY(window);
            auto* quantity=spectrum->controlPanel()->findChild<QComboBox*>("spectrum.quantity"); QVERIFY(quantity);
            auto* scale=spectrum->controlPanel()->findChild<QComboBox*>("spectrum.scale"); QVERIFY(scale);
            auto* all=spectrum->controlPanel()->findChild<QCheckBox*>("spectrum.allInputs"); QVERIFY(all);
            auto* remove=spectrum->controlPanel()->findChild<QCheckBox*>("spectrum.removeMean"); QVERIFY(remove);
            auto* range=spectrum->controlPanel()->findChild<QComboBox*>("spectrum.frequencyRange"); QVERIFY(range);
            window->setCurrentIndex(0);quantity->setCurrentIndex(0);scale->setCurrentIndex(0);
            all->setChecked(true);remove->setChecked(false);range->setCurrentIndex(1);
            auto checkSpectrum=[&](double seconds,int q) {
                if (q==0) {
                    start->setValue(0);end->setValue(seconds);analyze->click();tabs->setCurrentIndex(1);
                }
                quantity->setCurrentIndex(q);
                const auto expectedQuantity=static_cast<s7studio::analysis::SpectrumQuantity>(q);
                const auto size=std::size_t(rate*seconds);
                QTRY_VERIFY_WITH_TIMEOUT(spectrum->result() && spectrum->result()->state==s7studio::analysis::SpectrumResult::State::Ready
                    && spectrum->result()->size==size && spectrum->result()->settings.quantity==expectedQuantity,10000);
                const auto& result=*spectrum->result();
                QCOMPARE(result.runId,source->runId());QCOMPARE(result.firstStep,std::int64_t(1));
                QCOMPARE(result.lastStep,std::int64_t(size));QCOMPARE(result.sampleRate,rate);
                QCOMPARE(result.binSpacing,rate/size);QCOMPARE(result.coherentGain,1.);
                QCOMPARE(result.settings.window,s7studio::analysis::SpectrumWindow::Rectangular);
                QCOMPARE(result.traces.size(),std::size_t(4)); QVERIFY(result.frame);
                QCOMPARE(result.frame->steps.size(),qsizetype(size));
                QCOMPARE(result.frequencies.front(),0.);QCOMPARE(result.frequencies.back(),rate/2);
                const auto names=result.frame->channels;
                QSet<QLineSeries*> checkedLines;
                for (const auto& trace:result.traces) {
                    QCOMPARE(trace.unit,QString("V"));
                    std::vector<double> values;
                    const auto name=names[qsizetype(trace.channel)].name;
                    std::string element;
                    for (const auto& probe:config->probes) if (probe.name==("scope/"+name).toStdString()) element=probe.element;
                    QVERIFY(!element.empty());
                    for (std::size_t n=0;n<size;++n) {
                        const auto actual=result.frame->values[qsizetype(n*4+trace.channel)];
                        const auto expected=s7tests::education::signal_reference(lab.toStdString(),element,int(n),rate,edited);
                        QVERIFY(std::abs(actual-expected)<1e-10);values.push_back(actual);
                    }
                    const auto direct=s7tests::education::signal_dft(values);
                    QLineSeries* line=nullptr;
                    const QString plottedUnit=q==0 ? "V" : q==1 ? "V²" : "V²/Hz";
                    for (auto* candidate:spectrum->plotView()->series()) if (candidate->name()==name+" ["+plottedUnit+"]") line=candidate;
                    QVERIFY(line && line->isVisible());checkedLines.insert(line);
                    const auto points=line->points();QCOMPARE(points.size(),qsizetype(size/2+1));
                    double integrated=0,meanSquare=0;for (double value:values) meanSquare+=value*value/size;
                    for (std::size_t k=0;k<trace.values.size();++k) {
                        const double fold=k==0 || k==size/2 ? 1 : 2;
                        const double expected=q==0 ? fold*std::abs(direct[k]) : fold*std::norm(direct[k])/(q==2 ? result.binSpacing : 1);
                        QVERIFY(std::abs(trace.values[k]-expected)<1e-9);
                        QCOMPARE(result.frequencies[k],k*result.binSpacing);
                        QCOMPARE(points[qsizetype(k)].x(),result.frequencies[k]);
                        QVERIFY(std::abs(points[qsizetype(k)].y()-expected)<1e-9);
                        if (q>0) integrated+=trace.values[k]*(q==2 ? result.binSpacing : 1);
                    }
                    if (q>0) QVERIFY(std::abs(integrated-meanSquare)<1e-10);
                }
                QCOMPARE(checkedLines.size(),qsizetype(4));
                QCOMPARE(spectrum->plotView()->xTitle(),QString("Frequency (Hz)"));
                QCOMPARE(spectrum->plotView()->yTitle(),q==0 ? QString("Peak amplitude (V)") : q==1 ? QString("Power / bin (V²)") : QString("PSD (V²/Hz)"));
                QCOMPARE(spectrum->plotView()->xMin(),0.);QCOMPARE(spectrum->plotView()->xMax(),rate/2);
            };
            checkSpectrum(2,0);capture(scope,lab+'-'+label+"-spectrum",true);
            checkSpectrum(2,1);checkSpectrum(2,2);checkSpectrum(1,0);
            capture(scope,lab+'-'+label+"-selected-interval",true);
            tabs->setCurrentIndex(0);scope->hide();
        };
        auto editParameter=[&](const std::string& id,const QString& parameter,double value) {
            window_->raise();window_->activateWindow();QVERIFY(QTest::qWaitForWindowActive(window_.get()));
            auto node=scene()->elementNode(id);QVERIFY(node);
            scene()->clearSelection();node->setSelected(true);view->setFocus();
            QVERIFY(modalWorkflow([view]{QTest::keyClick(view->viewport(),Qt::Key_F4);},[&](QDialog* dialog) {
                auto* field=dialog->findChild<QLineEdit*>("control."+parameter);
                auto* buttons=dialog->findChild<QDialogButtonBox*>();if (!field || !buttons) return false;
                field->setText(QString::number(value,'g',16));QTest::mouseClick(buttons->button(QDialogButtonBox::Ok),Qt::LeftButton);return true;
            }));
        };
        run(savedRate);checkViewers(savedRate,false,"baseline");
        editParameter(synthesis ? "weight9" : "shifted",synthesis ? "factor" : "frequency_hz",synthesis ? 0 : 70);
        const auto copy=temporary_.filePath(file+"-edited.s7diagram");
        QVERIFY(fileAction("action.saveAs",copy));QVERIFY(fileAction("action.open",copy));
        openScope();run(savedRate);checkViewers(savedRate,true,"edited");
        if (!synthesis) {
            editParameter("shifted","frequency_hz",74);
            openScope();run(256,true);checkViewers(256,false,"256Hz");
        }
    }
    void educationLti_data() {
        QTest::addColumn<QString>("lab");
        QTest::newRow("SP05") << "SP05"; QTest::newRow("SP07") << "SP07";
    }
    void educationLti() {
        QFETCH(QString,lab);
        const bool convolution=lab=="SP05";
        const auto file=convolution ? QString("sp05_convolution") : QString("sp07_filter_transfer");
        const auto slug=convolution ? QString("SP05-convolution") : QString("SP07-filter-transfer");
        const double rate=convolution ? 20 : 64,seconds=convolution ? 2 : 64;
        const int count=int(rate*seconds);
        QVERIFY(fileAction("action.open",QString::fromStdString(s7tests::education_diagram_path(S7_GUI_EDUCATION_DIR, (file+".s7diagram").toStdString()).string())));
        auto* view=editor()->findChild<QGraphicsView*>();QVERIFY(view);
        const auto frames=scene()->textFrames();QCOMPARE(frames.size(),std::size_t(1));
        const auto frame=frames.front();QSet<QString> links;QPoint guidePoint(-1,-1);
        for (int y=8;y<frame->height()-8;y+=3) for (int x=10;x<frame->width()-10;x+=3) {
            const auto url=frame->linkAt(QPointF(x,y));if (!url.isEmpty()) links.insert(url.toString());
            if (url.path().contains("/labs/") && guidePoint.x()<0)
                guidePoint=view->mapFromScene(frame->mapToScene(QPointF(x+2,y+2)));
        }
        QCOMPARE(links.size(),qsizetype(3));
        QVERIFY(links.contains("qrc:/s7studio/help/education/labs/"+slug+"/README.md"));
        QVERIFY(view->viewport()->rect().contains(guidePoint));
        QTest::mouseClick(view->viewport(),Qt::LeftButton,{},guidePoint);
        auto* help=window_->findChild<QDialog*>("dialog.help");QVERIFY(help && help->isVisible());
        auto* browser=help->findChild<QTextBrowser*>("help.browser");QVERIFY(browser);
        QVERIFY(browser->source().path().contains(slug));QVERIFY(browser->toPlainText().contains("Predict",Qt::CaseInsensitive));
        capture(help,lab+"-student-guide",true);help->close();capture(window_.get(),lab+"-diagram",true);
        QMap<QString,QPointer<s7studio::ui::ScopeViewWindow>> scopes;
        QMap<QString,QPointer<s7studio::viewers::ResponseWindow>> responses;
        auto openViewers=[&] {
            scopes.clear();responses.clear();
            auto* manager=window_->findChild<s7studio::viewers::ViewerManager*>();QVERIFY(manager);
            for (const auto& name:QStringList{"scope",convolution ? "parts_scope" : "input_scope"}) {
                auto* scope=dynamic_cast<s7studio::ui::ScopeViewWindow*>(manager->openObserver("Scope",name));QVERIFY(scope);scopes[name]=scope;
            }
            if (!convolution) for (const auto& name:QStringList{"low_response","resonant_response"}) {
                auto* response=dynamic_cast<s7studio::viewers::ResponseWindow*>(manager->openObserver("FrequencyResponse",name));
                QVERIFY(response);responses[name]=response;
            }
        };
        openViewers();
        auto* runner=window_->findChild<s7studio::LocalSchemaRunner*>();QVERIFY(runner);
        QSignalSpy completed(runner,&s7studio::LocalSchemaRunner::runCompleted);
        auto run=[&] {
            completed.clear();QVERIFY(configureAndRun([&](QDialog* dialog) {
                auto* duration=dialog->findChild<QDoubleSpinBox*>("run.duration");
                auto* frequency=dialog->findChild<QDoubleSpinBox*>("run.frequency");
                auto* buttons=dialog->findChild<QDialogButtonBox*>();
                if (!duration || !frequency || !buttons || duration->value()!=seconds || frequency->value()!=rate) return false;
                QTest::mouseClick(buttons->button(QDialogButtonBox::Ok),Qt::LeftButton);return true;
            }));
            QTRY_VERIFY_WITH_TIMEOUT(!completed.isEmpty(),15000);
            QVERIFY2(completed.last()[0].toBool(),qPrintable(completed.last()[1].toString()));
        };
        auto checkViewers=[&](bool edited) {
            const auto source=runner->recordedSource();QVERIFY(source);
            QVERIFY(source->status().finished && !source->status().incomplete());
            const auto config=runner->activeConfiguration();QVERIFY(config);
            const auto channels=source->channels();QCOMPARE(channels.size(),qsizetype(convolution ? 6 : 7));
            auto elementFor=[&](const QString& name) {
                for (const auto& probe:config->probes) if (QString::fromStdString(probe.name)==name) return probe.element;
                return std::string{};
            };
            QMap<s7studio::observation::ChannelId,int> counts;std::uint64_t cursor=0;
            while (cursor<source->status().samples) {
                const auto page=source->read(cursor,4096);QVERIFY(page.error.isEmpty());QVERIFY(page.next>cursor);
                for (const auto& sample:page.samples) {
                    QCOMPARE(sample.step,qint64(++counts[sample.channel]));
                    QVERIFY(std::abs(sample.timeSeconds-sample.step/rate)<1e-12);
                    QString name;for (const auto& c:channels) if (c.id==sample.channel) name=c.name;
                    const auto element=elementFor(name);QVERIFY(!element.empty());
                    const auto expected=s7tests::education::lti_reference(lab.toStdString(),element,int(sample.step)-1,rate,edited);
                    QVERIFY(std::abs(sample.value-expected)<1e-10*std::max(1.,std::abs(expected)));
                }
                cursor=page.next;
            }
            QCOMPARE(counts.size(),channels.size());for (auto n:counts) QCOMPARE(n,count);
            QCOMPARE(runner->completedTicks(),long(count));
            for (auto it=scopes.cbegin();it!=scopes.cend();++it) {
                auto scope=it.value();QVERIFY(scope);QTRY_VERIFY(scope->source() && scope->source()->status().finished);
                while (scope->refreshSource()) {}
                const int expectedChannels=it.key()=="scope" ? (convolution ? 4 : 2) : (convolution ? 2 : 1);
                QCOMPARE(scope->recording().series().size(),qsizetype(expectedChannels));
                for (auto series=scope->recording().series().cbegin();series!=scope->recording().series().cend();++series) {
                    QCOMPARE(series->receivedSamples,std::uint64_t(count));QCOMPARE(series->channelUnit,QString("V"));QVERIFY(!series->isComparison());
                    auto* line=scope->plottedSeries(series.key());QVERIFY(line);
                    QTRY_VERIFY(!line->points().isEmpty());
                    QTRY_COMPARE(line->points().back().x(),series->lastTime);
                    QCOMPARE(line->name(),series->displayName());
                    const auto element=elementFor(it.key()+"/"+series->channelName);QVERIFY(!element.empty());
                    QCOMPARE(series->time.size(),qsizetype(count));QCOMPARE(series->value.size(),qsizetype(count));
                    for (int n=0;n<count;++n) {
                        QVERIFY(std::abs(series->time[n]-(n+1)/rate)<1e-12);
                        const auto expected=s7tests::education::lti_reference(lab.toStdString(),element,n,rate,edited);
                        QVERIFY(std::abs(series->value[n]-expected)<1e-10*std::max(1.,std::abs(expected)));
                    }
                    // Dense displays retain a pixel envelope, while the recording stays exact.
                    const auto points=line->points();QVERIFY(points.size()<=count);
                    if (convolution) QCOMPARE(points.size(),qsizetype(count));
                    QCOMPARE(points.front().x(),series->time.front());QCOMPARE(points.back().x(),series->time.back());
                    double plottedLow=points.front().y(),plottedHigh=plottedLow,previous=0;
                    for (const auto& point:points) {
                        const int n=int(std::llround(point.x()*rate))-1;QVERIFY(n>=0 && n<count);
                        QCOMPARE(point.x(),series->time[n]);QCOMPARE(point.y(),series->value[n]);
                        QVERIFY(point.x()>previous);previous=point.x();
                        plottedLow=std::min(plottedLow,point.y());plottedHigh=std::max(plottedHigh,point.y());
                    }
                    QCOMPARE(plottedLow,*std::min_element(series->value.cbegin(),series->value.cend()));
                    QCOMPARE(plottedHigh,*std::max_element(series->value.cbegin(),series->value.cend()));
                }
                QCOMPARE(scope->plotView()->xTitle(),QString("model time (s)"));QCOMPARE(scope->plotView()->yTitle(),QString("value (V)"));
                QCOMPARE(scope->plotView()->xMin(),0.);QCOMPARE(scope->plotView()->xMax(),seconds);
                QCheckBox* fitFull=nullptr;
                for (auto* box:scope->findChildren<QCheckBox*>()) if (box->text()=="Fit full run") fitFull=box;
                QVERIFY(fitFull);fitFull->setChecked(false);
                scope->plotView()->setXRange(0,convolution ? .6 : it.key()=="input_scope" ? .25 : 10);
                capture(scope,lab+(edited ? "-edited-" : "-baseline-")+it.key(),true);scope->hide();
            }
            for (auto it=responses.cbegin();it!=responses.cend();++it) {
                auto response=it.value();QVERIFY(response);
                while (response->refreshSource()) {}
                QTRY_VERIFY_WITH_TIMEOUT(response->hasResult() || !response->error().isEmpty(),15000);
                QVERIFY2(response->hasResult(),qPrintable(response->error()));
                QTRY_VERIFY_WITH_TIMEOUT(!response->isPreparingDisplay(),10000);
                const auto channel=it.key()=="low_response" ? std::string("low") : std::string("resonant");
                const auto resultPath=temporary_.filePath(lab+it.key()+(edited ? "-edited" : "-baseline")+".s7analysis");
                response->saveResult(resultPath);const auto result=s7studio::analysis::ResultFile::open(resultPath);
                QCOMPARE(result.kind,QString("frequency_response"));
                QCOMPARE(result.metadata["run_id"].toString(),QString::number(source->runId()));
                QCOMPARE(result.metadata["pulse_index"].toInt(),8);
                QCOMPARE(result.metadata["pulse_height"].toDouble(),1.);QCOMPARE(result.metadata["response_samples"].toInt(),count-8);
                QCOMPARE(result.metadata["input_unit"].toString(),QString("V"));QCOMPARE(result.metadata["output_unit"].toString(),QString("V"));
                QCOMPARE(result.x.size(),std::size_t(2049));QCOMPARE(result.x.front(),0.);QCOMPARE(result.x.back(),rate/2);
                for (std::size_t k=0;k<result.x.size();++k) {
                    QCOMPARE(result.x[k],double(k)/64);QVERIFY(result.valid[k]);
                    const auto expected=s7tests::education::lti_transfer(channel,result.x[k],rate,edited);
                    QVERIFY(std::abs(result.values[k]-expected)<1e-9);
                }
                auto* magnitude=response->findChild<s7studio::viewers::LinePlotView*>("response.magnitude");QVERIFY(magnitude);
                auto* phase=response->findChild<s7studio::viewers::LinePlotView*>("response.phase");QVERIFY(phase);
                auto* unwrap=response->findChild<QCheckBox*>("response.unwrap");QVERIFY(unwrap && unwrap->isChecked());
                auto* reference=response->findChild<QDoubleSpinBox*>("response.reference");QVERIFY(reference);QCOMPARE(reference->value(),1.);
                auto* overlay=response->findChild<QCheckBox*>("response.referenceModel");QVERIFY(overlay && !overlay->isChecked());
                auto checkBode=[&](bool unwrapped,double gainReference) {
                    QTRY_VERIFY_WITH_TIMEOUT(!response->isPreparingDisplay(),10000);
                    QCOMPARE(magnitude->xTitle(),QString("log10(f / 1 Hz)"));QCOMPARE(phase->xTitle(),magnitude->xTitle());
                    QCOMPARE(magnitude->yTitle(),QString("Gain (dB, explicit reference)"));
                    QCOMPARE(phase->yTitle(),unwrapped ? QString("Phase (degrees; unwrapped)") : QString("Phase (degrees; wrapped)"));
                    int magnitudePoints=0,phasePoints=0;
                    for (auto* line:magnitude->series()) {
                        if (line->name()=="Analytical reference") continue;
                        QCOMPARE(line->name(),QString("Response"));
                        for (const auto& point:line->points()) {
                            const double f=std::pow(10.,point.x());
                            const auto expected=s7tests::education::lti_transfer(channel,f,rate,edited);
                            QVERIFY(std::abs(point.y()-20*std::log10(std::abs(expected)/gainReference))<1e-7);++magnitudePoints;
                        }
                    }
                    for (auto* line:phase->series()) {
                        if (line->name()=="Analytical reference") continue;
                        QCOMPARE(line->name(),QString("Response"));
                        for (const auto& point:line->points()) {
                        const double f=std::pow(10.,point.x());
                        const double expected=unwrapped ? s7tests::education::lti_phase(channel,f,rate,edited)
                            : std::arg(s7tests::education::lti_transfer(channel,f,rate,edited))*180/std::acos(-1.);
                        if (unwrapped) QVERIFY2(std::abs(point.y()-expected)<1e-6,
                            qPrintable(QString("%1 phase at %2 Hz: actual %3, expected %4").arg(QString::fromStdString(channel)).arg(f,0,'g',17).arg(point.y(),0,'g',17).arg(expected,0,'g',17)));
                        else {QVERIFY(std::abs(std::remainder(point.y()-expected,360.))<1e-6);QVERIFY(std::abs(point.y())<=180+1e-8);}
                        ++phasePoints;
                        }
                    }
                    QCOMPARE(magnitudePoints,2048);QCOMPARE(phasePoints,2048);
                };
                checkBode(true,1);QVERIFY(!QTest::currentTestFailed());capture(response,lab+(edited ? "-edited-" : "-baseline-")+it.key(),true);
                reference->setValue(2);checkBode(true,2);QVERIFY(!QTest::currentTestFailed());
                reference->setValue(1);unwrap->setChecked(false);checkBode(false,1);QVERIFY(!QTest::currentTestFailed());
                capture(response,lab+(edited ? "-edited-" : "-baseline-")+it.key()+"-wrapped",true);
                unwrap->setChecked(true);
                if (channel=="resonant") {
                    auto* omega=response->findChild<QDoubleSpinBox*>("response.omega");QVERIFY(omega);
                    auto* damping=response->findChild<QDoubleSpinBox*>("response.damping");QVERIFY(damping);
                    auto* gain=response->findChild<QDoubleSpinBox*>("response.modelGain");QVERIFY(gain);
                    overlay->setChecked(true);
                    QVERIFY(omega->isEnabled() && damping->isEnabled() && gain->isEnabled());
                    omega->setValue(4);damping->setValue(edited ? .4 : .2);gain->setValue(1);
                    checkBode(true,1);QVERIFY(!QTest::currentTestFailed());
                    for (auto* plot:{magnitude,phase}) {
                        int checked=0;
                        for (auto* line:plot->series()) if (line->name()=="Analytical reference") {
                            for (const auto& point:line->points()) {
                                const double f=std::pow(10.,point.x());const std::complex<double> s(0,2*std::acos(-1.)*f);
                                const auto continuous=16./(s*s+(edited ? 3.2 : 1.6)*s+16.);
                                const double expected=plot==magnitude ? 20*std::log10(std::abs(continuous)) : std::arg(continuous)*180/std::acos(-1.);
                                QVERIFY(std::abs(point.y()-expected)<1e-7);++checked;
                            }
                        }
                        QCOMPARE(checked,2048);
                    }
                    capture(response,lab+(edited ? "-edited-" : "-baseline-")+it.key()+"-continuous-reference",true);
                }
                response->hide();
            }
        };
        run();QVERIFY(!QTest::currentTestFailed());checkViewers(false);QVERIFY(!QTest::currentTestFailed());
        window_->raise();window_->activateWindow();QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        auto node=scene()->elementNode(convolution ? "weight" : "damping");QVERIFY(node);
        scene()->clearSelection();node->setSelected(true);view->setFocus();
        QVERIFY(modalWorkflow([view]{QTest::keyClick(view->viewport(),Qt::Key_F4);},[&](QDialog* dialog) {
            auto* field=dialog->findChild<QLineEdit*>("control.factor");auto* buttons=dialog->findChild<QDialogButtonBox*>();
            if (!field || !buttons) return false;field->setText(convolution ? "0.75" : "3.2");
            QTest::mouseClick(buttons->button(QDialogButtonBox::Ok),Qt::LeftButton);return true;
        }));
        const auto copy=temporary_.filePath(file+"-edited.s7diagram");QVERIFY(fileAction("action.saveAs",copy));QVERIFY(fileAction("action.open",copy));
        openViewers();run();QVERIFY(!QTest::currentTestFailed());checkViewers(true);QVERIFY(!QTest::currentTestFailed());
    }
    void educationAm() {
        using namespace s7tests::education;
        QVERIFY(fileAction("action.open",QString(S7_GUI_EDUCATION_DIR)+"/SP14-coherent-am/sp14_coherent_am.s7diagram"));openTeachingGuide("SP14","SP14-coherent-am");QVERIFY(!QTest::currentTestFailed());
        const TeachingBindings bindings{{"rf_scope/rf",{"transmit",0,"V"}},{"baseband_scope/target",{"envelope",0,"V"}},
            {"baseband_scope/recovered",{"recovered",0,"V"}},{"mixer_scope/mixed",{"mixed",0,"V"}},
            {"carrier_scope/carrier",{"carrier",0,"1"}},{"carrier_scope/local",{"local",0,"1"}}};
        for(bool edited:{false,true}) {
            const double phase=edited ? std::numbers::pi/3:0;
            if(edited) {editTeachingNumber("local","phase",phase);QVERIFY(!QTest::currentTestFailed());const auto copy=temporary_.filePath("SP14-edited.s7diagram");QVERIFY(fileAction("action.saveAs",copy));QVERIFY(fileAction("action.open",copy));}
            TeachingScopes scopes;openTeachingScopes({"rf_scope","baseband_scope","mixer_scope","carrier_scope"},scopes);
            runTeachingProfile(4,256);QVERIFY(!QTest::currentTestFailed());const auto trace=am_reference(phase);const QString stem=edited ? "SP14-edited":"SP14-baseline";
            checkTeachingCapture(bindings,[&](const std::string& id,std::size_t port,int n) {return trace[std::size_t(n)].at(control_key(id,port));},1024,256,scopes,stem,.25);QVERIFY(!QTest::currentTestFailed());
            auto* runner=window_->findChild<s7studio::LocalSchemaRunner*>();QVERIFY(runner);
            for(const auto& id:QStringList{"rf_scope","baseband_scope","mixer_scope"}) {
                auto* scope=scopes[id].data();QVERIFY(scope);scope->show();
                auto* start=scope->findChild<QDoubleSpinBox*>("scope.analysisStart");auto* end=scope->findChild<QDoubleSpinBox*>("scope.analysisEnd");
                auto* analyze=scope->findChild<QPushButton*>("scope.analyze");auto* tabs=scope->findChild<QTabWidget*>("scope.analysisTabs");
                auto* spectrum=scope->findChild<s7studio::viewers::SpectrumView*>();QVERIFY(start && end && analyze && tabs && spectrum);
                auto* panel=spectrum->controlPanel();auto* window=panel->findChild<QComboBox*>("spectrum.window");auto* quantity=panel->findChild<QComboBox*>("spectrum.quantity");
                auto* scale=panel->findChild<QComboBox*>("spectrum.scale");auto* range=panel->findChild<QComboBox*>("spectrum.frequencyRange");
                auto* all=panel->findChild<QCheckBox*>("spectrum.allInputs");auto* remove=panel->findChild<QCheckBox*>("spectrum.removeMean");
                auto* size=panel->findChild<QComboBox*>("spectrum.size");QVERIFY(window && quantity && scale && range && all && remove && size);
                window->setCurrentIndex(0);scale->setCurrentIndex(0);range->setCurrentIndex(1);all->setChecked(true);remove->setChecked(false);
                start->setValue(2.002);end->setValue(4);analyze->click();tabs->setCurrentIndex(1);size->setCurrentIndex(size->findData(512));
                for(int q=0;q<3;++q) {
                    quantity->setCurrentIndex(q);
                    QTRY_VERIFY_WITH_TIMEOUT(spectrum->result() && spectrum->result()->state==s7studio::analysis::SpectrumResult::State::Ready && spectrum->result()->size==512 && int(spectrum->result()->settings.quantity)==q,10000);
                    const auto& r=*spectrum->result();QCOMPARE(r.runId,runner->recordedSource()->runId());QCOMPARE(r.firstStep,std::int64_t(513));QCOMPARE(r.lastStep,std::int64_t(1024));
                    QCOMPARE(r.sampleRate,256.);QCOMPARE(r.binSpacing,.5);QCOMPARE(r.coherentGain,1.);QVERIFY(r.frame);QCOMPARE(r.frame->steps.size(),qsizetype(512));
                    QCOMPARE(r.traces.size(),std::size_t(id=="baseband_scope" ? 2:1));
                    for(const auto& t:r.traces) {
                        QCOMPARE(t.unit,QString("V"));const auto name=r.frame->channels[qsizetype(t.channel)].name;const auto key=id+"/"+name;QVERIFY(bindings.contains(key));
                        const auto& [element,port,unit]=bindings[key];(void)unit;std::vector<double> values;
                        for(int n=0;n<512;++n) {
                            const auto value=trace[std::size_t(n+512)].at(control_key(element,port));values.push_back(value);
                            QVERIFY(std::abs(r.frame->values[qsizetype(n*r.frame->channels.size()+qsizetype(t.channel))]-value)<1e-10);
                        }
                        const QString plottedUnit=q==0 ? "V":q==1 ? "V²":"V²/Hz";QLineSeries* line=nullptr;
                        for(auto* candidate:spectrum->plotView()->series()) if(candidate->name()==name+" ["+plottedUnit+"]") line=candidate;
                        QVERIFY(line && line->isVisible());QCOMPARE(line->points().size(),qsizetype(257));double integrated=0,meanSquare=0;for(double value:values) meanSquare+=value*value/512;
                        for(std::size_t k=0;k<257;++k) {
                            const auto direct=am_bin(values,k);const double fold=k==0 || k==256 ? 1:2;
                            const auto value=q==0 ? fold*std::abs(direct):fold*std::norm(direct)/(q==2 ? .5:1);
                            QCOMPARE(r.frequencies[k],k*.5);QVERIFY(std::abs(t.values[k]-value)<1e-9);QCOMPARE(line->points()[qsizetype(k)].x(),k*.5);
                            QVERIFY(std::abs(line->points()[qsizetype(k)].y()-value)<1e-9);if(q>0) integrated+=value*(q==2 ? .5:1);
                        }if(q>0) QVERIFY(std::abs(integrated-meanSquare)<1e-10);
                    }
                    QCOMPARE(spectrum->plotView()->xTitle(),QString("Frequency (Hz)"));QCOMPARE(spectrum->plotView()->yTitle(),q==0 ? QString("Peak amplitude (V)"):q==1 ? QString("Power / bin (V²)"):QString("PSD (V²/Hz)"));
                    QCOMPARE(spectrum->plotView()->xMin(),0.);QCOMPARE(spectrum->plotView()->xMax(),128.);
                    if(q!=1) capture(scope,stem+"-"+id+QString("-spectrum-q%1").arg(q),true);
                }
                tabs->setCurrentIndex(0);scope->hide();
            }
        }
    }
    void educationCompensator() {
        using namespace s7tests::education;
        QVERIFY(fileAction("action.open",QString(S7_GUI_EDUCATION_DIR)+"/CT08-lead-lag/ct08_lead_lag.s7diagram"));openTeachingGuide("CT08","CT08-lead-lag");QVERIFY(!QTest::currentTestFailed());
        const TeachingBindings bindings{{"scope/reference",{"reference",0,"1"}},{"scope/P_output",{"base_y",0,"1"}},{"scope/lead_output",{"lead_y",0,"1"}},
            {"command_scope/P_command",{"base",0,"1"}},{"command_scope/lead_command",{"lead",0,"1"}},
            {"pulse_scope/pulse",{"pulse",0,"1"}},{"pulse_scope/open_output",{"open_y",0,"1"}},
            {"response/input",{"pulse",0,"1"}},{"response/output",{"open_y",0,"1"}}};
        for(int variant:{0,1}) {
            if(variant) {editTeachingNumber("zero","value",.2);QVERIFY(!QTest::currentTestFailed());const auto copy=temporary_.filePath("CT08-edited.s7diagram");QVERIFY(fileAction("action.saveAs",copy));QVERIFY(fileAction("action.open",copy));}
            TeachingScopes scopes;openTeachingScopes({"scope","command_scope","pulse_scope"},scopes);
            auto* manager=window_->findChild<s7studio::viewers::ViewerManager*>();QVERIFY(manager);
            auto* response=dynamic_cast<s7studio::viewers::ResponseWindow*>(manager->openObserver("FrequencyResponse","response"));QVERIFY(response);
            runTeachingProfile(64,10);QVERIFY(!QTest::currentTestFailed());const auto trace=compensator_reference(variant);const QString stem=variant ? "CT08-edited":"CT08-baseline";
            checkTeachingCapture(bindings,[&](const std::string& id,std::size_t port,int n) {return trace[std::size_t(n)].at(control_key(id,port));},640,10,scopes,stem,10);QVERIFY(!QTest::currentTestFailed());
            response->show();while(response->refreshSource()) {}
            QTRY_VERIFY_WITH_TIMEOUT(response->hasResult() || !response->error().isEmpty(),10000);QVERIFY2(response->hasResult(),qPrintable(response->error()));QTRY_VERIFY_WITH_TIMEOUT(!response->isPreparingDisplay(),10000);
            auto* reference=response->findChild<QDoubleSpinBox*>("response.reference");QVERIFY(reference);QCOMPARE(reference->value(),1.);
            auto* unwrap=response->findChild<QCheckBox*>("response.unwrap");QVERIFY(unwrap && unwrap->isChecked());
            const auto path=temporary_.filePath(stem+".s7analysis");response->saveResult(path);const auto result=s7studio::analysis::ResultFile::open(path);
            QCOMPARE(result.x.size(),std::size_t(513));QCOMPARE(result.metadata["pulse_index"].toInt(),8);QCOMPARE(result.metadata["response_samples"].toInt(),632);
            QCOMPARE(result.metadata["input_unit"].toString(),QString("1"));QCOMPARE(result.metadata["output_unit"].toString(),QString("1"));
            for(std::size_t k=0;k<513;++k) {QCOMPARE(result.x[k],k*10./1024);QVERIFY(result.valid[k]);QVERIFY(std::abs(result.values[k]-compensator_transfer(result.x[k],variant))<1e-10);}
            auto* magnitude=response->findChild<s7studio::viewers::LinePlotView*>("response.magnitude");auto* phase=response->findChild<s7studio::viewers::LinePlotView*>("response.phase");
            s7studio::viewers::LinePlotView* nyquist=nullptr;for(auto* p:response->findChildren<s7studio::viewers::LinePlotView*>()) if(p->xTitle()=="Re(H)") nyquist=p;
            QVERIFY(magnitude && phase && nyquist);auto* tabs=response->findChild<QTabWidget*>("response.views");QVERIFY(tabs);
            for(int p=0;p<3;++p) {
                auto* plot=p==0 ? magnitude:p==1 ? phase:nyquist;tabs->setCurrentIndex(p==2 ? 1:0);
                QTRY_VERIFY(plot->quickWidget());QTRY_COMPARE(plot->quickWidget()->status(),QQuickWidget::Ready);
                std::size_t count=0;
                for(auto* series:plot->series()) if(series->isVisible()) for(const auto& point:series->points()) {
                    const auto k=p==2 ? count:count+1;QVERIFY(k<513);const auto f=result.x[k],theta=2*std::numbers::pi*f/10;
                    const auto h=compensator_transfer(f,variant);const double a=variant ? .2:.8;
                    const auto degrees=(std::atan2(std::sin(theta),std::cos(theta)-a)-std::atan2(std::sin(theta),std::cos(theta)-.2)-2*std::atan2(std::sin(theta),std::cos(theta)-.9))*180/std::numbers::pi;
                    QVERIFY(std::abs(point.x()-(p==2 ? h.real():std::log10(f)))<1e-9);
                    QVERIFY(std::abs(point.y()-(p==0 ? 20*std::log10(std::abs(h)):p==1 ? degrees:h.imag()))<1e-8);++count;
                }QCOMPARE(count,std::size_t(p==2 ? 513:512));capture(response,stem+(p==2 ? "-nyquist":"-bode"),true);
            }
            response->openResult(path);QTRY_VERIFY_WITH_TIMEOUT(!response->isPreparingDisplay(),10000);const auto copy=temporary_.filePath(stem+"-reopened.s7analysis");response->saveResult(copy);QCOMPARE(s7studio::analysis::ResultFile::open(copy).values,result.values);response->hide();
        }
    }
    void educationLoop_data() {
        QTest::addColumn<bool>("margins");QTest::newRow("CT06")<<false;QTest::newRow("CT07")<<true;
    }
    void educationLoop() {
        QFETCH(bool,margins);using namespace s7tests::education;
        const QString lab=margins ? "CT07":"CT06",file=margins ? "ct07_stability_margins":"ct06_closed_loop_poles",slug=margins ? "CT07-stability-margins":"CT06-closed-loop-poles";
        QVERIFY(fileAction("action.open",QString::fromStdString(s7tests::education_diagram_path(S7_GUI_EDUCATION_DIR, (file+".s7diagram").toStdString()).string())));openTeachingGuide(lab,slug);QVERIFY(!QTest::currentTestFailed());
        TeachingBindings bindings;
        if(margins) bindings={{"scope/reference",{"reference",0,"1"}},{"scope/closed_output",{"closed_y",0,"1"}},
            {"pulse_scope/pulse",{"pulse",0,"1"}},{"pulse_scope/open_output",{"open_y",0,"1"}},
            {"response/input",{"pulse",0,"1"}},{"response/output",{"open_y",0,"1"}}};
        else bindings={{"scope/reference",{"reference",0,"1"}},{"scope/first_state",{"x",0,"1"}},{"scope/output",{"y",0,"1"}},
            {"command_scope/command",{"command",0,"1"}},{"command_scope/error",{"error",0,"1"}}};
        TeachingScopes scopes;QPointer<s7studio::viewers::ResponseWindow> response;
        auto open=[&] {
            openTeachingScopes({"scope",margins ? "pulse_scope":"command_scope"},scopes);
            if(margins) {
                auto* manager=window_->findChild<s7studio::viewers::ViewerManager*>();QVERIFY(manager);
                response=dynamic_cast<s7studio::viewers::ResponseWindow*>(manager->openObserver("FrequencyResponse","response"));QVERIFY(response);
            }
        };
        for(bool edited:{false,true}) {
            if(edited) {
                editTeachingNumber("gain","value",16);QVERIFY(!QTest::currentTestFailed());const auto copy=temporary_.filePath(file+"-edited.s7diagram");
                QVERIFY(fileAction("action.saveAs",copy));QVERIFY(fileAction("action.open",copy));
            }
            open();runTeachingProfile(margins ? 64:32,10);QVERIFY(!QTest::currentTestFailed());
            const double gain=edited ? 16:4;const auto trace=loop_reference(margins,gain);const auto stem=lab+(edited ? "-edited":"-baseline");
            checkTeachingCapture(bindings,[&](const std::string& id,std::size_t port,int n) {return trace[std::size_t(n)].at(control_key(id,port));},int(trace.size()),10,scopes,stem);QVERIFY(!QTest::currentTestFailed());
            if(!margins) continue;
            response->show();while(response->refreshSource()) {}
            QTRY_VERIFY_WITH_TIMEOUT(response->hasResult() || !response->error().isEmpty(),10000);QVERIFY2(response->hasResult(),qPrintable(response->error()));
            QTRY_VERIFY_WITH_TIMEOUT(!response->isPreparingDisplay(),10000);
            auto* reference=response->findChild<QDoubleSpinBox*>("response.reference");QVERIFY(reference);QCOMPARE(reference->value(),1.);
            auto* unwrap=response->findChild<QCheckBox*>("response.unwrap");QVERIFY(unwrap && unwrap->isChecked());
            const auto path=temporary_.filePath(stem+".s7analysis");response->saveResult(path);const auto result=s7studio::analysis::ResultFile::open(path);
            QCOMPARE(result.kind,QString("frequency_response"));QCOMPARE(result.x.size(),std::size_t(513));QCOMPARE(result.x.front(),0.);QCOMPARE(result.x.back(),5.);
            QCOMPARE(result.metadata["pulse_index"].toInt(),8);QCOMPARE(result.metadata["response_samples"].toInt(),632);
            QCOMPARE(result.metadata["input_unit"].toString(),QString("1"));QCOMPARE(result.metadata["output_unit"].toString(),QString("1"));
            for(std::size_t k=0;k<result.x.size();++k) {QCOMPARE(result.x[k],k*10./1024);QVERIFY(result.valid[k]);QVERIFY(std::abs(result.values[k]-loop_transfer(result.x[k],gain))<1e-10);}
            auto* magnitude=response->findChild<s7studio::viewers::LinePlotView*>("response.magnitude");auto* phase=response->findChild<s7studio::viewers::LinePlotView*>("response.phase");
            s7studio::viewers::LinePlotView* nyquist=nullptr;for(auto* plot:response->findChildren<s7studio::viewers::LinePlotView*>()) if(plot->xTitle()=="Re(H)") nyquist=plot;
            QVERIFY(magnitude && phase && nyquist);QCOMPARE(nyquist->yTitle(),QString("Im(H)"));
            auto* tabs=response->findChild<QTabWidget*>("response.views");QVERIFY(tabs);
            for(int which=0;which<3;++which) {
                auto* plot=which==0 ? magnitude:which==1 ? phase:nyquist;tabs->setCurrentIndex(which==2 ? 1:0);
                QTRY_VERIFY(plot->quickWidget());QTRY_COMPARE(plot->quickWidget()->status(),QQuickWidget::Ready);
                std::size_t points=0;
                for(auto* line:plot->series()) if(line->isVisible()) for(const auto& point:line->points()) {
                    const std::size_t k=which==2 ? points:points+1;QVERIFY(k<result.x.size());const auto h=loop_transfer(result.x[k],gain);
                    const auto theta=2*std::numbers::pi*result.x[k]/10;
                    const auto degrees=-2*std::atan2(std::sin(theta),std::cos(theta)-.9)*180/std::numbers::pi;
                    const auto x=which==2 ? h.real():std::log10(result.x[k]);const auto y=which==0 ? 20*std::log10(std::abs(h)):which==1 ? degrees:h.imag();
                    QVERIFY(std::abs(point.x()-x)<1e-9);QVERIFY(std::abs(point.y()-y)<1e-8);++points;
                }
                QCOMPARE(points,std::size_t(which==2 ? 513:512));capture(response,stem+(which==2 ? "-nyquist":"-bode"),true);
            }
            // Inspector must label the actual nearest bin, not the requested continuous crossover.
            auto* frequency=response->findChild<QDoubleSpinBox*>("response.frequency");QVERIFY(frequency);
            frequency->setValue(loop_margins(gain).phaseCrossover);
            QLabel* inspection=nullptr;for(auto* label:response->findChildren<QLabel*>()) if(label->text().contains("| H=(")) inspection=label;
            QVERIFY(inspection);const auto bin=std::size_t(std::llround(frequency->value()*1024/10));
            QTRY_VERIFY(inspection->text().startsWith(QString::number(result.x[bin],'g',9)+" Hz"));
            response->openResult(path);response->show();QTRY_VERIFY_WITH_TIMEOUT(!response->isPreparingDisplay(),10000);
            const auto reopened=temporary_.filePath(stem+"-reopened.s7analysis");response->saveResult(reopened);
            QCOMPARE(s7studio::analysis::ResultFile::open(reopened).values,result.values);response->hide();
        }
    }
    void educationControl_data() {
        QTest::addColumn<bool>("windup");QTest::newRow("CT04")<<false;QTest::newRow("CT05")<<true;
    }
    void educationControl() {
        QFETCH(bool,windup);
        using namespace s7tests::education;
        const QString lab=windup ? "CT05":"CT04",file=windup ? "ct05_actuator_windup":"ct04_controller_comparison";
        const QString slug=windup ? "CT05-actuator-windup":"CT04-controller-comparison";
        const int count=windup ? 1200:1600;const double seconds=windup ? 12:16;
        QVERIFY(fileAction("action.open",QString::fromStdString(s7tests::education_diagram_path(S7_GUI_EDUCATION_DIR, (file+".s7diagram").toStdString()).string())));
        auto* root=editor();auto* view=root->findChild<QGraphicsView*>();QVERIFY(view);
        const auto frames=scene()->textFrames();QCOMPARE(frames.size(),std::size_t(1));
        auto frame=frames.front();QSet<QString> links;QPoint guide(-1,-1);
        for(int y=8;y<frame->height()-8;y+=3) for(int x=10;x<frame->width()-10;x+=3) {
            const auto url=frame->linkAt(QPointF(x,y));if(!url.isEmpty()) links.insert(url.toString());
            if(url.path().contains("/labs/") && guide.x()<0) guide=view->mapFromScene(frame->mapToScene(QPointF(x+2,y+2)));
        }
        QCOMPARE(links.size(),qsizetype(3));QVERIFY(view->viewport()->rect().contains(guide));
        QTest::mouseClick(view->viewport(),Qt::LeftButton,{},guide);
        auto* help=window_->findChild<QDialog*>("dialog.help");QVERIFY(help && help->isVisible());
        auto* browser=help->findChild<QTextBrowser*>("help.browser");QVERIFY(browser && browser->source().path().contains(slug));
        QVERIFY(browser->toPlainText().contains("Predict"));capture(help,lab+"-student-guide",true);help->close();
        capture(window_.get(),lab+"-diagram",true);
        using Binding=std::pair<std::string,std::size_t>;QMap<QString,Binding> bindings;
        if(windup) bindings={{"scope/reference",{"reference",0}}, {"scope/aw_output",{"aw_y",0}}, {"scope/free_output",{"free_y",0}},
            {"actuator_scope/aw_control",{"aw",0}}, {"actuator_scope/free_control",{"free",0}},
            {"raw_scope/aw_unlimited",{"aw",1}}, {"raw_scope/free_unlimited",{"free",1}},
            {"state_scope/aw_integral",{"aw",2}}, {"state_scope/free_integral",{"free",2}}};
        else {
            bindings.insert("scope/reference",{"reference_step",0});
            for(const std::string mode:{"p","pi","pid"}) {
                const auto m=QString::fromStdString(mode);bindings.insert("scope/"+m+"_output",{mode+"_y",0});
                bindings.insert("error_scope/"+m+"_error",{mode+"_error",0});
                bindings.insert("actuator_scope/"+m+"_control",{mode=="p" ? "p_limit":mode,0});
            }
        }
        QMap<QString,QPointer<s7studio::ui::ScopeViewWindow>> scopes;
        auto openScopes=[&] {
            scopes.clear();auto* manager=window_->findChild<s7studio::viewers::ViewerManager*>();QVERIFY(manager);
            for(const auto& fullName:bindings.keys()) {
                const auto id=fullName.section('/',0,0);if(scopes.contains(id)) continue;
                auto* scope=dynamic_cast<s7studio::ui::ScopeViewWindow*>(manager->openObserver("Scope",id));QVERIFY(scope);scopes[id]=scope;
            }
        };
        auto* runner=window_->findChild<s7studio::LocalSchemaRunner*>();QVERIFY(runner);QSignalSpy complete(runner,&s7studio::LocalSchemaRunner::runCompleted);
        auto run=[&] {
            complete.clear();QVERIFY(configureAndRun([&](QDialog* dialog) {
                auto* duration=dialog->findChild<QDoubleSpinBox*>("run.duration");auto* frequency=dialog->findChild<QDoubleSpinBox*>("run.frequency");
                auto* buttons=dialog->findChild<QDialogButtonBox*>();if(!duration || !frequency || !buttons || duration->value()!=seconds || frequency->value()!=100) return false;
                QTest::mouseClick(buttons->button(QDialogButtonBox::Ok),Qt::LeftButton);return true;
            }));
            QTRY_VERIFY_WITH_TIMEOUT(!complete.empty(),10000);QVERIFY2(complete.last()[0].toBool(),qPrintable(complete.last()[1].toString()));
            QCOMPARE(runner->completedTicks(),long(count));
        };
        auto check=[&](bool edited) {
            const auto expected=control_reference(windup,edited);
            const auto source=runner->recordedSource();QVERIFY(source && source->status().finished && !source->status().incomplete());
            const auto config=runner->activeConfiguration();QVERIFY(config);QCOMPARE(config->probes.size(),std::size_t(bindings.size()));
            for(const auto& probe:config->probes) {
                const auto name=QString::fromStdString(probe.name);QVERIFY(bindings.contains(name));
                QCOMPARE(probe.element,bindings[name].first);QCOMPARE(probe.port,bindings[name].second);QCOMPARE(probe.unit,std::string("1"));
            }
            const auto channels=source->channels();QCOMPARE(channels.size(),bindings.size());
            QMap<s7studio::observation::ChannelId,int> counts;std::uint64_t cursor=0;
            while(true) {
                const auto page=source->read(cursor,4096);QVERIFY(page.error.isEmpty());if(page.samples.isEmpty()) break;
                for(const auto& sample:page.samples) {
                    QString name;for(const auto& c:channels) if(c.id==sample.channel) {name=c.name;}
                    QVERIFY(bindings.contains(name));const auto binding=bindings[name];
                    QCOMPARE(sample.step,qint64(++counts[sample.channel]));QCOMPARE(sample.timeSeconds,sample.step/100.);
                    const auto value=expected[std::size_t(sample.step-1)].at(control_key(binding.first,binding.second));
                    QVERIFY(std::abs(sample.value-value)<1e-10*std::max(1.,std::abs(value)));
                }
                QVERIFY(page.next>cursor);cursor=page.next;
            }
            QCOMPARE(counts.size(),channels.size());for(auto n:counts) QCOMPARE(n,count);
            for(auto it=scopes.cbegin();it!=scopes.cend();++it) {
                auto* scope=it.value().data();QVERIFY(scope);scope->show();scope->resize(1100,750);
                QTRY_VERIFY(scope->source() && scope->source()->status().finished);while(scope->refreshSource()) {}
                int expectedChannels=0;for(const auto& key:bindings.keys()) expectedChannels+=key.startsWith(it.key()+"/");
                QTRY_COMPARE(scope->recording().series().size(),qsizetype(expectedChannels));
                for(auto s=scope->recording().series().cbegin();s!=scope->recording().series().cend();++s) {
                    QVERIFY(!s->isComparison());QCOMPARE(s->receivedSamples,std::uint64_t(count));QCOMPARE(s->channelUnit,QString("1"));
                    const auto binding=bindings[it.key()+"/"+s->channelName];
                    QCOMPARE(s->time.size(),qsizetype(count));QCOMPARE(s->value.size(),qsizetype(count));
                    for(int n=0;n<count;++n) {
                        QCOMPARE(s->time[n],(n+1)/100.);const auto value=expected[std::size_t(n)].at(control_key(binding.first,binding.second));
                        QVERIFY(std::abs(s->value[n]-value)<1e-10*std::max(1.,std::abs(value)));
                    }
                    auto* line=scope->plottedSeries(s.key());QVERIFY(line);QTRY_VERIFY(!line->points().empty());QTRY_COMPARE(line->points().back().x(),seconds);
                    QCOMPARE(line->name(),s->displayName());QVERIFY(line->isVisible());const auto points=line->points();
                    QCOMPARE(points.front().x(),.01);QVERIFY(points.size()<=count);double previous=0,low=points.front().y(),high=low;
                    for(const auto& point:points) {
                        const auto n=int(std::llround(point.x()*100))-1;QVERIFY(n>=0 && n<count);QVERIFY(point.x()>previous);previous=point.x();
                        QCOMPARE(point.x(),s->time[n]);QCOMPARE(point.y(),s->value[n]);low=std::min(low,point.y());high=std::max(high,point.y());
                    }
                    QCOMPARE(low,*std::min_element(s->value.cbegin(),s->value.cend()));QCOMPARE(high,*std::max_element(s->value.cbegin(),s->value.cend()));
                }
                QCOMPARE(scope->plotView()->xTitle(),QString("model time (s)"));QCOMPARE(scope->plotView()->yTitle(),QString("value (1)"));
                QCOMPARE(scope->plotView()->xMin(),0.);QCOMPARE(scope->plotView()->xMax(),seconds);
                capture(scope,lab+(edited ? "-edited-":"-baseline-")+it.key(),true);scope->hide();
            }
        };
        openScopes();run();check(false);QVERIFY(!QTest::currentTestFailed());
        window_->raise();window_->activateWindow();QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        s7studio::diagram::DiagramEditor* edit=root;
        if(windup) {
            // Exercise the same double-click instance navigation as the guide.
            QVERIFY(QMetaObject::invokeMethod(root,"elementNodeDoubleClicked",Qt::DirectConnection,Q_ARG(QString,"aw"),Q_ARG(QString,"PIController"),Q_ARG(int,1)));
            auto* tabs=window_->findChild<s7studio::SchemaTabs*>();QVERIFY(tabs);edit=tabs->activeEditor();QVERIFY(edit && edit!=root);
        }
        auto node=edit->scene()->elementNode(windup ? "i_rate":"kd");QVERIFY(node);edit->showItem(node.get());
        auto* canvas=edit->findChild<QGraphicsView*>();QVERIFY(canvas);canvas->setFocus();
        QVERIFY(modalWorkflow([&] {QTest::keyClick(canvas->viewport(),Qt::Key_F4);},[&](QDialog* dialog) {
            auto* field=dialog->findChild<QLineEdit*>(windup ? "control.weights":"control.value");auto* buttons=dialog->findChild<QDialogButtonBox*>();
            if(!field || !buttons) return false;field->setText(windup ? "[1,0]":"0");QTest::mouseClick(buttons->button(QDialogButtonBox::Ok),Qt::LeftButton);return true;
        }));
        if(windup) {
            capture(window_.get(),lab+"-nested-edit",true);bool rootFound=false;
            for(auto* tabs:window_->findChildren<QTabWidget*>()) if(tabs->indexOf(root)>=0) {tabs->setCurrentWidget(root);rootFound=true;break;}
            QVERIFY(rootFound);
        }
        const auto copy=temporary_.filePath(file+"-edited.s7diagram");QVERIFY(fileAction("action.saveAs",copy));QVERIFY(fileAction("action.open",copy));
        openScopes();run();check(true);
    }
    void hiddenPlotReplacementClearsOldCurves() {
        s7studio::viewers::LinePlotView plot;plot.resize(640,400);
        plot.setXRange(0,1);plot.setYRange(0,1);
        auto* old=plot.addSeries("old",{QColor("#d62728"),3,false});
        s7studio::viewers::LinePlotView::setPoints(old,{{0,.8},{1,.8}});plot.show();
        QTRY_VERIFY(plot.quickWidget());QTRY_COMPARE(plot.quickWidget()->status(),QQuickWidget::Ready);
        auto* graph=plot.quickWidget()->rootObject()->findChild<QQuickItem*>("viewer.graphs");QVERIFY(graph);
        auto colorCounts=[&] {
            const auto image=plot.quickWidget()->grabFramebuffer();std::array<int,2> count{};
            const auto area=graph->mapRectToScene(graph->property("plotArea").toRectF());
            const double dpr=image.devicePixelRatio();
            const auto clipped=QRectF(area.topLeft()*dpr,area.size()*dpr).toAlignedRect().intersected(image.rect());
            // Font subpixel antialiasing can create red/blue label pixels.
            // Only data inside the graph's current plot area counts.
            for(int y=clipped.top();y<=clipped.bottom();++y) for(int x=clipped.left();x<=clipped.right();++x) {
                const auto c=image.pixelColor(x,y);
                count[0]+=c.red()>150 && c.green()<100 && c.blue()<100;
                count[1]+=c.blue()>150 && c.red()<100 && c.green()<140;
            }return count;
        };
        QTRY_VERIFY(colorCounts()[0]>50);
        plot.hide();plot.clearSeries();
        auto* current=plot.addSeries("current",{QColor("#1565c0"),3,false});
        s7studio::viewers::LinePlotView::setPoints(current,{{0,.2},{1,.2}});plot.show();
        QTRY_VERIFY(colorCounts()[1]>50);capture(&plot,"hidden-plot-replacement",true);QTRY_COMPARE(colorCounts()[0],0);
        QCOMPARE(plot.series().size(),qsizetype(1));
    }
    void educationStft() {
        using namespace s7tests::education;
        QVERIFY(fileAction("action.open",QString(S7_GUI_EDUCATION_DIR)+"/SP11-short-time-fourier/sp11_short_time_fourier.s7diagram"));
        auto* view=editor()->findChild<QGraphicsView*>();QVERIFY(view);
        const auto frames=scene()->textFrames();QCOMPARE(frames.size(),std::size_t(1));
        const auto frame=frames.front();QPoint guidePoint(-1,-1);QSet<QString> links;
        for(int y=8;y<frame->height()-8;y+=3) for(int x=10;x<frame->width()-10;x+=3) {
            const auto url=frame->linkAt(QPointF(x,y));if(!url.isEmpty()) links.insert(url.toString());
            if(url.path().contains("/labs/") && guidePoint.x()<0) guidePoint=view->mapFromScene(frame->mapToScene(QPointF(x+2,y+2)));
        }
        QCOMPARE(links.size(),qsizetype(3));QVERIFY(view->viewport()->rect().contains(guidePoint));
        QTest::mouseClick(view->viewport(),Qt::LeftButton,{},guidePoint);
        auto* help=window_->findChild<QDialog*>("dialog.help");QVERIFY(help && help->isVisible());
        auto* browser=help->findChild<QTextBrowser*>("help.browser");QVERIFY(browser && browser->source().path().contains("SP11-short-time-fourier"));
        QVERIFY(browser->toPlainText().contains("Predict"));capture(help,"SP11-student-guide",true);help->close();
        capture(window_.get(),"SP11-diagram",true);
        QPointer<s7studio::ui::ScopeViewWindow> scope;
        QMap<QString,QPointer<s7studio::viewers::TimeFrequencyWindow>> maps;
        auto openViewers=[&] {
            auto* manager=window_->findChild<s7studio::viewers::ViewerManager*>();QVERIFY(manager);maps.clear();
            scope=dynamic_cast<s7studio::ui::ScopeViewWindow*>(manager->openObserver("Scope","scope"));QVERIFY(scope);
            for(const auto& id:{QString("burst_map"),QString("map")}) {
                auto* map=dynamic_cast<s7studio::viewers::TimeFrequencyWindow*>(manager->openObserver("TimeFrequency",id));QVERIFY(map);maps[id]=map;
            }
        };
        openViewers();auto* runner=window_->findChild<s7studio::LocalSchemaRunner*>();QVERIFY(runner);
        QSignalSpy completed(runner,&s7studio::LocalSchemaRunner::runCompleted);
        auto run=[&] {
            completed.clear();QVERIFY(configureAndRun([](QDialog* dialog) {
                auto* rate=dialog->findChild<QDoubleSpinBox*>("run.frequency");auto* duration=dialog->findChild<QDoubleSpinBox*>("run.duration");
                auto* buttons=dialog->findChild<QDialogButtonBox*>();if(!rate || !duration || !buttons || rate->value()!=128 || duration->value()!=4) return false;
                buttons->button(QDialogButtonBox::Ok)->click();return true;
            }));
            QTRY_VERIFY_WITH_TIMEOUT(!completed.isEmpty(),10000);QVERIFY2(completed.last()[0].toBool(),qPrintable(completed.last()[1].toString()));
        };
        auto check=[&](bool edited) {
            const auto source=runner->recordedSource();QVERIFY(source && source->status().finished && !source->status().incomplete());
            const auto config=runner->activeConfiguration();QVERIFY(config);QCOMPARE(config->dt,1./128);QCOMPARE(runner->completedTicks(),512L);
            const QMap<QString,QString> binding{{"scope/burst","burst"},{"scope/chirp","chirp"},{"scope/mixture","mixture"},
                                               {"burst_map/in","burst"},{"map/in","mixture"}};
            for(auto it=binding.cbegin();it!=binding.cend();++it) {
                bool found=false;for(const auto& p:config->probes) if(QString::fromStdString(p.name)==it.key()) {
                    QCOMPARE(QString::fromStdString(p.element),it.value());found=true;
                }QVERIFY(found);
            }
            const auto channels=source->channels();QCOMPARE(channels.size(),qsizetype(5));
            const auto page=source->read(0,4096);QVERIFY(page.error.isEmpty());QCOMPARE(page.samples.size(),qsizetype(2560));
            QMap<s7studio::observation::ChannelId,int> count;
            for(const auto& sample:page.samples) {
                QCOMPARE(sample.step,qint64(++count[sample.channel]));QCOMPARE(sample.timeSeconds,sample.step/128.);
                QString name;for(const auto& c:channels) if(c.id==sample.channel) name=c.name;
                QVERIFY(binding.contains(name));QVERIFY(std::abs(sample.value-stft_signal(binding[name].toStdString(),int(sample.step)-1,edited))<1e-10);
            }
            QCOMPARE(count.size(),qsizetype(5));for(auto n:count) QCOMPARE(n,512);
            QTRY_VERIFY(scope->source() && scope->source()->status().finished);while(scope->refreshSource()) {}
            QCOMPARE(scope->recording().series().size(),qsizetype(3));
            for(auto it=scope->recording().series().cbegin();it!=scope->recording().series().cend();++it) {
                QCOMPARE(it->receivedSamples,std::uint64_t(512));QCOMPARE(it->channelUnit,QString("V"));
                auto* line=scope->plottedSeries(it.key());QVERIFY(line);QTRY_COMPARE(line->points().size(),qsizetype(512));
                QCOMPARE(line->name(),it->displayName());
                for(int n=0;n<512;++n) {
                    QCOMPARE(line->points()[n].x(),(n+1)/128.);QCOMPARE(line->points()[n].y(),it->value[n]);
                    QVERIFY(std::abs(it->value[n]-stft_signal(it->channelName.toStdString(),n,edited))<1e-10);
                }
            }
            QCOMPARE(scope->plotView()->xTitle(),QString("model time (s)"));QCOMPARE(scope->plotView()->yTitle(),QString("value (V)"));
            capture(scope,QString("SP11-")+(edited ? "edited" : "baseline")+"-time",true);scope->hide();
            const boost::json::value schema=window_->currentDocument().at("schema");
            for(auto it=maps.cbegin();it!=maps.cend();++it) {
                auto map=it.value();QVERIFY(map);map->show();map->raise();while(map->refreshSource()) {}
                QTRY_VERIFY_WITH_TIMEOUT(map->hasResult() || !map->error().isEmpty(),15000);QVERIFY2(map->hasResult(),qPrintable(map->error()));
                auto* fft=map->findChild<QComboBox*>("timeFrequency.fftSize");auto* hop=map->findChild<QSpinBox*>("timeFrequency.hopSize");
                auto* quantity=map->findChild<QComboBox*>("timeFrequency.quantity");auto* tabs=map->findChild<QTabWidget*>("timeFrequency.views");
                auto* row=map->findChild<QSpinBox*>("timeFrequency.row");auto* column=map->findChild<QSpinBox*>("timeFrequency.column");
                auto* band=map->findChild<QDoubleSpinBox*>("timeFrequency.displayMaximum");
                auto* plot=map->findChild<s7studio::viewers::SurfacePlotView*>();
                auto* slice=map->findChild<s7studio::viewers::LinePlotView*>("timeFrequency.frequencySlice");
                auto* trace=map->findChild<s7studio::viewers::LinePlotView*>("timeFrequency.inputTrace");
                QVERIFY(fft && hop && quantity && tabs && row && column && band && plot && slice && trace);band->setValue(64);
                std::vector<double> input;for(int n=0;n<512;++n) input.push_back(stft_signal(it.key()=="map" ? "mixture" : "burst",n,edited));
                for(const auto [n,h]:std::array<std::pair<int,int>,3>{{{64,32},{128,64},{64,16}}}) {
                    fft->setCurrentIndex(fft->findData(n));hop->setValue(h);
                    QTRY_VERIFY_WITH_TIMEOUT(map->hasResult() && map->result()->metadata["window_size"].toInt()==n &&
                        map->result()->metadata["hop_size"].toInt()==h && !map->isPreparingDisplay(),15000);
                    QVERIFY2(map->error().isEmpty(),qPrintable(map->error()));const auto& result=*map->result();
                    QCOMPARE(result.metadata["run_id"].toString(),QString::number(source->runId()));QCOMPARE(result.metadata["unit"].toString(),QString("V"));
                    QCOMPARE(result.metadata["first_step"].toString(),QString("1"));QCOMPARE(result.metadata["last_step"].toString(),QString("512"));
                    QVERIFY(result.metadata["boundary"].toString().contains("full windows only"));
                    QCOMPARE(result.metadata["rate_hz"].toDouble(),128.);QCOMPARE(result.metadata["origin_time"].toDouble(),1./128);
                    QCOMPARE(result.input.size(),std::size_t(512));for(int i=0;i<512;++i) QVERIFY(std::abs(result.input[std::size_t(i)]-input[std::size_t(i)])<1e-10);
                    const auto expected=stft_reference(input,std::size_t(n),std::size_t(h));QVERIFY(result.x==expected.times && result.y==expected.frequencies);
                    QCOMPARE(result.values.size(),expected.coefficients.size());
                    for(std::size_t i=0;i<result.values.size();++i) {QVERIFY(result.valid[i]);QVERIFY(std::abs(result.values[i]-expected.coefficients[i])<1e-9);}
                    column->setValue(128/h);row->setValue(32*n/128);
                    for(int q=0;q<5;++q) {
                        tabs->setCurrentIndex(0);quantity->setCurrentIndex(q);
                        QTRY_VERIFY_WITH_TIMEOUT(!map->isPreparingDisplay() && !plot->isPreparing(),10000);
                        const auto grid=plot->displayedGrid();QVERIFY(grid);QVERIFY(grid->x==expected.times && grid->y==expected.frequencies);
                        QCOMPARE(grid->values.size(),expected.coefficients.size());
                        const QString unit=q==2 ? "rad" : q==4 ? "V²/Hz" : q==0 ? "V" : "V²";
                        const auto label=quantity->currentText()+" ("+unit+")";
                        bool unitLabel=false;for(const auto& l:plot->bridge()->labels()) if(l.toMap()["text"].toString()==label) unitLabel=true;QVERIFY(unitLabel);
                        for(std::size_t k=0;k<expected.frequencies.size();++k) for(std::size_t t=0;t<expected.times.size();++t) {
                            const auto i=k*expected.times.size()+t;const auto c=expected.coefficients[i];
                            const bool valid=q!=2 || std::abs(c)>1e-12;QCOMPARE(bool(grid->present[i]),valid);
                            if(!valid) continue;
                            const auto value=stft_quantity(c,k,std::size_t(n),q);
                            const auto error=q==2 ? std::remainder(grid->values[i].real()-value,2*std::numbers::pi) : grid->values[i].real()-value;
                            QVERIFY(std::abs(error)<(q==2 ? 1e-6 : 1e-9));
                        }
                        if(!edited && it.key()=="burst_map" && n==64 && h==32 && q==2) {
                            // Use column 3's center on the full four-second model axis.
                            // Check the coordinate-rasterized color
                            // and cursor agree, rather than trusting matrix indices.
                            auto* heat=map->findChild<QWidget*>("surface.heatmap");QVERIFY(heat);
                            map->raise();map->activateWindow();QVERIFY(QTest::qWaitForWindowActive(map));
                            QPoint position;
                            QVERIFY(hoverUntil(heat,[&] {
                                const auto area=QRectF(heat->rect()).adjusted(62,16,-18,-52);
                                const auto duration = double(input.size()) / 128.;
                                position=QPointF(area.left()+expected.times.at(3)/duration*area.width(),area.bottom()-area.height()*4/64).toPoint();
                                return position;
                            },[&] {return column->value()==3 && row->value()==2;}));
                            const auto image=heat->grab().toImage();const auto color=image.pixelColor((position.x())*image.devicePixelRatio(),(position.y()+3)*image.devicePixelRatio());
                            QVERIFY(std::max({color.red(),color.green(),color.blue()})-std::min({color.red(),color.green(),color.blue()})>80);
                            column->setValue(128/h);row->setValue(32*n/128);
                        }
                        tabs->setCurrentIndex(2);QTRY_VERIFY_WITH_TIMEOUT(!map->isPreparingDisplay(),10000);
                        QCOMPARE(slice->xTitle(),QString("Frequency (Hz)"));QCOMPARE(slice->yTitle(),label);
                        int points=0;for(auto* line:slice->series()) for(const auto& p:line->points()) {
                            const auto k=std::size_t(std::llround(p.x()*n/128));QCOMPARE(p.x(),expected.frequencies[k]);
                            const auto c=expected.coefficients[k*expected.times.size()+std::size_t(column->value())];
                            QVERIFY(q!=2 || std::abs(c)>1e-12);const auto value=stft_quantity(c,k,std::size_t(n),q);
                            const auto error=q==2 ? std::remainder(p.y()-value,2*std::numbers::pi) : p.y()-value;
                            QVERIFY(std::abs(error)<(q==2 ? 1e-6 : 1e-9));++points;
                        }
                        int expectedPoints=0;for(std::size_t k=0;k<expected.frequencies.size();++k)
                            if(q!=2 || std::abs(expected.coefficients[k*expected.times.size()+std::size_t(column->value())])>1e-12) ++expectedPoints;
                        QCOMPARE(points,expectedPoints);
                        if(!edited && it.key()=="map" && n==64 && h==32 && q==4) {
                            // Compare actual rendered strokes with the independent
                            // PSD polyline. Model points alone cannot catch retired
                            // phase/magnitude geometry remaining in Qt Graphs.
                            auto* quick=slice->quickWidget();QVERIFY(quick);QTRY_COMPARE(quick->status(),QQuickWidget::Ready);
                            auto* graph=quick->rootObject()->findChild<QQuickItem*>("viewer.graphs");QVERIFY(graph);
                            double worstPixel=0;
                            auto pixelsMatch=[&] {
                                const auto area=graph->property("plotArea").toRectF();if(area.width()<100 || area.height()<100) return false;
                                const auto image=quick->grabFramebuffer();const double dpr=image.devicePixelRatio();
                                QList<QPointF> curve;
                                for(std::size_t k=0;k<expected.frequencies.size();++k) {
                                    const auto value=stft_quantity(expected.coefficients[k*expected.times.size()+std::size_t(column->value())],k,std::size_t(n),4);
                                    curve.append(graph->mapToScene(QPointF(area.left()+(expected.frequencies[k]-slice->xMin())/(slice->xMax()-slice->xMin())*area.width(),
                                        area.top()+(slice->yMax()-value)/(slice->yMax()-slice->yMin())*area.height()))*dpr);
                                }
                                const auto visible=graph->mapRectToScene(area).toAlignedRect();int blue=0;worstPixel=0;
                                const auto clipped=QRect(int(visible.x()*dpr),int(visible.y()*dpr),int(visible.width()*dpr),int(visible.height()*dpr)).intersected(image.rect());
                                for(int y=clipped.top();y<=clipped.bottom();++y) for(int x=clipped.left();x<=clipped.right();++x) {
                                    const auto color=image.pixelColor(x,y);if(!(color.blue()>150 && color.red()<100 && color.green()<160)) continue;
                                    ++blue;double nearest=1e9;
                                    for(int j=1;j<curve.size();++j) {
                                        const auto a=curve[j-1],delta=curve[j]-a;const double length=delta.x()*delta.x()+delta.y()*delta.y();
                                        const double u=length ? std::clamp(((x-a.x())*delta.x()+(y-a.y())*delta.y())/length,0.,1.) : 0;
                                        nearest=std::min(nearest,std::hypot(x-a.x()-u*delta.x(),y-a.y()-u*delta.y()));
                                    }worstPixel=std::max(worstPixel,nearest);
                                }
                                return blue>50 && worstPixel<3;
                            };
                            QTRY_VERIFY_WITH_TIMEOUT(pixelsMatch(),5000);QVERIFY2(worstPixel<3,qPrintable(QString("Unexpected stale stroke, %1 px from independent PSD").arg(worstPixel)));
                            capture(map,"SP11-baseline-map-slice-PSD",true);
                        }
                        tabs->setCurrentIndex(0);QTRY_VERIFY_WITH_TIMEOUT(!plot->isPreparing(),10000);
                        if(q==0 || (n==64 && h==32 && (q==2 || q==4)))
                            capture(map,QString("SP11-")+(edited ? "edited-" : "baseline-")+it.key()+QString("-N%1-H%2-q%3").arg(n).arg(h).arg(q),true);
                    }
                    QCOMPARE(trace->xTitle(),QString("Model time (s)"));QCOMPARE(trace->yTitle(),QString("Input (V)"));
                    int tracePoints=0;for(auto* line:trace->series()) for(const auto& p:line->points()) {
                        const auto index=std::size_t(std::llround(p.x()*128))-1;QVERIFY(index<512);QCOMPARE(p.x(),(index+1)/128.);
                        QVERIFY(std::abs(p.y()-input[index])<1e-10);++tracePoints;
                    }QCOMPARE(tracePoints,512);
                }
                const auto path=temporary_.filePath(QString("SP11-")+it.key()+ (edited ? "-edited" : "-baseline")+".s7analysis");
                map->saveResult(path);const auto saved=*map->result();hop->setValue(32);map->openResult(path);
                QTRY_VERIFY_WITH_TIMEOUT(!map->isPreparingDisplay(),10000);QCOMPARE(hop->value(),16);QVERIFY(map->result()->values==saved.values);
                for(int fault=0;fault<5;++fault) {
                    auto bad=saved;if(fault==0) bad.metadata["hop_size"]=0;
                    if(fault==1) bad.metadata["hop_size"]=65;
                    if(fault==2) bad.x[0]+=.001;
                    if(fault==3) bad.y[1]+=.125;
                    if(fault==4) bad.input.pop_back();
                    const auto badPath=temporary_.filePath(QString("SP11-invalid-%1.s7analysis").arg(fault));bad.save(badPath);
                    QVERIFY_EXCEPTION_THROWN(map->openResult(badPath),std::invalid_argument);QVERIFY(map->result()->values==saved.values);QCOMPARE(hop->value(),16);
                }
                map->hide();
            }
            QVERIFY(window_->currentDocument().at("schema")==schema);
        };
        run();QVERIFY(!QTest::currentTestFailed());check(false);QVERIFY(!QTest::currentTestFailed());
        window_->raise();window_->activateWindow();QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        auto node=scene()->elementNode("stop");QVERIFY(node);scene()->clearSelection();node->setSelected(true);view->setFocus();
        QVERIFY(modalWorkflow([view]{QTest::keyClick(view->viewport(),Qt::Key_F4);},[](QDialog* dialog) {
            auto* field=dialog->findChild<QLineEdit*>("control.start_time");auto* buttons=dialog->findChild<QDialogButtonBox*>();if(!field || !buttons) return false;
            field->setText("1.5");buttons->button(QDialogButtonBox::Ok)->click();return true;
        }));
        const auto copy=temporary_.filePath("sp11-edited.s7diagram");QVERIFY(fileAction("action.saveAs",copy));QVERIFY(fileAction("action.open",copy));
        openViewers();run();QVERIFY(!QTest::currentTestFailed());check(true);QVERIFY(!QTest::currentTestFailed());
    }
    void finishedAnalysisFramesStopWaiting() {
        s7studio::viewers::SpectrumView spectrum;
        spectrum.resize(900,500);spectrum.show();
        auto frame=std::make_shared<s7studio::observation::LiveFrame>();
        frame->runId=42;frame->generation=1;frame->rateNumerator=8;frame->rateDenominator=1;frame->dt=.125;
        frame->channels={{"finite input","V","f64"}};frame->received=8;frame->capacity=8;
        for(int i=1;i<=8;++i) {frame->steps.push_back(i);frame->times.push_back(i/8.);frame->values.push_back(1);}
        spectrum.setAnalysisSize(16);spectrum.setFrame(frame);
        QTRY_VERIFY(spectrum.result() && spectrum.result()->state==s7studio::analysis::SpectrumResult::State::Filling);
        auto finished=std::make_shared<s7studio::observation::LiveFrame>(*frame);finished->finished=true;
        spectrum.setFrame(finished);
        QTRY_VERIFY(spectrum.result() && spectrum.result()->state==s7studio::analysis::SpectrumResult::State::Unavailable);
        QVERIFY(spectrum.result()->message.contains("Run finished"));QVERIFY(spectrum.plotView()->series().front()->points().isEmpty());
        spectrum.setAnalysisSize(8);
        QTRY_VERIFY(spectrum.result() && spectrum.result()->state==s7studio::analysis::SpectrumResult::State::Ready && spectrum.result()->size==8);
        QVERIFY(spectrum.result()->frame->finished);QCOMPARE(spectrum.result()->runId,std::uint64_t(42));
        QCOMPARE(spectrum.result()->firstStep,std::int64_t(1));QCOMPARE(spectrum.result()->lastStep,std::int64_t(8));
        QVERIFY(std::abs(spectrum.result()->values[0]-1)<1e-12);
        s7studio::viewers::PairAnalysisView correlation(s7studio::analysis::PairKind::Correlation);
        correlation.resize(900,500);correlation.show();
        auto pair=std::make_shared<s7studio::observation::LiveFrame>();
        pair->runId=43;pair->generation=1;pair->rateNumerator=128;pair->rateDenominator=1;pair->dt=1./128;
        pair->channels={{"A","V","f64"},{"B","V","f64"}};pair->received=64;pair->capacity=64;
        for(int i=1;i<=64;++i) {pair->steps.push_back(i);pair->times.push_back(i/128.);pair->values.push_back(i);pair->values.push_back(2*i+1);}
        correlation.setAnalysisSize(128);correlation.setFrame(pair);
        QTRY_VERIFY(correlation.result() && correlation.result()->state==s7studio::analysis::PairResult::State::Filling);
        auto pairFinished=std::make_shared<s7studio::observation::LiveFrame>(*pair);pairFinished->finished=true;
        correlation.setFrame(pairFinished);
        QTRY_VERIFY(correlation.result() && correlation.result()->state==s7studio::analysis::PairResult::State::Unavailable);
        QVERIFY(correlation.result()->message.contains("Run finished"));QVERIFY(correlation.plotView()->series().front()->points().isEmpty());
        correlation.setAnalysisSize(64);
        QTRY_VERIFY(correlation.result() && correlation.result()->state==s7studio::analysis::PairResult::State::Ready);
        QCOMPARE(correlation.result()->runId,std::uint64_t(43));QVERIFY(correlation.result()->frame->finished);
    }
    void educationConvolution() {
        QVERIFY(fileAction("action.open",QString(S7_GUI_EDUCATION_DIR)+"/SP10-circular-convolution/sp10_circular_convolution.s7diagram"));
        auto* view=editor()->findChild<QGraphicsView*>();QVERIFY(view);
        const auto frames=scene()->textFrames();QCOMPARE(frames.size(),std::size_t(1));
        const auto frame=frames.front();QPoint guidePoint(-1,-1),implementationPoint(-1,-1);QSet<QString> links;
        for(int y=8;y<frame->height()-8;y+=3) for(int x=10;x<frame->width()-10;x+=3) {
            const auto url=frame->linkAt(QPointF(x,y));if(!url.isEmpty()) links.insert(url.toString());
            if(url.path().contains("/labs/") && guidePoint.x()<0) guidePoint=view->mapFromScene(frame->mapToScene(QPointF(x+2,y+2)));
            if(url.path().endsWith("/docs/CONVOLUTION.md") && implementationPoint.x()<0) implementationPoint=view->mapFromScene(frame->mapToScene(QPointF(x+2,y+2)));
        }
        QCOMPARE(links.size(),qsizetype(3));QVERIFY(view->viewport()->rect().contains(guidePoint));
        QTest::mouseClick(view->viewport(),Qt::LeftButton,{},guidePoint);
        auto* help=window_->findChild<QDialog*>("dialog.help");QVERIFY(help && help->isVisible());
        auto* browser=help->findChild<QTextBrowser*>("help.browser");
        QVERIFY(browser && browser->source().path().contains("SP10-circular-convolution"));
        QVERIFY(browser->toPlainText().contains("Predict"));capture(help,"SP10-student-guide",true);help->close();
        QVERIFY(view->viewport()->rect().contains(implementationPoint));
        QTest::mouseClick(view->viewport(),Qt::LeftButton,{},implementationPoint);
        QVERIFY(help->isVisible());QVERIFY(browser->source().path().endsWith("/docs/CONVOLUTION.md"));
        QVERIFY(browser->toPlainText().contains("FirConvolution"));help->close();
        capture(window_.get(),"SP10-diagram",true);
        QMap<QString,QPointer<s7studio::ui::ScopeViewWindow>> scopes;
        auto openScopes=[&] {
            scopes.clear();auto* manager=window_->findChild<s7studio::viewers::ViewerManager*>();QVERIFY(manager);
            for(const auto& id:{QString("inputs"),QString("scope")}) {
                auto* scope=dynamic_cast<s7studio::ui::ScopeViewWindow*>(manager->openObserver("Scope",id));QVERIFY(scope);scopes[id]=scope;
            }
        };
        openScopes();auto* runner=window_->findChild<s7studio::LocalSchemaRunner*>();QVERIFY(runner);
        QSignalSpy completed(runner,&s7studio::LocalSchemaRunner::runCompleted);
        auto run=[&] {
            completed.clear();QVERIFY(configureAndRun([](QDialog* dialog) {
                auto* rate=dialog->findChild<QDoubleSpinBox*>("run.frequency");auto* duration=dialog->findChild<QDoubleSpinBox*>("run.duration");
                auto* buttons=dialog->findChild<QDialogButtonBox*>();if(!rate || !duration || !buttons || rate->value()!=8 || duration->value()!=2) return false;
                QTest::mouseClick(buttons->button(QDialogButtonBox::Ok),Qt::LeftButton);return true;
            }));
            QTRY_VERIFY_WITH_TIMEOUT(!completed.isEmpty(),10000);QVERIFY2(completed.last()[0].toBool(),qPrintable(completed.last()[1].toString()));
        };
        auto check=[&](bool edited) {
            const auto source=runner->recordedSource();QVERIFY(source && source->status().finished && !source->status().incomplete());
            const auto config=runner->activeConfiguration();QVERIFY(config);QCOMPARE(config->dt,.125);QCOMPARE(runner->completedTicks(),16L);
            const QMap<QString,QString> binding{{"inputs/isolated input","linear_input"},{"inputs/period 4 input","cyclic4_input"},
                {"inputs/period 8 input","padded8_input"},{"scope/linear","linear"},{"scope/circular 4","cyclic4"},
                {"scope/padded 8","padded8"},{"scope/padded minus linear","difference"}};
            for(auto it=binding.cbegin();it!=binding.cend();++it) {
                bool found=false;for(const auto& p:config->probes) if(QString::fromStdString(p.name)==it.key()) {
                    QCOMPARE(QString::fromStdString(p.element),it.value());found=true;
                }QVERIFY(found);
            }
            const auto channels=source->channels();QCOMPARE(channels.size(),qsizetype(7));
            const auto page=source->read(0,4096);QVERIFY(page.error.isEmpty());QCOMPARE(page.samples.size(),qsizetype(112));
            QMap<s7studio::observation::ChannelId,int> count;
            for(const auto& sample:page.samples) {
                QCOMPARE(sample.step,qint64(++count[sample.channel]));QCOMPARE(sample.timeSeconds,sample.step/8.);
                QString name;for(const auto& c:channels) if(c.id==sample.channel) name=c.name;
                QVERIFY(binding.contains(name));
                QCOMPARE(sample.value,s7tests::education::convolution_signal(binding[name].toStdString(),int(sample.step)-1,edited));
            }
            QCOMPARE(count.size(),qsizetype(7));for(auto n:count) QCOMPARE(n,16);
            const boost::json::value originalSchema=window_->currentDocument().at("schema");
            for(auto it=scopes.cbegin();it!=scopes.cend();++it) {
                auto scope=it.value();QVERIFY(scope);QTRY_VERIFY(scope->source() && scope->source()->status().finished);
                while(scope->refreshSource()) {}
                QCOMPARE(scope->recording().series().size(),qsizetype(it.key()=="inputs" ? 3 : 4));
                for(auto series=scope->recording().series().cbegin();series!=scope->recording().series().cend();++series) {
                    QCOMPARE(series->receivedSamples,std::uint64_t(16));QCOMPARE(series->channelUnit,QString("V"));
                    auto* line=scope->plottedSeries(series.key());QVERIFY(line);QTRY_COMPARE(line->points().size(),qsizetype(16));
                    QCOMPARE(line->name(),series->displayName());const auto element=binding[it.key()+"/"+series->channelName];QVERIFY(!element.isEmpty());
                    for(int n=0;n<16;++n) {
                        QCOMPARE(line->points()[n].x(),(n+1)/8.);
                        QCOMPARE(line->points()[n].y(),series->value[n]);
                        QCOMPARE(series->value[n],s7tests::education::convolution_signal(element.toStdString(),n,edited));
                    }
                }
                QCOMPARE(scope->plotView()->xTitle(),QString("model time (s)"));QCOMPARE(scope->plotView()->yTitle(),QString("value (V)"));
                QCheckBox* fit=nullptr;for(auto* box:scope->findChildren<QCheckBox*>()) if(box->text()=="Fit full run") fit=box;
                QVERIFY(fit);fit->setChecked(false);scope->plotView()->setXRange(1,2);
                capture(scope,QString("SP10-")+(edited ? "edited-" : "baseline-")+it.key(),true);
                if(it.key()=="scope") {
                    auto* start=scope->findChild<QDoubleSpinBox*>("scope.analysisStart");auto* end=scope->findChild<QDoubleSpinBox*>("scope.analysisEnd");
                    auto* analyze=scope->findChild<QPushButton*>("scope.analyze");auto* tabs=scope->findChild<QTabWidget*>("scope.analysisTabs");
                    auto* spectrum=scope->findChild<s7studio::viewers::SpectrumView*>();QVERIFY(start && end && analyze && tabs && spectrum);
                    auto* controls=spectrum->controlPanel();
                    auto* window=controls->findChild<QComboBox*>("spectrum.window");auto* quantity=controls->findChild<QComboBox*>("spectrum.quantity");
                    auto* scale=controls->findChild<QComboBox*>("spectrum.scale");auto* all=controls->findChild<QCheckBox*>("spectrum.allInputs");
                    auto* remove=controls->findChild<QCheckBox*>("spectrum.removeMean");QVERIFY(window && quantity && scale && all && remove);
                    window->setCurrentIndex(0);quantity->setCurrentIndex(0);scale->setCurrentIndex(0);all->setChecked(true);remove->setChecked(false);
                    start->setValue(1.125);end->setValue(2);analyze->click();tabs->setCurrentIndex(1);
                    QTRY_VERIFY_WITH_TIMEOUT(spectrum->result() && spectrum->result()->state==s7studio::analysis::SpectrumResult::State::Ready &&
                        spectrum->result()->size==8 && spectrum->result()->firstStep==9 && spectrum->result()->lastStep==16 &&
                        spectrum->result()->traces.size()==4,10000);
                    const auto& result=*spectrum->result();QCOMPARE(result.runId,source->runId());QCOMPARE(result.binSpacing,1.);
                    QCOMPARE(result.frame->channels.size(),qsizetype(4));
                    for(const auto& trace:result.traces) {
                        const auto name=result.frame->channels[qsizetype(trace.channel)].name;const auto element=binding["scope/"+name];QVERIFY(!element.isEmpty());
                        std::vector<double> values;for(int n=8;n<16;++n) values.push_back(s7tests::education::convolution_signal(element.toStdString(),n,edited));
                        for(int n=0;n<8;++n) QCOMPARE(result.frame->values[n*4+trace.channel],values[std::size_t(n)]);
                        const auto dft=s7tests::education::signal_dft(values);QLineSeries* line=nullptr;
                        for(auto* candidate:spectrum->plotView()->series()) if(candidate->name()==name+" [V]") line=candidate;
                        QVERIFY(line);QCOMPARE(line->points().size(),qsizetype(5));QCOMPARE(trace.values.size(),std::size_t(5));
                        for(int k=0;k<5;++k) {
                            const double expected=(k==0 || k==4 ? 1 : 2)*std::abs(dft[std::size_t(k)]);
                            QVERIFY(std::abs(trace.values[std::size_t(k)]-expected)<1e-10);
                            QCOMPARE(line->points()[k].x(),double(k));QVERIFY(std::abs(line->points()[k].y()-expected)<1e-10);
                        }
                    }
                    capture(scope,QString("SP10-")+(edited ? "edited" : "baseline")+"-selected-spectrum",true);
                }
                scope->hide();
            }
            QVERIFY(window_->currentDocument().at("schema")==originalSchema);
        };
        run();QVERIFY(!QTest::currentTestFailed());check(false);QVERIFY(!QTest::currentTestFailed());
        window_->raise();window_->activateWindow();QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        auto node=scene()->elementNode("last_tap");QVERIFY(node);scene()->clearSelection();node->setSelected(true);view->setFocus();
        QVERIFY(modalWorkflow([view]{QTest::keyClick(view->viewport(),Qt::Key_F4);},[](QDialog* dialog) {
            auto* field=dialog->findChild<QLineEdit*>("control.value");auto* buttons=dialog->findChild<QDialogButtonBox*>();if(!field || !buttons) return false;
            field->setText("0.5");QTest::mouseClick(buttons->button(QDialogButtonBox::Ok),Qt::LeftButton);return true;
        }));
        const auto copy=temporary_.filePath("sp10-edited.s7diagram");QVERIFY(fileAction("action.saveAs",copy));QVERIFY(fileAction("action.open",copy));
        openScopes();run();QVERIFY(!QTest::currentTestFailed());check(true);QVERIFY(!QTest::currentTestFailed());
    }
    void educationSpectral_data() {
        QTest::addColumn<QString>("lab");QTest::newRow("SP08") << "SP08";QTest::newRow("SP09") << "SP09";
    }
    void educationSpectral() {
        QFETCH(QString,lab);
        const bool leakage=lab=="SP08";
        const auto file=leakage ? QString("sp08_dft_leakage") : QString("sp09_window_normalization");
        const auto slug=leakage ? QString("SP08-dft-leakage") : QString("SP09-window-normalization");
        QVERIFY(fileAction("action.open",QString::fromStdString(s7tests::education_diagram_path(S7_GUI_EDUCATION_DIR, (file+".s7diagram").toStdString()).string())));
        auto* view=editor()->findChild<QGraphicsView*>();QVERIFY(view);
        const auto frames=scene()->textFrames();QCOMPARE(frames.size(),std::size_t(1));
        const auto frame=frames.front();QPoint guidePoint(-1,-1);QSet<QString> links;
        for (int y=8;y<frame->height()-8;y+=3) for (int x=10;x<frame->width()-10;x+=3) {
            const auto url=frame->linkAt(QPointF(x,y));if (!url.isEmpty()) links.insert(url.toString());
            if (url.path().contains("/labs/") && guidePoint.x()<0) guidePoint=view->mapFromScene(frame->mapToScene(QPointF(x+2,y+2)));
        }
        QCOMPARE(links.size(),qsizetype(3));QVERIFY(links.contains("qrc:/s7studio/help/education/labs/"+slug+"/README.md"));
        QVERIFY(view->viewport()->rect().contains(guidePoint));QTest::mouseClick(view->viewport(),Qt::LeftButton,{},guidePoint);
        auto* help=window_->findChild<QDialog*>("dialog.help");QVERIFY(help && help->isVisible());
        auto* browser=help->findChild<QTextBrowser*>("help.browser");QVERIFY(browser && browser->source().path().contains(slug));
        QVERIFY(browser->toPlainText().contains("Predict",Qt::CaseInsensitive));capture(help,lab+"-student-guide",true);help->close();
        capture(window_.get(),lab+"-diagram",true);
        QPointer<s7studio::ui::ScopeViewWindow> scope;
        auto openScope=[&] {
            auto* manager=window_->findChild<s7studio::viewers::ViewerManager*>();QVERIFY(manager);
            scope=dynamic_cast<s7studio::ui::ScopeViewWindow*>(manager->openObserver("Scope","scope"));QVERIFY(scope);
        };
        openScope();auto* runner=window_->findChild<s7studio::LocalSchemaRunner*>();QVERIFY(runner);
        QSignalSpy completed(runner,&s7studio::LocalSchemaRunner::runCompleted);
        auto run=[&] {
            completed.clear();QVERIFY(configureAndRun([](QDialog* dialog) {
                auto* duration=dialog->findChild<QDoubleSpinBox*>("run.duration");auto* rate=dialog->findChild<QDoubleSpinBox*>("run.frequency");
                auto* buttons=dialog->findChild<QDialogButtonBox*>();if (!duration || !rate || !buttons || duration->value()!=2 || rate->value()!=128) return false;
                QTest::mouseClick(buttons->button(QDialogButtonBox::Ok),Qt::LeftButton);return true;
            }));
            QTRY_VERIFY_WITH_TIMEOUT(!completed.isEmpty(),10000);QVERIFY2(completed.last()[0].toBool(),qPrintable(completed.last()[1].toString()));
        };
        auto check=[&](bool edited) {
            const auto source=runner->recordedSource();QVERIFY(source);QVERIFY(source->status().finished && !source->status().incomplete());
            const auto config=runner->activeConfiguration();QVERIFY(config);QCOMPARE(config->dt,1./128);
            const auto channels=source->channels();QCOMPARE(channels.size(),qsizetype(4));
            auto elementFor=[&](const QString& name) {for (const auto& p:config->probes) if (QString::fromStdString(p.name)==name) return p.element;return std::string{};};
            const QMap<QString,QString> bindings=leakage
                ? QMap<QString,QString>{{"coherent reference","coherent"},{"test tone","test"},{"offset mixture","offset"},{"DC reference","dc"}}
                : QMap<QString,QString>{{"calibration","calibration"},{"strong tone","strong"},{"weak reference","weak"},{"mixture","mixture"}};
            for (auto it=bindings.cbegin();it!=bindings.cend();++it)
                QCOMPARE(QString::fromStdString(elementFor("scope/"+it.key())),it.value());
            const auto page=source->read(0,4096);QVERIFY(page.error.isEmpty());QCOMPARE(page.samples.size(),qsizetype(1024));
            QMap<s7studio::observation::ChannelId,int> counts;
            for (const auto& sample:page.samples) {
                QCOMPARE(sample.step,qint64(++counts[sample.channel]));QCOMPARE(sample.timeSeconds,sample.step/128.);
                QString name;for (const auto& c:channels) if (c.id==sample.channel) name=c.name;
                const auto element=elementFor(name);QVERIFY(!element.empty());
                QVERIFY(std::abs(sample.value-s7tests::education::spectral_signal(lab.toStdString(),element,int(sample.step)-1,edited))<1e-10);
            }
            QCOMPARE(counts.size(),qsizetype(4));for (auto n:counts) QCOMPARE(n,256);QCOMPARE(runner->completedTicks(),256L);
            QTRY_VERIFY(scope->source() && scope->source()->status().finished);while(scope->refreshSource()) {}
            QCOMPARE(scope->recording().series().size(),qsizetype(4));
            for (auto it=scope->recording().series().cbegin();it!=scope->recording().series().cend();++it) {
                QCOMPARE(it->receivedSamples,std::uint64_t(256));QCOMPARE(it->channelUnit,QString("V"));QVERIFY(!it->isComparison());
                auto* line=scope->plottedSeries(it.key());QVERIFY(line);QTRY_COMPARE(line->points().size(),qsizetype(256));
                const auto element=elementFor("scope/"+it->channelName);QVERIFY(!element.empty());QCOMPARE(line->name(),it->displayName());
                const auto points=line->points();
                for (int n=0;n<256;++n) {
                    QCOMPARE(points[n].x(),(n+1)/128.);QCOMPARE(points[n].y(),it->value[n]);
                    QVERIFY(std::abs(points[n].y()-s7tests::education::spectral_signal(lab.toStdString(),element,n,edited))<1e-10);
                }
            }
            QCOMPARE(scope->plotView()->xTitle(),QString("model time (s)"));QCOMPARE(scope->plotView()->yTitle(),QString("value (V)"));
            capture(scope,lab+(edited ? "-edited-time" : "-baseline-time"),true);
            const boost::json::value originalSchema=window_->currentDocument().at("schema");
            auto* start=scope->findChild<QDoubleSpinBox*>("scope.analysisStart");auto* end=scope->findChild<QDoubleSpinBox*>("scope.analysisEnd");
            auto* analyze=scope->findChild<QPushButton*>("scope.analyze");auto* tabs=scope->findChild<QTabWidget*>("scope.analysisTabs");
            auto* spectrum=scope->findChild<s7studio::viewers::SpectrumView*>();QVERIFY(start && end && analyze && tabs && spectrum);
            auto* controls=spectrum->controlPanel();
            auto* window=controls->findChild<QComboBox*>("spectrum.window");auto* quantity=controls->findChild<QComboBox*>("spectrum.quantity");
            auto* scale=controls->findChild<QComboBox*>("spectrum.scale");auto* range=controls->findChild<QComboBox*>("spectrum.frequencyRange");
            auto* all=controls->findChild<QCheckBox*>("spectrum.allInputs");auto* remove=controls->findChild<QCheckBox*>("spectrum.removeMean");
            auto* reference=controls->findChild<QDoubleSpinBox*>("spectrum.reference");auto* floor=controls->findChild<QDoubleSpinBox*>("spectrum.floor");
            auto* dbOffset=controls->findChild<QDoubleSpinBox*>("spectrum.dbOffset");auto* offset=controls->findChild<QDoubleSpinBox*>("spectrum.frequencyOffset");
            QVERIFY(window && quantity && scale && range && all && remove && reference && floor && dbOffset && offset);
            all->setChecked(true);remove->setChecked(false);scale->setCurrentIndex(0);window->setCurrentIndex(0);quantity->setCurrentIndex(0);
            range->setCurrentIndex(1);floor->setValue(-120);dbOffset->setValue(0);offset->setValue(0);reference->setValue(1);
            auto interval=[&](int first,int n) {
                start->setValue(first==0 ? 0 : (first+1)/128.);end->setValue((first+n)/128.);analyze->click();tabs->setCurrentIndex(1);
            };
            auto waitResult=[&](int first,int n,int w,int q,bool subtract) {
                QTRY_VERIFY_WITH_TIMEOUT(spectrum->result() && spectrum->result()->state==s7studio::analysis::SpectrumResult::State::Ready &&
                    spectrum->result()->size==std::size_t(n) && spectrum->result()->firstStep==first+1 &&
                    spectrum->result()->lastStep==first+n && spectrum->result()->settings.window==static_cast<s7studio::analysis::SpectrumWindow>(w) &&
                    spectrum->result()->settings.quantity==static_cast<s7studio::analysis::SpectrumQuantity>(q) && spectrum->result()->settings.removeMean==subtract,10000);
            };
            auto checkInterval=[&](int first,int n,int w,bool subtract,bool takeCapture) {
                window->setCurrentIndex(w);remove->setChecked(subtract);quantity->setCurrentIndex(0);scale->setCurrentIndex(0);interval(first,n);
                waitResult(first,n,w,0,subtract);QVERIFY(!QTest::currentTestFailed());
                const auto frame=spectrum->result()->frame;QVERIFY(frame);QCOMPARE(frame->channels.size(),qsizetype(4));
                std::vector<s7tests::education::LessonSpectrum> expected;
                for (int c=0;c<4;++c) {
                    const auto element=elementFor("scope/"+frame->channels[c].name);QVERIFY(!element.empty());std::vector<double> values;
                    QCOMPARE(frame->channels[c].unit,QString("V"));
                    for (int i=0;i<n;++i) {
                        const double actual=frame->values[i*4+c];QVERIFY(std::abs(actual-s7tests::education::spectral_signal(lab.toStdString(),element,first+i,edited))<1e-10);
                        values.push_back(actual);
                    }
                    expected.push_back(s7tests::education::lesson_spectrum(values,w,128,subtract));
                }
                for (int q=0;q<3;++q) {
                    quantity->setCurrentIndex(q);waitResult(first,n,w,q,subtract);QVERIFY(!QTest::currentTestFailed());
                    const auto& result=*spectrum->result();QCOMPARE(result.runId,source->runId());QCOMPARE(result.traces.size(),std::size_t(4));
                    QCOMPARE(result.sampleRate,128.);QCOMPARE(result.binSpacing,128./n);QCOMPARE(result.frequencies.back(),(n/2)*128./n);
                    QVERIFY(std::abs(result.coherentGain-expected[0].cg)<1e-12);QVERIFY(std::abs(result.enbw-expected[0].enbw)<1e-12);
                    for (const auto& trace:result.traces) {
                        const auto& ref=expected.at(trace.channel);QCOMPARE(trace.values.size(),ref.quantity[q].size());QCOMPARE(trace.unit,QString("V"));
                        double integrated=0;
                        for (std::size_t k=0;k<trace.values.size();++k) {
                            QCOMPARE(result.frequencies[k],k*128./n);QVERIFY(std::abs(trace.values[k]-ref.quantity[q][k])<1e-9);
                            if (q>0) integrated+=trace.values[k]*(q==2 ? 128./n : 1);
                        }
                        if (q>0) QVERIFY(std::abs(integrated-ref.weightedPower)<1e-9);
                    }
                    const QString unit=q==0 ? "V" : q==1 ? "V²" : "V²/Hz";
                    auto checkPlot=[&](bool db,double r) {
                        scale->setCurrentIndex(db ? 1 : 0);reference->setValue(r);
                        QCOMPARE(spectrum->plotView()->xTitle(),QString("Frequency (Hz)"));
                        QCOMPARE(spectrum->plotView()->yTitle(),db ? QString("dB re %1 %2").arg(r).arg(unit) : quantity->currentText()+" ("+unit+")");
                        QCOMPARE(spectrum->plotView()->xMin(),0.);QCOMPARE(spectrum->plotView()->xMax(),(n/2)*128./n);
                        for (const auto& trace:result.traces) {
                            const auto name=frame->channels[qsizetype(trace.channel)].name+" ["+unit+"]";
                            QLineSeries* line=nullptr;for (auto* candidate:spectrum->plotView()->series()) if(candidate->name()==name) line=candidate;
                            QVERIFY2(line && line->isVisible(),qPrintable("Missing quantity-labelled trace: "+name));
                            const auto points=line->points();QCOMPARE(points.size(),qsizetype(n/2+1));
                            for (int k=0;k<points.size();++k) {
                                const double value=expected.at(trace.channel).quantity[q][std::size_t(k)];
                                const double y=db ? std::max(-120.,value>0 ? (q==0 ? 20 : 10)*std::log10(value/r) : -std::numeric_limits<double>::infinity()) : value;
                                QCOMPARE(points[k].x(),k*128./n);QVERIFY(std::abs(points[k].y()-y)<(db ? 1e-4 : 1e-9));
                            }
                        }
                    };
                    checkPlot(false,1);QVERIFY(!QTest::currentTestFailed());
                    checkPlot(true,1);QVERIFY(!QTest::currentTestFailed());
                    if(takeCapture && (q==0 || (!leakage && w==1 && n==128)))
                        capture(scope,lab+(edited ? "-edited-" : "-baseline-")+QString("w%1-n%2-first%3-q%4-dB").arg(w).arg(n).arg(first).arg(q),true);
                    checkPlot(true,2);QVERIFY(!QTest::currentTestFailed());
                }
            };
            if (leakage) {
                checkInterval(0,128,0,false,true);QVERIFY(!QTest::currentTestFailed());
                checkInterval(0,256,0,false,true);QVERIFY(!QTest::currentTestFailed());
                checkInterval(128,128,0,false,true);QVERIFY(!QTest::currentTestFailed());
                checkInterval(127,129,0,false,true);QVERIFY(!QTest::currentTestFailed());
                checkInterval(0,128,0,true,false);QVERIFY(!QTest::currentTestFailed());
            } else {
                for (int w=0;w<3;++w) {checkInterval(0,128,w,false,true);QVERIFY(!QTest::currentTestFailed());}
                checkInterval(0,256,1,false,true);QVERIFY(!QTest::currentTestFailed());
                checkInterval(0,128,1,true,false);QVERIFY(!QTest::currentTestFailed());
                remove->setChecked(false);quantity->setCurrentIndex(2);all->setChecked(false);scale->setCurrentIndex(0);
                auto* channel=controls->findChild<QComboBox*>("spectrum.channel");QVERIFY(channel);
                const auto index=channel->findText("calibration [V]");QVERIFY(index>=0);channel->setCurrentIndex(index);
                QTRY_VERIFY(spectrum->result() && spectrum->result()->state==s7studio::analysis::SpectrumResult::State::Ready &&
                    spectrum->result()->traces.empty() && spectrum->result()->settings.channel==std::size_t(index) &&
                    spectrum->result()->settings.quantity==s7studio::analysis::SpectrumQuantity::Psd && !spectrum->result()->settings.removeMean &&
                    spectrum->result()->settings.window==s7studio::analysis::SpectrumWindow::Hann && spectrum->result()->size==128);
                QCOMPARE(spectrum->result()->runId,source->runId());
                auto* single=spectrum->plotView()->series().front();QVERIFY(single->name()=="calibration [V²/Hz]");
                std::vector<double> calibration;for (int n=0;n<128;++n) calibration.push_back(s7tests::education::spectral_signal("SP09","calibration",n,edited));
                const auto singleExpected=s7tests::education::lesson_spectrum(calibration,1,128);
                QCOMPARE(single->points().size(),qsizetype(65));
                for (std::size_t k=0;k<65;++k) {
                    QVERIFY(std::abs(spectrum->result()->values[k]-singleExpected.quantity[2][k])<1e-9);
                    QVERIFY(std::abs(single->points()[qsizetype(k)].y()-singleExpected.quantity[2][k])<1e-9);
                }
            }
            QVERIFY(window_->currentDocument().at("schema")==originalSchema);scope->hide();
        };
        run();QVERIFY(!QTest::currentTestFailed());check(false);QVERIFY(!QTest::currentTestFailed());
        window_->raise();window_->activateWindow();QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        auto node=scene()->elementNode(leakage ? "test" : "weak");QVERIFY(node);scene()->clearSelection();node->setSelected(true);view->setFocus();
        QVERIFY(modalWorkflow([view]{QTest::keyClick(view->viewport(),Qt::Key_F4);},[&](QDialog* dialog) {
            auto* field=dialog->findChild<QLineEdit*>(leakage ? "control.frequency_hz" : "control.amplitude");
            auto* buttons=dialog->findChild<QDialogButtonBox*>();if(!field || !buttons) return false;field->setText(leakage ? "18" : "0.1");
            QTest::mouseClick(buttons->button(QDialogButtonBox::Ok),Qt::LeftButton);return true;
        }));
        const auto copy=temporary_.filePath(file+"-edited.s7diagram");QVERIFY(fileAction("action.saveAs",copy));QVERIFY(fileAction("action.open",copy));
        openScope();run();QVERIFY(!QTest::currentTestFailed());check(true);QVERIFY(!QTest::currentTestFailed());
    }
    void simulationAndViewers_data() {
        QTest::addColumn<QString>("diagram");
        QTest::addColumn<QString>("observerType");
        QTest::newRow("scope") << "2int_osc.s7diagram" << "Scope";
        QTest::newRow("scope-linear") << "linear/rlc_step_symplectic.s7diagram" << "Scope";
        QTest::newRow("phase") << "2int_osc_phase_portrait.s7diagram" << "PhasePortrait";
        QTest::newRow("trajectory3d") << "3int_helix_phase_trajectory.s7diagram" << "PhaseTrajectory3D";
    }
    void simulationAndViewers() {
        QFETCH(QString, diagram); QFETCH(QString, observerType);
        if (observerType == "PhaseTrajectory3D" && !graphicsAvailable_)
            QSKIP("OpenGL unavailable: actual Qt Quick 3D viewer workflow was not tested");
        QVERIFY(fileAction("action.open", QString(S7_GUI_EXAMPLES_DIR) + '/' + diagram));
        QString observerId;
        for (const auto& node : scene()->elementNodes())
            if (QString::fromStdString(node->element().type) == observerType) observerId = QString::fromStdString(node->element().id);
        QVERIFY(!observerId.isEmpty());
        // Exercise the editor's object-routed double-click command, including
        // viewer selection/creation; no screen-coordinate lookup is involved.
        QVERIFY(QMetaObject::invokeMethod(editor(), "elementNodeDoubleClicked", Qt::DirectConnection,
            Q_ARG(QString, observerId), Q_ARG(QString, observerType), Q_ARG(int, 1)));
        auto* manager = window_->findChild<s7studio::viewers::ViewerManager*>();
        QVERIFY(manager);
        auto* viewer = manager->find(observerType, observerId);
        QVERIFY(viewer); QTRY_VERIFY(viewer->widget()->isVisible());
        auto* runner = window_->findChild<s7studio::LocalSchemaRunner*>();
        QVERIFY(runner);
        QSignalSpy samples(runner, &s7studio::LocalSchemaRunner::recordingAdvanced);
        QSignalSpy completed(runner, &s7studio::LocalSchemaRunner::runCompleted);
        QVERIFY(configureAndRun(-1));
        QTRY_VERIFY(runner->isRunning());
        QTRY_VERIFY(samples.count() > 0);
        QVERIFY(action("action.pause")->isEnabled()); action("action.pause")->trigger();
        QTRY_VERIFY(runner->isPaused());
        QTRY_VERIFY(action("action.resume")->isEnabled());
        viewer->widget()->close(); QVERIFY(!viewer->widget()->isVisible());
        QVERIFY(QMetaObject::invokeMethod(editor(), "elementNodeDoubleClicked", Qt::DirectConnection,
            Q_ARG(QString, observerId), Q_ARG(QString, observerType), Q_ARG(int, 1)));
        QTRY_VERIFY(viewer->widget()->isVisible());
        action("action.resume")->trigger(); QTRY_VERIFY(!runner->isPaused());
        action("action.stop")->trigger(); QTRY_VERIFY_WITH_TIMEOUT(!runner->isRunning(), 10000);
        QTRY_VERIFY(completed.count() > 0); QVERIFY(completed.last().at(0).toBool());
        if (auto* scope = dynamic_cast<s7studio::ui::ScopeViewWindow*>(viewer)) QVERIFY(!scope->recording().series().isEmpty());
        if (auto* phase = dynamic_cast<s7studio::ui::PhasePortraitViewWindow*>(viewer)) QVERIFY(!phase->points().isEmpty());
        if (auto* phase = dynamic_cast<s7studio::ui::PhaseTrajectory3DViewWindow*>(viewer)) QVERIFY(!phase->points().isEmpty());
        for (auto* quick : viewer->widget()->findChildren<QQuickWidget*>()) QTRY_COMPARE(quick->status(), QQuickWidget::Ready);
        capture(viewer->widget(), observerType + "-stopped");
        action("action.reset")->trigger(); QVERIFY(!runner->isRunning());
        if (auto* scope = dynamic_cast<s7studio::ui::ScopeViewWindow*>(viewer)) QVERIFY(scope->recording().series().isEmpty());
        if (auto* phase = dynamic_cast<s7studio::ui::PhasePortraitViewWindow*>(viewer)) QVERIFY(phase->points().isEmpty());
        if (auto* phase = dynamic_cast<s7studio::ui::PhaseTrajectory3DViewWindow*>(viewer)) QVERIFY(phase->points().isEmpty());
        completed.clear();
        QVERIFY(configureAndRun(diagram.startsWith("linear/") ? 10 : 1));
        QTRY_VERIFY_WITH_TIMEOUT(completed.count() > 0, 10000);
        QVERIFY(completed.last().at(0).toBool());
        if (auto* scope = dynamic_cast<s7studio::ui::ScopeViewWindow*>(viewer)) {
            QTRY_VERIFY(scope->source() && scope->source()->status().finished && !scope->source()->status().stopped);
        } else {
            auto* viewerStatus = viewer->widget()->findChild<QLabel*>("viewer.status");
            QVERIFY(viewerStatus);
            QTRY_VERIFY(viewerStatus->text().contains("completed"));
            QTRY_VERIFY(!viewerStatus->text().contains("loading history"));
        }
        auto* plot = dynamic_cast<s7studio::ui::ScopeViewWindow*>(viewer)
            ? static_cast<s7studio::ui::ScopeViewWindow*>(viewer)->plotView()
            : viewer->widget()->findChild<s7studio::viewers::LinePlotView*>();
        if (plot) {
            viewer->widget()->raise(); viewer->widget()->activateWindow();
            QVERIFY(QTest::qWaitForWindowActive(viewer->widget()));
            plot->setFocus(); QTRY_VERIFY(plot->hasFocus());
            // Read the range only now: a stopped run can still refit it while
            // the window activates.
            const auto width = plot->xMax() - plot->xMin();
            // A bare '=' does nothing; Ctrl+= zooms in.
            QTest::keyClick(plot, Qt::Key_Equal);
            QCOMPARE(plot->xMax() - plot->xMin(), width);
            QTest::keyClick(plot, Qt::Key_Equal, Qt::ControlModifier);
            QVERIFY(plot->xMax() - plot->xMin() < width);
            QTest::keyClick(plot, Qt::Key_Home);
        }
        capture(viewer->widget(), observerType + "-completed");
        if (auto* scope = dynamic_cast<s7studio::ui::ScopeViewWindow*>(viewer)) {
            const auto path = temporary_.filePath(QString("recording-%1.s7scope").arg(QString::fromLatin1(QTest::currentDataTag())));
            auto* save = scope->findChild<QPushButton*>("scope.saveRun");
            auto* open = scope->findChild<QPushButton*>("scope.openRun");
            auto* remove = scope->findChild<QPushButton*>("scope.removeComparisons");
            QVERIFY(save && open && remove);
            QVERIFY(modalWorkflow([save] { QTest::mouseClick(save, Qt::LeftButton); },
                [path](QDialog* dialog) { return selectFile(dialog, path); }));
            QVERIFY(QFileInfo(path).size() > 0);
            const auto liveCount = scope->recording().series().size();
            QVERIFY(modalWorkflow([open] { QTest::mouseClick(open, Qt::LeftButton); },
                [path](QDialog* dialog) { return selectFile(dialog, path); }));
            QTRY_COMPARE(scope->recording().series().size(), liveCount * 2);
            capture(viewer->widget(), "Scope-comparison");
            QTest::mouseClick(remove, Qt::LeftButton);
            QTRY_COMPARE(scope->recording().series().size(), liveCount);
        }
    }
    void analysisOpensWithPlotsAndCachesPreview_data() {
        QTest::addColumn<int>("analysisRate");
        QTest::newRow("standard") << 1024;
        QTest::newRow("paged") << 4096;
    }
    void analysisOpensWithPlotsAndCachesPreview() {
        QFETCH(int, analysisRate);
        QVERIFY(fileAction("action.open", QString(S7_GUI_EXAMPLES_DIR) + "/time_frequency/impulse.s7diagram"));
        auto* manager = window_->findChild<s7studio::viewers::ViewerManager*>(); QVERIFY(manager);
        auto* runner = window_->findChild<s7studio::LocalSchemaRunner*>(); QVERIFY(runner);
        auto* panel = window_->findChild<s7studio::ui::ObserversPanel*>(); QVERIFY(panel);
        QSignalSpy completed(runner, &s7studio::LocalSchemaRunner::runCompleted);
        QVERIFY(configureAndRun(8, analysisRate));
        QTRY_VERIFY_WITH_TIMEOUT(!completed.empty(), 15000);
        QVERIFY(completed.last().at(0).toBool());
        auto* viewer = dynamic_cast<s7studio::viewers::TimeFrequencyWindow*>(manager->openObserver("TimeFrequency", "map"));
        QVERIFY(viewer);
        if (analysisRate > 1024) {
            while (viewer->refreshSource()) {}
            viewer->analyze();
        }
        QTRY_VERIFY_WITH_TIMEOUT(viewer->hasResult(), 10000); // Standard capture opens automatically.
        QTRY_VERIFY_WITH_TIMEOUT(!viewer->isPreparingDisplay(), 10000);
        QTRY_COMPARE(panel->activePresentations(), 1);
        auto* presentation = panel->findChild<s7studio::viewers::ObserverPresentation*>(); QVERIFY(presentation);
        auto* preview = presentation->findChild<s7studio::viewers::SurfacePlotView*>(); QVERIFY(preview);
        auto* full = viewer->findChild<s7studio::viewers::SurfacePlotView*>(); QVERIFY(full);
        QTRY_VERIFY(preview->bridge()->geometry.bounds().max[2] > 1);
        QTRY_VERIFY(preview->bridge()->geometry.bounds().min[0] < 1 && preview->bridge()->geometry.bounds().max[0] > 7);
        QTRY_VERIFY(std::abs(preview->bridge()->geometry.bounds().max[2] - full->bridge()->geometry.bounds().max[2]) < 1e-10);
        auto visibleImpulse = [&] {
            auto *heatmap = preview->findChild<QWidget *>("surface.heatmap");
            if (!heatmap) return false;
            const auto image = heatmap->grab().toImage();
            const auto area = QRectF(heatmap->rect()).adjusted(62, 16, -18, -52);
            const auto bounds = preview->bridge()->geometry.bounds();
            const auto x = area.left() + area.width() * (1.5 - bounds.min[0]) / (bounds.max[0] - bounds.min[0]);
            const auto dpr = image.devicePixelRatio();
            for (int py = int((area.top() + area.height() / 4) * dpr);
                 py < int((area.bottom() - area.height() / 4) * dpr); ++py)
                for (int px = int((x - 3) * dpr); px <= int((x + 3) * dpr); ++px) {
                    const auto color = image.pixelColor(px, py);
                    if (color.red() > color.green() + 20) return true;
                }
            return false;
        };
        QTRY_VERIFY2(visibleImpulse(), "The narrow impulse must survive heatmap downscaling in the dock");
        const auto requests = panel->submittedRequests();
        QTest::qWait(350);
        QCOMPARE(panel->submittedRequests(), requests);
        const auto peak = full->bridge()->geometry.bounds().max[2];
        panel->hide(); QTRY_COMPARE(panel->activePresentations(), 0);
        panel->show(); QTRY_COMPARE(panel->activePresentations(), 1);
        presentation = panel->findChild<s7studio::viewers::ObserverPresentation*>(); QVERIFY(presentation);
        preview = presentation->findChild<s7studio::viewers::SurfacePlotView*>(); QVERIFY(preview);
        QTRY_VERIFY(std::abs(preview->bridge()->geometry.bounds().max[2] - peak) < 1e-10);
        QTRY_VERIFY(visibleImpulse());
        QCOMPARE(panel->submittedRequests(), requests);
        capture(viewer, "analysis-automatic-impulse-map");
        capture(window_.get(), "analysis-measured-map-preview");
        const auto previous = QApplication::palette();
        const auto restore = qScopeGuard([previous] { QApplication::setPalette(previous); });
        auto palette = previous;
        palette.setColor(QPalette::Window, QColor("#eeeeee"));
        palette.setColor(QPalette::WindowText, Qt::black);
        palette.setColor(QPalette::Button, QColor("#eeeeee"));
        palette.setColor(QPalette::ButtonText, Qt::black);
        QApplication::setPalette(palette);
        capture(viewer, "analysis-primary-action-light");
    }
    // The run each bundled example's article documents; the rate is the
    // diagram's own 1/dt. Live-only demonstrations use a short run.
    // The documented run of a bundled example or lab: its saved studio_run.
    static double documentedSeconds(const QString& path) {
        QFile file(QDir(QString(S7_GUI_EXAMPLES_DIR)).filePath(path));
        if (!file.open(QIODevice::ReadOnly)) return 0;
        return QJsonDocument::fromJson(file.readAll()).object()["studio_run"].toObject()["runtime_seconds"].toDouble();
    }
    // Empty when the plot's ranges show its data sensibly: finite, every
    // drawn point inside the axes, and the data not squeezed into a sliver.
    static QString plotRangeProblem(s7studio::viewers::LinePlotView* plot) {
        if (!std::isfinite(plot->xMin()) || !std::isfinite(plot->xMax()) || !std::isfinite(plot->yMin()) || !std::isfinite(plot->yMax())
            || !(plot->xMax() > plot->xMin()) || !(plot->yMax() > plot->yMin()))
            return QString("degenerate axes x[%1,%2] y[%3,%4]").arg(plot->xMin()).arg(plot->xMax()).arg(plot->yMin()).arg(plot->yMax());
        double low = std::numeric_limits<double>::infinity(), high = -low; qsizetype count = 0;
        for (auto* series : plot->series()) {
            if (!series->isVisible()) continue;
            for (const auto& point : series->points()) {
                if (point.x() < plot->xMin() || point.x() > plot->xMax() || !std::isfinite(point.y())) continue;
                low = std::min(low, point.y()); high = std::max(high, point.y()); ++count;
            }
        }
        if (!count) return {};
        const double span = plot->yMax() - plot->yMin();
        if (low < plot->yMin() - span * 1e-9 || high > plot->yMax() + span * 1e-9)
            return QString("data y[%1,%2] outside axis y[%3,%4]").arg(low).arg(high).arg(plot->yMin()).arg(plot->yMax());
        // Flat dB responses intentionally retain a readable context range;
        // tiny FFT roundoff must not be enlarged into an apparent ripple.
        const bool flatGain = plot->yTitle().startsWith("Gain (dB") && high - low < 1e-10;
        if (!flatGain && high > low && (high - low) < span * 0.25)
            return QString("data y[%1,%2] fills %3% of axis y[%4,%5]").arg(low).arg(high)
                .arg((high - low) / span * 100, 0, 'f', 1).arg(plot->yMin()).arg(plot->yMax());
        return {};
    }
    // Release check, run by the s7studio_gui_examples_<shard> tests: each
    // takes several minutes, so the ordinary workflow suite skips it.
    // S7_GUI_EXAMPLES="<shard>/<count>" selects every count-th example.
    void bundledExamplesRunAndRender_data() {
        if (qEnvironmentVariableIsEmpty("S7_GUI_EXAMPLES")) QSKIP("Bundled examples run in the s7studio_gui_examples tests");
        QTest::addColumn<QString>("diagram");
        const auto shard = qEnvironmentVariable("S7_GUI_EXAMPLES").split('/');
        const int index = shard.value(0).toInt(), count = std::max(1, shard.value(1).toInt());
        QDirIterator files(QString(S7_GUI_EXAMPLES_DIR), {"*.s7diagram"}, QDir::Files, QDirIterator::Subdirectories);
        QStringList all;
        while (files.hasNext()) all << QDir(QString(S7_GUI_EXAMPLES_DIR)).relativeFilePath(files.next());
        QDirIterator labs(QString(S7_GUI_EDUCATION_DIR), {"*.s7diagram"}, QDir::Files, QDirIterator::Subdirectories);
        while (labs.hasNext()) all << QDir(QString(S7_GUI_EXAMPLES_DIR)).relativeFilePath(labs.next());
        all.sort();
        QVERIFY(all.size() > 50);
        for (qsizetype i = 0; i < all.size(); ++i)
            if (i % count == index) QTest::newRow(qPrintable(all[i])) << all[i];
    }
    void bundledExamplesRunAndRender() {
        QFETCH(QString, diagram);
        const bool publication = qEnvironmentVariableIsSet("S7_README_SCREENSHOTS");
        const bool lorenzOverview = publication && diagram == "lorenz/lorenz_attractor.s7diagram";
        const auto path = QString(S7_GUI_EXAMPLES_DIR) + '/' + diagram;
        QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly));
        const auto json = QJsonDocument::fromJson(file.readAll()).object();
        // Hardware examples run continuously on a real device: never here.
        for (const auto& element : json["schema"].toObject()["elements"].toArray()) {
            const auto type = element.toObject()["type"].toString();
            if (type == "AudioSource" || type == "AudioBlockSource" || type == "AudioSink" || type == "SdrSource" || type == "SdrBlockSource" || type == "SdrSink")
                QSKIP("Hardware examples open a real sound device or radio");
        }
        // Distributed examples are deployed to runtime nodes, not run here: a
        // local Run would leave their recordings in the test's directory.
        if (json.contains("runtime_nodes"))
            QSKIP("Distributed example: deployed and checked by the s7_g2_audio_equalizer_local test");
        const double seconds = documentedSeconds(diagram);
        QVERIFY2(seconds > 0, "every bundled example needs studio_run.runtime_seconds (tools/example_runs.py for generated ones)");
        // Studio loads the build tree's analysis plugins at startup (the
        // shards wait for s7spectral_sdk_smoke to build them). Skip only when
        // a plugin was not built; a built one that Studio missed is a failure.
        static const QStringList spectralTypes{"FourierCoefficient", "CrossCorrelation", "ArgMax", "Conv2D", "FFT2D",
                                               "VectorPSD", "VectorFFT", "WindowedFFT", "AudioBlockPSD"};
        for (const auto& element : json["schema"].toObject()["elements"].toArray()) {
            const auto type = element.toObject()["type"].toString();
            const auto variable = type == "WaveletCoefficient" ? "S7_GUI_WAVELET_PLUGIN"
                                  : spectralTypes.contains(type) ? "S7_GUI_SPECTRAL_PLUGIN" : nullptr;
            if (!variable || s7::ElementRegistry::instance().find(type.toStdString())) continue;
            const auto plugin = qEnvironmentVariable(variable);
            if (plugin.isEmpty() || !QFileInfo::exists(plugin)) QSKIP("Optional analysis plugin is not built (s7spectral_sdk_smoke)");
            QFAIL(qPrintable(QStringLiteral("Studio did not load %1 for %2").arg(plugin, type)));
        }
        const double dt = json.value("dt").toDouble(); QVERIFY(dt > 0);
        QVERIFY(fileAction("action.open", path));
        const bool analysisGallery = diagram.startsWith("surfaces/") || diagram.startsWith("complex_functions/") ||
            diagram.startsWith("frequency_response/") || diagram.startsWith("time_frequency/") || diagram.startsWith("analysis_elements/");
        if (analysisGallery) {
            const auto page = editor()->pageLayout();
            const QRectF bounds(0, 0, page.widthMm * 96 / 25.4, page.heightMm * 96 / 25.4);
            const auto nodes = scene()->elementNodes();
            for (std::size_t i = 0; i < nodes.size(); ++i) {
                const QRectF body(nodes[i]->pos(), QSizeF(nodes[i]->width(), nodes[i]->height()));
                QVERIFY2(bounds.contains(body), qPrintable(diagram + ": element outside sheet: " + QString::fromStdString(nodes[i]->id())));
                for (std::size_t j = 0; j < i; ++j) {
                    const QRectF other(nodes[j]->pos(), QSizeF(nodes[j]->width(), nodes[j]->height()));
                    QVERIFY2(!body.intersects(other), qPrintable(diagram + ": overlapping elements: " +
                        QString::fromStdString(nodes[i]->id()) + " / " + QString::fromStdString(nodes[j]->id())));
                }
                for (const auto& frame : scene()->textFrames())
                    QVERIFY2(!body.intersects(frame->sceneBoundingRect()), qPrintable(diagram + ": element overlaps notes"));
            }
            for (const auto& frame : scene()->textFrames())
                QVERIFY2(bounds.contains(frame->sceneBoundingRect()), qPrintable(diagram + ": notes outside sheet"));
        }
        auto* manager = window_->findChild<s7studio::viewers::ViewerManager*>(); QVERIFY(manager);
        QList<std::pair<QString, s7studio::viewers::ObservationViewer*>> viewers;
        for (const auto& node : json.value("diagram").toObject().value("nodes").toArray()) {
            const auto object = node.toObject();
            if (!object.value("observer").toBool()) continue;
            const auto type = object.value("type").toString(), id = object.value("id").toString();
            if (type == "PhaseTrajectory3D" && !graphicsAvailable_) continue;
            auto* viewer = manager->openObserver(type, id);
            QVERIFY2(viewer, qPrintable(type + ' ' + id));
            viewer->widget()->resize(publication ? QSize(1320, 820) : QSize(1100, 650));
            if (publication) {
                if (auto* retention = viewer->widget()->findChild<QSpinBox*>("live.samples")) retention->setValue(32768);
            }
            viewers.push_back({type + '-' + id, viewer});
        }
        if (viewers.isEmpty() && json.value("studio_run").toObject().contains("sweep_rates")) {
            QVERIFY(modalWorkflow([&] { action("action.runSweep")->trigger(); }, [](QDialog* dialog) {
                auto* buttons = dialog->findChild<QDialogButtonBox*>();
                if (!buttons || !buttons->button(QDialogButtonBox::Ok)->isEnabled()) return false;
                buttons->button(QDialogButtonBox::Ok)->click();
                return true;
            }));
            auto* viewer = window_->findChild<s7studio::viewers::SweepWindow*>(); QVERIFY(viewer);
            auto* progress = viewer->findChild<QLabel*>("sweep.progress"); QVERIFY(progress);
            QTRY_VERIFY2_WITH_TIMEOUT(progress->text().contains("Sweep complete"), qPrintable(progress->text()), 30000);
            capture(viewer, QFileInfo(path).completeBaseName() + "-sweep");
            viewer->close();
            return;
        }
        QVERIFY(!viewers.isEmpty());
        auto* runner = window_->findChild<s7studio::LocalSchemaRunner*>(); QVERIFY(runner);
        QSignalSpy completed(runner, &s7studio::LocalSchemaRunner::runCompleted);
        // A message box during the run is a defect of the example; report its
        // text rather than hang in its modal loop.
        QStringList dialogs;
        QTimer dismiss; dismiss.setInterval(50);
        connect(&dismiss, &QTimer::timeout, this, [&dialogs] {
            if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
                const auto* box = qobject_cast<QMessageBox*>(dialog);
                dialogs << (box ? box->windowTitle() + ": " + box->text() + ' ' + box->informativeText() : dialog->windowTitle());
                dialog->reject();
            }
        });
        QVERIFY(configureAndRun(seconds, std::round(1 / dt * 1e6) / 1e6));
        dismiss.start();
        // A refused run (see the Problems panel) never starts a worker.
        QTRY_VERIFY2(runner->isRunning() || completed.count() > 0 || !dialogs.isEmpty(), "the run did not start");
        QTRY_VERIFY_WITH_TIMEOUT(completed.count() > 0 || !dialogs.isEmpty(), 180000);
        QVERIFY2(dialogs.isEmpty(), qPrintable(dialogs.join('\n')));
        QVERIFY2(completed.last().at(0).toBool(), qPrintable(completed.last().value(1).toString()));
        const auto base = QString(diagram).replace('/', '_').remove(".s7diagram");
        QStringList problems;
        for (const auto& [name, viewer] : viewers) {
            if (publication && viewer->source()) {
                const auto status = viewer->source()->status();
                QVERIFY2(!status.incomplete(), qPrintable(status.storageError + ' ' + status.runError));
                QCOMPARE(status.captureDropped, std::uint64_t(0));
            }
            if (dynamic_cast<s7studio::ui::PhaseTrajectory3DViewWindow*>(viewer) ||
                dynamic_cast<s7studio::ui::PhasePortraitViewWindow*>(viewer)) {
                QTRY_VERIFY(viewer->source() && viewer->source()->status().finished);
                while (viewer->refreshSource()) {}
            }
            if (auto* surface = dynamic_cast<s7studio::viewers::SurfaceWindow*>(viewer)) {
                while (surface->refreshSource()) {}
                QVERIFY2(surface->error().isEmpty(), qPrintable(surface->error()));
                QVERIFY(surface->grid().complete());
            }
            if (auto* scope = dynamic_cast<s7studio::ui::ScopeViewWindow*>(viewer)) {
                QTRY_VERIFY(scope->source() && scope->source()->status().finished);
                while (scope->refreshSource()) {}
                QVERIFY(!scope->recording().series().isEmpty());
            }
            if (auto* map = dynamic_cast<s7studio::viewers::TimeFrequencyWindow*>(viewer)) {
                while (map->refreshSource()) {}
                QTRY_VERIFY_WITH_TIMEOUT(map->hasResult() || !map->error().isEmpty(), 30000);
                QVERIFY2(map->hasResult(), qPrintable(map->error()));
                QTRY_VERIFY_WITH_TIMEOUT(!map->isPreparingDisplay(), 10000);
                capture(map, base + '-' + name + "-STFT");
                map->setWavelet(true);
                QTRY_VERIFY_WITH_TIMEOUT(map->result()->metadata["method"].toString().contains("Morlet") || !map->error().isEmpty(), 30000);
                QVERIFY2(map->error().isEmpty(), qPrintable(map->error()));
            }
            if (auto* response = dynamic_cast<s7studio::viewers::ResponseWindow*>(viewer)) {
                while (response->refreshSource()) {}
                QTRY_VERIFY_WITH_TIMEOUT(response->hasResult() || !response->error().isEmpty(), 10000);
                QVERIFY2(response->hasResult(), qPrintable(response->error()));
                QTRY_VERIFY_WITH_TIMEOUT(!response->isPreparingDisplay(), 10000);
            }
            QTest::qWait(400);
            auto* widget = viewer->widget();
            if (publication) {
                if (auto* trajectory = dynamic_cast<s7studio::ui::PhaseTrajectory3DViewWindow*>(viewer)) {
                    trajectory->setViewPreset(s7studio::ui::PhaseTrajectory3DViewWindow::ViewPreset::Perspective);
                    auto* quick = widget->findChild<QQuickWidget*>(); QVERIFY(quick && quick->rootObject());
                    auto* camera = quick->rootObject()->findChild<QObject*>("viewer.camera"); QVERIFY(camera);
                    QVERIFY(camera->setProperty("z", 370.));
                }
                if (auto* fit = widget->findChild<QPushButton*>("live.timeScale.fitRun")) fit->click();
            }
            // The redisplay defect below showed at this size, not at 1100x650.
            if (diagram == "frequency_response/rlc.s7diagram" && dynamic_cast<s7studio::viewers::ResponseWindow*>(viewer)) { widget->resize(1320, 820); QTest::qWait(300); }
            if(diagram=="frequency_response/rlc.s7diagram" && dynamic_cast<s7studio::viewers::ResponseWindow*>(viewer)) {auto* reference=widget->findChild<QCheckBox*>("response.referenceModel");QVERIFY(reference);reference->setChecked(true);auto* cursor=widget->findChild<QDoubleSpinBox*>("response.frequency");QVERIFY(cursor);cursor->setValue(5);}
            if (diagram == "frequency_response/rlc.s7diagram" && dynamic_cast<s7studio::viewers::ResponseWindow*>(viewer)) {
                // The reference redisplays the visible Bode plot. Qt Graphs once
                // left the measured curve undrawn until a resize; both curves
                // must be painted (blue measured, translucent orange reference).
                auto* magnitude = widget->findChild<s7studio::viewers::LinePlotView*>("response.magnitude"); QVERIFY(magnitude);
                auto* response = dynamic_cast<s7studio::viewers::ResponseWindow*>(viewer);
                QTRY_VERIFY_WITH_TIMEOUT(!response->isPreparingDisplay(), 10000);
                // Grab the window as shown: grabbing the plot alone renders a
                // fresh frame, which hid the defect.
                const auto painted = [widget, magnitude] {
                    const QRect area(magnitude->mapTo(widget, QPoint(0, 0)), magnitude->size());
                    const auto image = widget->grab(area).toImage();
                    const auto near = [](QColor a, QColor b) {
                        return std::abs(a.red() - b.red()) < 25 && std::abs(a.green() - b.green()) < 25 && std::abs(a.blue() - b.blue()) < 25;
                    };
                    int measured = 0, reference = 0;
                    for (int y = 0; y < image.height(); ++y)
                        for (int x = 0; x < image.width(); ++x) {
                            const QColor pixel = image.pixelColor(x, y);
                            measured += near(pixel, QColor("#1565c0"));
                            reference += near(pixel, QColor(234, 180, 118));
                        }
                    return measured > 50 && reference > 50;
                };
                QTRY_VERIFY2_WITH_TIMEOUT(painted(), "the Bode plot does not draw both the measured and the reference curve", 10000);
            }
            widget->raise();
            const auto checkPlots = [&](const QString& view) {
                for (auto* plot : widget->findChildren<s7studio::viewers::LinePlotView*>())
                    if (plot->isVisible())
                        if (const auto problem = plotRangeProblem(plot); !problem.isEmpty())
                            problems << QString("%1 %2 %3: %4").arg(diagram, name, view, problem);
            };
            auto* tabs = widget->findChild<QTabWidget*>(dynamic_cast<s7studio::ui::ScopeViewWindow*>(viewer)
                ? QStringLiteral("scope.analysisTabs") : QStringLiteral("live.views"));
            if(!tabs)tabs=widget->findChild<QTabWidget*>("response.views");
            if(!tabs)tabs=widget->findChild<QTabWidget*>("timeFrequency.views");
            if (auto* analyze = widget->findChild<QPushButton*>("scope.analyze"); analyze && analyze->isEnabled() && !lorenzOverview) analyze->click();
            const int pages = lorenzOverview ? 1 : (tabs ? tabs->count() : 1);
            for (int page = 0; page < pages; ++page) {
                if (tabs) tabs->setCurrentIndex(page);
                if (publication && diagram == "signal_measurement/am_coherent_detection.s7diagram" &&
                    name.endsWith("carrier_live") && tabs && tabs->tabText(page) == "Spectrum") {
                    auto* channel = widget->findChild<QComboBox*>("spectrum.channel"); QVERIFY(channel);
                    const auto index = channel->findText("carrier_live/carrier", Qt::MatchStartsWith);
                    QVERIFY(index >= 0); channel->setCurrentIndex(index);
                }
                QTest::qWait(page ? 1200 : 400);
                const auto view = tabs ? tabs->tabText(page).replace(' ', "").replace('/', "") : QStringLiteral("view");
                if (!dynamic_cast<s7studio::ui::PhaseTrajectory3DViewWindow*>(viewer)) checkPlots(view);
                capture(widget, base + '-' + name + '-' + view);
            }
            if (tabs) tabs->setCurrentIndex(0);
            if (dynamic_cast<s7studio::viewers::SurfaceWindow*>(viewer)) {
                auto* presentation = widget->findChild<QComboBox*>("surface.presentation"); QVERIFY(presentation);
                for (int mode : {1, 2}) {
                    presentation->setCurrentIndex(mode); QTest::qWait(150);
                    capture(widget, base + '-' + name + (mode == 1 ? "-Wireframe" : "-Heatmap"));
                }
                presentation->setCurrentIndex(0);
            }
        }
        // Normal captures include observer previews; publication captures fit
        // the complete graph in the larger window.
        if (publication) {
            for (auto* dock : window_->findChildren<QDockWidget*>()) dock->hide();
            action("action.fitDiagram")->trigger();
        }
        capture(window_.get(), base + "-studio");
        if (lorenzOverview) {
            // Capture one actual desktop with the model and both observers;
            // do not assemble separate window images or alter recorded data.
            s7studio::ui::ScopeViewWindow* scope = nullptr;
            s7studio::ui::PhaseTrajectory3DViewWindow* trajectory = nullptr;
            for (const auto& [name, viewer] : viewers) {
                viewer->widget()->hide();
                if (name == "Scope-base_scope") scope = dynamic_cast<s7studio::ui::ScopeViewWindow*>(viewer);
                if (name == "PhaseTrajectory3D-base_trajectory") trajectory = dynamic_cast<s7studio::ui::PhaseTrajectory3DViewWindow*>(viewer);
            }
            QVERIFY(scope && trajectory);
            QCOMPARE(trajectory->points().size(), qsizetype(160000));
            QCOMPARE(scope->recording().series().size(), std::size_t(3));
            auto* screen = QGuiApplication::primaryScreen(); QVERIFY(screen);
            QVERIFY2(screen->size().width() >= 2400 && screen->size().height() >= 1500,
                     "Lorenz overview needs a 2400x1500 or larger private display");
            window_->setGeometry(0, 0, 2400, 620);
            trajectory->setGeometry(0, 620, 1200, 880);
            scope->setGeometry(1200, 620, 1200, 880);
            scope->show(); trajectory->show();
            QTest::qWait(500);
            auto* view = editor()->findChild<QGraphicsView*>(); QVERIFY(view);
            QRectF modelBounds;
            for (const auto& node : scene()->elementNodes()) {
                if (QString::fromStdString(node->id()).startsWith("base_"))
                    modelBounds = modelBounds.united(QRectF(node->pos(), QSizeF(node->width(), node->height())));
            }
            QVERIFY(!modelBounds.isEmpty());
            view->resetTransform();
            view->fitInView(modelBounds.adjusted(-100, -40, 100, 40), Qt::KeepAspectRatio);
            view->centerOn(modelBounds.center());
            trajectory->setViewPreset(s7studio::ui::PhaseTrajectory3DViewWindow::ViewPreset::Perspective);
            auto* quick = trajectory->findChild<QQuickWidget*>(); QVERIFY(quick && quick->rootObject());
            auto* camera = quick->rootObject()->findChild<QObject*>("viewer.camera"); QVERIFY(camera);
            QVERIFY(camera->setProperty("z", 370.));
            for (auto* check : scope->findChildren<QCheckBox*>())
                if (check->text() == "Fit full run") check->setChecked(false);
            scope->plotView()->setXRange(20, 40);
            auto* visibleRange = scope->findChild<QPushButton*>("scope.visibleAnalysisRange"); QVERIFY(visibleRange);
            visibleRange->click();
            window_->raise(); scope->raise(); trajectory->raise();
            QTest::qWait(1500);
            const auto directory = qEnvironmentVariable("S7_USABILITY_CAPTURE_DIR");
            QVERIFY(!directory.isEmpty());
            QVERIFY(screen->grabWindow(0, 0, 0, 2400, 1500).save(directory + "/lorenz-overview.png"));
        }
        for (const auto& problem : problems) qWarning().noquote() << "plot range:" << problem;
        if (qEnvironmentVariableIsEmpty("S7_EXAMPLES_REPORT_ONLY")) QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }
    // Opt-in publication capture of an example that opens a real sound device
    // or radio, which bundledExamplesRunAndRender always skips:
    //   S7_GUI_HARDWARE_CAPTURE=audio/microphone_spectrum.s7diagram
    //   S7_USABILITY_CAPTURE_DIR=<dir> [S7_GUI_HARDWARE_SECONDS=20]
    //   PIPEWIRE_RUNTIME_DIR=$XDG_RUNTIME_DIR (run_gui_test.py gives the test
    //   its own runtime directory, which has no PipeWire socket)
    // Runs the continuous example, saves every observer view every 2 seconds
    // (pick the frame with the wanted sound), then stops the run.
    void hardwareExampleCapture() {
        const auto diagram = qEnvironmentVariable("S7_GUI_HARDWARE_CAPTURE");
        const auto directory = qEnvironmentVariable("S7_USABILITY_CAPTURE_DIR");
        if (diagram.isEmpty() || directory.isEmpty())
            QSKIP("Opt-in: set S7_GUI_HARDWARE_CAPTURE and S7_USABILITY_CAPTURE_DIR to open a real device");
        const double seconds = qEnvironmentVariable("S7_GUI_HARDWARE_SECONDS", "20").toDouble();
        QVERIFY(seconds >= 2);
        const auto path = QString(S7_GUI_EXAMPLES_DIR) + '/' + diagram;
        QFile file(path); QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(path));
        const auto json = QJsonDocument::fromJson(file.readAll()).object();
        const double dt = json.value("dt").toDouble(); QVERIFY(dt > 0);
        QVERIFY(fileAction("action.open", path));
        auto* manager = window_->findChild<s7studio::viewers::ViewerManager*>(); QVERIFY(manager);
        QList<std::pair<QString, s7studio::viewers::ObservationViewer*>> viewers;
        for (const auto& node : json.value("diagram").toObject().value("nodes").toArray()) {
            const auto object = node.toObject();
            if (!object.value("observer").toBool()) continue;
            const auto type = object.value("type").toString(), id = object.value("id").toString();
            auto* viewer = manager->openObserver(type, id); QVERIFY2(viewer, qPrintable(type + ' ' + id));
            viewer->widget()->resize(1320, 820);
            viewers.push_back({type + '-' + id, viewer});
        }
        QVERIFY(!viewers.isEmpty());
        auto* runner = window_->findChild<s7studio::LocalSchemaRunner*>(); QVERIFY(runner);
        QSignalSpy completed(runner, &s7studio::LocalSchemaRunner::runCompleted);
        QVERIFY(configureAndRun(-1, std::round(1 / dt * 1e6) / 1e6));
        QTRY_VERIFY2(runner->isRunning() || completed.count() > 0, "the run did not start");
        QVERIFY2(completed.isEmpty(), qPrintable(completed.isEmpty() ? QString() : completed.last().value(1).toString()));
        const auto base = QString(diagram).replace('/', '_').remove(".s7diagram");
        for (int shot = 0; shot * 2 < seconds; ++shot) {
            QTest::qWait(2000);
            QVERIFY2(runner->isRunning(), qPrintable("the device run ended early: " +
                (completed.isEmpty() ? QString() : completed.last().value(1).toString())));
            for (const auto& [name, viewer] : viewers) {
                auto* widget = viewer->widget(); widget->raise();
                const auto suffix = QString("-%1").arg(shot, 2, 10, QChar('0'));
                if (auto* bars = widget->findChild<QRadioButton*>("spectrum.style.bars")) {
                    auto* curve = widget->findChild<QRadioButton*>("spectrum.style.curve"); QVERIFY(curve);
                    bars->setChecked(true); QTest::qWait(300);
                    capture(widget, base + '-' + name + "-Bars" + suffix);
                    curve->setChecked(true); QTest::qWait(300);
                    capture(widget, base + '-' + name + "-Curve" + suffix);
                    bars->setChecked(true);
                    continue;
                }
                auto* tabs = widget->findChild<QTabWidget*>("live.views");
                for (int page = 0; page < (tabs ? tabs->count() : 1); ++page) {
                    if (tabs) tabs->setCurrentIndex(page);
                    QTest::qWait(300);
                    const auto view = tabs ? tabs->tabText(page).replace(' ', "").replace('/', "") : QStringLiteral("view");
                    capture(widget, base + '-' + name + '-' + view + suffix);
                }
            }
        }
        action("action.stop")->trigger(); QTRY_VERIFY_WITH_TIMEOUT(!runner->isRunning(), 10000);
        QTRY_VERIFY(completed.count() > 0); QVERIFY2(completed.last().at(0).toBool(), qPrintable(completed.last().value(1).toString()));
    }
    void menuOrganizationAndTracePolicy() {
        QStringList names;
        for (auto* entry : window_->menuBar()->actions()) {
            QVERIFY(entry->menu()); names.append(entry->menu()->objectName());
        }
        QCOMPARE(names, QStringList({"menu.file", "menu.edit", "menu.view", "menu.diagram",
                                    "menu.run", "menu.nodes", "menu.tools", "menu.settings", "menu.help"}));
        auto* view = window_->findChild<QMenu*>("menu.view");
        auto* diagram = window_->findChild<QMenu*>("menu.diagram");
        auto* run = window_->findChild<QMenu*>("menu.run");
        auto* nodes = window_->findChild<QMenu*>("menu.nodes");
        auto* page = window_->findChild<QMenu*>("menu.page");
        QVERIFY(view && diagram && run && nodes && page);
        QVERIFY(view->actions().contains(action("action.fitDiagram")));
        QVERIFY(!diagram->actions().contains(action("action.fitDiagram")));
        QVERIFY(diagram->actions().contains(page->menuAction()));
        QVERIFY(nodes->actions().contains(action("action.deploy")));
        QVERIFY(!run->actions().contains(action("action.deploy")));
        QVERIFY(!window_->findChild<QAction*>("action.trustedNetworks"));
        auto* keep = action("action.keepScopeTraces"); QVERIFY(keep);
        QVERIFY(run->actions().contains(keep)); QVERIFY(!view->actions().contains(keep));
        activateMenu("menu.run", keep);
        QVERIFY(keep->isChecked());
        QVERIFY(!window_->currentDocument().as_object().at("studio_run").as_object().at("clear_scope_traces").as_bool());
        QVERIFY(dialogAction("action.runConfiguration", [](QDialog* dialog) {
            auto* check = dialog->findChild<QCheckBox*>("run.keepScopeTraces");
            if (!check || !check->isChecked() || check->text() != "Keep Previous Scope Traces") return false;
            check->setChecked(false);
            QTest::mouseClick(dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok), Qt::LeftButton);
            return true;
        }));
        QVERIFY(!keep->isChecked());
        QVERIFY(window_->currentDocument().as_object().at("studio_run").as_object().at("clear_scope_traces").as_bool());
        activateMenu("menu.diagram", page->menuAction());
        QTRY_VERIFY(page->isVisible());
        page->setActiveAction(action("action.paperA5")); QTest::keyClick(page, Qt::Key_Return);
        QCOMPARE(std::min(editor()->pageLayout().widthMm, editor()->pageLayout().heightMm), 148.);
        activateMenu("menu.diagram", action("action.drawWire"));
        QCOMPARE(scene()->mode(), s7studio::diagram::DiagramScene::DrawMode);
        activateMenu("menu.diagram", action("action.selectMove"));
        QCOMPARE(scene()->mode(), QSchematic::Scene::NormalMode);
        QVERIFY(action("action.selectMove")->isChecked());
    }
    void editingMenuTextFocus() {
        window_->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        auto node = scene()->addElement({"source", "Constant", {{"value", 1.}}, {}, {}, "Source"}, {0, 0});
        QVERIFY(node); node->setSelected(true);
        auto* picker = window_->findChild<s7studio::ui::ElementPickerPanel*>(); QVERIFY(picker);
        auto* search = picker->findChild<QLineEdit*>(); QVERIFY(search);
        search->setFocus(); QTRY_VERIFY(search->hasFocus());
        QTest::keyClicks(search, "text");
        activateMenu("menu.edit", action("action.selectAll"));
        QCOMPARE(search->selectedText(), QStringLiteral("text"));
        activateMenu("menu.edit", action("action.copy"));
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("text"));
        activateMenu("menu.edit", action("action.delete"));
        QVERIFY(search->text().isEmpty()); QVERIFY(scene()->elementNode("source"));
        activateMenu("menu.edit", action("action.undo"));
        QCOMPARE(search->text(), QStringLiteral("text"));
        auto* view = editor()->findChild<QGraphicsView*>(); QVERIFY(view);
        view->setFocus(); QTRY_VERIFY(view->hasFocus());
        QTest::keyClick(view->viewport(), Qt::Key_Delete);
        QVERIFY(!scene()->elementNode("source"));
        QTest::keyClick(view->viewport(), Qt::Key_Z, Qt::ControlModifier);
        QVERIFY(scene()->elementNode("source"));
        QCOMPARE(action("action.copy")->shortcut(), QKeySequence(QKeySequence::Copy));
        QVERIFY(!action("action.copy")->text().contains('\t'));
    }
    void exampleFileChooser() {
        const auto before = window_->currentDocument();
        const QDir app(QCoreApplication::applicationDirPath());
        QString expected = QString(S7_GUI_EXAMPLES_DIR);
        for (const auto& base : {QStringLiteral("../share/s7"), QStringLiteral("share/s7")}) {
            if (QFileInfo(app.filePath(base)).isDir()) { expected = QDir::cleanPath(app.filePath(base + "/examples")); break; }
        }
        QVERIFY(modalWorkflow([this] { activateMenu("menu.file", action("action.examples")); }, [&](QDialog* dialog) {
            auto* file = qobject_cast<QFileDialog*>(dialog);
            if (!file || file->directory().absolutePath() != expected || !file->nameFilters().front().contains("*.s7diagram")) return false;
            capture(file, "example-file-chooser", true);
            file->reject(); return true;
        }));
        QCOMPARE(window_->currentDocument(), before);
        QVERIFY(dialogAction("action.examples", [&](QDialog* dialog) {
            return selectFile(dialog, expected + "/linear/rc_charge_euler.s7diagram");
        }));
        QVERIFY(scene()->elementNode("state"));
        // Save uses a new destination, never the bundled source file.
        const auto copy = temporary_.filePath("example-copy.s7diagram");
        QVERIFY(fileAction("action.save", copy)); QVERIFY(QFileInfo::exists(copy));
    }
    void exampleReplacementSafety() {
        const auto input = temporary_.filePath("existing.s7diagram");
        QVERIFY(QFile::copy(QString(S7_GUI_EXAMPLES_DIR) + "/linear/rc_charge_euler.s7diagram", input));
        QVERIFY(fileAction("action.open", input));
        QVERIFY(scene()->addElement({"unsaved", "Constant", {}, {}, {}, "Unsaved"}, {0, 0}));
        const auto pending = window_->currentDocument();
        auto* runner = window_->findChild<s7studio::LocalSchemaRunner*>(); QVERIFY(runner);
        runner->run(pending.as_object().at("schema"), .001, -1, {});
        QTRY_VERIFY(runner->isRunning()); runner->pause(); QTRY_VERIFY(runner->isPaused());
        const auto example = QString(S7_GUI_EXAMPLES_DIR) + "/linear/rc_discharge_euler.s7diagram";
        const auto openExample = [&](const QString& path) {
            QVERIFY(QMetaObject::invokeMethod(window_.get(), "openExampleDiagram", Qt::DirectConnection, Q_ARG(QString, path)));
        };
        QVERIFY(modalWorkflow([&] { openExample(example); }, [](QDialog* dialog) {
            auto* box = qobject_cast<QMessageBox*>(dialog); if (!box) return false;
            QTest::mouseClick(box->button(QMessageBox::Cancel), Qt::LeftButton); return true;
        }));
        QCOMPARE(window_->currentDocument(), pending);
        QVERIFY(runner->isPaused());
        const auto invalid = temporary_.filePath("bad-example.s7diagram");
        QFile broken(invalid); QVERIFY(broken.open(QIODevice::WriteOnly));
        broken.write("{\"document_kind\":\"s7.diagram\",\"schema\":{\"elements\":[{\"id\":\"x\",\"type\":\"Constant\"},{\"id\":\"x\",\"type\":\"Constant\"}],\"connections\":[]}}"); broken.close();
        QVERIFY(modalWorkflow([&] { openExample(invalid); }, [](QDialog* dialog) {
            auto* box = qobject_cast<QMessageBox*>(dialog); if (!box || !box->text().contains("twice")) return false;
            QTest::mouseClick(box->button(QMessageBox::Ok), Qt::LeftButton); return true;
        }));
        QCOMPARE(window_->currentDocument(), pending);
        QVERIFY(runner->isPaused());
        QVERIFY(modalWorkflow([&] { openExample(example); }, [](QDialog* dialog) {
            auto* box = qobject_cast<QMessageBox*>(dialog); if (!box) return false;
            QTest::mouseClick(box->button(QMessageBox::Save), Qt::LeftButton); return true;
        }));
        QFile saved(input); QVERIFY(saved.open(QIODevice::ReadOnly));
        QVERIFY(saved.readAll().contains("unsaved"));
        saved.close();
        QVERIFY(!scene()->elementNode("unsaved"));
        QCOMPARE(runner->state(), s7studio::RunState::Idle);
        window_->openPath(input);
        QVERIFY(scene()->addElement({"second_unsaved", "Constant", {}, {}, {}, "Unsaved"}, {0, 0}));
        const auto failedSaveDocument = window_->currentDocument();
        QVERIFY(QFile::rename(input, input + ".preserved")); QVERIFY(QDir{}.mkdir(input));
        bool saveFailed = false;
        QTimer responder;
        connect(&responder, &QTimer::timeout, this, [&] {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (!box) return;
            if (box->windowTitle() == "Unsaved changes") QTest::mouseClick(box->button(QMessageBox::Save), Qt::LeftButton);
            else if (box->windowTitle() == "Save failed") { saveFailed = true; QTest::mouseClick(box->button(QMessageBox::Ok), Qt::LeftButton); }
        });
        responder.start(10); openExample(example); responder.stop();
        QVERIFY(saveFailed); QCOMPARE(window_->currentDocument(), failedSaveDocument);
        QVERIFY(modalWorkflow([&] { openExample(example); }, [](QDialog* dialog) {
            auto* box = qobject_cast<QMessageBox*>(dialog); if (!box) return false;
            QTest::mouseClick(box->button(QMessageBox::Discard), Qt::LeftButton); return true;
        }));
        QVERIFY(!scene()->elementNode("second_unsaved"));
    }
    void textFrameFontDefaultsAndExamples() {
        auto* size = window_->findChild<QSpinBox*>("frame.toolbarFontSize"); QVERIFY(size);
        QCOMPARE(size->value(), 10); QCOMPARE(size->minimum(), 1);
        s7studio::diagram::TextFrameNode defaults("default", {});
        QCOMPARE(defaults.params().at("font_size").as_int64(), 10);
        s7studio::diagram::TextFrameNode small("small", {{"font_size", 4}});
        QCOMPARE(small.params().at("font_size").as_int64(), 4);
        QVERIFY(fileAction("action.open", QString(S7_GUI_EXAMPLES_DIR) + "/2int_osc_phase_portrait.s7diagram"));
        auto frames = scene()->textFrames(); QVERIFY(!frames.empty());
        scene()->clearSelection(); frames.front()->setSelected(true);
        QVERIFY(dialogAction("action.textFrameFont", [](QDialog* dialog) {
            auto* points = dialog->findChild<QSpinBox*>("frame.fontSize"); if (!points) return false;
            points->setValue(4);
            QTest::mouseClick(dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok), Qt::LeftButton); return true;
        }));
        QCOMPARE(frames.front()->params().at("font_size").as_int64(), 4);
        int framesChecked = 0;
        QStringList diagrams;
        for (const auto& directory : {QString(S7_GUI_EXAMPLES_DIR), QString(S7_GUI_EDUCATION_DIR)}) {
            QDirIterator files(directory, {"*.s7diagram"}, QDir::Files, QDirIterator::Subdirectories);
            while (files.hasNext()) diagrams << files.next();
        }
        for (const auto& path : diagrams) {
            QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly));
            const auto root = QJsonDocument::fromJson(file.readAll()).object();
            for (const auto& value : root["diagram"].toObject()["text_frames"].toArray()) {
                ++framesChecked;
                QVERIFY2(value.toObject()["params"].toObject()["font_size"].toInt() >= 10, qPrintable(file.fileName()));
            }
        }
        QVERIFY(framesChecked >= 62);
    }
    void toolbarPaletteChanges() {
        const auto previous = QApplication::palette();
        const auto restore = qScopeGuard([previous] { QApplication::setPalette(previous); });
        const auto icon = action("action.runConfiguration")->icon();
        auto* toolbar = window_->findChild<QToolBar*>("toolbar.run"); QVERIFY(toolbar);
        for (const bool dark : {false, true}) {
            const QColor background = dark ? QColor("#202020") : QColor("#eeeeee");
            const QColor foreground = dark ? QColor("#ffffff") : QColor("#101010");
            const QColor disabled = dark ? QColor("#999999") : QColor("#666666");
            auto palette = previous;
            palette.setColor(QPalette::Button, background); palette.setColor(QPalette::ButtonText, foreground);
            palette.setColor(QPalette::Disabled, QPalette::ButtonText, disabled);
            QApplication::setPalette(palette); QCoreApplication::processEvents();
            for (const auto mode : {QIcon::Normal, QIcon::Disabled}) {
                const auto image = icon.pixmap(QSize(24, 24), mode).toImage();
                int pixels = 0;
                const auto expected = mode == QIcon::Normal ? foreground : disabled;
                for (int y = 0; y < image.height(); ++y) for (int x = 0; x < image.width(); ++x) {
                    const auto color = image.pixelColor(x, y);
                    if (color.alpha() > 200) {
                        ++pixels;
                        // Premultiplied alpha round-trips can change a channel
                        // by one level at antialiased SVG edges.
                        QVERIFY(std::abs(color.red() - expected.red()) <= 2);
                        QVERIFY(std::abs(color.green() - expected.green()) <= 2);
                        QVERIFY(std::abs(color.blue() - expected.blue()) <= 2);
                    }
                }
                QVERIFY(pixels > 0);
            }
            const auto image = toolbar->grab().toImage(); int matching = 0;
            for (int y = 0; y < image.height(); ++y) for (int x = 0; x < image.width(); ++x)
                matching += image.pixelColor(x, y).rgb() == background.rgb();
            QVERIFY(matching > image.width() * image.height() / 3);
            capture(toolbar, dark ? "run-toolbar-dark" : "run-toolbar-light", true);
        }
    }
    void diagramZoomShortcuts_data() {
        QTest::addColumn<int>("key");
        QTest::addColumn<Qt::KeyboardModifiers>("modifiers");
        QTest::newRow("equal") << int(Qt::Key_Equal) << Qt::KeyboardModifiers(Qt::ControlModifier);
        QTest::newRow("plus") << int(Qt::Key_Plus) << Qt::KeyboardModifiers(Qt::ControlModifier);
        QTest::newRow("shift-plus") << int(Qt::Key_Plus) << Qt::KeyboardModifiers(Qt::ControlModifier | Qt::ShiftModifier);
        QTest::newRow("keypad-plus") << int(Qt::Key_Plus) << Qt::KeyboardModifiers(Qt::ControlModifier | Qt::KeypadModifier);
    }
    void diagramZoomShortcuts() {
        QFETCH(int, key);
        QFETCH(Qt::KeyboardModifiers, modifiers);
        window_->raise(); window_->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        auto* view = editor()->findChild<QGraphicsView*>(); QVERIFY(view);
        view->setFocus();
        QTRY_VERIFY(view->hasFocus());
        editor()->resetZoom();
        QSignalSpy zoomed(view, SIGNAL(zoomChanged(qreal))); QVERIFY(zoomed.isValid());
        QTest::keyClick(view->viewport(), Qt::Key(key), modifiers);
        QCOMPARE(zoomed.count(), 1);
        QVERIFY(std::abs(view->transform().m11() - 1.15) < 1e-6);
        zoomed.clear();
        QTest::keyClick(view->viewport(), Qt::Key_Minus, Qt::ControlModifier);
        QCOMPARE(zoomed.count(), 1);
        QVERIFY(std::abs(view->transform().m11() - 1.0) < 1e-6);
    }
    void diagramZoomFocusAndOtherInputs() {
        window_->raise(); window_->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        auto* view = editor()->findChild<QGraphicsView*>(); QVERIFY(view);
        editor()->resetZoom();
        // Canvas zoom shortcuts must leave focused library text entry alone.
        auto* picker = window_->findChild<s7studio::ui::ElementPickerPanel*>(); QVERIFY(picker);
        auto* search = picker->findChild<QLineEdit*>(); QVERIFY(search);
        search->setFocus(); QTRY_VERIFY(search->hasFocus());
        const auto before = view->transform();
        QTest::keyClick(search, Qt::Key_Plus, Qt::ControlModifier);
        QCOMPARE(view->transform(), before);
        QTest::keyClick(search, Qt::Key_Equal, Qt::ControlModifier);
        QCOMPARE(view->transform(), before);
        QTest::keyClick(search, Qt::Key_Minus, Qt::ControlModifier);
        QCOMPARE(view->transform(), before);
        QTest::keyClicks(search, "Gain"); QCOMPARE(search->text(), QStringLiteral("Gain"));

        auto* zoomIn = action("action.zoomIn"); auto* zoomOut = action("action.zoomOut");
        QVERIFY(zoomIn && zoomOut);
        // Activate the visible View menu through keyboard dispatch.
        QMenu* viewMenu = nullptr;
        for (auto* menu : window_->menuBar()->findChildren<QMenu*>())
            if (menu->actions().contains(zoomIn)) viewMenu = menu;
        QVERIFY(viewMenu);
        viewMenu->popup(window_->menuBar()->mapToGlobal(QPoint(0, window_->menuBar()->height())));
        QTRY_VERIFY(viewMenu->isVisible());
        viewMenu->setActiveAction(zoomIn);
        QTest::keyClick(viewMenu, Qt::Key_Return);
        QTRY_VERIFY(!viewMenu->isVisible());
        QVERIFY(std::abs(view->transform().m11() - 1.15) < 1e-6);
        view->setFocus(); QTRY_VERIFY(view->hasFocus());
        const QPoint position = view->viewport()->rect().center();
        QWheelEvent wheel(QPointF(position), QPointF(view->viewport()->mapToGlobal(position)),
            QPoint(), QPoint(0, -120), Qt::NoButton, Qt::ControlModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(view->viewport(), &wheel);
        QVERIFY(std::abs(view->transform().m11() - 1.0) < 1e-6);

        // A nested editor receives zoom; its inactive root keeps its scale.
        auto nested = scene()->addElement({"nested", "Schema", {}, boost::json::object{
            {"name", "nested"}, {"elements", boost::json::array{}}, {"connections", boost::json::array{}}}, {}, "Plant"}, {0, 0});
        QVERIFY(nested);
        auto* schemaTabs = window_->findChild<s7studio::SchemaTabs*>(); QVERIFY(schemaTabs);
        auto* child = schemaTabs->open(editor(), "nested"); QVERIFY(child);
        auto* childView = child->findChild<QGraphicsView*>(); QVERIFY(childView);
        QCoreApplication::processEvents();
        child->resetZoom(); childView->setFocus(); QTRY_VERIFY(childView->hasFocus());
        QTest::keyClick(childView->viewport(), Qt::Key_Equal, Qt::ControlModifier);
        QVERIFY(std::abs(childView->transform().m11() - 1.15) < 1e-6);
        QVERIFY(std::abs(view->transform().m11() - 1.0) < 1e-6);
    }
    void runToolbarPresentation() {
        auto* toolbar = window_->findChild<QToolBar*>("toolbar.run"); QVERIFY(toolbar);
        QCOMPARE(toolbar->actions().size(), 7);
        auto* configure = action("action.runConfiguration"); QVERIFY(configure);
        auto* sweep = action("action.runSweep"); QVERIFY(sweep);
        auto* run = action("action.run"); QVERIFY(run);
        auto* menu = window_->findChild<QMenu*>("menu.run"); QVERIFY(menu);
        QVERIFY(menu->actions().contains(sweep));
        QCOMPARE(sweep->text(), QStringLiteral("Run Sweep…"));
        QCOMPARE(toolbar->actions().indexOf(sweep), toolbar->actions().indexOf(run) + 1);
        const auto sweepIcon = sweep->icon().pixmap(toolbar->iconSize());
        QVERIFY(!sweepIcon.isNull());
        QVERIFY(sweepIcon.toImage() != run->icon().pixmap(toolbar->iconSize()).toImage());
        QCOMPARE(toolbar->actions().indexOf(configure), toolbar->actions().indexOf(action("action.stop")) + 1);
        // Real hover must show descriptions even when a button is disabled.
        const auto checkTooltip = [&](QAction* command) {
            auto* button = qobject_cast<QToolButton*>(toolbar->widgetForAction(command));
            QVERIFY(button);
            window_->activateWindow();
            QVERIFY(QTest::qWaitForWindowActive(window_.get()));
            QTest::mouseMove(window_->menuBar(), window_->menuBar()->rect().center());
            QToolTip::hideText();
            QTRY_VERIFY(!QToolTip::isVisible());
            QTest::mouseMove(button, button->rect().center());
            QTRY_VERIFY2_WITH_TIMEOUT(QToolTip::isVisible(), qPrintable(command->text()), 3000);
            QTRY_COMPARE(QToolTip::text(), command->toolTip());
        };
        window_->raise(); window_->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        QVERIFY(!action("action.pause")->isEnabled());
        for (auto* command : toolbar->actions()) {
            auto* button = qobject_cast<QToolButton*>(toolbar->widgetForAction(command)); QVERIFY(button);
            QCOMPARE(button->toolButtonStyle(), Qt::ToolButtonIconOnly);
            QVERIFY(!command->icon().isNull());
            QVERIFY(!command->toolTip().isEmpty());
            QVERIFY(command->toolTip() != command->text());
            auto* accessible = QAccessible::queryAccessibleInterface(button); QVERIFY(accessible);
            // Qt omits a dialog-opening ellipsis from the accessible name.
            QCOMPARE(accessible->text(QAccessible::Name), QString(command->text()).remove("...").remove(QChar(0x2026)));
            checkTooltip(command);
        }
        capture(toolbar, "run-toolbar-idle", true);
        // Hover needs a sustained run, without unrelated full-run recording I/O.
        QVERIFY(scene()->addElement({"source", "Constant", {{"value", 1.0}}, {}, {}, "Source"}, {0, 0}));
        auto* runner = window_->findChild<s7studio::LocalSchemaRunner*>(); QVERIFY(runner);
        QVERIFY(modalWorkflow([&] { QTest::mouseClick(toolbar->widgetForAction(configure), Qt::LeftButton); }, [](QDialog* dialog) {
            if (dialog->objectName() != QStringLiteral("dialog.runConfiguration")) return false;
            dialog->findChild<QDoubleSpinBox*>("run.duration")->setValue(-1);
            dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
            return true;
        }));
        QCOMPARE(runner->state(), s7studio::RunState::Idle);
        QVERIFY(!modalWorkflow([&] { QTest::mouseClick(toolbar->widgetForAction(action("action.run")), Qt::LeftButton); },
            [](QDialog* dialog) { dialog->reject(); return true; }));
        QTRY_VERIFY(runner->isRunning());
        QTRY_VERIFY(!action("action.run")->isEnabled());
        checkTooltip(action("action.run"));
        capture(toolbar, "run-toolbar-running", true);
        QTest::mouseClick(toolbar->widgetForAction(action("action.pause")), Qt::LeftButton);
        QTRY_VERIFY(runner->isPaused());
        QTRY_VERIFY(action("action.resume")->isEnabled());
        capture(toolbar, "run-toolbar-paused", true);
        QTest::mouseClick(toolbar->widgetForAction(action("action.resume")), Qt::LeftButton);
        QTRY_VERIFY(!runner->isPaused());
        QTest::mouseClick(toolbar->widgetForAction(action("action.stop")), Qt::LeftButton);
        QTRY_VERIFY(!runner->isRunning());
        QTRY_VERIFY(action("action.run")->isEnabled());
        capture(toolbar, "run-toolbar-stopped", true);
        QTest::mouseClick(toolbar->widgetForAction(action("action.reset")), Qt::LeftButton);
        QCOMPARE(runner->state(), s7studio::RunState::Idle);
    }
    void keyboardRunShortcuts() {
        QVERIFY(fileAction("action.open", QString(S7_GUI_EXAMPLES_DIR) + "/linear/rlc_step_symplectic.s7diagram"));
        const auto saved = window_->currentDocument();
        window_->raise(); window_->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        auto* view = editor()->findChild<QGraphicsView*>(); QVERIFY(view); view->setFocus();
        QVERIFY(modalWorkflow([view] { QTest::keyClick(view->viewport(), Qt::Key_R, Qt::ControlModifier | Qt::ShiftModifier); }, [](QDialog* dialog) {
            auto* duration = dialog->findChild<QDoubleSpinBox*>("run.duration");
            if (!duration) return false;
            duration->setValue(-1);
            dialog->reject(); return true;
        }));
        QCOMPARE(window_->currentDocument(), saved);
        auto* runner = window_->findChild<s7studio::LocalSchemaRunner*>(); QVERIFY(runner);
        QVERIFY(!runner->isRunning());
        QVERIFY(configureDuration(-1));
        window_->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        view->setFocus();
        QVERIFY(!modalWorkflow([view] { QTest::keyClick(view->viewport(), Qt::Key_F5); },
            [](QDialog* dialog) { dialog->reject(); return true; }));
        QTRY_VERIFY(runner->isRunning());
        window_->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        view->setFocus(); QTest::keyClick(view->viewport(), Qt::Key_F5, Qt::ShiftModifier);
        QTRY_VERIFY(!runner->isRunning());
    }
    void engineeringErrorFeedback() {
        QVERIFY(fileAction("action.open", QString(S7_GUI_EXAMPLES_DIR) + "/linear/rlc_step_symplectic.s7diagram"));
        auto* runner = window_->findChild<s7studio::LocalSchemaRunner*>(); QVERIFY(runner);
        auto node = scene()->elementNode("state"); QVERIFY(node);
        auto broken = node->element(); broken.type = "UnavailableEngineeringPlugin";
        scene()->changeElement(node, broken);
        QVERIFY(configureAndRun(1));
        QTRY_VERIFY(!runner->isRunning());
        auto* problems = window_->findChild<s7studio::ui::ProblemsPanel*>(); QVERIFY(problems);
        QTRY_VERIFY(problems->errorCount() > 0);
        bool actionable = false;
        for (const auto& problem : problems->problems()) actionable |= problem.message.contains("UnavailableEngineeringPlugin");
        QVERIFY(actionable); capture(window_.get(), "missing-element-error");
        action("action.undo")->trigger();
        QVERIFY(scene()->elementNode("state")->element().type == "SymplecticIntegrator");
    }
    void analysisViewerDoesNotModifyDiagram_data() {
        QTest::addColumn<QString>("diagram");
        QTest::addColumn<QString>("type");
        QTest::addColumn<QString>("id");
        QTest::addColumn<bool>("doubleClick");
        QTest::addColumn<bool>("runFirst");
        for (bool run : {false, true}) for (bool click : {false, true}) {
            const auto suffix = QString(click ? "-double-click" : "-open") + (run ? "-after-run" : "");
            QTest::newRow(qPrintable(QString("time-frequency") + suffix)) << "time_frequency/impulse.s7diagram" << "TimeFrequency" << "map" << click << run;
            QTest::newRow(qPrintable(QString("response") + suffix)) << "frequency_response/rlc.s7diagram" << "FrequencyResponse" << "response" << click << run;
            QTest::newRow(qPrintable(QString("surface") + suffix)) << "surfaces/saddle.s7diagram" << "Surface3D" << "surface" << click << run;
            QTest::newRow(qPrintable(QString("complex") + suffix)) << "complex_functions/inverse.s7diagram" << "ComplexSurface3D" << "surface" << click << run;
            QTest::newRow(qPrintable(QString("scope") + suffix)) << "2int_osc.s7diagram" << "Scope" << "scope_1" << click << run;
            QTest::newRow(qPrintable(QString("live") + suffix)) << "2int_osc.s7diagram" << "LiveOscilloscope" << "live_1" << click << run;
        }
    }
    void analysisViewerDoesNotModifyDiagram() {
        QFETCH(QString, diagram); QFETCH(QString, type); QFETCH(QString, id); QFETCH(bool, doubleClick); QFETCH(bool, runFirst);
        QVERIFY(fileAction("action.open", QString(S7_GUI_EXAMPLES_DIR) + '/' + diagram));
        QVERIFY(!window_->documentModified());
        const auto original = window_->currentDocument();
        if (runFirst) {
            auto* runner = window_->findChild<s7studio::LocalSchemaRunner*>(); QVERIFY(runner);
            QSignalSpy completed(runner, &s7studio::LocalSchemaRunner::runCompleted);
            QVERIFY(startRun());
            QTRY_VERIFY_WITH_TIMEOUT(!completed.empty(), 15000);
            QVERIFY(completed.last().at(0).toBool());
        }
        auto* manager = window_->findChild<s7studio::viewers::ViewerManager*>(); QVERIFY(manager);
        if (doubleClick) {
            action("action.fitDiagram")->trigger();
            auto* view = editor()->findChild<QGraphicsView*>(); QVERIFY(view);
            const auto node = scene()->elementNode(id.toStdString()); QVERIFY(node);
            QTest::mouseDClick(view->viewport(), Qt::LeftButton, {}, view->mapFromScene(node->sceneBoundingRect().center()));
        } else manager->openObserver(type, id);
        auto* viewer = manager->find(type, id); QVERIFY(viewer);
        QTRY_VERIFY(viewer->widget()->isVisible());
        viewer->widget()->close();
        QTRY_VERIFY(!viewer->widget()->isVisible());
        QTest::qWait(200);
        if (window_->currentDocument() != original) {
            QFile baseline(artifacts_ + '/' + QString::fromLatin1(QTest::currentDataTag()) + "-before.json");
            QVERIFY(baseline.open(QIODevice::WriteOnly));
            baseline.write(QByteArray::fromStdString(boost::json::serialize(original)));
        }
        QCOMPARE(window_->currentDocument(), original);
        QVERIFY(!window_->documentModified());
        bool prompted = false;
        QTimer dismiss;
        dismiss.setInterval(10);
        connect(&dismiss, &QTimer::timeout, this, [&] {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                prompted = true; box->done(QMessageBox::Cancel);
            }
        });
        dismiss.start();
        const bool closed = window_->close();
        dismiss.stop();
        QVERIFY(!prompted); QVERIFY(closed); QVERIFY(!window_->isVisible());
    }
    void unchangedRunConfigurationPreservesPrecision() {
        QFile source(QString(S7_GUI_EXAMPLES_DIR) + "/time_frequency/impulse.s7diagram");
        QVERIFY(source.open(QIODevice::ReadOnly));
        auto document = boost::json::parse(source.readAll().toStdString()).as_object();
        document["dt"] = .00003;
        document["studio_run"] = boost::json::object{{"runtime_seconds", .123456789123}, {"clear_scope_traces", true}};
        const auto path = temporary_.filePath("precise-run.s7diagram");
        QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QByteArray::fromStdString(boost::json::serialize(document))); file.close();
        QVERIFY(fileAction("action.open", path));
        const auto original = window_->currentDocument();
        QVERIFY(!window_->documentModified());
        const auto accept = [](QDialog* dialog) {
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (!buttons) return false;
            buttons->button(QDialogButtonBox::Ok)->click(); return true;
        };
        QVERIFY(dialogAction("action.runConfiguration", accept));
        QCOMPARE(window_->currentDocument(), original);
        QVERIFY(!window_->documentModified());
        QVERIFY(dialogAction("action.runConfiguration", [](QDialog* dialog) {
            dialog->findChild<QDoubleSpinBox*>("run.frequency")->setValue(2000);
            dialog->findChild<QDoubleSpinBox*>("run.duration")->setValue(.25);
            dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click(); return true;
        }));
        QVERIFY(window_->documentModified());
        const auto edited = window_->currentDocument().as_object();
        QCOMPARE(edited.at("dt").to_number<double>(), .0005);
        QCOMPARE(edited.at("studio_run").at("runtime_seconds").to_number<double>(), .25);
    }
    void newDiagramFromFileMenu() {
        const auto originalPath = temporary_.filePath("new-diagram-original.s7diagram");
        QVERIFY(QFile::copy(QString(S7_GUI_EXAMPLES_DIR) + "/2int_osc.s7diagram", originalPath));
        QVERIFY(fileAction("action.open", originalPath));
        QVERIFY(scene()->addElement({"unsaved", "Constant", {}, {}, {}, "Unsaved"}, {0, 0}));
        const auto edited = window_->currentDocument();

        auto* command = action("action.newDiagram");
        auto* menu = window_->findChild<QMenu*>("menu.file");
        QVERIFY(menu && command && menu->actions().contains(command));
        const auto selectNew = [&] { activateMenu("menu.file", command); };
        for (const auto choice : {QMessageBox::Cancel, QMessageBox::Discard}) {
            QVERIFY(modalWorkflow(selectNew, [choice](QDialog* dialog) {
                auto* box = qobject_cast<QMessageBox*>(dialog);
                if (!box || !box->button(choice)) return false;
                QTest::mouseClick(box->button(choice), Qt::LeftButton);
                return true;
            }));
            if (choice == QMessageBox::Cancel) {
                QCOMPARE(window_->currentDocument(), edited);
                QVERIFY(window_->documentModified());
            }
        }
        QVERIFY(scene()->elementNodes().empty());
        QVERIFY(!window_->documentModified());
        QVERIFY(!action("action.undo")->isEnabled());
        QVERIFY(window_->windowTitle().contains("Untitled"));
        const auto newPath = temporary_.filePath("new-diagram.s7diagram");
        QVERIFY(fileAction("action.save", newPath));
        QVERIFY(QFile::exists(newPath));
    }
private:
    // ADR-030: Run of a diagram placed on nodes runs only the part placed on
    // "this Studio", its embedded node. A NetSink there discards its input; a
    // NetSource there runs only once its producer node runs the deployed NetSink.
    QString placedDiagram(const QString& name, const QString& elements, const QString& connections, const QString& probes,
                          const QString& farEndpoint = QStringLiteral("wss://127.0.0.1:1")) {
        const auto text = QString(R"({"document_kind":"s7.diagram","dt":0.01,
            "runtime_nodes":[{"node_uuid":"11111111-2222-3333-4444-555555555555","name":"far","endpoint":"%5"},
                             {"node_uuid":"33333333-4444-5555-6666-777777777777","name":"this Studio"}],
            "schema":{"name":"%1","dt":0.01,"elements":[%2],"connections":[%3]},"probes":[%4]})")
                              .arg(name, elements, connections, probes, farEndpoint); // moc reads a "//" inside a raw string as a comment
        const auto path = temporary_.filePath(name + ".s7diagram");
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(text.toUtf8()) < 0) return {};
        return path;
    }
    struct ThisStudio {
        s7studio::LocalSchemaRunner* runner = nullptr;
        QPlainTextEdit* log = nullptr;
        QString far = "\"node\":\"11111111-2222-3333-4444-555555555555\"", here = "\"node\":\"33333333-4444-5555-6666-777777777777\"";
        QString farPart = QString(R"({"id":"far_one","type":"Constant","params":{"value":5},"node":"11111111-2222-3333-4444-555555555555"},
                                     {"id":"far_gain","type":"Gain","params":{"factor":1},"node":"11111111-2222-3333-4444-555555555555"})");
        QString farWire = R"({"from_element":"far_one","from_port":0,"to_element":"far_gain","to_port":0})";
    };
    // The embedded node gets its identity from a node certificate (Headless Nodes).
    bool thisStudio(ThisStudio& studio) {
        auto* nodes = window_->findChild<s7studio::ui::HeadlessNodesPanel*>();
        auto* panel = window_->findChild<s7studio::ui::RunPanel*>();
        studio.runner = window_->findChild<s7studio::LocalSchemaRunner*>();
        if (!nodes || !panel || !studio.runner) return false;
        studio.log = panel->findChild<QPlainTextEdit*>();
        const QString certs(S7_TEST_CERT_DIR);
        nodes->setClientCertificate(certs + "/s7_root_ca.cert.pem", certs + "/s7_studio.cert.pem", certs + "/s7_studio.key.pem");
        nodes->setNodeCertificate(certs + "/s7_runtime_node_b.cert.pem", certs + "/s7_runtime_node_b.key.pem");
        return studio.log != nullptr;
    }
private slots:
    // A NetSink on this Studio has no consumer: its input is discarded and the run completes.
    void runPlacedOnThisStudioDiscards() {
        ThisStudio studio; QVERIFY(thisStudio(studio));
        const auto path = placedDiagram("embedded_discard",
            studio.farPart + QString(R"(,{"id":"one","type":"Constant","params":{"value":1},%1},
                {"id":"send","type":"NetSink","params":{"type":"F64","stream_id":"5d4c3b2a-1f0e-4d9c-8b7a-6f5e4d3c2b1a"},%1})").arg(studio.here),
            studio.farWire + R"(,{"from_element":"one","from_port":0,"to_element":"send","to_port":0})",
            R"({"name":"one","element":"one","port":0},{"name":"far","element":"far_gain","port":0})");
        QVERIFY(!path.isEmpty()); QVERIFY(fileAction("action.open", path));
        QSignalSpy completed(studio.runner, &s7studio::LocalSchemaRunner::runCompleted);
        QVERIFY(configureAndRun(0.5, 100));
        QTRY_VERIFY_WITH_TIMEOUT(!completed.empty(), 10000);
        QVERIFY2(completed.last()[0].toBool(), qPrintable(completed.last()[1].toString()));
        QCOMPARE(studio.runner->completedTicks(), 50L);
        const auto log = studio.log->toPlainText();
        QVERIFY2(log.contains("Running the 2 element(s) placed on this Studio"), qPrintable(log));
        QVERIFY(log.contains("watches far_gain, which runs on another node: not observed here."));
    }
    // A NetSource on this Studio whose producer node does not run the deployed NetSink: Run is refused, with the reason.
    void runPlacedOnThisStudioChecksProducers() {
        ThisStudio studio; QVERIFY(thisStudio(studio));
        QSignalSpy completed(studio.runner, &s7studio::LocalSchemaRunner::runCompleted);
        const auto path = placedDiagram("embedded_receive",
            studio.farPart + QString(R"(,{"id":"send","type":"NetSink","params":{"type":"F64","stream_id":"4c3b2a19-0f8e-4d7c-9b6a-5e4d3c2b1a09"},%1})").arg(studio.far)
                + QString(R"(,{"id":"receive","type":"NetSource","params":{"type":"F64","stream_id":"4c3b2a19-0f8e-4d7c-9b6a-5e4d3c2b1a09"},%1},
                {"id":"out","type":"Gain","params":{"factor":1},%1})").arg(studio.here),
            studio.farWire + R"(,{"from_element":"far_gain","from_port":0,"to_element":"send","to_port":0},
                {"from_element":"receive","from_port":0,"to_element":"out","to_port":0})",
            R"({"name":"out","element":"out","port":0})");
        QVERIFY(!path.isEmpty()); QVERIFY(fileAction("action.open", path));
        // Replace the document before the queued network completion can run.
        QVERIFY(action("action.run") && action("action.run")->isEnabled());
        QVERIFY(action("action.newDiagram") && action("action.newDiagram")->isEnabled());
        action("action.run")->trigger();
        action("action.newDiagram")->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(window_->statusBar()->currentMessage().contains("changed during producer checks"), 15000);
        QVERIFY(!studio.runner->isRunning()); QVERIFY(completed.empty());
        QVERIFY(fileAction("action.open", path));
        QVERIFY(configureAndRun(0.5, 100));
        QTRY_VERIFY2_WITH_TIMEOUT(studio.log->toPlainText().contains("Cannot start run: NetSink 'send' on node 11111111"),
                                  qPrintable(studio.log->toPlainText()), 15000);
        QVERIFY(!studio.runner->isRunning()); QVERIFY(completed.empty());
    }
    // Deploy, then Run: a headless producer node (in this process: each node
    // binds its own endpoint) runs the deployed NetSink; Run checks it and this
    // Studio's NetSource receives its stream over mTLS.
    void runPlacedOnThisStudioReceivesDeployedStream() {
        ThisStudio studio; QVERIFY(thisStudio(studio));
        const auto cert = [](const char* name) { return (std::filesystem::path(S7_TEST_CERT_DIR) / name).string(); };
        auto definition = s7::JsonSchemaLoader::load_from_json(boost::json::parse(R"({"name":"producer","elements":[]})"));
        definition.server.enabled = true;
        definition.server.port = 0;
        definition.server.tls = {.enabled = true, .cert_file = cert("s7_runtime_node.cert.pem"), .key_file = cert("s7_runtime_node.key.pem"),
                                 .ca_file = cert("s7_root_ca.cert.pem"), .require_client_cert = true};
        definition.control = {.studio_key_purpose_oid = "2.25.4266950079767543379770189370854073200",
                              .studio_certificate_sha256 = s7::transport::inspect_certificate_file(cert("s7_studio.cert.pem")).fingerprint_sha256};
        definition.clock.assume_synchronized = true;
        s7::RuntimeService producer{definition, temporary_.filePath("producer").toStdString()};
        producer.initialize_graph();
        const auto port = producer.start_websocket_server();
        std::atomic<bool> stop{false};
        std::thread serving([&] {
            std::ostringstream out, err;
            static_cast<void>(producer.serve(stop, std::chrono::steady_clock::now() + std::chrono::seconds(60), out, err));
        });
        struct Stop { std::atomic<bool>& stop; std::thread& thread; ~Stop() { stop = true; thread.join(); } } stopping{stop, serving};

        const auto path = placedDiagram("embedded_deployed",
            QString(R"({"id":"one","type":"Constant","params":{"value":1},%1},{"id":"count","type":"Accumulator","params":{},%1},
                {"id":"send","type":"NetSink","params":{"type":"F64","stream_id":"7c6b5a49-3f2e-4d1c-8b0a-9f8e7d6c5b4a"},%1})").arg(studio.far)
                + QString(R"(,{"id":"receive","type":"NetSource","params":{"type":"F64","stream_id":"7c6b5a49-3f2e-4d1c-8b0a-9f8e7d6c5b4a"},%1},
                {"id":"out","type":"Gain","params":{"factor":1},%1})").arg(studio.here),
            R"({"from_element":"one","from_port":0,"to_element":"count","to_port":0},
                {"from_element":"count","from_port":0,"to_element":"send","to_port":0},
                {"from_element":"receive","from_port":0,"to_element":"out","to_port":0})",
            R"({"name":"out","element":"out","port":0})", QStringLiteral("wss://127.0.0.1:%1").arg(port));
        QVERIFY(!path.isEmpty()); QVERIFY(fileAction("action.open", path));
        auto* log = window_->findChild<s7studio::ui::LogPanel*>()->findChild<QPlainTextEdit*>(); QVERIFY(log);
        QVERIFY(action("action.deploy")->isEnabled()); action("action.deploy")->trigger();
        QTRY_VERIFY2_WITH_TIMEOUT(log->toPlainText().contains("[deploy] 11111111") || log->toPlainText().contains("[deploy] error"),
                                  qPrintable(log->toPlainText()), 20000);
        QVERIFY2(log->toPlainText().contains(": committed") && !log->toPlainText().contains("[deploy] error"), qPrintable(log->toPlainText()));
        QVERIFY2(!log->toPlainText().contains("[deploy] 33333333"), "the embedded node is paired, not deployed to");

        QSignalSpy completed(studio.runner, &s7studio::LocalSchemaRunner::runCompleted);
        QVERIFY(configureAndRun(0.5, 100));
        QTRY_VERIFY2_WITH_TIMEOUT(!completed.empty(), qPrintable(studio.log->toPlainText()), 20000);
        QVERIFY2(completed.last()[0].toBool(), qPrintable(completed.last()[1].toString() + '\n' + studio.log->toPlainText()));
        QCOMPARE(studio.runner->completedTicks(), 50L);
        // The counter from its first value, nothing lost or repeated: 49 or 50 after 50 steps.
        const auto text = studio.log->toPlainText();
        const auto match = QRegularExpression(QStringLiteral(R"(out\[0\]=(\d+))")).match(text);
        QVERIFY2(match.hasMatch(), qPrintable(text));
        const auto last = match.captured(1).toInt();
        QVERIFY2(last == 49 || last == 50, qPrintable(text));
    }
    // A NetSource on this Studio whose sink is outside the diagram cannot be checked: refused.
    void runPlacedOnThisStudioRefusesExternalSources() {
        ThisStudio studio; QVERIFY(thisStudio(studio));
        QSignalSpy completed(studio.runner, &s7studio::LocalSchemaRunner::runCompleted);
        const auto path = placedDiagram("embedded_external",
            studio.farPart + QString(R"(,{"id":"receive","type":"NetSource","params":{"type":"F64","stream_id":"6a5b4c3d-2e1f-4a0b-9c8d-7e6f5a4b3c2d"},%1},
                {"id":"out","type":"Gain","params":{"factor":1},%1})").arg(studio.here),
            studio.farWire + R"(,{"from_element":"receive","from_port":0,"to_element":"out","to_port":0})", "");
        QVERIFY(!path.isEmpty()); QVERIFY(fileAction("action.open", path));
        QVERIFY(configureAndRun(0.5, 100));
        QTRY_VERIFY2(studio.log->toPlainText().contains("NetSource 'receive' on this Studio has no sink with its stream_id"),
                     qPrintable(studio.log->toPlainText()));
        QVERIFY(!studio.runner->isRunning()); QVERIFY(completed.empty());
    }
    void unsavedCloseChoices_data() {
        QTest::addColumn<int>("choice");
        QTest::newRow("save") << int(QMessageBox::Save);
        QTest::newRow("discard") << int(QMessageBox::Discard);
        QTest::newRow("cancel") << int(QMessageBox::Cancel);
    }
    void unsavedCloseChoices() {
        QFETCH(int, choice);
        const auto path = temporary_.filePath(QString("unsaved-%1.s7diagram").arg(choice));
        QVERIFY(QFile::copy(QString(S7_GUI_EXAMPLES_DIR) + "/2int_osc.s7diagram", path));
        QVERIFY(fileAction("action.open", path));
        const auto original = window_->currentDocument();
        auto nodes = scene()->elementNodes();
        QVERIFY(!nodes.empty());
        scene()->clearSelection();
        nodes.front()->setSelected(true);
        auto* view = editor()->findChild<QGraphicsView*>();
        QVERIFY(view);
        view->setFocus();
        QTest::keyClick(view->viewport(), Qt::Key_Delete);
        QTRY_VERIFY(window_->documentModified());
        const auto edited = window_->currentDocument();
        QVERIFY(dialogAction("action.closeDiagram", [choice](QDialog* dialog) {
            auto* box = qobject_cast<QMessageBox*>(dialog);
            if (!box || !box->button(QMessageBox::StandardButton(choice))) return false;
            QTest::mouseClick(box->button(QMessageBox::StandardButton(choice)), Qt::LeftButton);
            return true;
        }));
        if (choice == QMessageBox::Cancel) {
            QCOMPARE(window_->currentDocument(), edited);
            QVERIFY(window_->documentModified());
        } else {
            QVERIFY(scene()->elementNodes().empty());
            QVERIFY(fileAction("action.open", path));
            QCOMPARE(window_->currentDocument(), choice == QMessageBox::Save ? edited : original);
        }
    }
    void failureArtifactProbe() {
        QVERIFY2(!qEnvironmentVariableIsSet("S7_GUI_INJECT_FAILURE"), "Requested failure to verify GUI artifacts");
    }
};

int main(int argc, char** argv) {
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    app.setOrganizationName("s7-test"); app.setApplicationName("studio-gui-workflows");
    Workflows tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "workflows_test.moc"
