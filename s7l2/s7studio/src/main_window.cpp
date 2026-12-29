// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission

#include "main_window.hpp"
#include "observers_panel.hpp"
#include <QApplication>
#include "parameter_editor.hpp"
#include "element_documentation.hpp"
#include "help_dialogs.hpp"
#include "lab_workspace.hpp"
#include "atomic_file.hpp"
#include "schema_tabs.hpp"
#include <QUndoGroup>

#include "deployment_support.hpp"
#include "diagram_document.hpp"
#include "diagram_editor.hpp"
#include "diagram/diagram_scene.hpp"
#include "diagram/net_model.hpp"
#include "diagram/element_ports.hpp"
#include "element_picker_panel.hpp"
#include "element_requirements.hpp"
#include "headless_nodes_panel.hpp"
#include "json_utils.hpp"
#include "main_window_builder.hpp"
#include "editor_actions.hpp"
#include "tool_windows.hpp"
#include "ui_icons.hpp"
#include "viewers/viewer_print.hpp"
#include "scene_serializer.hpp"
#include "studio_network_service.hpp"
#include "viewers/quick_support.hpp"
#include "viewers/viewer_manager.hpp"
#include "viewers/viewer_registry.hpp"
#include "viewers/sweep_window.hpp"
#include "viewers/signal_statistics_window.hpp"
#include <s7/sweep_plan.hpp>
#include <QInputDialog>
#include <QScrollArea>
#include <s7/element_registry.hpp>
#include "live_oscilloscope_window.hpp"
#include "viewers/live_spectrum_window.hpp"

#include <s7/builtin_element_registry.hpp>
#include <s7/io.hpp>
#include <s7/element_catalog.hpp>
#include <s7/element_registry.hpp>
#include <s7/schema_library.hpp>

#include "s7/plugin_loader.hpp"
#include "wire_type_labels.hpp"

#include <qschematic/items/node.hpp>
#include <qschematic/scene.hpp>

#include <QDateTime>
#include <QDir>
#include <QJsonDocument>
#include <QTimer>
#include <QAction>
#include <QActionGroup>
#include <QColorDialog>
#include <QCoreApplication>
#include <QDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QCloseEvent>
#include <QCheckBox>
#include <QSignalBlocker>
#include <QScopedValueRollback>
#include <QLabel>
#include <QKeySequence>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QUndoStack>
#include <QUndoCommand>
#include <QMessageBox>
#include <QFontComboBox>
#include <QFont>
#include <QGraphicsItem>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsTextItem>
#include <QIcon>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPen>
#include <QPalette>
#include <QPushButton>
#include <QProgressDialog>
#include <QStringList>
#include <QSpinBox>
#include <QStatusBar>
#include <QSplitter>
#include <QTabWidget>
#include "diagram_print.hpp"
#include "diagram_print_dialog.hpp"
#include "printing/print_actions.hpp"
#include <QToolBar>
#include <QToolButton>
#include <QSettings>
#include <QVBoxLayout>
#include <QWidget>
#include <s7/json_parse.hpp>
#include <limits>


#include <algorithm>
#include <array>
#include <boost/system/error_code.hpp>
#include <cmath>
#include <filesystem>
#include <string>
#include <set>
#include <vector>

namespace s7studio {

namespace {

constexpr double kPaperA5WidthMm = 210.0;
constexpr double kPaperA5HeightMm = 148.0;
constexpr double kPaperA4WidthMm = 297.0;
constexpr double kPaperA4HeightMm = 210.0;
constexpr double kPaperA3WidthMm = 420.0;
constexpr double kPaperA3HeightMm = 297.0;
constexpr double kPaperLetterWidthMm = 279.4;
constexpr double kPaperLetterHeightMm = 215.9;
constexpr const char* kBundledDemoDiagramPath = ":/s7/demo_startup.s7diagram";

using CanKeepSdrActive = bool (*)(std::string_view);

bool hasPlutoReceiver(const boost::json::value& schema, CanKeepSdrActive canKeepSdrActive)
{
    const auto* root = schema.if_object();
    const auto* elements = root ? root->if_contains("elements") : nullptr;
    if (!elements || !elements->is_array()) return false;
    for (const auto& value : elements->as_array()) {
        const auto* element = value.if_object();
        if (!element) continue;
        if (const auto* nested = element->if_contains("schema"); nested && nested->is_object()) {
            if (hasPlutoReceiver(*nested, canKeepSdrActive)) return true;
            continue;
        }
        const auto type = json_utils::stringValue(*element, "type");
        if (type == "SdrSource" || type == "SdrBlockSource") {
            const auto* params = element->if_contains("params");
            if (!params || !params->is_object()) continue;
            const auto backend = json_utils::stringValue(params->as_object(), "backend");
            if ((backend.empty() || backend == "soapy") &&
                canKeepSdrActive(json_utils::stringValue(params->as_object(), "device"))) return true;
        } else if (const auto* descriptor = s7::ElementRegistry::instance().find(type);
                   descriptor && descriptor->metadata().schema_definition &&
                   hasPlutoReceiver(*descriptor->metadata().schema_definition, canKeepSdrActive)) {
            return true;
        }
    }
    return false;
}

auto selectedTextFrame(diagram::DiagramScene* scene) -> std::shared_ptr<diagram::TextFrameNode>
{
    if (!scene) {
        return {};
    }
    for (const auto& frame : scene->textFrames()) {
        if (frame->isSelected()) {
            return frame;
        }
    }
    return {};
}

auto nextTextFrameId(const diagram::DiagramScene& scene) -> std::string
{
    int maxSuffix = 0;
    for (const auto& frame : scene.textFrames()) {
        const auto id = QString::fromStdString(frame->id());
        if (!id.startsWith(QStringLiteral("text_frame_"))) {
            continue;
        }
        bool ok = false;
        const int suffix = id.mid(QStringLiteral("text_frame_").size()).toInt(&ok);
        if (ok) {
            maxSuffix = std::max(maxSuffix, suffix);
        }
    }
    return "text_frame_" + std::to_string(maxSuffix + 1);
}

auto developmentPluginCandidates() -> std::vector<std::string>
{
    const QDir appDir(QCoreApplication::applicationDirPath());
    // Preserve search order so the loader can try the next copy after an ABI mismatch.
    const auto analysis = [](const QString& name, const QString& smokeDir) {
        const auto file = QStringLiteral("lib%1" S7_STUDIO_MODULE_SUFFIX).arg(name);
        return QStringList{QStringLiteral("analysis-plugins/install/lib/s7/plugins/") + file, // tools/build_analysis_plugins.sh
                           QStringLiteral("s7runtime/plugin_sdk_test/%1/").arg(smokeDir) + file}; // s7spectral_sdk_smoke
    };
    const QList<QStringList> modules{
        {QStringLiteral("s7noise/" S7_STUDIO_NOISE_PLUGIN)},
        {QStringLiteral("s7audio/" S7_STUDIO_AUDIO_PLUGIN)},
#if defined(S7_STUDIO_SDR_PLUGIN)
        {QStringLiteral("s7sdr/" S7_STUDIO_SDR_PLUGIN)},
        {QStringLiteral("s7radio/" S7_STUDIO_RADIO_PLUGIN)},
#endif
        // The optional analysis plugins are built out of tree; an installed
        // Studio finds them in its plugin directory instead.
        analysis(QStringLiteral("s7spectral"), QStringLiteral("build")),
        analysis(QStringLiteral("s7wavelet"), QStringLiteral("wavelet")),
    };
    std::vector<std::string> candidates;
    for (const auto& locations : modules) {
        for (const auto& module : locations) {
            for (const auto& prefix : {QStringLiteral("../"), QStringLiteral("../../")}) {
                const QFileInfo file(appDir.filePath(prefix + module));
                if (file.isFile()) {
                    candidates.push_back(file.absoluteFilePath().toStdString());
                }
            }
        }
    }
    return candidates;
}

auto isDiagramDocument(const boost::json::value& json) -> bool
{
    if (!json.is_object()) {
        return false;
    }

    const auto& object = json.as_object();
    if (const auto it = object.find("document_kind"); it != object.end() && it->value().is_string()) {
        return it->value().as_string() == "s7.diagram";
    }

    return object.contains("diagram") || object.contains("schema");
}

auto isElementLibraryDocument(const boost::json::value& json) -> bool
{
    if (!json.is_object()) {
        return false;
    }

    const auto& object = json.as_object();
    if (const auto it = object.find("document_kind"); it != object.end() && it->value().is_string()) {
        return it->value().as_string() == "s7.element_library";
    }

    return false;
}

auto schemaDisplayName(const boost::json::value& schemaJson, const QString& fallback) -> QString
{
    if (schemaJson.is_object()) {
        const auto& object = schemaJson.as_object();
        if (const auto name = json_utils::stringValue(object, "name"); !name.empty()) {
            return QString::fromUtf8(name.c_str());
        }
    }

    return fallback;
}

auto elementLibraryForType(const QString& type, const s7::PluginLoader* loader) -> QString
{
    if (loader) for (const auto& plugin : loader->loaded_plugin_info()) {
        if (std::ranges::find(plugin.elements, type.toStdString()) != plugin.elements.end())
            return QStringLiteral("%1 (plugin)").arg(QString::fromStdString(plugin.name));
    }
    if (const auto* viewer = viewers::ViewerRegistry::instance().find(type)) {
        if (viewer->documentation && !viewer->documentation->library.empty())
            return QString::fromStdString(viewer->documentation->library);
    }
    if (const auto* descriptor = s7::ElementRegistry::instance().find(type.toStdString())) {
        const auto& metadata = descriptor->metadata();
        if (!metadata.library.empty()) {
            const auto name = QString::fromStdString(metadata.library);
            return metadata.schema_definition ? QStringLiteral("%1 (schema library)").arg(name) : name;
        }
    }
    return QStringLiteral("Unavailable (source library not registered)");
}

class DiagramMetadataCommand final : public QUndoCommand {
public:
    explicit DiagramMetadataCommand(std::function<void(bool)> apply,
                                    QString text = QStringLiteral("Edit diagram properties"))
        : QUndoCommand(std::move(text)), apply_(std::move(apply)) {}
    void redo() override { apply_(false); }
    void undo() override { apply_(true); }
private:
    std::function<void(bool)> apply_;
};

QString sweepParameterName(const std::string& name)
{
    auto title = QString::fromStdString(name);
    title.replace('_', ' ');
    if (!title.isEmpty()) title[0] = title[0].toUpper();
    return title;
}

struct SweepTarget {
    QString title;
    s7::ParameterSpec spec;
    boost::json::value value;
    bool wired;
};

std::optional<SweepTarget> resolveSweepTarget(const boost::json::object& document, const s7::SweepAxis& axis)
{
    const auto* schema = &document.at("schema").as_object();
    const auto* layout = document.if_contains("diagram");
    QStringList titles;
    const auto ids = QString::fromStdString(axis.element).split('/');
    for (qsizetype index = 0; index < ids.size(); ++index) {
        const auto id = ids[index].toStdString();
        const auto& elements = schema->at("elements").as_array();
        const auto found = std::ranges::find_if(elements, [&](const auto& item) {
            return item.as_object().at("id").as_string() == id;
        });
        if (found == elements.end()) return std::nullopt;
        const auto& element = found->as_object();
        auto title = ids[index];
        if (layout && layout->is_object()) {
            if (const auto* nodes = layout->as_object().if_contains("nodes"); nodes && nodes->is_array()) {
                for (const auto& node : nodes->as_array()) {
                    const auto& item = node.as_object();
                    const auto* label = item.if_contains("title");
                    if (label && label->is_string() && item.at("id").as_string() == id)
                        title = QString::fromStdString(std::string(label->as_string()));
                }
            }
        }
        titles << title;
        const auto* nested = element.if_contains("schema");
        if (index + 1 < ids.size()) {
            if (!nested || !nested->is_object()) return std::nullopt;
            schema = &nested->as_object();
            layout = schema->if_contains("diagram");
            continue;
        }
        auto metadata = ui::elementConfigurationMetadata(s7::ElementRegistry::instance(),
            QString::fromStdString(std::string(element.at("type").as_string())), nested ? *nested : boost::json::value{});
        if (!metadata) return std::nullopt;
        const auto field = std::ranges::find(metadata->parameters, axis.parameter, &s7::ParameterSpec::name);
        if (field == metadata->parameters.end() || field->set_by_deployment) return std::nullopt;

        bool wired = false;
        if (metadata->schema_definition) {
            const auto input = std::ranges::find(metadata->input_ports, axis.parameter, &s7::PortSpec::name);
            const auto* connections = schema->if_contains("connections");
            if (input != metadata->input_ports.end() && input->optional && connections && connections->is_array()) {
                const auto port = static_cast<std::size_t>(input - metadata->input_ports.begin());
                wired = std::ranges::any_of(connections->as_array(), [&](const auto& entry) {
                    const auto& wire = entry.as_object();
                    return wire.at("to_element").as_string() == id && wire.at("to_port").template to_number<std::size_t>() == port;
                });
            }
        }
        const auto* params = element.if_contains("params");
        const auto* value = params && params->is_object() ? params->as_object().if_contains(axis.parameter) : nullptr;
        return SweepTarget{titles.join(QStringLiteral(" / ")), *field, value ? *value : field->default_value, wired};
    }
    return std::nullopt;
}

void validateSweepValues(const s7::ParameterSpec& spec, const boost::json::array& values)
{
    s7::ElementMetadata metadata;
    metadata.parameters.push_back(spec);
    for (const auto& value : values)
        static_cast<void>(s7::checked_params("sweep", metadata, {{spec.name, value}}));
}

auto portListSummary(const std::vector<s7::PortSpec>& ports) -> QString
{
    if (ports.empty()) {
        return QStringLiteral("none");
    }

    QStringList lines;
    lines.reserve(static_cast<int>(ports.size()));
    for (const auto& port : ports) {
        const auto signalName = s7::signal_type_name(port.type);
        lines.push_back(QStringLiteral("- %1 (%2): %3")
                            .arg(QString::fromStdString(port.name),
                                 QString::fromLatin1(signalName.data(), static_cast<int>(signalName.size())),
                                 QString::fromStdString(port.description.empty() ? std::string("No description") : port.description)));
    }
    return lines.join('\n');
}


} // namespace

MainWindow::MainWindow(QWidget* parent, bool restoreStartupDiagram, std::shared_ptr<ui::StudioNetworkService> networkService)
    : QMainWindow(parent)
    , networkService_(networkService ? std::move(networkService) : ui::makeStudioNetworkService())
{
    // The Observers dock adds plot previews when a run starts.
    viewers::prepareWindowForQuickWidgets(*this);
    viewers_ = new viewers::ViewerManager(viewers::ViewerRegistry::instance(), this);
    connect(viewers_, &viewers::ViewerManager::viewerCreated, this,
        [this](const QString& typeId, const QString& instanceId, viewers::ObservationViewer* viewer) {
            if (typeId == QStringLiteral("SignalStatistics")) {
                const auto descriptors = observersFrozen_ ? preparedObservers_ : observerDescriptors();
                const auto found = std::ranges::find(descriptors, instanceId, &viewers::ObserverDescriptor::id);
                auto* meter = dynamic_cast<viewers::SignalStatisticsWindow*>(viewer->widget());
                if (meter && found != descriptors.end()) meter->setWindow(found->measurement);
                return;
            }
            if (auto* spectrum = typeId == QStringLiteral("LiveSpectrum") ? dynamic_cast<viewers::LiveSpectrumWindow*>(viewer->widget()) : nullptr) {
                const auto node = diagramEditor_ && diagramEditor_->scene() ? diagramEditor_->scene()->elementNode(instanceId.toStdString()) : nullptr;
                if (node) spectrum->applyParameters(QJsonDocument::fromJson(QByteArray::fromStdString(boost::json::serialize(node->element().params))).object());
                return;
            }
            auto* live = typeId == QStringLiteral("LiveOscilloscope") ? dynamic_cast<ui::LiveOscilloscopeWindow*>(viewer->widget()) : nullptr;
            if (!live) return;
            applyTriggerPreset(instanceId, true);
            connect(live, &ui::LiveOscilloscopeWindow::triggerSettingsEdited, this, [this, instanceId] { storeTriggerPreset(instanceId); });
        });
    runner_ = new LocalSchemaRunner(this);
    controller_ = std::make_unique<ui::ModelRunController>(runner_);

    buildActions();
    // Viewer print buttons: palette-aware icons and the diagram named in
    // each printout's header.
    viewers::setViewerButtonIcons(ui::icon(QStringLiteral("printer")), ui::icon(QStringLiteral("player-pause")));
    viewers::setPrintContextProvider([this] {
        const auto path = document_.path();
        return path.isEmpty() ? QStringLiteral("Diagram: %1").arg(documentDisplayName())
                              : QStringLiteral("Diagram: %1 \u00B7 %2").arg(documentDisplayName(), QDir::toNativeSeparators(path));
    });
    buildUi();
    refreshDocumentTitle();

    connectRunnerSignals();
    if (diagramEditor_) {
        connect(diagramEditor_, &diagram::DiagramEditor::elementNodeDoubleClicked,
                this,
                &MainWindow::onElementNodeDoubleClicked);
    }

    appendLog("[studio] Local embedded runtime ready");
    restoreWindowLayout();
    if (restoreStartupDiagram) this->restoreStartupDiagram();
    markDocumentSaved();
    refreshActions();
    onStatusChanged("idle");
}

MainWindow::~MainWindow()
{
    shuttingDown_ = true;
    viewers::setPrintContextProvider({});
    networkTask_.requestCancel();
    retireRunForShutdown();
    delete std::exchange(observersPanel_, nullptr);
    // Nested pages can remain queued for deletion after SchemaTabs::reset().
    // Their scene teardown must not reach actions already destroyed by QWidget.
    for (auto* editor : findChildren<diagram::DiagramEditor*>()) {
        disconnect(editor, nullptr, this, nullptr);
        if (editor->scene()) disconnect(editor->scene(), nullptr, this, nullptr);
    }
    // Tear down tab callbacks while all editors and tool widgets still exist.
    // QTabWidget otherwise emits currentChanged while its pages are destroyed.
    if (schemaTabs_) {
        schemaTabs_->reset();
        delete schemaTabs_;
        schemaTabs_=nullptr;
    }
    if (runner_) {
        disconnect(runner_, nullptr, this, nullptr);
    }
    closeViewers();
}

void MainWindow::retireRunForShutdown()
{
    ++runGeneration_;
    if (runner_) {
        disconnect(runner_, nullptr, this, nullptr);
        runner_->reset(); // join before schemas, viewers or plugin loader are destroyed
    }
    runObserverTypes_.clear();
    observersFrozen_ = false;
}

void MainWindow::resetLocalRun()
{
    if (observersPanel_) observersPanel_->clearRun();
    // Disconnect before joining: the retiring worker may emit its final
    // notifications during reset. Already queued lambdas retain their old ID.
    ++runGeneration_;
    disconnect(runner_, nullptr, this, nullptr);
    runner_->reset();
    viewers_->presentLive({});
    viewers_->presentArrays({});
    runObserverTypes_.clear();
    observersFrozen_ = false;
    connectRunnerSignals();
    onStatusChanged(QStringLiteral("idle"));
}

void MainWindow::connectRunnerSignals()
{
    const auto generation = runGeneration_;
    connect(runner_, &LocalSchemaRunner::logMessage, this, [this, generation](const QString& message) {
        if (shuttingDown_ || generation != runGeneration_) return;
        appendLog(message);
        if (runPanel_) runPanel_->append(message);
    });
    connect(runner_, &LocalSchemaRunner::statusChanged, this, [this, generation](const QString& status) {
        if (!shuttingDown_ && generation == runGeneration_) onStatusChanged(status);
    });
    connect(runner_, &LocalSchemaRunner::runCompleted, this, [this, generation](bool success, const QString& error) {
        if (!shuttingDown_ && generation == runGeneration_) onRunCompleted(success, error);
    });
    connect(runner_, &LocalSchemaRunner::ticksProgress, this, [this, generation](long completed, long total) {
        if (!shuttingDown_ && generation == runGeneration_) onTickProgress(completed, total);
    });
    connect(runner_, &LocalSchemaRunner::stateChanged, this, [this, generation](RunState state) {
        // Prepared is published synchronously before the producer starts, so
        // open live windows can apply retention/trigger settings to short runs.
        if (!shuttingDown_ && generation == runGeneration_ && state == RunState::Prepared) {
            for (const auto& descriptor : preparedObservers_) if (descriptor.type == "LiveOscilloscope") applyTriggerPreset(descriptor.id, true);
            viewers_->presentLive(runner_->liveSources());
            viewers_->presentArrays(runner_->arraySources());
            viewers_->present(runner_->recordedSource(), [this](const QString& id) { return observerViewerType(id); });
            if (const auto configuration = runner_->activeConfiguration()) observersPanel_->bindRun(configuration->id, preparedObservers_);
        }
    });
    connect(runner_, &LocalSchemaRunner::recordingAdvanced, this, [this, generation] {
        if (!shuttingDown_ && generation == runGeneration_) onRecordingAdvanced();
    });
}

void MainWindow::buildActions()
{
    const auto actions = ui::MainWindowBuilder::createActions(this);
    newDiagramAction_ = actions.newDiagramAction;
    openAction_ = actions.openAction;
    closeDiagramAction_ = actions.closeDiagramAction;
    saveAction_ = actions.saveAction;
    saveAsAction_ = actions.saveAsAction;
    loadLibraryAction_ = actions.loadLibraryAction;
    saveLibraryAction_ = actions.saveLibraryAction;
    examplesAction_ = actions.examplesAction;
    openLabsAction_ = actions.openLabsAction;
    fitDiagramAction_ = actions.fitDiagramAction;
    exitAction_ = actions.exitAction;
    runAction_ = actions.runAction;
    runSweepAction_ = actions.runSweepAction;
    runParametersAction_ = actions.runParametersAction;
    pauseAction_ = actions.pauseAction;
    resumeAction_ = actions.resumeAction;
    stopAction_ = actions.stopAction;
    resetAction_ = actions.resetAction;
    deployAction_ = actions.deployAction;
    openDeployedAction_ = actions.openDeployedAction;

    zoomInAction_ = new QAction("Zoom In", this);
    zoomInAction_->setObjectName(QStringLiteral("action.zoomIn"));
    zoomOutAction_ = new QAction("Zoom Out", this);
    zoomOutAction_->setObjectName(QStringLiteral("action.zoomOut"));
    resetZoomAction_ = new QAction("Actual Size", this);
    fitPageAction_ = new QAction("Fit Page", this);
    overlayScopeTracesAction_ = new QAction("Keep Previous Scope Traces", this);
    overlayScopeTracesAction_->setObjectName(QStringLiteral("action.keepScopeTraces"));
    overlayScopeTracesAction_->setCheckable(true);
    overlayScopeTracesAction_->setChecked(false);
    overlayScopeTracesAction_->setToolTip("On the next run, keep the preceding Scope recording as a labelled comparison. Phase views always restart.");
    connect(overlayScopeTracesAction_, &QAction::triggered, this, [this](bool keep) {
        document_.setClearScopesBeforeRun(!keep);
        setWindowModified(documentModified());
    });

    modeNormalAction_ = new QAction("Select/Move", this);
    modeNormalAction_->setObjectName(QStringLiteral("action.selectMove"));
    modeNormalAction_->setCheckable(true);
    connect(modeNormalAction_, &QAction::triggered, this, [this] { setDiagramMode(QSchematic::Scene::NormalMode); });
    modeNormalAction_->setChecked(true);
    modeNormalAction_->setToolTip("Switch to Normal mode (move/select elements)");
    modeNormalAction_->setIcon(ui::icon(QStringLiteral("pointer")));

    modeWireAction_ = new QAction("Wire Mode", this);
    modeWireAction_->setObjectName(QStringLiteral("action.drawWire"));
    modeWireAction_->setCheckable(true);
    modeWireAction_->setText(QStringLiteral("Wire Draw"));
    modeWireAction_->setToolTip("Draw wires click by click: a port or wire, bends, then a port or wire (Esc cancels). "
                                "In normal mode, drag from a port to connect, or Alt+drag from a wire.");
    modeWireAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_W));
    modeWireAction_->setIcon(ui::icon(QStringLiteral("vector-bezier-2")));

    addTextFrameAction_ = new QAction("Insert Text Frame", this);
    addTextFrameAction_->setObjectName(QStringLiteral("action.insertTextFrame"));
    addTextFrameAction_->setToolTip("Insert a diagram-only text frame");
    addTextFrameAction_->setIcon(ui::icon(QStringLiteral("text-caption")));

    textColorAction_ = new QAction("Text Color…", this);
    textColorAction_->setObjectName(QStringLiteral("action.textColor"));
    textColorAction_->setToolTip("Set selected text frame text color");
    textColorAction_->setIcon(ui::icon(QStringLiteral("text-color")));
    lineColorAction_ = new QAction("Line Color…", this);
    lineColorAction_->setObjectName(QStringLiteral("action.lineColor"));
    lineColorAction_->setToolTip("Set selected text frame border color");
    lineColorAction_->setIcon(ui::icon(QStringLiteral("border-style-2")));
    fillColorAction_ = new QAction("Fill Color…", this);
    fillColorAction_->setObjectName(QStringLiteral("action.fillColor"));
    fillColorAction_->setToolTip("Set selected text frame background color");
    fillColorAction_->setIcon(ui::icon(QStringLiteral("bucket")));

    paperA5Action_ = new QAction("A5", this);
    paperA4Action_ = new QAction("A4", this);
    paperA3Action_ = new QAction("A3", this);
    paperLetterAction_ = new QAction("Letter", this);
    portraitPageAction_ = new QAction("Portrait", this);
    landscapePageAction_ = new QAction("Landscape", this);

    paperA5Action_->setObjectName(QStringLiteral("action.paperA5"));
    paperA4Action_->setObjectName(QStringLiteral("action.paperA4"));
    paperA3Action_->setObjectName(QStringLiteral("action.paperA3"));
    paperLetterAction_->setObjectName(QStringLiteral("action.paperLetter"));
    portraitPageAction_->setObjectName(QStringLiteral("action.pagePortrait"));
    landscapePageAction_->setObjectName(QStringLiteral("action.pageLandscape"));
    paperA5Action_->setCheckable(true);
    paperA4Action_->setCheckable(true);
    paperA3Action_->setCheckable(true);
    paperLetterAction_->setCheckable(true);
    portraitPageAction_->setCheckable(true);
    landscapePageAction_->setCheckable(true);

     paperSizeGroup_ = new QActionGroup(this);
    paperSizeGroup_->setExclusive(true);
    paperSizeGroup_->addAction(paperA5Action_);
    paperSizeGroup_->addAction(paperA4Action_);
    paperSizeGroup_->addAction(paperA3Action_);
    paperSizeGroup_->addAction(paperLetterAction_);

    pageOrientationGroup_ = new QActionGroup(this);
    pageOrientationGroup_->setExclusive(true);
    pageOrientationGroup_->addAction(portraitPageAction_);
    pageOrientationGroup_->addAction(landscapePageAction_);

    zoomInAction_->setIcon(ui::icon(QStringLiteral("zoom-in")));
    zoomOutAction_->setIcon(ui::icon(QStringLiteral("zoom-out")));
    auto zoomInShortcuts = QKeySequence::keyBindings(QKeySequence::ZoomIn);
    // Main-keyboard '+' can carry Shift; Ctrl+= also works without Shift.
    // Handle both through the action, rather than the vendor view's different
    // zoom increment. Qt normalizes KeypadModifier for shortcut matching.
    for (const auto& shortcut : {QKeySequence(Qt::CTRL | Qt::Key_Equal),
                                 QKeySequence(Qt::CTRL | Qt::Key_Plus),
                                 QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Plus)}) {
        if (!zoomInShortcuts.contains(shortcut)) zoomInShortcuts.append(shortcut);
    }
    zoomInAction_->setShortcuts(zoomInShortcuts);
    zoomOutAction_->setShortcuts(QKeySequence::keyBindings(QKeySequence::ZoomOut));
    // Menus remain available while editing text, but canvas shortcuts should
    // only dispatch from a root or nested diagram editor.
    zoomInAction_->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    zoomOutAction_->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    resetZoomAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_0));
    fitPageAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_9));
    fitDiagramAction_->setText(QStringLiteral("Fit Diagram to Window"));
    fitDiagramAction_->setToolTip(QStringLiteral("Zoom so that the whole diagram fills the window (Ctrl+8)"));
    fitDiagramAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_8));

    newDiagramAction_->setShortcuts(QKeySequence::New);
    openAction_->setShortcut(QKeySequence::Open);
    closeDiagramAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_W));
    saveAction_->setShortcut(QKeySequence::Save);
    saveAsAction_->setShortcut(QKeySequence::SaveAs);

    connect(newDiagramAction_, &QAction::triggered, this, &MainWindow::newDiagram);
    connect(openAction_, &QAction::triggered, this, &MainWindow::openDocumentFile);
    connect(closeDiagramAction_, &QAction::triggered, this, &MainWindow::closeCurrentDiagram);
    connect(saveAction_, &QAction::triggered, this, &MainWindow::saveDocument);
    connect(saveAsAction_, &QAction::triggered, this, &MainWindow::saveDocumentAs);
    connect(loadLibraryAction_, &QAction::triggered, this, &MainWindow::loadElementLibrary);
    connect(saveLibraryAction_, &QAction::triggered, this, &MainWindow::saveSchemaLibrary);
    connect(examplesAction_, &QAction::triggered, this, &MainWindow::chooseExampleDiagram);
    connect(openLabsAction_, &QAction::triggered, this, [this] {
        openHelpLink(this, QUrl(QStringLiteral("qrc:/s7studio/help/education/index.md")),
                     [this](const QString& path) { return openHelpExample(path); });
    });
    connect(fitDiagramAction_, &QAction::triggered, this, [this] {
        if (activeDiagramEditor()) {
            activeDiagramEditor()->fitDiagramInView();
        }
    });
    connect(exitAction_, &QAction::triggered, this, &QWidget::close);

    connect(runAction_, &QAction::triggered, this, &MainWindow::launchRunWithCurrentConfiguration);
    connect(runSweepAction_, &QAction::triggered, this, &MainWindow::configureSweep);
    connect(runParametersAction_, &QAction::triggered, this, &MainWindow::openRunParametersDialog);
    connect(deployAction_, &QAction::triggered, this, &MainWindow::deployToNodes);
    connect(openDeployedAction_, &QAction::triggered, this, &MainWindow::openDeployedDiagram);
    connect(pauseAction_, &QAction::triggered, this, [this] { controller_->pause(); });
    connect(resumeAction_, &QAction::triggered, this, [this] { controller_->resume(); });
    connect(stopAction_, &QAction::triggered, this, [this] { controller_->stop(); });
    connect(resetAction_, &QAction::triggered, this, [this] {
        resetLocalRun();
        clearViewerSamples();
        refreshActions();
    });

    connect(zoomInAction_, &QAction::triggered, this, &MainWindow::zoomDiagramIn);
    connect(zoomOutAction_, &QAction::triggered, this, &MainWindow::zoomDiagramOut);
    connect(resetZoomAction_, &QAction::triggered, this, &MainWindow::resetDiagramZoom);
    connect(fitPageAction_, &QAction::triggered, this, &MainWindow::fitDiagramToView);
    connect(modeWireAction_, &QAction::toggled, this, [this](const bool checked) {
        setDiagramMode(checked ? diagram::DiagramScene::DrawMode : QSchematic::Scene::NormalMode);
    });
    connect(addTextFrameAction_, &QAction::triggered, this, &MainWindow::addTextFrame);
    connect(textColorAction_, &QAction::triggered, this, &MainWindow::setSelectedTextFrameTextColor);
    connect(lineColorAction_, &QAction::triggered, this, &MainWindow::setSelectedTextFrameLineColor);
    connect(fillColorAction_, &QAction::triggered, this, &MainWindow::setSelectedTextFrameFillColor);

    connect(paperA5Action_, &QAction::triggered, this, &MainWindow::setPaperA5);
    connect(paperA4Action_, &QAction::triggered, this, &MainWindow::setPaperA4);
    connect(paperA3Action_, &QAction::triggered, this, &MainWindow::setPaperA3);
    connect(paperLetterAction_, &QAction::triggered, this, &MainWindow::setPaperLetter);
    connect(portraitPageAction_, &QAction::triggered, this, &MainWindow::setPagePortrait);
    connect(landscapePageAction_, &QAction::triggered, this, &MainWindow::setPageLandscape);
}

void MainWindow::buildUi()
{
    ui::MainWindowActions actions;
    actions.newDiagramAction = newDiagramAction_;
    actions.openAction = openAction_;
    actions.closeDiagramAction = closeDiagramAction_;
    actions.saveAction = saveAction_;
    actions.saveAsAction = saveAsAction_;
    actions.loadLibraryAction = loadLibraryAction_;
    actions.saveLibraryAction = saveLibraryAction_;
    actions.examplesAction = examplesAction_;
    actions.openLabsAction = openLabsAction_;
    actions.fitDiagramAction = fitDiagramAction_;
    actions.exitAction = exitAction_;
    actions.runAction = runAction_;
    actions.runSweepAction = runSweepAction_;
    actions.runParametersAction = runParametersAction_;
    actions.pauseAction = pauseAction_;
    actions.resumeAction = resumeAction_;
    actions.stopAction = stopAction_;
    actions.resetAction = resetAction_;
    actions.deployAction = deployAction_;
    actions.openDeployedAction = openDeployedAction_;

    const auto menus = ui::MainWindowBuilder::buildMenuAndToolbar(this, actions);
    recentDiagramsMenu_ = new QMenu(QStringLiteral("Recent Diagrams"), this);
    recentDiagramsMenu_->setObjectName(QStringLiteral("menu.recentDiagrams"));
    findChild<QMenu*>(QStringLiteral("menu.file"))->insertMenu(closeDiagramAction_, recentDiagramsMenu_);
    refreshRecentDiagrams();
    auto* openSweep = menus.file->addAction(QStringLiteral("Open Sweep Results…"));
    openSweep->setObjectName(QStringLiteral("action.openSweepResults"));
    menus.file->insertAction(closeDiagramAction_, openSweep);
    connect(openSweep, &QAction::triggered, this, [this] {
        const auto path = QFileDialog::getOpenFileName(this, QStringLiteral("Open Sweep Results"), {},
                                                      QStringLiteral("S7 Sweep Results (*.s7sweep)"));
        if (!path.isEmpty()) (new viewers::SweepWindow(path, this))->show();
    });

    {
        auto* fileMenu = findChild<QMenu*>(QStringLiteral("menu.file"));
        auto* libraries = findChild<QMenu*>(QStringLiteral("menu.libraries"));
        const auto add = [this, fileMenu, libraries](const QString& text, const char* name, auto slot) {
            auto* action = new QAction(text, this);
            action->setObjectName(QString::fromLatin1(name));
            fileMenu->insertAction(libraries->menuAction(), action);
            connect(action, &QAction::triggered, this, slot);
            return action;
        };
        add(QStringLiteral("Page Setup…"), "action.pageSetup", [this] { diagramPageSetup(); });
        add(QStringLiteral("Export as PDF…"), "action.exportPdf", [this] { printDiagram(2); });
        add(QStringLiteral("Print…"), "action.print", [this] { printDiagram(0); })->setShortcut(QKeySequence::Print);
        fileMenu->insertSeparator(libraries->menuAction());
    }

    diagramDrawToolBar_ = addToolBar(QStringLiteral("Diagram Drawing"));
    diagramDrawToolBar_->setObjectName(QStringLiteral("toolbar.drawing"));
    diagramDrawToolBar_->setToolButtonStyle(Qt::ToolButtonIconOnly);
    diagramDrawToolBar_->addAction(modeWireAction_);
    diagramDrawToolBar_->addSeparator();
    diagramDrawToolBar_->addAction(addTextFrameAction_);
    diagramDrawToolBar_->addSeparator();
    diagramDrawToolBar_->addAction(textColorAction_);
    diagramDrawToolBar_->addAction(lineColorAction_);
    diagramDrawToolBar_->addAction(fillColorAction_);
    diagramDrawToolBar_->addSeparator();
    textFrameFontCombo_ = new QFontComboBox(diagramDrawToolBar_);
    textFrameFontCombo_->setObjectName(QStringLiteral("frame.toolbarFontFamily"));
    textFrameFontCombo_->setAccessibleName(QStringLiteral("Text frame font"));
    textFrameFontCombo_->setMinimumContentsLength(10);
    diagramDrawToolBar_->addWidget(textFrameFontCombo_);
    textFrameFontSizeSpin_ = new QSpinBox(diagramDrawToolBar_);
    textFrameFontSizeSpin_->setObjectName(QStringLiteral("frame.toolbarFontSize"));
    textFrameFontSizeSpin_->setRange(diagram::TextFrameNode::kMinimumFontPoints, 72);
    textFrameFontSizeSpin_->setValue(diagram::TextFrameNode::kDefaultFontPoints);
    textFrameFontSizeSpin_->setSuffix(QStringLiteral(" pt"));
    diagramDrawToolBar_->addWidget(textFrameFontSizeSpin_);

    connect(textFrameFontCombo_, &QFontComboBox::currentFontChanged,
            this, &MainWindow::setSelectedTextFrameFont);
    connect(textFrameFontSizeSpin_, qOverload<int>(&QSpinBox::valueChanged),
            this, &MainWindow::setSelectedTextFrameFontSize);

    auto* viewMenu = menus.view;
    viewMenu->addAction(zoomInAction_);
    viewMenu->addAction(zoomOutAction_);
    viewMenu->addAction(resetZoomAction_);
    viewMenu->addSeparator();
    viewMenu->addAction(fitDiagramAction_);
    viewMenu->addAction(fitPageAction_);
    viewMenu->addSeparator();
    menus.run->addSeparator();
    menus.run->addAction(overlayScopeTracesAction_);

    auto* diagramMenu = menus.diagram;
    auto* diagramProperties = diagramMenu->addAction(QStringLiteral("Diagram Properties…"));
    diagramProperties->setObjectName(QStringLiteral("action.diagramProperties"));
    connect(diagramProperties, &QAction::triggered, this, &MainWindow::editDiagramProperties);
    diagramMenu->addSeparator();
    diagramMenu->addAction(modeNormalAction_);
    diagramMenu->addAction(modeWireAction_);
    diagramMenu->addSeparator();
    diagramMenu->addAction(addTextFrameAction_);
    auto* formatting = diagramMenu->addMenu(QStringLiteral("Text Frame"));
    formatting->setObjectName(QStringLiteral("menu.textFrame"));
    textFrameFontAction_ = formatting->addAction(QStringLiteral("Font and Size…"));
    textFrameFontAction_->setObjectName(QStringLiteral("action.textFrameFont"));
    connect(textFrameFontAction_, &QAction::triggered, this, &MainWindow::chooseTextFrameFont);
    formatting->addAction(textColorAction_);
    formatting->addAction(lineColorAction_);
    formatting->addAction(fillColorAction_);
    diagramMenu->addSeparator();
    auto* pageMenu = diagramMenu->addMenu(QStringLiteral("Page"));
    pageMenu->setObjectName(QStringLiteral("menu.page"));
    pageMenu->addAction(paperA5Action_);
    pageMenu->addAction(paperA4Action_);
    pageMenu->addAction(paperA3Action_);
    pageMenu->addAction(paperLetterAction_);
    pageMenu->addSeparator();
    pageMenu->addAction(portraitPageAction_);
    pageMenu->addAction(landscapePageAction_);

    auto* settingsMenu = menus.settings;
    auto* scopeTempDirectoryAction = settingsMenu->addAction(QStringLiteral("Scope Temporary Data Directory…"));
    connect(scopeTempDirectoryAction, &QAction::triggered,
            this, &MainWindow::chooseScopeTemporaryDirectory);
    auto* scopeAnalysisAction = settingsMenu->addAction(QStringLiteral("Scope Analysis Limit…"));
    scopeAnalysisAction->setObjectName(QStringLiteral("settings.scopeAnalysisLimit"));
    connect(scopeAnalysisAction, &QAction::triggered, this, [this] {
        QDialog dialog(this);
        dialog.setWindowTitle(QStringLiteral("Scope analysis limit"));
        auto* layout = new QVBoxLayout(&dialog);
        auto* explanation = new QLabel(QStringLiteral(
            "Maximum exact sample positions per analysis interval. Longer runs use the newest positions in the selected time range. "
            "Spectrum and correlation use the selected positions without decimation or resampling."), &dialog);
        explanation->setWordWrap(true);
        layout->addWidget(explanation);
        auto* form = new QFormLayout;
        auto* limit = new QComboBox(&dialog);
        limit->setObjectName(QStringLiteral("scope.analysisSampleLimit"));
        for (const auto count : {4096, 8192, 16384, 32768, 65536})
            limit->addItem(QStringLiteral("%1 samples / channel").arg(count), count);
        const auto current = QSettings{}.value(QStringLiteral("scope/analysisSampleLimit"), 16384).toInt();
        limit->setCurrentIndex(std::max(0, limit->findData(current)));
        form->addRow(QStringLiteral("Analysis sample limit"), limit);
        layout->addLayout(form);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        layout->addWidget(buttons);
        if (dialog.exec() == QDialog::Accepted)
            QSettings{}.setValue(QStringLiteral("scope/analysisSampleLimit"), limit->currentData());
    });

    auto* helpMenu = menus.help;
    helpMenu->setObjectName(QStringLiteral("menu.help"));
    auto* contentsAction = helpMenu->addAction(QStringLiteral("S7 Studio &Help"));
    contentsAction->setObjectName(QStringLiteral("action.help"));
    contentsAction->setShortcut(QKeySequence::HelpContents);
    connect(contentsAction, &QAction::triggered, this, [this] {
        showHelp(this, [this](const QString& path) { return openHelpExample(path); });
    });
    helpMenu->addSeparator();
    auto* aboutAction = helpMenu->addAction(QStringLiteral("&About S7 Studio…"));
    aboutAction->setObjectName(QStringLiteral("action.about"));
    aboutAction->setMenuRole(QAction::AboutRole);
    connect(aboutAction, &QAction::triggered, this, [this] { showAbout(this); });
    auto* aboutQtAction = helpMenu->addAction(QStringLiteral("About &Qt…"));
    aboutQtAction->setObjectName(QStringLiteral("action.aboutQt"));
    aboutQtAction->setMenuRole(QAction::AboutQtRole);
    connect(aboutQtAction, &QAction::triggered, this, [this] { QMessageBox::aboutQt(this); });

    const auto widgets = ui::MainWindowBuilder::buildCentralWidgets(this);
    diagramEditor_ = widgets.diagramEditor;
    diagramEditor_->setModelTimeStepSource([this] { return 1.0 / document_.frequencyHz(); });
    connect(diagramEditor_, &diagram::DiagramEditor::libraryElementAdded, this, &MainWindow::onLibraryElementAdded);
    connect(diagramEditor_, &diagram::DiagramEditor::elementSweepRequested, this, &MainWindow::selectSweepParameter);
    connect(diagramEditor_, &diagram::DiagramEditor::elementPropertiesRequested, this, &MainWindow::showElementProperties);
    connect(diagramEditor_, &diagram::DiagramEditor::elementInformationRequested, this, &MainWindow::showElementInformation);
    connect(diagramEditor_, &diagram::DiagramEditor::helpLinkActivated, this, [this](const QUrl& link) {
        openHelpLink(this, link, [this](const QString& path) { return openHelpExample(path); });
    });
    schemaTabs_=new SchemaTabs(widgets.diagramTabs,diagramEditor_,this);
    connect(schemaTabs_,&SchemaTabs::message,this,&MainWindow::appendLog);
    connect(schemaTabs_,&SchemaTabs::editorOpened,this,[this](diagram::DiagramEditor* editor) {
        editor->addActions(editorShortcuts_);
        editor->setModelTimeStepSource([this] { return 1.0 / document_.frequencyHz(); });
        connect(editor, &diagram::DiagramEditor::libraryElementAdded, this, &MainWindow::onLibraryElementAdded);
        connect(editor,&diagram::DiagramEditor::elementNodeDoubleClicked,this,&MainWindow::onElementNodeDoubleClicked);
        connect(editor,&diagram::DiagramEditor::elementSweepRequested,this,&MainWindow::selectSweepParameter);
        connect(editor,&diagram::DiagramEditor::elementPropertiesRequested,this,&MainWindow::showElementProperties);
        connect(editor, &diagram::DiagramEditor::elementInformationRequested, this, &MainWindow::showElementInformation);
        connect(editor, &diagram::DiagramEditor::helpLinkActivated, this, [this](const QUrl& link) {
            openHelpLink(this, link, [this](const QString& path) { return openHelpExample(path); });
        });
        connect(editor->scene(),&diagram::DiagramScene::diagramChanged,this,&MainWindow::syncTextFrameStyleControls);
        connect(editor->scene(),&QGraphicsScene::selectionChanged,this,&MainWindow::syncTextFrameStyleControls);
        connect(editor->scene(),&QSchematic::Scene::modeChanged,this,[this,editor](int mode) {
            if (activeDiagramEditor()==editor && modeWireAction_) {
                const QSignalBlocker blocker(modeWireAction_);
                modeWireAction_->setChecked(mode==diagram::DiagramScene::DrawMode);
                modeNormalAction_->setChecked(mode==QSchematic::Scene::NormalMode);
            }
        });
        connect(editor->scene(),&diagram::DiagramScene::statusMessage,this,[this](const QString& message) {statusBar()->showMessage(message,6000);});
        connect(editor->scene(),&diagram::DiagramScene::diagramChanged,this,[editor] {
            QString error;
            static_cast<void>(diagram::updateWireTypeLabels(*editor->scene(),&error));
        });
    });
    connect(schemaTabs_,&SchemaTabs::activeEditorChanged,this,[this](diagram::DiagramEditor* editor) {
        syncPageActions();syncTextFrameStyleControls();
        refreshSweepMarkers(editor);
        if (modeWireAction_) {
            const QSignalBlocker blocker(modeWireAction_);
            modeWireAction_->setChecked(editor->scene()->mode()==diagram::DiagramScene::DrawMode);
            modeNormalAction_->setChecked(editor->scene()->mode()==QSchematic::Scene::NormalMode);
        }
    });
    const auto editing = ui::buildEditorActions(this, menus.edit, schemaTabs_->undoGroup(), [this] { return activeDiagramEditor(); });
    undoAction_ = editing.undo;
    redoAction_ = editing.redo;
    editorShortcuts_ = editing.shortcuts;
    auto* information = menus.edit->addAction(QStringLiteral("Element Information…"));
    information->setObjectName(QStringLiteral("action.elementInformation"));
    connect(information, &QAction::triggered, this, [this] {
        const auto* editor = activeDiagramEditor();
        if (!editor) return;
        for (const auto& node : editor->scene()->elementNodes()) if (node->isSelected()) {
            showElementInformation(QString::fromStdString(node->id()));
            return;
        }
    });
    connect(menus.edit, &QMenu::aboutToShow, this, [this, information] {
        const auto* editor = activeDiagramEditor();
        bool selected = false;
        if (editor) for (const auto& node : editor->scene()->elementNodes()) selected |= node->isSelected();
        information->setEnabled(selected);
    });
    editorShortcuts_.append({zoomInAction_, zoomOutAction_});
    diagramEditor_->addActions(editorShortcuts_);
    diagramDrawToolBar_->insertAction(modeWireAction_, undoAction_);
    diagramDrawToolBar_->insertAction(modeWireAction_, redoAction_);
    diagramDrawToolBar_->insertSeparator(modeWireAction_);
    auto& registry = s7::ElementRegistry::instance();
    s7::register_builtin_elements(registry);
    s7::register_io_elements(registry);
    s7::register_net_elements(registry);
    // One loader per process: a second loader would find the types already
    // registered, list no plugins, and fail every diagram's plugin requirement.
    static const auto processPluginLoader = std::make_shared<s7::PluginLoader>();
    pluginLoader_ = processPluginLoader;
    pluginLoader_->load_plugins(registry);
    for (const auto& candidate : developmentPluginCandidates()) {
        // A copy found in the plugin search paths (S7_PLUGIN_PATH, ~/.s7/plugins)
        // wins; a second copy would fail on its already registered types.
        const auto file = std::filesystem::path(candidate).filename();
        if (std::ranges::any_of(pluginLoader_->loaded_plugin_info(),
                                [&](const auto& plugin) { return plugin.path.filename() == file; })) continue;
        pluginLoader_->load_plugin(candidate, registry);
    }
    runner_->setHardwareFactory(reinterpret_cast<s7::hardware::CreateLiveRun>(
        pluginLoader_->loaded_symbol(s7::hardware::live_run_symbol)));

    elementPickerPanel_ = new ui::ElementPickerPanel(registry, this);
    connect(elementPickerPanel_, &ui::ElementPickerPanel::elementRequested,
            this, &MainWindow::onElementRequested);
    headlessNodesPanel_ = new ui::HeadlessNodesPanel(this);
    buildToolWindows();
    auto* headlessNodes = new QAction(QStringLiteral("Headless Nodes"), this);
    headlessNodes->setObjectName(QStringLiteral("action.headlessNodes"));
    connect(headlessNodes, &QAction::triggered, this, [this] { toolWindows_->show(headlessNodesDock_); });
    menus.nodes->insertAction(deployAction_, headlessNodes);
    menus.nodes->insertSeparator(deployAction_);
    viewMenu->addSeparator();
    menuBar()->insertMenu(menus.settings->menuAction(), toolWindows_->menu());
    viewMenu->addAction(toolWindows_->hideAllAction());
    auto* appearance = viewMenu->addMenu(QStringLiteral("&Appearance"));
    appearance->addAction(toolWindows_->stripesAction());
    for (auto* toolBar : findChildren<QToolBar*>(Qt::FindDirectChildrenOnly)) {
        if (toolBar->objectName().startsWith(QStringLiteral("toolbar."))) {
            auto* toggle = toolBar->toggleViewAction();
            toggle->setText(toolBar->windowTitle() + QStringLiteral(" Toolbar"));
            appearance->addAction(toggle);
        }
    }

    connect(headlessNodesPanel_, &ui::HeadlessNodesPanel::nodeActivated,
            this, &MainWindow::onHeadlessNodeActivated);

    if (pluginLoader_) {
        appendLog(QStringLiteral("[studio] plugins loaded: %1").arg(pluginLoader_->loaded_count()));
    }

    connectSceneSignals();
    syncPageActions();
    syncTextFrameStyleControls();
}

diagram::DiagramEditor* MainWindow::activeDiagramEditor() const
{
    return schemaTabs_ ? schemaTabs_->activeEditor() : diagramEditor_;
}

void MainWindow::onElementRequested(const QString& elementType, const QString& /*displayName*/)
{
    if (auto* editor = activeDiagramEditor()) editor->addLibraryElement(elementType);
}

void MainWindow::onLibraryElementAdded(const QString& elementId)
{
    refreshPlacementLabels();
    appendLog(QStringLiteral("[studio] added element %1").arg(elementId));
}

void MainWindow::onHeadlessNodeActivated(const QString& endpoint,
                                         const QString& nodeUuid,
                                         const QString& nodeName)
{
    const auto title = nodeName.isEmpty() ? endpoint : nodeName;
    appendLog(QStringLiteral("[studio] headless node activated: %1 (%2)").arg(title, nodeUuid.isEmpty() ? QStringLiteral("no-uuid") : nodeUuid));
}

void MainWindow::buildToolWindows()
{
    toolWindows_ = new ui::ToolWindows(this);
    elementPickerDock_ = toolWindows_->add(QStringLiteral("elementLibrary"), QStringLiteral("Element Library"), QStringLiteral("books"),
                                           elementPickerPanel_, Qt::RightDockWidgetArea, QKeySequence(Qt::ALT | Qt::Key_1));
    elementPickerDock_->setTitleBarWidget(elementPickerPanel_->createTitleBar(elementPickerDock_));
    headlessNodesDock_ = toolWindows_->add(QStringLiteral("headlessNodes"), QStringLiteral("Headless Nodes"), QStringLiteral("server-2"),
                                           headlessNodesPanel_, Qt::RightDockWidgetArea, QKeySequence(Qt::ALT | Qt::Key_2));

    problemsPanel_ = new ui::ProblemsPanel(this);
    connect(problemsPanel_, &ui::ProblemsPanel::activated, this, &MainWindow::showProblem);
    problemsDock_ = toolWindows_->add(QStringLiteral("problems"), QStringLiteral("Problems"), QStringLiteral("alert-triangle"), problemsPanel_,
                                      Qt::BottomDockWidgetArea, QKeySequence(Qt::ALT | Qt::Key_6));
    runPanel_ = new ui::RunPanel({runAction_, pauseAction_, resumeAction_, stopAction_, resetAction_, nullptr, runParametersAction_}, this);
    runDock_ = toolWindows_->add(QStringLiteral("run"), QStringLiteral("Run"), QStringLiteral("player-play"), runPanel_,
                                 Qt::BottomDockWidgetArea, QKeySequence(Qt::ALT | Qt::Key_4));
    deployPanel_ = new ui::DeployPanel({deployAction_, openDeployedAction_}, this);
    deployDock_ = toolWindows_->add(QStringLiteral("deploy"), QStringLiteral("Deploy"), QStringLiteral("cloud-upload"), deployPanel_,
                                    Qt::BottomDockWidgetArea, QKeySequence(Qt::ALT | Qt::Key_8));
    logPanel_ = new ui::LogPanel(this);
    logDock_ = toolWindows_->add(QStringLiteral("log"), QStringLiteral("Log"), QStringLiteral("file-text"), logPanel_,
                                 Qt::BottomDockWidgetArea, QKeySequence(Qt::ALT | Qt::Key_7));

    recordedSignalsDialog_ = new QDialog(this); recordedSignalsDialog_->setWindowTitle("Recorded Signals"); recordedSignalsDialog_->setObjectName("observers.recordedSignalsDialog"); recordedSignalsDialog_->resize(650, 400);
    probesPanel_ = new ui::ProbesPanel(recordedSignalsDialog_); (new QVBoxLayout(recordedSignalsDialog_))->addWidget(probesPanel_);
    connect(probesPanel_, &ui::ProbesPanel::openScopeRequested, this, &MainWindow::onProbeOpenScopeRequested);
    connect(probesPanel_, &ui::ProbesPanel::openPhasePortraitRequested, this, &MainWindow::onProbeOpenPhasePortraitRequested);
    connect(probesPanel_, &ui::ProbesPanel::renameRequested, this, &MainWindow::onProbeRenameRequested);
    connect(probesPanel_, &ui::ProbesPanel::deleteRequested, this, &MainWindow::onProbeDeleteRequested);
    observersPanel_ = new ui::ObserversPanel(viewers_, this);
    connect(observersPanel_, &ui::ObserversPanel::selectionChanged, this, [this](const boost::json::array& selection) {
        if (diagramEditor_ && diagramEditor_->scene()) diagramEditor_->scene()->setObserversPanel(selection, true);
    });
    connect(observersPanel_, &ui::ObserversPanel::recordedSignalsRequested, recordedSignalsDialog_, [this] { refreshProbesPanel(); recordedSignalsDialog_->show(); recordedSignalsDialog_->raise(); });
    observersDock_ = toolWindows_->add(QStringLiteral("observers"), QStringLiteral("Observers"), QStringLiteral("pointer"), observersPanel_,
                                    Qt::RightDockWidgetArea, QKeySequence(Qt::ALT | Qt::Key_3));

    // Problem count in the status bar; a click opens Problems.
    problemsStatus_ = new QToolButton(this);
    problemsStatus_->setAutoRaise(true);
    problemsStatus_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    problemsStatus_->setToolTip(QStringLiteral("Problems (Alt+6)"));
    connect(problemsStatus_, &QToolButton::clicked, this, [this] { toolWindows_->show(problemsDock_); });
    statusBar()->addPermanentWidget(problemsStatus_);

    // The Element Library is open at first start; restoreWindowLayout() brings back the last layout.
    toolWindows_->show(elementPickerDock_);
    toolWindows_->normalize();
    refreshProblems();
}

void MainWindow::refreshProblems()
{
    if (!problemsPanel_) {
        return;
    }
    std::vector<ui::Problem> problems;
    if (diagramEditor_ && diagramEditor_->scene()) {
        for (const auto& node : diagramEditor_->scene()->elementNodes()) {
            if (!node->problem().isEmpty()) {
                problems.push_back({ui::Problem::Severity::Error, node->problem(), QString::fromStdString(node->id()), {}});
            }
        }
        for (const auto& wire : diagramEditor_->scene()->signalWires()) {
            if (!wire->problem().isEmpty()) {
                const auto target = wire->downstream.node.lock();
                problems.push_back({ui::Problem::Severity::Error, wire->problem(), {},
                                    target ? QStringLiteral("%1:%2").arg(QString::fromStdString(target->id())).arg(wire->downstream.index)
                                           : QString()});
            }
        }
    }
    // Type errors only count when every element type is available (otherwise they follow from that).
    const bool typesKnown = std::ranges::none_of(problems, [](const ui::Problem& problem) { return !problem.element.isEmpty(); });
    if (!lastWireTypeError_.isEmpty() && typesKnown) {
        problems.push_back({ui::Problem::Severity::Error, QStringLiteral("Types: %1").arg(lastWireTypeError_), {}, {}});
    }
    for (const auto& warning : loadWarnings_) {
        problems.push_back({ui::Problem::Severity::Warning, warning, {}, {}});
    }
    if (!sweepError_.isEmpty()) {
        problems.push_back({ui::Problem::Severity::Error, sweepError_, {}, {}, false});
    }
    problemsPanel_->setProblems(std::move(problems));

    const int errors = problemsPanel_->errorCount();
    const int warnings = problemsPanel_->warningCount();
    if (errors > 0) {
        problemsStatus_->setIcon(ui::icon(QStringLiteral("circle-x"), QColor(0xc6, 0x28, 0x28)));
        problemsStatus_->setText(QStringLiteral("%1 error(s)").arg(errors));
    } else if (warnings > 0) {
        problemsStatus_->setIcon(ui::icon(QStringLiteral("alert-triangle"), QColor(0xc7, 0x7c, 0x02)));
        problemsStatus_->setText(QStringLiteral("%1 warning(s)").arg(warnings));
    } else {
        problemsStatus_->setIcon(ui::icon(QStringLiteral("circle-check"), QColor(0x2e, 0x7d, 0x32)));
        problemsStatus_->setText(QStringLiteral("No problems"));
    }
}

void MainWindow::showProblem(const ui::Problem& problem)
{
    auto* scene = diagramEditor_ ? diagramEditor_->scene() : nullptr;
    if (!scene) {
        return;
    }
    QGraphicsItem* item = nullptr;
    if (!problem.element.isEmpty()) {
        if (const auto node = scene->elementNode(problem.element.toStdString())) {
            item = node.get();
        }
    } else if (!problem.wireInput.isEmpty()) {
        for (const auto& wire : scene->signalWires()) {
            const auto target = wire->downstream.node.lock();
            if (target && QStringLiteral("%1:%2").arg(QString::fromStdString(target->id())).arg(wire->downstream.index) == problem.wireInput) {
                item = wire.get();
            }
        }
    }
    if (item) {
        diagramEditor_->showItem(item);
    }
}

void MainWindow::saveWindowLayout()
{
    QSettings settings;
    settings.setValue(QStringLiteral("mainWindow/geometry"), saveGeometry());
    settings.setValue(QStringLiteral("mainWindow/state"), saveState());
}

void MainWindow::restoreWindowLayout()
{
    const QSettings settings;
    restoreGeometry(settings.value(QStringLiteral("mainWindow/geometry")).toByteArray());
    restoreState(settings.value(QStringLiteral("mainWindow/state")).toByteArray());
    toolWindows_->normalize();
}

void MainWindow::chooseScopeTemporaryDirectory()
{
    QSettings settings;
    const auto currentDirectory = settings.value(
        QStringLiteral("scope/temporaryDirectory"), QDir::tempPath()).toString();
    const auto directory = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Choose Scope temporary data directory"), currentDirectory);
    if (directory.isEmpty()) {
        return;
    }
    if (!QDir(directory).exists()) {
        QMessageBox::critical(this, QStringLiteral("Invalid directory"),
                              QStringLiteral("The selected Scope temporary data directory does not exist."));
        return;
    }
    settings.setValue(QStringLiteral("scope/temporaryDirectory"), directory);
    statusBar()->showMessage(QStringLiteral("Scope temporary data directory set to %1").arg(directory), 5000);
}

void MainWindow::appendLog(const QString& message)
{
    if (logPanel_) {
        logPanel_->append(message);
    }
    statusBar()->showMessage(message, 5000);
}

void MainWindow::onStatusChanged(const QString& status)
{
    if (observersPanel_) {
        const auto configuration = runner_->activeConfiguration();
        observersPanel_->setRunState(runner_->state(), runner_->completedTicks(), configuration ? configuration->dt : 0.);
    }
    if (shuttingDown_) return;
    if (runPanel_) {
        // A state notification may have been queued before another command.
        runPanel_->setStatus(QString::fromLatin1(runStateName(runner_->state())));
        if (const auto configuration = runner_->activeConfiguration()) {
            runPanel_->setConfigurationSummary(QStringLiteral("Run %1 — %2 Hz, %3. Edits apply to the next run.")
                .arg(configuration->id).arg(1.0 / configuration->dt, 0, 'g', 10)
                .arg(configuration->ticks < 0 ? QStringLiteral("continuous") : QStringLiteral("%1 steps").arg(configuration->ticks)));
        } else runPanel_->setConfigurationSummary(QString());
    }
    (void)status;
    refreshActions();
}

void MainWindow::onRunCompleted(bool success, const QString& error)
{
    if (shuttingDown_) return;
    onRecordingAdvanced(); // final samples and status, even with no pending notification
    if (const auto configuration = runner_->activeConfiguration()) observersPanel_->setRunState(runner_->state(), runner_->completedTicks(), configuration->dt, error);
    if (success) {
        appendLog("[studio] run completed");
        runPanel_->append(QStringLiteral("Run completed."));
    } else if (!error.isEmpty()) {
        appendLog(QString("[studio] run failed: %1").arg(error));
        runPanel_->append(QStringLiteral("Run failed: %1").arg(error));
        // A failed run must not look like an empty one.
        toolWindows_->show(runDock_);
    }
    refreshActions();
}

void MainWindow::onTickProgress(const long completed, const long total)
{
    if (runPanel_) {
        const auto configuration = runner_->activeConfiguration();
        runPanel_->setProgress(completed, total, configuration ? static_cast<double>(completed)*configuration->dt : 0.);
        observersPanel_->setRunState(runner_->state(), completed, configuration ? configuration->dt : 0.);
    }
}

void MainWindow::onElementNodeDoubleClicked(const QString& elementId,
                                            const QString& elementType,
                                            const int /*channelCount*/)
{
    auto* scene = activeDiagramEditor() ? activeDiagramEditor()->scene() : nullptr;
    if (!scene) {
        return;
    }
    if (elementType == QStringLiteral("TextFrame")) {
        for (const auto& frame : scene->textFrames()) {
            if (QString::fromStdString(frame->id()) != elementId) {
                continue;
            }
            scene->clearSelection();
            frame->setSelected(true);
            syncTextFrameStyleControls();
            auto params = frame->params();
            QDialog dialog(this);
            dialog.setObjectName(QStringLiteral("dialog.textFrame"));
            dialog.setWindowTitle(QStringLiteral("Edit Text Frame"));
            dialog.resize(580, 360);
            auto* layout = new QVBoxLayout(&dialog);
            auto* formatting = new QFormLayout;
            auto* family = new QFontComboBox(&dialog);
            family->setObjectName(QStringLiteral("frame.editorFontFamily"));
            family->setCurrentFont(QFont(QString::fromStdString(json_utils::stringValue(params, "font_family", "Sans Serif"))));
            const auto initialFamily = family->currentFont().family();
            auto* size = new QSpinBox(&dialog);
            size->setObjectName(QStringLiteral("frame.editorFontSize"));
            const auto initialSize = json_utils::intValue(params, "font_size", diagram::TextFrameNode::kDefaultFontPoints);
            size->setRange(diagram::TextFrameNode::kMinimumFontPoints, std::max(72, initialSize));
            size->setValue(initialSize);
            size->setSuffix(QStringLiteral(" pt"));
            formatting->addRow(QStringLiteral("Font"), family);
            formatting->addRow(QStringLiteral("Size"), size);
            auto* format = new QComboBox(&dialog);
            format->setObjectName(QStringLiteral("frame.textFormat"));
            format->addItem(QStringLiteral("Plain text"), QStringLiteral("plain"));
            format->addItem(QStringLiteral("Markdown (formatted text and links)"), QStringLiteral("markdown"));
            format->setCurrentIndex(json_utils::stringValue(params, "text_format", "plain") == "markdown" ? 1 : 0);
            formatting->addRow(QStringLiteral("Text format"), format);
            layout->addLayout(formatting);
            auto* text = new QPlainTextEdit(QString::fromStdString(json_utils::stringValue(params, "text", "")), &dialog);
            text->setObjectName(QStringLiteral("frame.text"));
            text->setAccessibleName(QStringLiteral("Text frame content"));
            layout->addWidget(text, 1);
            const auto previewFont = [text, family, size] {
                const auto cursor = text->textCursor();
                auto font = family->currentFont(); font.setPointSize(size->value());
                text->setFont(font);
                text->setTextCursor(cursor);
            };
            connect(family, &QFontComboBox::currentFontChanged, &dialog, previewFont);
            connect(size, qOverload<int>(&QSpinBox::valueChanged), &dialog, previewFont);
            previewFont();
            auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
            connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
            connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
            layout->addWidget(buttons);
            text->setFocus();
            if (dialog.exec() != QDialog::Accepted) return;
            params["text"] = text->toPlainText().toStdString();
            params["text_format"] = format->currentData().toString().toStdString();
            if (family->currentFont().family() != initialFamily) params["font_family"] = family->currentFont().family().toStdString();
            if (size->value() != initialSize) params["font_size"] = size->value();
            scene->changeTextFrame(frame, std::move(params));
            appendLog(QStringLiteral("[studio] updated text frame: %1").arg(elementId));
            syncTextFrameStyleControls();
            return;
        }
        return;
    }
    const auto elementNode = scene->elementNode(elementId.toStdString());
    if (!elementNode) {
        return;
    }

    if (viewers::ViewerRegistry::instance().find(elementType)) {
        if (activeDiagramEditor()!=diagramEditor_) {
            appendLog(QStringLiteral("[studio] Nested tabs edit schema structure; open runtime observers from the root diagram."));
            return;
        }
        if (!observerMatchesActiveRun(elementId)) {
            appendLog(QStringLiteral("[studio] This observer was added or changed after the run snapshot. Run again to observe its new configuration."));
            return;
        }
        viewers_->openObserver(elementType, QString::fromStdString(elementNode->id()));
        return;
    }

    const auto* descriptor = s7::ElementRegistry::instance().find(elementType.toStdString());
    if (elementNode->element().schema.is_object() || (descriptor && descriptor->metadata().schema_definition)) {
        try {schemaTabs_->open(activeDiagramEditor(),elementNode->id());}
        catch(const std::exception& e) {QMessageBox::warning(this,QStringLiteral("Open schema"),QString::fromUtf8(e.what()));}
        return;
    }

    showElementProperties(elementId);
}

void MainWindow::showElementInformation(const QString& elementId)
{
    const auto* editor = activeDiagramEditor();
    if (!editor) return;
    const auto node = editor->scene()->elementNode(elementId.toStdString());
    if (!node) return;
    const auto& element = node->element();
    ui::showElementInformation(s7::ElementRegistry::instance(), QString::fromStdString(element.type), this, element.schema);
}

void MainWindow::showElementProperties(const QString& elementId)
{
    showElementPropertiesFor(elementId, {});
}

void MainWindow::showElementPropertiesFor(const QString& elementId, const QString& parameter)
{
    auto* scene = activeDiagramEditor() ? activeDiagramEditor()->scene() : nullptr;
    const auto elementNode = scene ? scene->elementNode(elementId.toStdString()) : nullptr;
    if (!elementNode) return;
    const auto elementType = QString::fromStdString(elementNode->element().type);
    auto metadata = ui::elementConfigurationMetadata(s7::ElementRegistry::instance(), elementType, elementNode->element().schema);

    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("dialog.elementProperties"));
    dialog.setWindowTitle(QStringLiteral("Element Properties - %1").arg(elementId));
    dialog.resize(720, 680);
    auto* layout = new QVBoxLayout(&dialog);
    auto* identityForm = new QFormLayout;
    auto* nameEdit = new QLineEdit(elementNode->title(), &dialog);
    nameEdit->setObjectName(QStringLiteral("element.name"));
    nameEdit->setToolTip(QStringLiteral("Display name in this diagram. The internal element ID stays unchanged."));
    identityForm->addRow(QStringLiteral("Name"), nameEdit);
    const auto addIdentity = [&](const char* label, const QString& value, const char* objectName) {
        auto* field = new QLabel(value, &dialog);
        field->setObjectName(QString::fromLatin1(objectName));
        field->setTextFormat(Qt::PlainText); field->setTextInteractionFlags(Qt::TextSelectableByMouse);
        field->setWordWrap(true); identityForm->addRow(QString::fromLatin1(label), field);
    };
    addIdentity("Type", elementType, "element.type");
    addIdentity("Library", elementLibraryForType(elementType, pluginLoader_.get()), "element.library");
    addIdentity("Internal ID", elementId, "element.id");
    layout->addLayout(identityForm);
    auto* splitter = new QSplitter(Qt::Vertical, &dialog);
    splitter->setObjectName(QStringLiteral("element.propertiesSplitter"));
    auto* documentation = new QWidget(splitter);
    auto* documentationLayout = new QVBoxLayout(documentation);
    documentationLayout->setContentsMargins(0, 0, 0, 0);
    documentationLayout->addWidget(ui::createElementDocumentation(
        ui::elementDocumentation(s7::ElementRegistry::instance(), elementType, elementNode->element().schema),
        elementType, documentation), 1);
    splitter->addWidget(documentation);
    auto* settings = new QWidget(splitter);
    auto* settingsLayout = new QVBoxLayout(settings);
    settingsLayout->setContentsMargins(0, 0, 0, 0);

    // Ports and deployment remain available without crowding routine tuning.
    auto* detailsButton = new QToolButton(&dialog);
    detailsButton->setText(QStringLiteral("Ports and deployment"));
    detailsButton->setCheckable(true); detailsButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    detailsButton->setArrowType(Qt::RightArrow);
    auto* details = new QWidget(&dialog); auto* form = new QFormLayout(details);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    const QString currentPlacement = QString::fromStdString(elementNode->element().placement);
    auto* nodeCombo = new QComboBox(details);
    nodeCombo->addItem(QStringLiteral("(not placed)"), QString());
    if (headlessNodesPanel_) for (const auto& known : headlessNodesPanel_->knownNodes())
        nodeCombo->addItem(QStringLiteral("%1  %2  (%3)").arg(known.nodeName, known.endpoint, known.nodeUuid.left(8)), known.nodeUuid);
    // This Studio's embedded node (ADR-030), when it has its node certificate (a stable identity).
    if (const auto uuid = embeddedNodeUuidIfIdentified(); !uuid.isEmpty())
        nodeCombo->addItem(QStringLiteral("this Studio (embedded node, %1)").arg(uuid.left(8)), uuid);
    if (!currentPlacement.isEmpty() && nodeCombo->findData(currentPlacement) < 0) nodeCombo->addItem(currentPlacement, currentPlacement);
    nodeCombo->setCurrentIndex(std::max(0, nodeCombo->findData(currentPlacement)));
    nodeCombo->setAccessibleName(QStringLiteral("Deployment node"));
    nodeCombo->setToolTip(QStringLiteral("Used only when deploying to a runtime node. Local simulation does not require placement."));
    form->addRow(QStringLiteral("Deployment node"), nodeCombo);
    if (metadata) {
        auto* inputs = new QLabel(portListSummary(metadata->input_ports), details); inputs->setWordWrap(true); inputs->setTextFormat(Qt::PlainText);
        auto* outputs = new QLabel(portListSummary(metadata->output_ports), details); outputs->setWordWrap(true); outputs->setTextFormat(Qt::PlainText);
        form->addRow(QStringLiteral("Inputs"), inputs); form->addRow(QStringLiteral("Outputs"), outputs);
    }
    details->setVisible(false);
    connect(detailsButton, &QToolButton::toggled, details, &QWidget::setVisible);
    connect(detailsButton, &QToolButton::toggled, &dialog, [detailsButton](bool checked) { detailsButton->setArrowType(checked ? Qt::DownArrow : Qt::RightArrow); });
    settingsLayout->addWidget(detailsButton); settingsLayout->addWidget(details);
    if (metadata && metadata->schema_definition &&
        std::ranges::any_of(metadata->input_ports, &s7::PortSpec::optional)) {
        const diagram::NetModel model(*scene);
        QStringList wired;
        for (auto& parameter : metadata->parameters) {
            const auto port = std::ranges::find(metadata->input_ports, parameter.name, &s7::PortSpec::name);
            if (port == metadata->input_ports.end() || !port->optional) continue;
            const diagram::PortRef target{elementNode->id(), static_cast<int>(port - metadata->input_ports.begin())};
            if (std::ranges::find(model.connections(), target, &diagram::NetConnection::to) != model.connections().end()) {
                wired << QString::fromStdString(parameter.name);
                parameter.description += " A wire currently supplies this input.";
            }
        }
        auto text = QStringLiteral("Fixed input values apply when the corresponding ports are unwired.");
        if (!wired.isEmpty()) text += QStringLiteral(" Currently supplied by wires: %1.").arg(wired.join(QStringLiteral(", ")));
        auto* hint = new QLabel(text, settings);
        hint->setObjectName(QStringLiteral("element.fixedInputHelp"));
        hint->setTextFormat(Qt::PlainText);
        hint->setWordWrap(true);
        settingsLayout->addWidget(hint);
    }
    auto* editor = new ui::ParameterEditor(metadata,
                                           elementNode->element().params, &dialog);
    const auto path = schemaTabs_->elementPath(activeDiagramEditor(), elementNode->id());
    editor->setSweepActions([this, path](const auto& spec) -> QString {
        if (spec.set_by_deployment || path.empty()) return {};
        const bool marked = std::ranges::any_of(document_.sweepParameters(), [&](const auto& entry) {
            const auto axis = s7::SweepAxis::from_json(entry);
            return axis.element == path && axis.parameter == spec.name;
        });
        return marked ? QStringLiteral("Sweep ✓") : QStringLiteral("Sweep…");
    }, [this, path, elementNode](const auto& spec) {
        const auto* current = elementNode->element().params.if_contains(spec.name);
        editSweepParameter(path, spec, current ? *current : spec.default_value, elementNode->title());
    });
    if (!parameter.isEmpty()) QTimer::singleShot(0, editor, [editor, parameter] { editor->focusParameter(parameter); });
    settingsLayout->addWidget(editor, 1);
    splitter->addWidget(settings);
    splitter->setChildrenCollapsible(false);
    splitter->setStretchFactor(0, 1); splitter->setStretchFactor(1, 2);
    splitter->setSizes({200, 400});
    layout->addWidget(splitter, 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    boost::json::object params;
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        if (nameEdit->text().trimmed().isEmpty()) {
            editor->showError(QStringLiteral("Name must not be empty.")); nameEdit->setFocus(); return;
        }
        QString error;
        if (!editor->readParameters(params, error)) { editor->showError(error); return; }
        if (elementType == QStringLiteral("SignalStatistics")) {
            try { static_cast<void>(s7::MeasurementWindow::from_json(params)); }
            catch (const std::exception& exception) { editor->showError(QString::fromUtf8(exception.what())); return; }
        }
        dialog.accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    if (dialog.exec() == QDialog::Accepted) {
        auto element = elementNode->element(); element.params = std::move(params);
        const auto name = nameEdit->text().trimmed();
        if (name != elementNode->title()) element.title = name;
        element.placement = nodeCombo->currentData().toString().toStdString();
        scene->changeElement(elementNode, std::move(element));
        refreshPlacementLabels();
        appendLog(QStringLiteral("[studio] updated element params: %1").arg(elementId));
    }
}

void MainWindow::onRecordingAdvanced()
{
    if (shuttingDown_ || !runner_) return;
    runner_->acknowledgeRecordingAdvanced();
    if (!runner_->activeConfiguration()) return;
    // Capture already happened on the worker; this only attaches read-only data.
    viewers_->presentLive(runner_->liveSources());
    viewers_->present(runner_->recordedSource(),
        [this](const QString& observerId) { return observerViewerType(observerId); });
}

auto MainWindow::observerViewerType(const QString& observerId) const -> QString
{
    if (observersFrozen_) return runObserverTypes_.value(observerId);
    const auto node = diagramEditor_ && diagramEditor_->scene()
        ? diagramEditor_->scene()->elementNode(observerId.toStdString()) : nullptr;
    if (node) {
        const auto type = QString::fromStdString(node->element().type);
        if (viewers::ViewerRegistry::instance().find(type)) return type;
    }
    return QStringLiteral("Scope");
}

void MainWindow::applyTriggerPreset(const QString& observerId, bool reportInvalid)
{
    const auto node = diagramEditor_ && diagramEditor_->scene() ? diagramEditor_->scene()->elementNode(observerId.toStdString()) : nullptr;
    if (!node || node->element().type != "LiveOscilloscope") return;
    // An observer saved without a preset uses the defaults, as it always did.
    observation::TriggerSettings settings;
    if (const auto* preset = json_utils::findObjectValue(node->element().params, "trigger")) {
        QString error;
        const auto json = QJsonDocument::fromJson(QByteArray::fromStdString(boost::json::serialize(*preset)));
        const auto parsed = preset->is_object() ? observation::triggerSettingsFromJson(json.object(), &error) : std::nullopt;
        if (!parsed) {
            if (reportInvalid)
                appendLog(QStringLiteral("[studio] %1: ignoring saved trigger settings: %2")
                    .arg(observerId, preset->is_object() ? error : QStringLiteral("trigger must be an object")));
            return;
        }
        settings = *parsed;
    }
    QString error;
    if (!viewers_->setObserverTrigger(observerId, settings, &error) && reportInvalid) appendLog(QStringLiteral("[studio] %1 trigger: %2").arg(observerId, error));
}

void MainWindow::storeTriggerPreset(const QString& observerId)
{
    auto* live = dynamic_cast<ui::LiveOscilloscopeWindow*>(viewers_->find(QStringLiteral("LiveOscilloscope"), observerId));
    auto* scene = diagramEditor_ ? diagramEditor_->scene() : nullptr;
    const auto node = live && scene ? scene->elementNode(observerId.toStdString()) : nullptr;
    if (!node || node->element().type != "LiveOscilloscope") return;
    const auto json = QJsonDocument(observation::triggerSettingsToJson(live->triggerSettings())).toJson(QJsonDocument::Compact);
    auto element = node->element();
    auto preset = s7::parse_json(json.toStdString());
    if (const auto* old = element.params.if_contains("trigger"); old && *old == preset) return;
    element.params["trigger"] = std::move(preset);
    // Trigger settings act on the running acquisition at once, unlike other edits.
    const QScopedValueRollback presetGuard(storingTriggerPreset_, true);
    scene->changeElement(node, std::move(element));
}

bool MainWindow::observerMatchesActiveRun(const QString& observerId) const
{
    if (!observersFrozen_) return true;
    const auto configuration = runner_->activeConfiguration();
    if (!configuration || !runObserverTypes_.contains(observerId)) return false;
    const auto node = diagramEditor_->scene()->elementNode(observerId.toStdString());
    if (node && viewers::ViewerRegistry::instance().find(QString::fromStdString(node->element().type))
        && runObserverTypes_.value(observerId) != QString::fromStdString(node->element().type)) return false;
    auto select = [&](const std::vector<RunProbe>& probes) {
        std::vector<RunProbe> selected;
        for (const auto& probe : probes)
            if (viewers::ViewerManager::observerIdOf(QString::fromStdString(probe.name)) == observerId) selected.push_back(probe);
        return selected;
    };
    return select(configuration->probes) == select(currentRunProbes());
}

void MainWindow::refreshActions()
{
    const auto state = controller_->actionState();
    if (runAction_) {
        runAction_->setEnabled(state.runEnabled);
    }
    if (pauseAction_) {
        pauseAction_->setEnabled(state.pauseEnabled);
    }
    if (resumeAction_) {
        resumeAction_->setEnabled(state.resumeEnabled);
    }
    if (stopAction_) {
        stopAction_->setEnabled(state.stopEnabled);
    }
    if (resetAction_) {
        resetAction_->setEnabled(state.resetEnabled);
    }
}

void MainWindow::zoomDiagramIn()
{
    if (activeDiagramEditor()) {
        activeDiagramEditor()->zoomIn();
    }
}

void MainWindow::zoomDiagramOut()
{
    if (activeDiagramEditor()) {
        activeDiagramEditor()->zoomOut();
    }
}

void MainWindow::resetDiagramZoom()
{
    if (activeDiagramEditor()) {
     activeDiagramEditor()->resetZoom();
     }
 }

 void MainWindow::setDiagramMode(const int mode)
{
    if (activeDiagramEditor() && activeDiagramEditor()->scene()) {
        activeDiagramEditor()->scene()->setMode(mode);
        const QSignalBlocker wire(modeWireAction_), normal(modeNormalAction_);
        modeWireAction_->setChecked(mode == diagram::DiagramScene::DrawMode);
        modeNormalAction_->setChecked(mode == QSchematic::Scene::NormalMode);
    }
}

void MainWindow::connectSceneSignals()
{
    auto* scene = diagramEditor_ ? diagramEditor_->scene() : nullptr;
    if (!scene) {
        return;
    }

    connect(scene, &QSchematic::Scene::modeChanged, this, [this](int mode) {
        if (modeWireAction_) {
            const QSignalBlocker blockerWire(modeWireAction_);
            modeWireAction_->setChecked(mode == diagram::DiagramScene::DrawMode);
            modeNormalAction_->setChecked(mode == QSchematic::Scene::NormalMode);
        }
    });
    connect(scene, &diagram::DiagramScene::statusMessage, this, [this](const QString& message) {
        statusBar()->showMessage(message, 6000);
    });

    connect(scene, &QGraphicsScene::selectionChanged,
            this, &MainWindow::syncTextFrameStyleControls,
            Qt::UniqueConnection);

    // Wire labels show resolved types; re-resolve shortly after the diagram changes.
    if (!wireTypeTimer_) {
        wireTypeTimer_ = new QTimer(this);
        wireTypeTimer_->setSingleShot(true);
        wireTypeTimer_->setInterval(150);
        connect(wireTypeTimer_, &QTimer::timeout, this, &MainWindow::refreshWireTypeLabels);
    }
    connect(scene, &diagram::DiagramScene::diagramChanged, wireTypeTimer_, qOverload<>(&QTimer::start),
            Qt::UniqueConnection);
    // A probe's wire label depends on resolved types too (it is drawn on the
    // net's first wire, same as the type label), so probe changes go through
    // the same debounced refresh.
    connect(scene, &diagram::DiagramScene::probesChanged, wireTypeTimer_, qOverload<>(&QTimer::start),
            Qt::UniqueConnection);
    connect(scene, &diagram::DiagramScene::probesChanged, this, &MainWindow::onProbesChanged, Qt::UniqueConnection);
    connect(scene, &diagram::DiagramScene::diagramChanged, this, &MainWindow::refreshObserversPanel, Qt::UniqueConnection);
    connect(scene, &diagram::DiagramScene::diagramChanged, this, &MainWindow::syncTextFrameStyleControls, Qt::UniqueConnection);
    connect(scene, &diagram::DiagramScene::probesChanged, this, &MainWindow::refreshObserversPanel, Qt::UniqueConnection);
    connect(scene, &diagram::DiagramScene::observersPanelChanged, this, &MainWindow::refreshObserversPanel, Qt::UniqueConnection);
    // Undo/redo of a stored preset updates the open window.
    connect(scene, &diagram::DiagramScene::diagramChanged, this, [this, scene] {
        if (storingTriggerPreset_) return;
        for (const auto& node : scene->elementNodes())
            if (node->element().type == "LiveOscilloscope") applyTriggerPreset(QString::fromStdString(node->id()), false);
    });
    const auto reportNextRunEdit = [this] {
        if (!shuttingDown_ && !storingTriggerPreset_ && runner_->isRunning())
            statusBar()->showMessage(QStringLiteral("Edits apply to the next run; the active simulation keeps its starting configuration."), 6000);
    };
    connect(scene, &diagram::DiagramScene::diagramChanged, this, reportNextRunEdit);
    connect(scene, &diagram::DiagramScene::probesChanged, this, reportNextRunEdit);
    wireTypeTimer_->start();
    onProbesChanged();
    refreshObserversPanel();
    auto* modifiedTimer = new QTimer(this);
    modifiedTimer->setSingleShot(true);
    modifiedTimer->setInterval(150);
    connect(modifiedTimer, &QTimer::timeout, this, [this] { setWindowModified(documentModified()); });
    connect(scene, &diagram::DiagramScene::diagramChanged, modifiedTimer, qOverload<>(&QTimer::start));
    connect(scene, &diagram::DiagramScene::probesChanged, modifiedTimer, qOverload<>(&QTimer::start));
}

void MainWindow::refreshWireTypeLabels()
{
    if (!diagramEditor_ || !diagramEditor_->scene()) {
        return;
    }
    QString error;
    static_cast<void>(diagram::updateWireTypeLabels(*diagramEditor_->scene(), &error));
    if (error != lastWireTypeError_) {
        lastWireTypeError_ = error;
        if (!error.isEmpty()) {
            appendLog(QStringLiteral("[studio] types: %1").arg(error));
        }
    }
    refreshProblems();
}

void MainWindow::onProbesChanged()
{
    refreshProbesPanel();
}

void MainWindow::refreshProbesPanel()
{
    if (!probesPanel_) {
        return;
    }
    std::vector<ui::ProbeRow> rows;
    if (diagramEditor_ && diagramEditor_->scene()) {
        for (const auto& probe : diagramEditor_->scene()->probes()) {
            rows.push_back(ui::ProbeRow{probe.name, probe.point.element, probe.point.port, probe.unit});
        }
    }
    probesPanel_->setProbes(std::move(rows));
}

QVector<viewers::ObserverDescriptor> MainWindow::observerDescriptors() const
{
    QVector<viewers::ObserverDescriptor> result;
    if (!diagramEditor_ || !diagramEditor_->scene()) return result;
    const auto probes = currentRunProbes();
    for (const auto& node : diagramEditor_->scene()->elementNodes()) {
        const auto id = QString::fromStdString(node->id()), type = QString::fromStdString(node->element().type);
        if (!viewers::ViewerRegistry::instance().find(type)) continue;
        viewers::ObserverDescriptor descriptor{id, type, {}};
        if (type == QStringLiteral("SignalStatistics")) {
            try { descriptor.measurement = s7::MeasurementWindow::from_json(node->element().params); }
            catch (const std::exception&) { /* Invalid windows remain visible with a status. */ }
        }
        for (const auto& probe : probes) if (QString::fromStdString(probe.name).startsWith(id+"/"))
            descriptor.inputs.push_back({QString::fromStdString(probe.name), QString::fromStdString(probe.unit), QString::fromStdString(probe.element), probe.port});
        if (diagram::isAxisObserverElementType(node->element().type))
            std::sort(descriptor.inputs.begin(), descriptor.inputs.end(), [id, type](const auto& a, const auto& b) {
                const auto& roles = viewers::ViewerRegistry::instance().find(type)->inputSuffixes;
                return roles.indexOf(a.name.mid(id.size()+1)) < roles.indexOf(b.name.mid(id.size()+1));
            });
        result.push_back(std::move(descriptor));
    }
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
    return result;
}
void MainWindow::refreshObserversPanel()
{
    refreshSweepMarkers(diagramEditor_);
    if (activeDiagramEditor() != diagramEditor_) refreshSweepMarkers(activeDiagramEditor());
    if (!observersPanel_ || !diagramEditor_ || !diagramEditor_->scene()) return;
    auto* scene = diagramEditor_->scene();
    const auto descriptors = observerDescriptors();
    if (!scene->observersPanelManual()) {
        boost::json::array defaults;
        for (qsizetype i = 0; i < std::min<qsizetype>(3, descriptors.size()); ++i)
            defaults.push_back(boost::json::object{{"element_id", descriptors[i].id.toStdString()}, {"type", descriptors[i].type.toStdString()}, {"collapsed", false}});
        const QSignalBlocker block(scene);
        scene->setObserversPanel(std::move(defaults), false, false);
    }
    observersPanel_->setDocument(schemaDisplayName(document_.schema(), "untitled"), descriptors, scene->observersPanel());
}

auto MainWindow::currentRunProbes() const -> std::vector<RunProbe>
{
    std::vector<RunProbe> probes;
    if (diagramEditor_ && diagramEditor_->scene()) {
        const auto* scene = diagramEditor_->scene();
        for (const auto& probe : scene->probes()) {
            probes.push_back(RunProbe{probe.name.toStdString(), probe.point.element, probe.point.port, probe.unit.toStdString()});
        }
        const diagram::NetModel model(*scene);
        for (const auto& connection : model.observationConnections()) {
            auto channelName = std::string("signal") + std::to_string(connection.to.port);
            const auto observer = scene->elementNode(connection.to.element);
            const auto arrayKind = observer ? diagram::arrayObserverKind(observer->element().type)
                                            : diagram::ArrayObserverKind::None;
            if (arrayKind != diagram::ArrayObserverKind::None) {
                const auto* viewer = viewers::ViewerRegistry::instance().find(QString::fromStdString(observer->element().type));
                const auto role = viewer ? viewer->inputSuffixes.value(connection.to.port).toStdString() : channelName;
                probes.push_back(RunProbe{connection.to.element + "/" + role, connection.from.element,
                    connection.from.port, {}, false, {}, arrayKind});
                continue;
            }
            if (const auto scope = scene->elementNode(connection.to.element)) {
                const auto* axisType = diagram::isAxisObserverElementType(scope->element().type)
                    ? viewers::ViewerRegistry::instance().find(QString::fromStdString(scope->element().type)) : nullptr;
                if (axisType) {
                    const auto& axes = axisType->inputSuffixes;
                    if (connection.to.port >= 0 && connection.to.port < static_cast<int>(axes.size())) {
                        channelName = axes[connection.to.port].toStdString();
                    }
                }
                const auto* names = json_utils::findObjectValue(scope->element().params, "channel_names");
                if (!diagram::isAxisObserverElementType(scope->element().type) &&
                    names && names->is_array() && connection.to.port < static_cast<int>(names->as_array().size()) &&
                    names->as_array()[connection.to.port].is_string()) {
                    channelName = names->as_array()[connection.to.port].as_string().c_str();
                }
            }
            std::string unit;
            for (const auto& probe : scene->probes()) if (probe.point == connection.from) {
                unit = probe.unit.toStdString(); break;
            }
            const bool live = observer && (observer->element().type == "LiveOscilloscope" || observer->element().type == "LiveSpectrum");
            if (observer) {
                const auto* units = json_utils::findObjectValue(observer->element().params, "channel_units");
                if (units && units->is_array() && connection.to.port >= 0 &&
                    connection.to.port < static_cast<int>(units->as_array().size()) && units->as_array()[connection.to.port].is_string())
                    unit = units->as_array()[connection.to.port].as_string().c_str();
            }
            probes.push_back(RunProbe{connection.to.element + "/" + channelName, connection.from.element,
                connection.from.port, unit, !live, live ? connection.to.element : std::string{}});
        }
    }
    return probes;
}

void MainWindow::onProbeOpenScopeRequested(const QString& probeName)
{
    if (!observerMatchesActiveRun(viewers::ViewerManager::observerIdOf(probeName))) {
        appendLog(QStringLiteral("[studio] This probe changed after the run snapshot; run again to observe it."));
        return;
    }
    viewers_->open(QStringLiteral("Scope"), {probeName, {}});
}

void MainWindow::onProbeOpenPhasePortraitRequested(const QString& xProbeName, const QString& yProbeName)
{
    if (!observerMatchesActiveRun(viewers::ViewerManager::observerIdOf(xProbeName))
        || !observerMatchesActiveRun(viewers::ViewerManager::observerIdOf(yProbeName))) {
        appendLog(QStringLiteral("[studio] These probes changed after the run snapshot; run again to observe them."));
        return;
    }
    // Ad-hoc portraits of two probes are keyed by the pair.
    viewers_->open(QStringLiteral("PhasePortrait"),
                   {QStringLiteral("%1|%2").arg(xProbeName, yProbeName), {xProbeName, yProbeName}});
}

void MainWindow::onProbeRenameRequested(const QString& probeName, const QString& newName)
{
    auto* scene = diagramEditor_ ? diagramEditor_->scene() : nullptr;
    if (!scene) {
        return;
    }
    for (const auto& probe : scene->probes()) {
        if (probe.name == probeName) {
            if (!scene->renameProbe(probe.point, newName)) {
                QMessageBox::warning(this, QStringLiteral("Rename Probe"),
                                     QStringLiteral("A probe named “%1” already exists.").arg(newName));
            }
            return;
        }
    }
}

void MainWindow::onProbeDeleteRequested(const QString& probeName)
{
    auto* scene = diagramEditor_ ? diagramEditor_->scene() : nullptr;
    if (!scene) {
        return;
    }
    for (const auto& probe : scene->probes()) {
        if (probe.name == probeName) {
            scene->removeProbe(probe.point);
            return;
        }
    }
}

void MainWindow::addTextFrame()
{
    auto* scene = activeDiagramEditor() ? activeDiagramEditor()->scene() : nullptr;
    if (!scene) {
        return;
    }
    const auto frameId = nextTextFrameId(*scene);
    const auto params = diagram::TextFrameNode::defaultParams();
    const QSizeF size(params.at("width").to_number<double>(), params.at("height").to_number<double>());
    const auto frame = scene->addTextFrame(frameId, params, activeDiagramEditor()->suggestedNewItemPosition(size));
    scene->clearSelection();
    frame->setSelected(true);
    setDiagramMode(QSchematic::Scene::NormalMode);
    syncTextFrameStyleControls();
    appendLog(QStringLiteral("[studio] added diagram text frame: %1").arg(QString::fromStdString(frameId)));
}

void MainWindow::setSelectedTextFrameTextColor()
{
    const auto frame = selectedTextFrame(activeDiagramEditor() ? activeDiagramEditor()->scene() : nullptr);
    if (!frame) {
        return;
    }

    auto params = frame->params();
    const auto current = QColor(QString::fromStdString(json_utils::stringValue(params, "text_color", "#202020")));
    const auto selected = QColorDialog::getColor(current, this, QStringLiteral("Select text color"));
    if (!selected.isValid()) {
        return;
    }

    params["text_color"] = selected.name(QColor::HexRgb).toStdString();
    activeDiagramEditor()->scene()->changeTextFrame(frame, std::move(params));
    syncTextFrameStyleControls();
}

void MainWindow::chooseTextFrameFont()
{
    const auto frame = selectedTextFrame(activeDiagramEditor() ? activeDiagramEditor()->scene() : nullptr);
    if (!frame) return;
    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("dialog.textFrameFont"));
    dialog.setWindowTitle(QStringLiteral("Text Frame Font and Size"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* form = new QFormLayout;
    auto* family = new QFontComboBox(&dialog);
    family->setObjectName(QStringLiteral("frame.fontFamily"));
    family->setCurrentFont(QFont(QString::fromStdString(json_utils::stringValue(frame->params(), "font_family", "Sans Serif"))));
    auto* size = new QSpinBox(&dialog);
    size->setObjectName(QStringLiteral("frame.fontSize"));
    const auto currentSize = json_utils::intValue(frame->params(), "font_size", diagram::TextFrameNode::kDefaultFontPoints);
    size->setRange(diagram::TextFrameNode::kMinimumFontPoints, std::max(72, currentSize)); size->setValue(currentSize);
    form->addRow(QStringLiteral("Font family"), family);
    form->addRow(QStringLiteral("Size (points)"), size);
    layout->addLayout(form);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted) return;
    auto params = frame->params();
    params["font_family"] = family->currentFont().family().toStdString();
    params["font_size"] = size->value();
    activeDiagramEditor()->scene()->changeTextFrame(frame, std::move(params));
    syncTextFrameStyleControls();
}

void MainWindow::setSelectedTextFrameLineColor()
{
    const auto frame = selectedTextFrame(activeDiagramEditor() ? activeDiagramEditor()->scene() : nullptr);
    if (!frame) {
        return;
    }

    auto params = frame->params();
    const auto current = QColor(QString::fromStdString(json_utils::stringValue(params, "line_color", "#444444")));
    const auto selected = QColorDialog::getColor(current, this, QStringLiteral("Select line color"));
    if (!selected.isValid()) {
        return;
    }

    params["line_color"] = selected.name(QColor::HexRgb).toStdString();
    activeDiagramEditor()->scene()->changeTextFrame(frame, std::move(params));
    syncTextFrameStyleControls();
}

void MainWindow::setSelectedTextFrameFillColor()
{
    const auto frame = selectedTextFrame(activeDiagramEditor() ? activeDiagramEditor()->scene() : nullptr);
    if (!frame) {
        return;
    }

    auto params = frame->params();
    const auto current = QColor(QString::fromStdString(json_utils::stringValue(params, "fill_color", "#fff4cc")));
    const auto selected = QColorDialog::getColor(current, this, QStringLiteral("Select fill color"));
    if (!selected.isValid()) {
        return;
    }

    params["fill_color"] = selected.name(QColor::HexRgb).toStdString();
    activeDiagramEditor()->scene()->changeTextFrame(frame, std::move(params));
    syncTextFrameStyleControls();
}

void MainWindow::setSelectedTextFrameFont(const QFont& font)
{
    const auto frame = selectedTextFrame(activeDiagramEditor() ? activeDiagramEditor()->scene() : nullptr);
    if (!frame) {
        return;
    }
    auto params = frame->params();
    params["font_family"] = font.family().toStdString();
    activeDiagramEditor()->scene()->changeTextFrame(frame, std::move(params));
}

void MainWindow::setSelectedTextFrameFontSize(const int pointSize)
{
    const auto frame = selectedTextFrame(activeDiagramEditor() ? activeDiagramEditor()->scene() : nullptr);
    if (!frame) {
        return;
    }
    auto params = frame->params();
    params["font_size"] = std::max(diagram::TextFrameNode::kMinimumFontPoints, pointSize);
    activeDiagramEditor()->scene()->changeTextFrame(frame, std::move(params));
}

void MainWindow::syncTextFrameStyleControls()
{
    const auto frame = selectedTextFrame(activeDiagramEditor() ? activeDiagramEditor()->scene() : nullptr);
    const bool enabled = static_cast<bool>(frame);
    if (enabled && diagramDrawToolBar_) diagramDrawToolBar_->show();

    if (textFrameFontAction_) textFrameFontAction_->setEnabled(enabled);
    if (textColorAction_) textColorAction_->setEnabled(enabled);
    if (lineColorAction_) lineColorAction_->setEnabled(enabled);
    if (fillColorAction_) fillColorAction_->setEnabled(enabled);
    if (textFrameFontCombo_) textFrameFontCombo_->setEnabled(enabled);
    if (textFrameFontSizeSpin_) textFrameFontSizeSpin_->setEnabled(enabled);

    if (!enabled) {
        return;
    }

    const auto& params = frame->params();
    if (textFrameFontCombo_) {
        const QSignalBlocker blocker(textFrameFontCombo_);
        textFrameFontCombo_->setCurrentFont(QFont(QString::fromStdString(json_utils::stringValue(params, "font_family", "Sans Serif"))));
    }
    if (textFrameFontSizeSpin_) {
        const QSignalBlocker blocker(textFrameFontSizeSpin_);
        const auto points = std::max(diagram::TextFrameNode::kMinimumFontPoints, json_utils::intValue(params, "font_size", diagram::TextFrameNode::kDefaultFontPoints));
        textFrameFontSizeSpin_->setMaximum(std::max(72, points));
        textFrameFontSizeSpin_->setValue(points);
    }
}

void MainWindow::applyPaperSize(const double widthMm, const double heightMm)
{
    if (!activeDiagramEditor()) {
        return;
    }

    auto pageLayout = activeDiagramEditor()->pageLayout();
    pageLayout.widthMm = widthMm;
    pageLayout.heightMm = heightMm;
    activeDiagramEditor()->setPageLayout(pageLayout);
    activeDiagramEditor()->fitPageInView();
    syncPageActions();
}

void MainWindow::setPaperA5()
{
    applyPaperSize(kPaperA5WidthMm, kPaperA5HeightMm);
}

void MainWindow::setPaperA4()
{
    applyPaperSize(kPaperA4WidthMm, kPaperA4HeightMm);
}

void MainWindow::setPaperA3()
{
    applyPaperSize(kPaperA3WidthMm, kPaperA3HeightMm);
}

void MainWindow::setPaperLetter()
{
    applyPaperSize(kPaperLetterWidthMm, kPaperLetterHeightMm);
}

void MainWindow::setPagePortrait()
{
    if (!activeDiagramEditor()) {
        return;
    }

    auto pageLayout = activeDiagramEditor()->pageLayout();
    pageLayout.orientation = diagram::PageOrientation::Portrait;
    activeDiagramEditor()->setPageLayout(pageLayout);
    activeDiagramEditor()->fitPageInView();
    syncPageActions();
}

void MainWindow::setPageLandscape()
{
    if (!activeDiagramEditor()) {
        return;
    }

    auto pageLayout = activeDiagramEditor()->pageLayout();
    pageLayout.orientation = diagram::PageOrientation::Landscape;
    activeDiagramEditor()->setPageLayout(pageLayout);
    activeDiagramEditor()->fitPageInView();
    syncPageActions();
}

void MainWindow::syncPageActions()
{
    if (!activeDiagramEditor()) {
        return;
    }

    const auto pageLayout = activeDiagramEditor()->pageLayout();
    const double maxSide = std::max(pageLayout.widthMm, pageLayout.heightMm);
    const double minSide = std::min(pageLayout.widthMm, pageLayout.heightMm);

    auto nearlyEqual = [](const double lhs, const double rhs) {
        return std::abs(lhs - rhs) < 0.5;
    };

    paperA5Action_->setChecked(nearlyEqual(maxSide, kPaperA5WidthMm) && nearlyEqual(minSide, kPaperA5HeightMm));
    paperA4Action_->setChecked(nearlyEqual(maxSide, kPaperA4WidthMm) && nearlyEqual(minSide, kPaperA4HeightMm));
    paperA3Action_->setChecked(nearlyEqual(maxSide, kPaperA3WidthMm) && nearlyEqual(minSide, kPaperA3HeightMm));
    paperLetterAction_->setChecked(nearlyEqual(maxSide, kPaperLetterWidthMm) && nearlyEqual(minSide, kPaperLetterHeightMm));

    portraitPageAction_->setChecked(pageLayout.orientation == diagram::PageOrientation::Portrait);
    landscapePageAction_->setChecked(pageLayout.orientation == diagram::PageOrientation::Landscape);
}

void MainWindow::closeViewers()
{
    if (observersPanel_) observersPanel_->clearRun();
    viewers_->closeAll();
}

void MainWindow::clearViewerSamples()
{
    viewers_->clearSamples();
}

bool MainWindow::documentModified() const
{
    return document_.modified(currentDocument());
}

QString MainWindow::documentDisplayName() const
{
    auto name = schemaDisplayName(document_.schema(), {}).trimmed();
    if (name.isEmpty() || name.compare(QStringLiteral("untitled"), Qt::CaseInsensitive) == 0) {
        name = QFileInfo(document_.sourceLabel()).completeBaseName();
        if (name.isEmpty()) name = QStringLiteral("Untitled");
    }
    return name;
}

void MainWindow::diagramPageSetup()
{
    auto* editor = activeDiagramEditor();
    if (!editor) return;
    const auto sheet = editor->pageLayout();
    const auto current = diagramPrintPaper_.value_or(printing::sheetLayout(sheet.widthMm, sheet.heightMm, sheet.orientation == diagram::PageOrientation::Landscape));
    if (const auto chosen = printing::pageSetup(this, current)) diagramPrintPaper_ = *chosen;
}

void MainWindow::printDiagram(const int action)
{
    auto* editor = activeDiagramEditor();
    if (!editor) return;
    QString levelPath;
    if (editor != diagramEditor_) {
        if (auto* tabs = findChild<QTabWidget*>(QStringLiteral("diagram.tabs"))) levelPath = tabs->tabText(tabs->indexOf(editor));
    }
    std::shared_ptr<diagram::DiagramPrintJob> job;
    try {
        job = std::make_shared<diagram::DiagramPrintJob>(*editor->scene(), editor->pageLayout(), documentDisplayName(), levelPath,
                                                         QDir::toNativeSeparators(document_.path()));
    } catch (const std::exception& error) {
        QMessageBox::warning(this, QStringLiteral("Print Diagram"), QString::fromUtf8(error.what()));
        return;
    }
    const auto footer = printing::standardFooter();
    const auto base = document_.path().isEmpty() ? QDir::home().filePath(documentDisplayName())
                                                 : QFileInfo(document_.path()).absolutePath() + QLatin1Char('/') + QFileInfo(document_.path()).completeBaseName();
    const auto suggested = base + (levelPath.isEmpty() ? QString() : QLatin1Char('_') + QString(levelPath).replace(QLatin1Char('/'), QLatin1Char('_'))) + QStringLiteral(".pdf");
    // Printing previews first; a PDF wastes no paper and skips the page preview.
    DiagramPrintDialog dialog(job, job->sheetLayout(), diagramPrintPaper_, footer, suggested,
                              action == 2 ? printing::PreviewDialog::Mode::PdfOnly : printing::PreviewDialog::Mode::Preview, this);
    dialog.exec();
    diagramPrintPaper_ = dialog.paper();
    const auto& result = dialog.result();
    if (result.outcome == printing::PrintResult::Outcome::Done) {
        statusBar()->showMessage(action == 2 || result.message.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive)
            ? QStringLiteral("Saved %1").arg(result.message) : QStringLiteral("Sent the diagram to %1").arg(result.message), 8000);
        appendLog(QStringLiteral("[studio] printed diagram: %1").arg(result.message));
    } else if (result.outcome == printing::PrintResult::Outcome::Failed) {
        appendLog(QStringLiteral("[studio] printing failed: %1").arg(result.message));
    }
}

void MainWindow::refreshDocumentTitle()
{
    const auto name = documentDisplayName();
    setWindowTitle(QStringLiteral("s7studio - %1[*]").arg(name));
    if (diagramEditor_) if (auto* tabs = findChild<QTabWidget*>(QStringLiteral("diagram.tabs"))) {
        const int index = tabs->indexOf(diagramEditor_);
        tabs->setTabText(index, name);
        tabs->setTabToolTip(index, name);
    }
}

void MainWindow::editDiagramProperties()
{
    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("dialog.diagramProperties"));
    dialog.setWindowTitle(QStringLiteral("Diagram Properties"));
    dialog.resize(540, 340);
    auto* layout = new QVBoxLayout(&dialog);
    auto* form = new QFormLayout;
    const auto oldName = schemaDisplayName(document_.schema(), QStringLiteral("untitled"));
    auto* name = new QLineEdit(oldName, &dialog);
    name->setObjectName(QStringLiteral("diagram.name"));
    form->addRow(QStringLiteral("Name"), name);
    layout->addLayout(form);
    auto* label = new QLabel(QStringLiteral("Description"), &dialog);
    auto* description = new QPlainTextEdit(document_.description(), &dialog);
    description->setObjectName(QStringLiteral("diagram.description"));
    label->setBuddy(description);
    layout->addWidget(label); layout->addWidget(description, 1);
    auto* error = new QLabel(&dialog); error->setTextFormat(Qt::PlainText);
    layout->addWidget(error);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        if (name->text().trimmed().isEmpty()) {
            error->setText(QStringLiteral("Name must not be empty.")); name->setFocus(); return;
        }
        dialog.accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted) return;
    const auto newName = name->text().trimmed();
    const auto oldDescription = document_.description(), newDescription = description->toPlainText();
    if (newName == oldName && newDescription == oldDescription) return;
    // Root-document metadata belongs to the root undo history, even when the
    // command was invoked while inspecting a nested schema. Keep its tabs open.
    if (auto* tabs = findChild<QTabWidget*>(QStringLiteral("diagram.tabs"))) tabs->setCurrentWidget(diagramEditor_);
    diagramEditor_->scene()->undoStack()->push(new DiagramMetadataCommand(
        [this, oldName, newName, oldDescription, newDescription](bool revert) {
            if (!document_.schema().is_object()) document_.schema() = boost::json::object{};
            document_.schema().as_object()["name"] = (revert ? oldName : newName).toStdString();
            document_.setDescription(revert ? oldDescription : newDescription);
            refreshDocumentTitle();
            refreshObserversPanel();
            setWindowModified(documentModified());
        }));
}

void MainWindow::markDocumentSaved()
{
    refreshObserversPanel();
    document_.markSaved(currentDocument());
    setWindowModified(false);
}

bool MainWindow::confirmDocumentReplacement()
{
    // Nested edits normally propagate immediately; a failed propagation must
    // never be interpreted as a clean document.
    const bool committed = !schemaTabs_ || schemaTabs_->commitAll();
    if (committed && !documentModified()) return true;
    const auto choice = QMessageBox::warning(this, QStringLiteral("Unsaved changes"),
        QStringLiteral("Save changes to the current diagram before continuing?"),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel);
    if (choice == QMessageBox::Discard) return true;
    if (choice != QMessageBox::Save || !committed) return false;
    saveDocument();
    return !documentModified();
}

void MainWindow::closeEvent(QCloseEvent* event)
{
    if (shuttingDown_) {
        QMainWindow::closeEvent(event);
        return;
    }

    if (!confirmDocumentReplacement()) {
        event->ignore();
        return;
    }
    shuttingDown_ = true;
    networkTask_.requestCancel();
    retireRunForShutdown();
    saveWindowLayout();
    if (diagramEditor_ && diagramEditor_->scene()) {
        disconnect(diagramEditor_->scene(), nullptr, this, nullptr);
    }
    if (runner_) {
        disconnect(runner_, nullptr, this, nullptr);
    }

    closeViewers();
    QMainWindow::closeEvent(event);
}

void MainWindow::openRunParametersDialog()
{
    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("dialog.runConfiguration"));
    dialog.setWindowTitle(QStringLiteral("Run Configuration"));
    dialog.resize(420, 260);

    auto* layout = new QVBoxLayout(&dialog);
    if (runner_->isRunning()) {
        auto* notice = new QLabel(QStringLiteral("Changes apply to the next run. The active run keeps its starting configuration."), &dialog);
        notice->setObjectName(QStringLiteral("run.editNotice"));
        notice->setWordWrap(true);
        layout->addWidget(notice);
    }
    auto* form = new QFormLayout();

    const auto* scene = diagramEditor_ ? diagramEditor_->scene() : nullptr;
    std::shared_ptr<diagram::ElementNode> audioSource;
    if (scene) {
        for (const auto& node : scene->elementNodes()) {
            if (node->element().type == "AudioBlockSource") {
                audioSource = node;
                break;
            }
        }
    }
    QComboBox* audioInput = nullptr;
    QComboBox* audioChannels = nullptr;
    std::vector<s7::hardware::AudioInputDevice> audioInputs;
    if (audioSource) {
        audioInput = new QComboBox(&dialog);
        audioChannels = new QComboBox(&dialog);
        audioInput->setObjectName(QStringLiteral("run.audioInput"));
        audioInput->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        audioInput->setMinimumContentsLength(32);
        audioChannels->setObjectName(QStringLiteral("run.audioChannels"));
        if (pluginLoader_) {
            const auto discover = reinterpret_cast<s7::hardware::ListAudioInputs>(
                pluginLoader_->loaded_symbol("s7audio", s7::hardware::audio_inputs_symbol));
            if (discover) discover(audioInputs);
        }

        audioInput->addItem(QStringLiteral("Use the diagram's audio input"));
        const auto& params = audioSource->element().params;
        const auto backend = params.if_contains("backend");
        const auto device = params.if_contains("device");
        const auto channels = params.if_contains("channels");
        const auto options = params.if_contains("options");
        const bool monitor = options && options->is_string() && [options] {
                boost::system::error_code error;
                const auto value = s7::parse_json(options->as_string(), error);
                const auto* capture = value.is_object() ? value.as_object().if_contains("capture_sink") : nullptr;
                return capture && *capture == "true";
            }();
        int current = 0;
        for (const auto& entry : audioInputs) {
            auto label = QStringLiteral("%1 · %2").arg(QString::fromStdString(entry.backend), QString::fromStdString(entry.label));
            if (entry.channels) label += QStringLiteral(" (%1 channels)").arg(entry.channels);
            audioInput->addItem(label);
            if (backend && backend->is_string() && backend->as_string() == entry.backend.c_str() &&
                device && device->is_string() && device->as_string() == entry.selector.c_str() && monitor == entry.monitor)
                current = audioInput->count() - 1;
        }
        const auto selectChannels = [audioChannels, &audioInputs](int index) {
            const auto previous = audioChannels->currentData().toInt();
            audioChannels->clear();
            if (index <= 0) return;
            audioChannels->addItem(QStringLiteral("Mono"), 1);
            const auto count = audioInputs.at(static_cast<std::size_t>(index - 1)).channels;
            if (count != 1) audioChannels->addItem(QStringLiteral("Stereo"), 2);
            const auto selected = audioChannels->findData(previous ? previous : (count >= 2 ? 2 : 1));
            if (selected >= 0) audioChannels->setCurrentIndex(selected);
        };
        // Build the channel choices before applying the saved selection.
        audioInput->setCurrentIndex(current);
        selectChannels(current);
        if (channels && channels->is_array()) {
            const auto selected = audioChannels->findData(static_cast<int>(channels->as_array().size()));
            if (selected >= 0) audioChannels->setCurrentIndex(selected);
        }
        connect(audioInput, &QComboBox::currentIndexChanged, &dialog, selectChannels);
        form->addRow(QStringLiteral("Audio input"), audioInput);
        form->addRow(QStringLiteral("Capture channels"), audioChannels);
    }

    auto* runtimeSecondsSpin = new QDoubleSpinBox(&dialog);
    runtimeSecondsSpin->setObjectName(QStringLiteral("run.duration"));
    runtimeSecondsSpin->setDecimals(9);
    runtimeSecondsSpin->setRange(-1, 604800);
    runtimeSecondsSpin->setSingleStep(0.1);
    runtimeSecondsSpin->setSpecialValueText(QStringLiteral("-1 (continuous)"));
    runtimeSecondsSpin->setValue(std::clamp(document_.runtimeSeconds(), -1.0, 604800.0));
    const double initialDisplayedDuration = runtimeSecondsSpin->value();

    auto* continuous = new QCheckBox(QStringLiteral("Run continuously until stopped"), &dialog);
    continuous->setObjectName(QStringLiteral("run.continuous"));
    continuous->setChecked(document_.runtimeSeconds() == -1.0);
    runtimeSecondsSpin->setEnabled(!continuous->isChecked());
    connect(continuous, &QCheckBox::toggled, &dialog, [runtimeSecondsSpin](bool enabled) {
        runtimeSecondsSpin->setEnabled(!enabled);
        if (enabled) runtimeSecondsSpin->setValue(-1.0);
        else if (runtimeSecondsSpin->value() == -1.0) runtimeSecondsSpin->setValue(60.0);
    });
    connect(runtimeSecondsSpin, &QDoubleSpinBox::valueChanged, &dialog, [continuous](double value) {
        continuous->setChecked(value == -1.0);
    });
    form->addRow(continuous);
    const auto captureProbes = currentRunProbes();
    const auto recordingChannels = std::ranges::count_if(captureProbes, [](const auto& probe) { return probe.record; });
    const auto liveChannels = std::ranges::count_if(captureProbes, [](const auto& probe) { return !probe.liveGroup.empty(); });
    const auto captureText = audioSource
        ? QStringLiteral("The audio input publishes one block per model step. Full-run scalar recording: %1 channels.").arg(recordingChannels)
        : QStringLiteral("Live acquisition: %1 channels, bounded RAM. Full-run recording: %2 channels (Scope, phase viewers and named probes). Recording retains the entire run and grows on disk.")
              .arg(liveChannels).arg(recordingChannels);
    auto* captureSummary = new QLabel(captureText, &dialog);
    captureSummary->setWordWrap(true);
    captureSummary->setObjectName(QStringLiteral("run.captureSummary"));
    form->addRow(captureSummary);

    auto* frequencySpin = new QDoubleSpinBox(&dialog);
    frequencySpin->setObjectName(QStringLiteral("run.frequency"));
    frequencySpin->setDecimals(6);
    frequencySpin->setRange(0.001, std::max(1'000'000.0, document_.frequencyHz()));
    frequencySpin->setSingleStep(10.0);
    frequencySpin->setValue(std::max(0.001, document_.frequencyHz()));
    const double initialDisplayedFrequency = frequencySpin->value();
    frequencySpin->setSuffix(QStringLiteral(" Hz"));

    auto* dtLabel = new QLabel(&dialog);
    auto refreshDtLabel = [dtLabel](const double frequencyHz) {
        const double dtSeconds = 1.0 / std::max(frequencyHz, 1e-12);
        dtLabel->setText(QStringLiteral("%1 s").arg(dtSeconds, 0, 'g', 10));
    };
    refreshDtLabel(frequencySpin->value());
    connect(frequencySpin,
            qOverload<double>(&QDoubleSpinBox::valueChanged),
            &dialog,
            [refreshDtLabel](const double valueHz) { refreshDtLabel(valueHz); });

    auto* clearSamplesCheck = new QCheckBox(QStringLiteral("Keep Previous Scope Traces"), &dialog);
    clearSamplesCheck->setObjectName(QStringLiteral("run.keepScopeTraces"));
    clearSamplesCheck->setChecked(!document_.clearScopesBeforeRun());
    clearSamplesCheck->setToolTip(QStringLiteral("On the next run, keep the preceding Scope recording as a labelled comparison. Phase views always restart."));

    auto* recordingMayDropCheck = new QCheckBox(QStringLiteral("Never slow the run for recording (may drop samples)"), &dialog);
    recordingMayDropCheck->setObjectName(QStringLiteral("run.recordingMayDrop"));
    recordingMayDropCheck->setChecked(document_.recordingMayDrop());
    recordingMayDropCheck->setToolTip(QStringLiteral("By default the run waits when the full-run recording cannot keep up, and the log reports how long. "
        "With this option the run never waits; samples it cannot record are dropped and the recording is marked incomplete. "
        "Live views never slow a run."));

    form->addRow(QStringLiteral("Model duration (s)"), runtimeSecondsSpin);
    form->addRow(QStringLiteral("Model step rate"), frequencySpin);
    form->addRow(QStringLiteral("Model step dt"), dtLabel);
    QComboBox* sdrAfterRun = nullptr;
    if (supportsKeepingSdrActive(serializeScene().runtimeSchema)) {
        sdrAfterRun = new QComboBox(&dialog);
        sdrAfterRun->setObjectName(QStringLiteral("run.sdrAfterRun"));
        sdrAfterRun->addItem(QStringLiteral("Set SDR to idle"), false);
        sdrAfterRun->addItem(QStringLiteral("Keep SDR active with current settings"), true);
        sdrAfterRun->setCurrentIndex(sdrAfterRun->findData(document_.keepSdrActiveForNextRun()));
        sdrAfterRun->setToolTip(QStringLiteral("Both choices release the sample stream at the end of the run."));
        form->addRow(QStringLiteral("After the next run"), sdrAfterRun);
    }
    runtimeSecondsSpin->setAccessibleName(QStringLiteral("Model duration in seconds"));
    runtimeSecondsSpin->setToolTip(QStringLiteral("Simulated duration, not wall-clock time. -1 runs continuously until stopped."));
    frequencySpin->setAccessibleName(QStringLiteral("Model steps per second"));
    frequencySpin->setToolTip(QStringLiteral("Sets the local simulation rate and effective dt of rate-dependent elements. This is not a real-time pacing limit."));
    layout->addLayout(form);
    layout->addWidget(clearSamplesCheck);
    layout->addWidget(recordingMayDropCheck);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    auto* durationNotice = new QLabel(&dialog);
    durationNotice->setObjectName(QStringLiteral("run.durationNotice"));
    durationNotice->setWordWrap(true);
    layout->addWidget(durationNotice);
    const auto validateDuration = [runtimeSecondsSpin, frequencySpin, durationNotice, buttons] {
        try {
            const auto steps = ui::ModelRunController::computeTicks(runtimeSecondsSpin->value(), 1.0 / frequencySpin->value());
            buttons->button(QDialogButtonBox::Ok)->setEnabled(true);
            durationNotice->setText(steps >= 0 && steps < 100
                ? QStringLiteral("Warning: this simulation runs for %1 steps, fewer than 100. Increase the duration or model step rate for more samples.").arg(steps)
                : QString{});
            durationNotice->setVisible(steps >= 0 && steps < 100);
        } catch (const std::exception& ex) {
            durationNotice->setText(QStringLiteral("Invalid duration: %1").arg(QString::fromUtf8(ex.what())));
            durationNotice->show();
            buttons->button(QDialogButtonBox::Ok)->setEnabled(false);
        }
    };
    connect(runtimeSecondsSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), &dialog, validateDuration);
    connect(frequencySpin, qOverload<double>(&QDoubleSpinBox::valueChanged), &dialog, validateDuration);
    validateDuration();
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);

    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    if (audioSource && audioInput && audioInput->currentIndex() > 0) {
        const auto& input = audioInputs.at(static_cast<std::size_t>(audioInput->currentIndex() - 1));
        const auto channelCount = audioChannels->currentData().toInt();
        auto element = audioSource->element();
        const auto sourceId = element.id;
        element.params["backend"] = input.backend;
        element.params["device"] = input.selector;
        element.params["channels"] = channelCount == 2 ? boost::json::array{"0", "1"} : boost::json::array{"0"};
        const auto* options = element.params.if_contains("options");
        boost::system::error_code optionsError;
        auto settings = options && options->is_string() ? s7::parse_json(options->as_string(), optionsError)
                                                        : boost::json::value(boost::json::object{});
        if (optionsError || !settings.is_object()) {
            QMessageBox::warning(this, QStringLiteral("Audio input"), QStringLiteral("Audio source options must be a JSON object."));
            return;
        }
        if (input.monitor) settings.as_object()["capture_sink"] = "true";
        else settings.as_object().erase("capture_sink");
        element.params["options"] = boost::json::serialize(settings);
        audioSource->setElement(std::move(element));

        const diagram::NetModel net(*scene);
        for (const auto& wire : net.connections()) {
            if (wire.from.element != sourceId) continue;
            auto target = scene->elementNode(wire.to.element);
            if (!target || target->element().type != "AudioBlockPSD") continue;
            auto psd = target->element();
            psd.params["channels"] = channelCount;
            target->setElement(std::move(psd));
        }
        static_cast<void>(syncSchemaFromScene());
    }

    // Merely accepting the dialog must preserve the saved values, including
    // precision beyond the spin boxes, and must not materialize library schemas
    // into the editable graph. Runtime preparation configures its own snapshot.
    if (runtimeSecondsSpin->value() != initialDisplayedDuration)
        document_.setRuntimeSeconds(runtimeSecondsSpin->value());
    document_.setClearScopesBeforeRun(!clearSamplesCheck->isChecked());
    document_.setRecordingMayDrop(recordingMayDropCheck->isChecked());
    document_.setKeepSdrActiveForNextRun(sdrAfterRun && sdrAfterRun->currentData().toBool());
    if (overlayScopeTracesAction_ && overlayScopeTracesAction_->isChecked() == document_.clearScopesBeforeRun()) {
        const QSignalBlocker blocker(overlayScopeTracesAction_);
        overlayScopeTracesAction_->setChecked(!document_.clearScopesBeforeRun());
    }

    if (frequencySpin->value() != initialDisplayedFrequency)
        applyDiscretizationFrequency(frequencySpin->value());
    setWindowModified(documentModified());
}

bool MainWindow::supportsKeepingSdrActive(const boost::json::value& schema) const
{
    const auto canKeepSdrActive = pluginLoader_ ? reinterpret_cast<CanKeepSdrActive>(
        pluginLoader_->loaded_symbol("s7sdr", "s7_sdr_can_keep_sdr_active")) : nullptr;
    return canKeepSdrActive && hasPlutoReceiver(schema, canKeepSdrActive);
}

void MainWindow::launchRunWithCurrentConfiguration()
{
    if (schemaTabs_ && !schemaTabs_->commitAll()) {
        appendLog(QStringLiteral("[studio] Apply or undo the pending schema-tab edits before continuing."));
        return;
    }

    refreshWireTypeLabels();
    if (const auto problem = diagramProblem(); !problem.isEmpty()) {
        statusBar()->showMessage(QStringLiteral("The diagram cannot run: %1").arg(problem), 8000);
        toolWindows_->show(problemsDock_);
        return;
    }
    if (runner_->isRunning()) return;
    const double dtSeconds = 1.0 / std::max(document_.frequencyHz(), 1e-12);
    try {
        static_cast<void>(ui::ModelRunController::computeTicks(document_.runtimeSeconds(), dtSeconds));
    } catch (const std::exception& ex) {
        const auto message = QStringLiteral("Cannot start run: %1").arg(QString::fromUtf8(ex.what()));
        appendLog(message);
        runPanel_->append(message);
        toolWindows_->show(runDock_);
        return;
    }
    // A diagram placed on nodes runs its part placed on this Studio's embedded
    // node (ADR-030), once the producers of its NetSources are checked.
    if (diagramIsPlaced()) {
        QString problem;
        auto part = embeddedRunPart(problem);
        if (!part) {
            const auto message = QStringLiteral("Cannot start run: %1").arg(problem);
            appendLog(message);
            runPanel_->append(message);
            toolWindows_->show(runDock_);
            return;
        }
        checkProducersThenRun(std::move(*part));
        return;
    }
    runner_->setNextDeployment({});
    startLocalRun(std::nullopt);
}

void MainWindow::refreshSweepMarkers(diagram::DiagramEditor* editor)
{
    if (!editor || !schemaTabs_) return;
    for (const auto& node : editor->scene()->elementNodes()) {
        const auto path = schemaTabs_->elementPath(editor, node->id());
        node->setSweepMarked(std::ranges::any_of(document_.sweepParameters(), [&](const auto& entry) {
            const auto axis = s7::SweepAxis::from_json(entry);
            return axis.element == path || axis.element.starts_with(path + '/');
        }));
    }
}

void MainWindow::setSweepParameters(boost::json::array axes)
{
    if (axes == document_.sweepParameters()) return;
    diagramEditor_->scene()->undoStack()->push(new DiagramMetadataCommand(
        [this, before = document_.sweepParameters(), after = std::move(axes)](bool revert) {
            document_.setSweepParameters(revert ? before : after);
            refreshSweepMarkers(diagramEditor_);
            refreshSweepMarkers(activeDiagramEditor());
            setWindowModified(documentModified());
        }, QStringLiteral("Edit parameter sweep")));
}

void MainWindow::selectSweepParameter(const QString& elementId)
{
    auto* editor = activeDiagramEditor();
    const auto node = editor ? editor->scene()->elementNode(elementId.toStdString()) : nullptr;
    if (!node) return;
    const auto& element = node->element();
    const auto metadata = ui::elementConfigurationMetadata(s7::ElementRegistry::instance(),
        QString::fromStdString(element.type), element.schema);
    QStringList names;
    if (metadata) for (const auto& spec : metadata->parameters)
        if (!spec.set_by_deployment) names << sweepParameterName(spec.name);
    if (names.isEmpty()) {
        if (node->sweepMarked()) configureSweep();
        else statusBar()->showMessage(QStringLiteral("This element has no editable run parameters."), 6000);
        return;
    }
    bool accepted = false;
    const auto selected = QInputDialog::getItem(this, node->title(), QStringLiteral("Parameter"), names, 0, false, &accepted);
    if (!accepted) return;
    const auto match = std::ranges::find_if(metadata->parameters, [&](const auto& spec) {
        return !spec.set_by_deployment && sweepParameterName(spec.name) == selected;
    });
    const auto* current = element.params.if_contains(match->name);
    editSweepParameter(schemaTabs_->elementPath(editor, element.id), *match,
                       current ? *current : match->default_value, node->title());
}

void MainWindow::editSweepParameter(const std::string& path, const s7::ParameterSpec& spec,
                                    const boost::json::value& current, const QString& title)
{
    auto axes = document_.sweepParameters();
    auto found = std::ranges::find_if(axes, [&](const auto& entry) {
        const auto axis = s7::SweepAxis::from_json(entry);
        return axis.element == path && axis.parameter == spec.name;
    });
    const bool existing = found != axes.end();
    const bool numeric = spec.type == "int" || spec.type == "real" || spec.type == "value";
    const s7::SweepAxis initial = existing ? s7::SweepAxis::from_json(*found)
        : s7::SweepAxis{path, spec.name, boost::json::array{current}};
    const auto show = [](const boost::json::value& value) { return QString::fromStdString(boost::json::serialize(value)); };
    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("sweep.axisDialog"));
    dialog.setWindowTitle(QStringLiteral("%1 · %2").arg(title, sweepParameterName(spec.name)));
    auto* form = new QFormLayout(&dialog);
    auto* mode = new QComboBox(&dialog);
    mode->addItem(QStringLiteral("List"));
    if (numeric) mode->addItem(QStringLiteral("Range"));
    form->addRow(QStringLiteral("Values"), mode);
    auto* list = new QLineEdit(initial.selection.is_array() ? show(initial.selection).sliced(1).chopped(1) : show(current), &dialog);
    list->setObjectName(QStringLiteral("sweep.values"));
    list->setPlaceholderText(QStringLiteral("0.25, 0.5, 1, 2"));
    form->addRow(QStringLiteral("List"), list);
    auto* start = new QLineEdit(&dialog);
    auto* stop = new QLineEdit(&dialog);
    auto* step = new QLineEdit(&dialog);
    start->setObjectName(QStringLiteral("sweep.start"));
    stop->setObjectName(QStringLiteral("sweep.end"));
    step->setObjectName(QStringLiteral("sweep.step"));
    form->addRow(QStringLiteral("Start"), start);
    form->addRow(QStringLiteral("Stop"), stop);
    form->addRow(QStringLiteral("Step"), step);
    if (initial.selection.is_object()) {
        const auto& range = initial.selection.as_object();
        start->setText(show(range.at("start")));
        stop->setText(show(range.at("stop")));
        step->setText(show(range.at("step")));
        mode->setCurrentIndex(1);
    } else {
        start->setText(current.is_number() ? show(current) : QStringLiteral("0"));
        stop->setText(start->text());
        step->setText(QStringLiteral("1"));
    }
    auto* preview = new QLabel(&dialog);
    preview->setTextFormat(Qt::PlainText);
    preview->setWordWrap(true);
    preview->setObjectName(QStringLiteral("sweep.preview"));
    form->addRow(preview);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    auto* ok = buttons->button(QDialogButtonBox::Ok);
    ok->setText(existing ? QStringLiteral("Apply") : QStringLiteral("Add to sweep"));
    form->addRow(buttons);
    s7::SweepAxis axis = initial;
    const auto update = [&] {
        const bool range = mode->currentIndex() == 1;
        form->setRowVisible(list, !range);
        for (auto* field : {start, stop, step}) form->setRowVisible(field, range);
        try {
            if (range) {
                const auto parse = [](const QLineEdit* field) { return s7::parse_json(field->text().trimmed().toStdString()); };
                axis.selection = boost::json::object{{"start", parse(start)}, {"stop", parse(stop)}, {"step", parse(step)}};
            } else {
                axis.selection = s7::parse_json(("[" + list->text() + "]").toStdString());
            }
            const auto values = axis.values();
            validateSweepValues(spec, values);
            QStringList shown;
            for (std::size_t i = 0; i < std::min<std::size_t>(5, values.size()); ++i) shown << show(values[i]);
            if (values.size() > 5) shown << QStringLiteral("…") << show(values.back());
            preview->setText(QStringLiteral("%1 values · %2").arg(values.size()).arg(shown.join(QStringLiteral(", "))));
            ok->setEnabled(true);
        } catch (const std::exception& error) {
            preview->setText(QString::fromUtf8(error.what()));
            ok->setEnabled(false);
        }
    };
    for (auto* field : {list, start, stop, step}) connect(field, &QLineEdit::textChanged, &dialog, update);
    connect(mode, &QComboBox::currentIndexChanged, &dialog, update);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (existing) {
        auto* remove = buttons->addButton(QStringLiteral("Remove from sweep"), QDialogButtonBox::DestructiveRole);
        connect(remove, &QPushButton::clicked, &dialog, [&dialog] { dialog.done(2); });
    }
    update();
    const auto result = dialog.exec();
    if (result == QDialog::Rejected) return;
    if (result == 2) axes.erase(found);
    else if (existing) *found = axis.to_json();
    else axes.emplace_back(axis.to_json());
    setSweepParameters(std::move(axes));
}

void MainWindow::configureSweep()
{
    if (!schemaTabs_->commitAll()) {
        appendLog(QStringLiteral("[studio] Apply or undo the pending schema-tab edits before continuing."));
        return;
    }
    auto snapshot = serializeScene();
    if (snapshot.probes.empty()) {
        for (const auto& probe : currentRunProbes()) {
            if (probe.arrayObserver != diagram::ArrayObserverKind::None) continue;
            snapshot.probes.push_back({{probe.element, probe.port}, QString::fromStdString(probe.name),
                                       QString::fromStdString(probe.unit)});
        }
    }
    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("sweep.runDialog"));
    dialog.setWindowTitle(QStringLiteral("Run Sweep"));
    dialog.resize(680, 420);
    auto* layout = new QVBoxLayout(&dialog);
    auto* form = new QFormLayout;
    auto* duration = new QDoubleSpinBox(&dialog);
    duration->setObjectName(QStringLiteral("sweep.duration"));
    duration->setDecimals(9);
    duration->setRange(1e-9, 604800);
    duration->setSingleStep(0.1);
    duration->setValue(document_.runtimeSeconds() > 0 ? document_.runtimeSeconds() : 60.0);
    form->addRow(QStringLiteral("&Duration (s)"), duration);
    const auto defaultRate = s7::Rate::from_seconds(snapshot.dt);
    const auto rateInput = [](s7::Rate rate) {
        auto value = QString::number(rate.numerator);
        if (rate.denominator != 1) value += '/' + QString::number(rate.denominator);
        return value;
    };
    const auto saved = document_.sweepRates();
    const bool single = saved.is_null() || (saved.is_array() && saved.as_array().size() == 1);
    const auto singleRate = single && saved.is_array() ? s7::sweep_rates(saved).front() : defaultRate;
    auto* rate = new QLineEdit(rateInput(singleRate), &dialog);
    rate->setObjectName(QStringLiteral("sweep.rate"));
    rate->setToolTip(QStringLiteral("Enter a decimal or an exact fraction in Hz, such as 30000/1001."));
    auto* rateSweep = new QCheckBox(QStringLiteral("Sweep sampling rates"), &dialog);
    rateSweep->setObjectName(QStringLiteral("sweep.enableRates"));
    rateSweep->setChecked(!single);
    auto rateList = saved;
    if (single) {
        // Refining the current grid keeps its sample boundaries available.
        boost::json::array defaults;
        auto candidate = singleRate;
        for (int i = 0; i < 3; ++i) {
            if (candidate.denominator == 1) defaults.emplace_back(candidate.numerator);
            else defaults.emplace_back(rateInput(candidate).toStdString());
            if (candidate.denominator % 2 == 0) candidate.denominator /= 2;
            else if (candidate.numerator <= std::numeric_limits<std::uint64_t>::max() / 2) candidate.numerator *= 2;
            else break;
        }
        rateList = std::move(defaults);
    }
    auto* rates = new QLineEdit(QString::fromStdString(boost::json::serialize(rateList)), &dialog);
    rates->setObjectName(QStringLiteral("sweep.rates"));
    rates->setToolTip(QStringLiteral("Enter a JSON list or a range with start, stop and step in Hz, or a geometric factor."));
    form->addRow(QStringLiteral("Sampling &rate (Hz)"), rate);
    form->addRow(rateSweep);
    form->addRow(QStringLiteral("&Rate list or range (Hz)"), rates);
    auto* snapTimings = new QCheckBox(QStringLiteral("Snap off-grid element timings to samples"), &dialog);
    snapTimings->setObjectName(QStringLiteral("sweep.snapTimings"));
    snapTimings->setToolTip(QStringLiteral("Use the nearest valid sample for each off-grid time. "
                                         "The sweep reports every adjustment."));
    form->addRow(snapTimings);
    const auto setRateFields = [rate, rates](bool sweep) { rate->setEnabled(!sweep); rates->setEnabled(sweep); };
    setRateFields(rateSweep->isChecked());
    layout->addLayout(form);
    auto* scroller = new QScrollArea(&dialog);
    scroller->setWidgetResizable(true);
    layout->addWidget(scroller, 1);
    auto* summary = new QLabel(&dialog);
    summary->setTextFormat(Qt::PlainText);
    summary->setWordWrap(true);
    summary->setObjectName(QStringLiteral("sweep.runSummary"));
    layout->addWidget(summary);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Help, &dialog);
    auto* run = buttons->button(QDialogButtonBox::Ok);
    run->setText(QStringLiteral("Run Sweep"));
    layout->addWidget(buttons);
    std::optional<s7::SweepAxis> focus;
    boost::json::value rateSelection;
    const auto serialized = snapshot.toJson().as_object();
    const std::function<void()> refresh = [&] {
        auto* rows = new QWidget;
        auto* rowsLayout = new QVBoxLayout(rows);
        std::size_t total = 1;
        bool ready = (rateSweep->isChecked() || !document_.sweepParameters().empty()) && !snapshot.probes.empty();
        QStringList notes;
        if (!rateSweep->isChecked() && document_.sweepParameters().empty())
            notes << QStringLiteral("Enable a rate sweep or use Sweep… next to a parameter in Element Properties.");
        if (snapshot.probes.empty()) notes << QStringLiteral("Connect a scalar observer or add a named probe to record a signal.");
        for (const auto& entry : document_.sweepParameters()) {
            const auto axis = s7::SweepAxis::from_json(entry);
            auto* row = new QHBoxLayout;
            auto* label = new QLabel(rows);
            label->setTextFormat(Qt::PlainText);
            label->setWordWrap(true);
            row->addWidget(label, 1);
            const auto target = resolveSweepTarget(serialized, axis);
            const auto title = target
                ? QStringLiteral("%1 · %2").arg(target->title, sweepParameterName(axis.parameter))
                : QString::fromStdString(axis.address());
            try {
                if (!target) throw std::invalid_argument("Property is unavailable.");
                if (target->wired) throw std::invalid_argument("This input is driven by a wire. Sweep the source property instead.");
                const auto values = axis.values();
                validateSweepValues(target->spec, values);
                if (total > 65'536 / values.size())
                    throw std::invalid_argument("There are too many combinations.");
                total *= values.size();
                label->setText(QStringLiteral("%1\n%2 values · %3 … %4").arg(title).arg(values.size())
                    .arg(QString::fromStdString(boost::json::serialize(values.front())), QString::fromStdString(boost::json::serialize(values.back()))));
            } catch (const std::exception& error) {
                label->setText(QStringLiteral("%1\n%2").arg(title, QString::fromUtf8(error.what())));
                ready = false;
            }
            if (target) {
                auto* edit = new QPushButton(QStringLiteral("Edit…"), rows);
                row->addWidget(edit);
                connect(edit, &QPushButton::clicked, &dialog, [&, axis, target] {
                    editSweepParameter(axis.element, target->spec, target->value, target->title);
                    QMetaObject::invokeMethod(&dialog, refresh, Qt::QueuedConnection);
                });
                auto* show = new QPushButton(QStringLiteral("Show on diagram"), rows);
                row->addWidget(show);
                connect(show, &QPushButton::clicked, &dialog, [&, axis] { focus = axis; dialog.reject(); });
            } else {
                auto* remove = new QPushButton(QStringLiteral("Remove"), rows);
                row->addWidget(remove);
                connect(remove, &QPushButton::clicked, &dialog, [&, entry] {
                    auto axes = document_.sweepParameters();
                    const auto found = std::ranges::find(axes, entry);
                    if (found != axes.end()) axes.erase(found);
                    setSweepParameters(std::move(axes));
                    QMetaObject::invokeMethod(&dialog, refresh, Qt::QueuedConnection);
                });
            }
            rowsLayout->addLayout(row);
        }
        rowsLayout->addStretch();
        scroller->setWidget(rows);
        try {
            rateSelection = rateSweep->isChecked() ? s7::parse_json(rates->text().toStdString())
                : boost::json::value(boost::json::array{rate->text().trimmed().toStdString()});
            const auto grid = s7::sweep_rates(rateSelection);
            if (total > 65'536 / grid.size()) throw std::invalid_argument("There are too many combinations.");
            std::uint64_t minSteps = std::numeric_limits<std::uint64_t>::max(), maxSteps = 0;
            long double totalSteps = 0;
            QStringList resolved;
            for (const auto sampleRate : grid) {
                const auto count = sampleRate.complete_steps(duration->value());
                if (!count) throw std::invalid_argument("The duration gives zero steps at " + sampleRate.to_string() +
                    ". Minimum duration is " + boost::json::serialize(1.0/sampleRate.to_hz()) + " s.");
                static_cast<void>(sampleRate.step_time_ns(count));
                minSteps = std::min(minSteps, count);
                maxSteps = std::max(maxSteps, count);
                totalSteps += count;
                if (resolved.size() < 5) resolved << QString::fromStdString(sampleRate.to_string());
            }
            if (ready) {
                notes << QStringLiteral("%1 runs").arg(total * grid.size());
                if (resolved.size() < static_cast<qsizetype>(grid.size())) resolved << QStringLiteral("…");
                notes << resolved.join(QStringLiteral(", "));
                const auto steps = minSteps == maxSteps ? QString::number(minSteps)
                    : QStringLiteral("%1–%2").arg(minSteps).arg(maxSteps);
                notes << QStringLiteral("%1 s requested · %2 steps per run · at most %3 MiB in sample data")
                    .arg(duration->value()).arg(steps)
                    .arg(static_cast<double>(totalSteps * total * snapshot.probes.size() * 32 / (1024 * 1024)), 0, 'g', 4);
                if (minSteps < 100) notes << QStringLiteral("Some runs have fewer than 100 samples.");
                if (grid.size() > 1) notes << QStringLiteral("Sample-count delays and discrete coefficients can change their physical response with rate.");
            }
        } catch (const std::exception& error) {
            notes << QString::fromUtf8(error.what());
            ready = false;
        }
        summary->setText(notes.join('\n'));
        run->setEnabled(ready);
    };
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::helpRequested, &dialog, [&dialog] {
        openHelpLink(&dialog, QUrl(QString::fromLatin1(sweepGuidePath)));
    });
    connect(rateSweep, &QCheckBox::toggled, &dialog, [&, setRateFields](bool enabled) { setRateFields(enabled); refresh(); });
    connect(rate, &QLineEdit::textChanged, &dialog, refresh);
    connect(rates, &QLineEdit::textChanged, &dialog, refresh);
    connect(duration, qOverload<double>(&QDoubleSpinBox::valueChanged), &dialog, refresh);
    refresh();
    if (dialog.exec() != QDialog::Accepted) {
        if (focus) {
            schemaTabs_->activateRoot();
            auto* editor = diagramEditor_;
            auto ids = QString::fromStdString(focus->element).split('/');
            const auto id = ids.takeLast();
            try {
                for (const auto& part : ids) editor = schemaTabs_->open(editor, part.toStdString());
                if (const auto node = editor->scene()->elementNode(id.toStdString())) {
                    editor->showItem(node.get());
                    showElementPropertiesFor(id, QString::fromStdString(focus->parameter));
                }
            } catch (const std::exception& error) {
                statusBar()->showMessage(QString::fromUtf8(error.what()), 6000);
            }
        }
        return;
    }
    const auto grid = s7::sweep_rates(rateSelection);
    const auto savedRates = !rateSweep->isChecked() && grid.front() == defaultRate
        ? boost::json::value() : rateSelection;
    if (savedRates != saved) {
        diagramEditor_->scene()->undoStack()->push(new DiagramMetadataCommand(
            [this, saved, savedRates](bool revert) {
                document_.setSweepRates(revert ? saved : savedRates);
                setWindowModified(documentModified());
            }, QStringLiteral("Edit sweep sampling rates")));
    }
    auto axes = document_.sweepParameters();
    for (auto& entry : axes) {
        const auto axis = s7::SweepAxis::from_json(entry);
        const auto target = resolveSweepTarget(serialized, axis);
        if (target) entry.as_object()["label"] = QStringLiteral("%1 · %2")
            .arg(target->title, sweepParameterName(axis.parameter)).toStdString();
    }
    snapshot.runConfiguration["sweep"] = std::move(axes);
    snapshot.runConfiguration["sweep_rates"] = std::move(rateSelection);
    const auto bytes = QByteArray::fromStdString(boost::json::serialize(snapshot.toJson()));
    sweepError_.clear();
    refreshProblems();
    auto* sweep = new viewers::SweepWindow({bytes, duration->value(), runWorkingDirectory(), snapTimings->isChecked()}, this);
    connect(sweep, &viewers::SweepWindow::failed, this, [this, generation = documentGeneration_](const QString& message) {
        if (shuttingDown_ || generation != documentGeneration_) return;
        sweepError_ = message;
        appendLog(message);
        refreshProblems();
        toolWindows_->show(problemsDock_);
    });
    sweep->show();
}

void MainWindow::startLocalRun(std::optional<EmbeddedRunPart> part)
{
    if (runner_->isRunning()) return;
    const double dtSeconds = 1.0 / std::max(document_.frequencyHz(), 1e-12);
    const auto previousRun = runner_->activeConfiguration();
    onRecordingAdvanced(); // present final samples before retiring their generation
    resetLocalRun();
    runPanel_->clearOutput();
    runPanel_->append(QStringLiteral("Running at %1 Hz, %2.")
                          .arg(document_.frequencyHz())
                          .arg(document_.runtimeSeconds() < 0 ? QStringLiteral("continuously") : QStringLiteral("%1 s").arg(document_.runtimeSeconds())));
    viewers_->beginRun(previousRun ? QStringLiteral("Run %1").arg(previousRun->id) : QStringLiteral("Previous run"),
                       !document_.clearScopesBeforeRun());

    if (diagramEditor_ && diagramEditor_->scene()) {
        static_cast<void>(syncSchemaFromScene());
        updateSchemaDiscretizationParams(document_.schema(), document_.frequencyHz(), dtSeconds);
    }

    auto probes = currentRunProbes();
    boost::json::value runSchema = document_.schema();
    if (part) {
        // Only the embedded node's elements run here; observers of elements
        // on other nodes see nothing (remote observers are not available).
        std::set<std::string> local;
        for (const auto& element : part->schema.at("elements").as_array())
            local.insert(std::string(element.as_object().at("id").as_string()));
        std::erase_if(probes, [&](const RunProbe& probe) {
            if (local.contains(probe.element)) return false;
            runPanel_->append(QStringLiteral("Observer %1 watches %2, which runs on another node: not observed here.")
                                  .arg(QString::fromStdString(probe.name), QString::fromStdString(probe.element)));
            return true;
        });
        runSchema = part->schema;
        updateSchemaDiscretizationParams(runSchema, document_.frequencyHz(), dtSeconds);
        for (const auto& note : part->notes) runPanel_->append(note);
        runner_->setNextDeployment(part->deployment);
    }
    preparedObservers_ = observerDescriptors();
    for (const auto& observer : preparedObservers_) {
        if (observer.type != QStringLiteral("SignalStatistics")) continue;
        if (auto* existing = viewers_->find(observer.type, observer.id))
            if (auto* meter = dynamic_cast<viewers::SignalStatisticsWindow*>(existing->widget()))
                meter->setWindow(observer.measurement);
    }
    for (const auto& probe : probes) {
        const auto observerId = viewers::ViewerManager::observerIdOf(QString::fromStdString(probe.name));
        runObserverTypes_.insert(observerId, observerViewerType(observerId));
    }
    observersFrozen_ = true;
    auto* focus = QApplication::focusWidget();
    const QPointer<QWidget> previousFocus(focus);
    toolWindows_->show(observersDock_);
    if (previousFocus) previousFocus->setFocus(Qt::OtherFocusReason);
    observersPanel_->setRunState(RunState::Preparing, 0, dtSeconds);
    runner_->setRecordingOverflow(document_.recordingMayDrop() ? RecordingOverflow::Drop : RecordingOverflow::Lossless);
    runner_->setKeepSdrActive(document_.keepSdrActiveForNextRun() && supportsKeepingSdrActive(runSchema));
    document_.setKeepSdrActiveForNextRun(false);
    // Relative file paths (impulse.wav, output.wav, ...) resolve beside the saved diagram.
    const auto workingDirectory = runWorkingDirectory();
    if (QDir::cleanPath(QDir::currentPath()) != QDir::cleanPath(workingDirectory) && !QDir::setCurrent(workingDirectory))
        runPanel_->append(QStringLiteral("Cannot use %1 for files with relative paths; they resolve in %2.")
                              .arg(QDir::toNativeSeparators(workingDirectory), QDir::toNativeSeparators(QDir::currentPath())));
    else
        runPanel_->append(QStringLiteral("Files with relative paths are read and written in %1.")
                              .arg(QDir::toNativeSeparators(QDir::currentPath())));
    controller_->run(runSchema, dtSeconds, ui::RunExecutionConfig{document_.runtimeSeconds()}, probes);
    viewers_->presentLive(runner_->liveSources());
    refreshActions();
}

void MainWindow::applyDiscretizationFrequency(const double frequencyHz)
{
    if (frequencyHz <= 0.0 || frequencyHz == document_.frequencyHz()) {
        return;
    }

    document_.setFrequencyHz(frequencyHz);
    const double dtSeconds = 1.0 / std::max(document_.frequencyHz(), 1e-12);

    if (diagramEditor_ && diagramEditor_->scene()) {
        static_cast<void>(syncSchemaFromScene());
    }
    updateSchemaDiscretizationParams(document_.schema(), document_.frequencyHz(), dtSeconds);
    applySchemaParamsToScene();
}

auto MainWindow::updateSchemaDiscretizationParams(boost::json::value& schema,
                                                  const double frequencyHz,
                                                  const double dtSeconds) -> bool
{
    (void)frequencyHz;
    return s7::configure_schema_discretization(schema,dtSeconds);
}

bool MainWindow::loadSchemaJson(const boost::json::value& schemaJson, const QString& sourceLabel)
{
    diagramPrintPaper_.reset();
    const auto candidate = diagram::DiagramDocument::fromJson(schemaJson);
    DocumentSession candidateSession;
    candidateSession.openDiagram(candidate, sourceLabel);
    const auto elementCheck = prepareElementTypes(schemaJson);
    // Deserialization may reject a schema after clearing its destination.
    // Check it before retiring the open document and its run.
    diagram::DiagramScene staged;
    diagram::SceneSerializer{}.deserialize(candidate, staged);

    if (runner_) resetLocalRun();
    if (schemaTabs_) schemaTabs_->reset();

    closeViewers();
    clearViewerSamples();

    ++documentGeneration_;
    sweepError_.clear();
    document_ = std::move(candidateSession);
    if (overlayScopeTracesAction_) overlayScopeTracesAction_->setChecked(false);

    if (diagramEditor_) {
        diagramEditor_->loadDocument(candidate);
        syncPageActions();
        syncTextFrameStyleControls();
        refreshPlacementLabels();
    }
    reportElementTypes(elementCheck, sourceLabel);

    const auto name = schemaDisplayName(document_.schema(), sourceLabel);
    appendLog(QString("[studio] loaded schema: %1").arg(sourceLabel));
    statusBar()->showMessage(QString("Loaded schema: %1").arg(name), 5000);
    refreshDocumentTitle();
    markDocumentSaved();
    return true;
}

bool MainWindow::loadDiagramJson(const boost::json::value& diagramJson, const QString& sourceLabel)
{
    diagramPrintPaper_.reset();
    const auto document = diagram::DiagramDocument::fromJson(diagramJson);
    DocumentSession candidateSession;
    candidateSession.openDiagram(document, sourceLabel);
    const auto elementCheck = prepareElementTypes(document.runtimeSchema);
    // Keep the current editor and run intact when the layout or wire model is
    // invalid. SceneSerializer clears its destination before checking both.
    diagram::DiagramScene staged;
    diagram::SceneSerializer{}.deserialize(document, staged);

    if (runner_) resetLocalRun();
    if (schemaTabs_) schemaTabs_->reset();

    closeViewers();
    clearViewerSamples();

    QProgressDialog loading(QStringLiteral("Preparing diagram…"), QString(), 0, 100, this);
    loading.setWindowTitle(QStringLiteral("Loading diagram"));
    loading.setWindowModality(Qt::WindowModal);
    loading.setCancelButton(nullptr);
    loading.setMinimumDuration(0);
    loading.setAutoClose(false);
    loading.setAutoReset(false);
    loading.show();
    int lastProgress = -1;
    const auto updateProgress = [&](const int value) {
        const int bounded = std::clamp(value, 0, 100);
        if (bounded != lastProgress) {
            lastProgress = bounded;
            loading.setValue(bounded);
        }
    };
    updateProgress(0);

    ++documentGeneration_;
    sweepError_.clear();
    document_ = std::move(candidateSession);
    if (overlayScopeTracesAction_) overlayScopeTracesAction_->setChecked(!document_.clearScopesBeforeRun());

    loading.setLabelText(QStringLiteral("Building diagram and restoring wire routes…"));
    updateProgress(8);
    if (diagramEditor_) {
        diagramEditor_->loadDocument(document, [&](const int value) { updateProgress(8 + value * 87 / 100); });
        syncPageActions();
        syncTextFrameStyleControls();
        refreshPlacementLabels();
    }
    updateProgress(97);
    reportElementTypes(elementCheck, sourceLabel);

    const auto name = !document.id.isEmpty() ? document.id : schemaDisplayName(document_.schema(), sourceLabel);
    appendLog(QString("[studio] loaded diagram: %1").arg(sourceLabel));
    statusBar()->showMessage(QString("Loaded diagram: %1").arg(name), 5000);
    refreshDocumentTitle();
    updateProgress(100);
    loading.close();
    markDocumentSaved();
    return true;
}

void MainWindow::refreshRecentDiagrams()
{
    recentDiagramsMenu_->clear();
    const auto paths = QSettings{}.value(QStringLiteral("files/recentDiagrams")).toStringList().mid(0, 10);
    for (qsizetype i = 0; i < paths.size(); ++i) {
        const QFileInfo info(paths[i]);
        const auto label = QStringLiteral("%1 %2 — %3")
            .arg(i < 9 ? QStringLiteral("&%1").arg(i + 1) : QString::number(i + 1),
                 info.fileName().replace('&', QStringLiteral("&&")),
                 info.absolutePath().replace('&', QStringLiteral("&&")));
        auto* action = recentDiagramsMenu_->addAction(label);
        action->setData(paths[i]);
        action->setToolTip(paths[i]);
        action->setStatusTip(paths[i]);
        action->setEnabled(info.isFile());
        connect(action, &QAction::triggered, this, [this, path = paths[i]] {
            static_cast<void>(openRecentDiagram(path, true));
        });
    }
    if (paths.isEmpty()) {
        auto* empty = recentDiagramsMenu_->addAction(QStringLiteral("No recent diagrams"));
        empty->setEnabled(false);
    }
    recentDiagramsMenu_->addSeparator();
    auto* clear = recentDiagramsMenu_->addAction(QStringLiteral("Clear recent diagrams"));
    clear->setObjectName(QStringLiteral("action.clearRecentDiagrams"));
    clear->setEnabled(!paths.isEmpty());
    connect(clear, &QAction::triggered, this, [this] {
        QSettings settings;
        settings.remove(QStringLiteral("files/recentDiagrams"));
        settings.remove(QStringLiteral("files/recentWorkingCopies"));
        settings.sync();
        refreshRecentDiagrams();
    });
}

void MainWindow::rememberRecentDiagram(const QString& path, bool workingCopy)
{
    const QFileInfo info(path);
    const auto normalized = info.canonicalFilePath().isEmpty() ? info.absoluteFilePath() : info.canonicalFilePath();
    QSettings settings;
    auto paths = settings.value(QStringLiteral("files/recentDiagrams")).toStringList();
    paths.removeAll(normalized);
    paths.prepend(normalized);
    paths = paths.mid(0, 10);
    auto workingCopies = settings.value(QStringLiteral("files/recentWorkingCopies")).toStringList();
    workingCopies.removeAll(normalized);
    if (workingCopy) workingCopies.push_back(normalized);
    workingCopies.removeIf([&paths](const QString& item) { return !paths.contains(item); });
    settings.setValue(QStringLiteral("files/recentDiagrams"), paths);
    settings.setValue(QStringLiteral("files/recentWorkingCopies"), workingCopies);
    settings.sync();
    refreshRecentDiagrams();
}

bool MainWindow::openRecentDiagram(const QString& path, bool interactive)
{
    try {
        const bool workingCopy = QSettings{}.value(QStringLiteral("files/recentWorkingCopies")).toStringList().contains(path);
        auto parsed = json_utils::parseFile(path);
        if (!isDiagramDocument(parsed)) throw std::runtime_error("The recent file is no longer a diagram");
        static_cast<void>(diagram::DiagramDocument::fromJson(parsed));
        if (!confirmDocumentReplacement()) return false;
        parsed = json_utils::parseFile(path);
        if (!loadDiagramJson(parsed, QFileInfo(path).fileName())) return false;
        if (!workingCopy) document_.setPath(QFileInfo(path).absoluteFilePath());
        rememberRecentDiagram(path, workingCopy);
        return true;
    } catch (const std::exception& ex) {
        appendLog(QStringLiteral("[studio] cannot reopen %1: %2").arg(path, QString::fromUtf8(ex.what())));
        if (interactive) QMessageBox::critical(this, QStringLiteral("Open failed"), QString::fromUtf8(ex.what()));
        return false;
    }
}

void MainWindow::restoreStartupDiagram()
{
    const auto paths = QSettings{}.value(QStringLiteral("files/recentDiagrams")).toStringList().mid(0, 10);
    for (const auto& path : paths) {
        if (openRecentDiagram(path, false)) return;
    }
    loadDemoDiagram();
}

void MainWindow::newDiagram()
{
    if (!confirmDocumentReplacement()) return;

    ++documentGeneration_;
    document_ = DocumentSession{};
    loadSchemaJson(document_.schema(), {});
    statusBar()->showMessage(QStringLiteral("New diagram created"), 4000);
}

void MainWindow::openDocumentFile()
{
    openJsonDocument(
        QStringLiteral("Open Diagram"),
        QStringLiteral("Diagram, schema, or library files (*.json *.s7diagram *.s7library);;All files (*)"),
        true,
        QStringLiteral("Open failed"));
}

void MainWindow::closeCurrentDiagram()
{
    if (!confirmDocumentReplacement()) return;
    if (schemaTabs_) schemaTabs_->reset();

    if (runner_) resetLocalRun();

    closeViewers();
    clearViewerSamples();

    ++documentGeneration_;
    sweepError_.clear();
    document_.reset();
    if (overlayScopeTracesAction_) overlayScopeTracesAction_->setChecked(false);

    if (diagramEditor_) {
        diagramEditor_->clearDiagram();
        diagramEditor_->fitPageInView();
        syncPageActions();
        syncTextFrameStyleControls();
    }

    markDocumentSaved();
    refreshDocumentTitle();
    appendLog(QStringLiteral("[studio] closed diagram"));
    statusBar()->showMessage(QStringLiteral("Diagram closed"), 4000);
    onStatusChanged(QStringLiteral("idle"));
}

void MainWindow::saveDocument()
{
    if (document_.path().isEmpty()) {
        saveDocumentAs();
        return;
    }

    saveDocumentToPath(document_.path());
}

void MainWindow::saveDocumentAs()
{
    QString selectedFilter;
    const auto filePath = QFileDialog::getSaveFileName(
        this,
        QStringLiteral("Save Diagram"),
        document_.path().isEmpty() ? QStringLiteral("diagram.s7diagram") : document_.path(),
        QStringLiteral("Diagram files (*.s7diagram);;JSON files (*.json);;All files (*)"),
        &selectedFilter);
    if (filePath.isEmpty()) {
        return;
    }

    QString normalizedPath = filePath;
    if (QFileInfo(normalizedPath).suffix().isEmpty()) {
        normalizedPath += selectedFilter.startsWith(QStringLiteral("JSON"))
            ? QStringLiteral(".json")
            : QStringLiteral(".s7diagram");
    }

    saveDocumentToPath(normalizedPath);
}

void MainWindow::openJsonDocument(const QString& dialogTitle,
                                  const QString& filter,
                                  const bool preferDiagram,
                                  const QString& errorTitle)
{
    const auto filePath = QFileDialog::getOpenFileName(
        this,
        dialogTitle,
        QString(),
        filter);
    if (filePath.isEmpty()) {
        return;
    }
    openPath(filePath, preferDiagram, errorTitle);
}

void MainWindow::openPath(const QString& filePath, const bool preferDiagram, const QString& errorTitle)
{
    try {
        auto parsed = json_utils::parseFile(filePath);
        const auto sourceLabel = QFileInfo(filePath).fileName();
        if (isElementLibraryDocument(parsed)) {
            loadElementLibraryJson(parsed, sourceLabel);
            return;
        }
        const bool diagramDocument = isDiagramDocument(parsed);
        if (diagramDocument) static_cast<void>(diagram::DiagramDocument::fromJson(parsed));
        if (!confirmDocumentReplacement()) return;
        parsed = json_utils::parseFile(filePath);
        if (diagramDocument) {
            if (!loadDiagramJson(parsed, sourceLabel)) return;
            document_.setPath(QFileInfo(filePath).absoluteFilePath());
            rememberRecentDiagram(filePath);
        } else {
            if (!loadSchemaJson(parsed, sourceLabel)) return;
            document_.clearPath();
            if (preferDiagram) {
                appendLog(QString("[studio] file '%1' is a runtime schema; showing synthesized diagram view").arg(sourceLabel));
            }
        }
    } catch (const std::exception& ex) {
        QMessageBox::critical(this, errorTitle, QString::fromUtf8(ex.what()));
        appendLog(QString("[studio] failed to open document: %1").arg(QString::fromUtf8(ex.what())));
    }
}

void MainWindow::loadElementLibraryJson(const boost::json::value& libraryJson, const QString& sourceLabel)
{
    try {
        const auto library = s7::SchemaLibraryLoader::load_from_json(libraryJson);
        auto& registry = s7::ElementRegistry::instance();
        s7::SchemaLibraryLoader::register_library(library, registry);

        if (elementPickerPanel_) {
            elementPickerPanel_->refreshCatalog();
        }

        appendLog(QString("[studio] loaded element library: %1").arg(sourceLabel));
        statusBar()->showMessage(QString("Loaded element library: %1").arg(QString::fromStdString(library.name)), 5000);
    } catch (const std::exception& ex) {
        QMessageBox::critical(this, QStringLiteral("Load library failed"), QString::fromUtf8(ex.what()));
        appendLog(QString("[studio] failed to load element library: %1").arg(QString::fromUtf8(ex.what())));
    }
}

void MainWindow::loadElementLibrary()
{
    const auto filePath = QFileDialog::getOpenFileName(
        this,
        QStringLiteral("Load Element Library"),
        QString(),
        QStringLiteral("Element libraries (*.s7library *.json);;All files (*)"));
    if (filePath.isEmpty()) {
        return;
    }

    try {
        const auto parsed = json_utils::parseFile(filePath);
        loadElementLibraryJson(parsed, QFileInfo(filePath).fileName());
    } catch (const std::exception& ex) {
        QMessageBox::critical(this, QStringLiteral("Load library failed"), QString::fromUtf8(ex.what()));
        appendLog(QString("[studio] failed to load element library: %1").arg(QString::fromUtf8(ex.what())));
    }
}

void MainWindow::loadDemoDiagram()
{
    if (!confirmDocumentReplacement()) return;
    try {
        const auto filePath = QString::fromUtf8(kBundledDemoDiagramPath);
        const auto parsed = json_utils::parseFile(filePath);
        const auto sourceLabel = QFileInfo(filePath).fileName();
        if (isDiagramDocument(parsed)) {
            if (!loadDiagramJson(parsed, sourceLabel)) return;
        } else {
            if (!loadSchemaJson(parsed, sourceLabel)) return;
        }
    } catch (const std::exception& ex) {
        appendLog(QStringLiteral("[studio] failed to load bundled demo: %1").arg(QString::fromUtf8(ex.what())));
        loadSchemaJson(boost::json::object{{"name", "untitled"}, {"elements", boost::json::array{}}, {"connections", boost::json::array{}}},
                       QStringLiteral("empty schema"));
    }
    document_.clearPath();
}

QString MainWindow::examplesDirectory() const
{
    const QDir app(QCoreApplication::applicationDirPath());
    QString directory = QStringLiteral(S7STUDIO_EXAMPLES_DIR);
    for (const auto& base : {QStringLiteral("../share/s7"), QStringLiteral("share/s7")}) {
        if (!QFileInfo(app.filePath(base)).isDir()) continue;
        directory = QDir::cleanPath(app.filePath(base + "/examples"));
        break;
    }
    return directory;
}

bool MainWindow::openHelpExample(const QString& relativePath)
{
    const auto canonical = resolveHelpExample(QDir(examplesDirectory()).absoluteFilePath(QStringLiteral("..")), relativePath);
    if (canonical.isEmpty()) {
        appendLog(QStringLiteral("[studio] bundled example is missing or outside the teaching asset directory: %1").arg(relativePath));
        return false;
    }
    // Lab diagrams open as the student's own copy; other examples as untitled working copies.
    if (relativePath.startsWith(QStringLiteral("education/"))) return openLabCopy(canonical);
    return openExampleDiagram(canonical);
}

bool MainWindow::openLabCopy(const QString& bundledDiagram)
{
    try {
        const auto parsed = json_utils::parseFile(bundledDiagram);
        if (!isDiagramDocument(parsed)) throw std::invalid_argument("The lab file is not an S7 diagram document.");
        static_cast<void>(diagram::DiagramDocument::fromJson(parsed));
    } catch (const std::exception& ex) {
        QMessageBox::critical(this, QStringLiteral("Open Lab Failed"), QString::fromUtf8(ex.what()));
        appendLog(QStringLiteral("[studio] failed to open lab: %1").arg(QString::fromUtf8(ex.what())));
        return false;
    }
    const auto copy = labCopyFor(bundledDiagram);
    const auto lab = QFileInfo(copy.folder).fileName();
    bool startOver = false;
    if (copy.exists) {
        QMessageBox box(QMessageBox::Question, QStringLiteral("Open Lab"),
            QStringLiteral("You already have a copy of lab %1 in\n%2\n\nOpen your copy to continue where you left off, "
                           "or start over from the original lab. Starting over keeps your current copy, renamed "
                           "with \u201cprevious\u201d and the date.").arg(lab, QDir::toNativeSeparators(copy.folder)),
            QMessageBox::Cancel, this);
        box.setObjectName(QStringLiteral("dialog.openLab"));
        auto* open = box.addButton(QStringLiteral("Open My Copy"), QMessageBox::AcceptRole);
        open->setObjectName(QStringLiteral("openLab.openCopy"));
        auto* fresh = box.addButton(QStringLiteral("Start Over"), QMessageBox::ActionRole);
        fresh->setObjectName(QStringLiteral("openLab.startOver"));
        box.setDefaultButton(open);
        box.exec();
        if (box.clickedButton() != open && box.clickedButton() != fresh) return false;
        startOver = box.clickedButton() == fresh;
    }
    if (!confirmDocumentReplacement()) return false;
    if (startOver) {
        QString error;
        const auto previous = setAsideLabCopy(copy, error);
        if (previous.isEmpty()) {
            QMessageBox::critical(this, QStringLiteral("Open Lab Failed"), error);
            appendLog(QStringLiteral("[studio] %1").arg(error));
            return false;
        }
        appendLog(QStringLiteral("[studio] previous copy of lab %1 kept as %2").arg(lab, QDir::toNativeSeparators(previous)));
    }
    if (const auto error = copyLabFiles(bundledDiagram, copy); !error.isEmpty()) {
        QMessageBox::critical(this, QStringLiteral("Open Lab Failed"), error);
        appendLog(QStringLiteral("[studio] %1").arg(error));
        return false;
    }
    try {
        const auto parsed = json_utils::parseFile(copy.diagram);
        if (!loadDiagramJson(parsed, QFileInfo(copy.diagram).fileName())) return false;
    } catch (const std::exception& ex) {
        QMessageBox::critical(this, QStringLiteral("Open Lab Failed"), QString::fromUtf8(ex.what()));
        appendLog(QStringLiteral("[studio] cannot open %1: %2").arg(copy.diagram, QString::fromUtf8(ex.what())));
        return false;
    }
    document_.setPath(QFileInfo(copy.diagram).absoluteFilePath());
    markDocumentSaved();
    rememberRecentDiagram(copy.diagram);
    appendLog(QStringLiteral("[studio] lab %1: your copy is %2; runs read and write files in that folder")
                  .arg(lab, QDir::toNativeSeparators(copy.diagram)));
    statusBar()->showMessage(QStringLiteral("Lab %1: your copy is in %2").arg(lab, QDir::toNativeSeparators(copy.folder)), 10000);
    return true;
}

QString MainWindow::runWorkingDirectory() const
{
    return document_.path().isEmpty() ? launchDirectory_ : QFileInfo(document_.path()).absolutePath();
}

void MainWindow::chooseExampleDiagram()
{
    const auto directory = examplesDirectory();
    if (!QFileInfo(directory).isDir()) {
        QMessageBox::critical(this, QStringLiteral("Examples Not Found"),
            QStringLiteral("The bundled examples directory is missing: %1").arg(QDir::toNativeSeparators(directory)));
        return;
    }
    const auto path = QFileDialog::getOpenFileName(this, QStringLiteral("Example Diagrams"), directory,
        QStringLiteral("Diagram files (*.s7diagram);;All files (*)"));
    if (!path.isEmpty()) static_cast<void>(openExampleDiagram(path));
}

bool MainWindow::openExampleDiagram(const QString& path)
{
    try {
        // Stage parsing and layout before asking to retire the current document
        // or run. Keep these exact bytes across the Save/Discard/Cancel prompt.
        const auto parsed = json_utils::parseFile(path);
        if (!isDiagramDocument(parsed)) throw std::invalid_argument("The example is not an S7 diagram document.");
        const auto document = diagram::DiagramDocument::fromJson(parsed);
        if (!document.runtimeSchema.is_object()) throw std::invalid_argument("The example has no schema object.");
        static_cast<void>(prepareElementTypes(document.runtimeSchema));
        diagram::DiagramScene staged;
        diagram::SceneSerializer{}.deserialize(document, staged);
        if (!confirmDocumentReplacement()) return false;
        if (!loadDiagramJson(parsed, QFileInfo(path).fileName())) return false;
        // A bundled example is a working copy, never an implicit Save target.
        document_.clearPath();
        markDocumentSaved();
        rememberRecentDiagram(path, true);
        return true;
    } catch (const std::exception& ex) {
        QMessageBox::critical(this, QStringLiteral("Open Example Failed"), QString::fromUtf8(ex.what()));
        appendLog(QStringLiteral("[studio] failed to open example: %1").arg(QString::fromUtf8(ex.what())));
        return false;
    }
}

void MainWindow::saveSchemaLibrary()
{
    if (schemaTabs_ && !schemaTabs_->commitAll()) {
        appendLog(QStringLiteral("[studio] Apply or undo the pending schema-tab edits before continuing."));
        return;
    }

    if (!diagramEditor_ || !diagramEditor_->scene()) {
        QMessageBox::critical(this,
                              QStringLiteral("Save library failed"),
                              QStringLiteral("Diagram scene is not available."));
        return;
    }

    auto document = syncSchemaFromScene();
    if (schemaTabs_ && activeDiagramEditor()!=diagramEditor_) document.runtimeSchema=schemaTabs_->activeSchema();
    const auto schemaJson = document.runtimeSchema;
    if (!schemaJson.is_object()) {
        QMessageBox::critical(this,
                              QStringLiteral("Save library failed"),
                              QStringLiteral("Current diagram does not contain a valid runtime schema."));
        return;
    }

    QString selectedFilter;
    const auto filePath = QFileDialog::getSaveFileName(
        this,
        QStringLiteral("Save Diagram as Library Element"),
        QStringLiteral("schema_library.s7library"),
        QStringLiteral("Element libraries (*.s7library *.json);;All files (*)"),
        &selectedFilter);
    if (filePath.isEmpty()) {
        return;
    }

    QString normalizedPath = filePath;
    if (QFileInfo(normalizedPath).suffix().isEmpty()) {
        normalizedPath += selectedFilter.startsWith(QStringLiteral("JSON"))
            ? QStringLiteral(".json")
            : QStringLiteral(".s7library");
    }

    const auto defaultTypeName = schemaDisplayName(schemaJson, QFileInfo(normalizedPath).baseName());

    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Schema Library Element"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* form = new QFormLayout();

    auto* typeEdit = new QLineEdit(defaultTypeName, &dialog);
    auto* displayEdit = new QLineEdit(defaultTypeName, &dialog);
    auto* descriptionEdit = new QLineEdit(QStringLiteral("Schema-based library element"), &dialog);
    auto* categoryEdit = new QLineEdit(QFileInfo(normalizedPath).baseName(), &dialog);
    auto* versionEdit = new QLineEdit(QStringLiteral("1.0.0"), &dialog);

    form->addRow(QStringLiteral("Type name"), typeEdit);
    form->addRow(QStringLiteral("Display name"), displayEdit);
    form->addRow(QStringLiteral("Description"), descriptionEdit);
    form->addRow(QStringLiteral("Category"), categoryEdit);
    form->addRow(QStringLiteral("Version"), versionEdit);
    layout->addLayout(form);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    const auto typeName = typeEdit->text().trimmed();
    if (typeName.isEmpty()) {
        QMessageBox::critical(this,
                              QStringLiteral("Save library failed"),
                              QStringLiteral("Type name cannot be empty."));
        return;
    }

    s7::SchemaLibraryDefinition library;
    const auto outputFile = normalizedPath;

    if (QFile::exists(outputFile)) {
        try {
            library = s7::SchemaLibraryLoader::load_from_file(outputFile.toStdString());
        } catch (const std::exception& ex) {
            QMessageBox::critical(this, QStringLiteral("Save library failed"), QString::fromUtf8(ex.what()));
            return;
        }
    } else {
        library.name = QFileInfo(outputFile).baseName().toStdString();
    }

    s7::SchemaLibraryElementDefinition element;
    element.type_name = typeName.toStdString();
    element.display_name = displayEdit->text().trimmed().isEmpty() ? element.type_name : displayEdit->text().trimmed().toStdString();
    element.description = descriptionEdit->text().trimmed().toStdString();
    element.category = categoryEdit->text().trimmed().isEmpty() ? library.name : categoryEdit->text().trimmed().toStdString();
    element.version = versionEdit->text().trimmed().isEmpty() ? std::string{"1.0.0"} : versionEdit->text().trimmed().toStdString();
    element.schema = schemaJson;

    for (const auto& existing : library.elements) {
        if (existing.type_name == element.type_name) {
            QMessageBox::critical(this,
                                  QStringLiteral("Save library failed"),
                                  QStringLiteral("The library already contains an element named '%1'.").arg(typeName));
            return;
        }
    }

    if (s7::ElementRegistry::instance().find(element.type_name)) {
        QMessageBox::critical(this,
                              QStringLiteral("Save library failed"),
                              QStringLiteral("An element type with that name is already registered. Choose a different type name."));
        return;
    }

    library.elements.push_back(element);

    const auto payload = library.to_json();
    const auto json = boost::json::serialize(payload);
    QString error;
    if (!writeFileAtomically(outputFile, QByteArray::fromStdString(json) + '\n', error)) {
        QMessageBox::critical(this,
                              QStringLiteral("Save library failed"),
                              QStringLiteral("Failed to write '%1': %2").arg(outputFile, error));
        return;
    }

    try {
        s7::SchemaLibraryDefinition registrationOnly;
        registrationOnly.name = library.name;
        registrationOnly.elements.push_back(element);
        s7::SchemaLibraryLoader::register_library(registrationOnly, s7::ElementRegistry::instance());
    } catch (const std::exception& ex) {
        appendLog(QString("[studio] library saved but registration skipped: %1").arg(QString::fromUtf8(ex.what())));
    }

    if (elementPickerPanel_) {
        elementPickerPanel_->refreshCatalog();
    }

    appendLog(QString("[studio] saved schema library element: %1").arg(typeName));
    statusBar()->showMessage(QString("Saved schema library: %1").arg(QFileInfo(outputFile).fileName()), 5000);
}

auto MainWindow::saveDocumentToPath(const QString& filePath) -> bool
{
    if (schemaTabs_ && !schemaTabs_->commitAll()) {
        QMessageBox::warning(this,QStringLiteral("Save failed"),QStringLiteral("A schema tab could not apply its edits. See the log."));
        return false;
    }
    if (!diagramEditor_ || !diagramEditor_->scene()) {
        QMessageBox::critical(this, QStringLiteral("Save failed"), QStringLiteral("Diagram scene is not available."));
        return false;
    }

    auto document = syncSchemaFromScene();

    const auto payload = document.toJson();
    const auto json = boost::json::serialize(payload);
    QString error;
    if (!writeFileAtomically(filePath, QByteArray::fromStdString(json) + '\n', error)) {
        QMessageBox::critical(this,
                              QStringLiteral("Save failed"),
                              QStringLiteral("Failed to write '%1': %2").arg(filePath, error));
        return false;
    }

    document_.schema() = document.runtimeSchema;
    markDocumentSaved();
    document_.setPath(QFileInfo(filePath).absoluteFilePath());
    document_.setSourceLabel(QFileInfo(filePath).fileName());
    refreshDocumentTitle();
    rememberRecentDiagram(filePath);
    appendLog(QString("[studio] saved diagram: %1").arg(QFileInfo(filePath).fileName()));
    statusBar()->showMessage(QString("Saved diagram: %1").arg(QFileInfo(filePath).fileName()), 5000);
    return true;
}

void MainWindow::fitDiagramToView()
{
    if (activeDiagramEditor()) {
        activeDiagramEditor()->fitPageInView();
    }
}

auto MainWindow::serializeScene() const -> diagram::DiagramDocument
{
    diagram::SerializationOptions options;
    options.schemaName = schemaDisplayName(document_.schema(), QStringLiteral("untitled"));
    options.dt = 1.0 / std::max(document_.frequencyHz(), 1e-12);
    const auto pageLayout = diagramEditor_->pageLayout();
    options.sheetOrientation = pageLayout.orientation;
    options.sheetWidthMm = pageLayout.widthMm;
    options.sheetHeightMm = pageLayout.heightMm;
    auto document = diagram::SceneSerializer{}.serialize(*diagramEditor_->scene(), options);
    // The plugins the elements come from, so a runtime (or Studio) can find them.
    auto& schema = document.runtimeSchema.as_object();
    if (auto requirements = pluginLoader_ ? pluginRequirements(schema, *pluginLoader_) : boost::json::array{}; requirements.empty()) {
        schema.erase("requires");
    } else {
        schema["requires"] = std::move(requirements);
    }
    return document_.complete(std::move(document));
}

auto MainWindow::syncSchemaFromScene() -> diagram::DiagramDocument
{
    if (schemaTabs_) schemaTabs_->commitAll();
    auto document = serializeScene();
    auto schema = document_.schema().is_object() ? document_.schema().as_object() : boost::json::object{{"name", "untitled"}};
    const auto& fromScene = document.runtimeSchema.as_object();
    schema["elements"] = fromScene.contains("elements") ? fromScene.at("elements") : boost::json::array{};
    schema["connections"] = fromScene.contains("connections") ? fromScene.at("connections") : boost::json::array{};
    if (const auto* requirements = fromScene.if_contains("requires")) {
        schema["requires"] = *requirements;
    } else {
        schema.erase("requires");
    }
    document_.schema() = schema;
    document.runtimeSchema = std::move(schema);
    return document;
}

void MainWindow::applySchemaParamsToScene()
{
    if (!diagramEditor_ || !diagramEditor_->scene() || !document_.schema().is_object()) {
        return;
    }
    const auto* elements = document_.schema().as_object().if_contains("elements");
    if (!elements || !elements->is_array()) {
        return;
    }
    for (const auto& value : elements->as_array()) {
        if (!value.is_object()) {
            continue;
        }
        const auto& object = value.as_object();
        const auto node = diagramEditor_->scene()->elementNode(json_utils::stringValue(object, "id"));
        const auto* params = object.if_contains("params");
        if (!node) continue;
        auto element = node->element();
        bool changed=false;
        if (params && params->is_object() && element.params!=params->as_object()) {
            element.params=params->as_object();
            changed=true;
        }
        if (const auto* nested=object.if_contains("schema"); nested && nested->is_object() && element.schema!=*nested) {
            element.schema=*nested;
            changed=true;
        }
        if (changed) node->setElement(element);
    }
    if (schemaTabs_) schemaTabs_->refresh();
}

auto MainWindow::prepareElementTypes(const boost::json::value& schema) -> ElementCheck
{
    if (!pluginLoader_ || !schema.is_object()) {
        return {};
    }
    std::vector<std::filesystem::path> buildTreePlugins;
    for (const auto& candidate : developmentPluginCandidates()) {
        buildTreePlugins.emplace_back(candidate);
    }
    const auto before = pluginLoader_->loaded_count();
    auto check = ensureElementTypes(schema.as_object(), *pluginLoader_, s7::ElementRegistry::instance(), buildTreePlugins);
    if (pluginLoader_->loaded_count() != before) {
        appendLog(QStringLiteral("[studio] plugins loaded: %1").arg(pluginLoader_->loaded_count()));
        if (elementPickerPanel_) {
            elementPickerPanel_->refreshCatalog();
        }
    }
    return check;
}

void MainWindow::reportElementTypes(const ElementCheck& check, const QString& sourceLabel)
{
    if (diagramEditor_ && diagramEditor_->scene()) {
        for (const auto& [id, problem] : check.elementProblems) {
            if (const auto node = diagramEditor_->scene()->elementNode(id)) {
                node->setProblem(problem);
            }
        }
    }
    loadWarnings_ = check.warnings;
    for (const auto& warning : check.warnings) {
        appendLog(QStringLiteral("[studio] %1").arg(warning));
    }
    for (const auto& error : check.errors) {
        appendLog(QStringLiteral("[studio] error: %1").arg(error));
    }
    refreshProblems();
    if (!check.errors.empty()) {
        // Missing plugins or element types: the affected elements are listed under Problems.
        statusBar()->showMessage(QStringLiteral("%1 uses element types that are not available; see Problems.").arg(sourceLabel), 8000);
        toolWindows_->show(problemsDock_);
    }
}

auto MainWindow::diagramProblem() const -> QString
{
    if (!problemsPanel_) {
        return {};
    }
    for (const auto& problem : problemsPanel_->problems()) {
        if (problem.severity == ui::Problem::Severity::Error && problem.blocksDiagram) {
            return problem.element.isEmpty() ? problem.message : QStringLiteral("%1: %2").arg(problem.element, problem.message);
        }
    }
    return {};
}

auto MainWindow::currentDocument() const -> boost::json::value
{
    return serializeScene().toJson();
}

void MainWindow::refreshPlacementLabels()
{
    if (!diagramEditor_ || !diagramEditor_->scene()) {
        return;
    }
    QMap<QString, QString> names;
    for (const auto& value : document_.runtimeNodes()) {
        if (value.is_object()) {
            const auto& node = value.as_object();
            names[QString::fromStdString(json_utils::stringValue(node, "node_uuid", ""))] =
                QString::fromStdString(json_utils::stringValue(node, "name", ""));
        }
    }
    if (headlessNodesPanel_) {
        for (const auto& known : headlessNodesPanel_->knownNodes()) {
            names[known.nodeUuid] = known.nodeName;
        }
    }
    if (const auto uuid = embeddedNodeUuidIfIdentified(); !uuid.isEmpty()) names[uuid] = QStringLiteral("this Studio");
    diagram::updatePlacementLabels(*diagramEditor_->scene(), names);
}

} // namespace s7studio
