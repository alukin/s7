// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission

#include "main_window.hpp"

#include "deployment_support.hpp"
#include "diagram/diagram_scene.hpp"
#include "diagram_editor.hpp"
#include "headless_nodes_panel.hpp"
#include "schema_tabs.hpp"
#include "studio_network_service.hpp"
#include "tool_windows.hpp"

#include <QAction>
#include <QInputDialog>
#include <QMessageBox>
#include <QStatusBar>

#include <s7/wire_format.hpp>

#include <algorithm>
#include <memory>
#include <utility>

namespace s7studio {

// Compare the serialized edit state as well as the session. A second open of
// the same file is a different document, and Save As changes relative paths.
auto MainWindow::documentGuard() const -> std::function<bool()>
{
    return [this, generation = documentGeneration_, path = document_.path(),
            keepActive = document_.keepSdrActiveForNextRun(), snapshot = currentDocument()] {
        return generation == documentGeneration_ && path == document_.path() &&
               keepActive == document_.keepSdrActiveForNextRun() && snapshot == currentDocument();
    };
}

auto MainWindow::startNetworkTask(ui::NetworkTaskRunner::Work work, std::function<void()> completed) -> bool
{
    if (networkTask_.busy()) {
        QMessageBox::information(this, QStringLiteral("Busy"), QStringLiteral("A network request is still running."));
        return false;
    }
    deployAction_->setEnabled(false);
    openDeployedAction_->setEnabled(false);
    try {
        return networkTask_.start(
            std::move(work),
            [this, completed = std::move(completed)] {
                deployAction_->setEnabled(true);
                openDeployedAction_->setEnabled(true);
                if (!shuttingDown_ && completed)
                    completed();
            },
            [this](const QString& error) {
                deployAction_->setEnabled(true);
                openDeployedAction_->setEnabled(true);
                if (!shuttingDown_)
                    appendLog(QStringLiteral("[network] request failed: %1").arg(error));
            });
    } catch (const std::exception& ex) {
        deployAction_->setEnabled(true);
        openDeployedAction_->setEnabled(true);
        appendLog(QStringLiteral("[network] cannot start request: %1").arg(QString::fromUtf8(ex.what())));
        return false;
    }
}

auto MainWindow::knownNodeAddresses() const -> QMap<QString, diagram::NodeAddress>
{
    QMap<QString, diagram::NodeAddress> known;
    if (headlessNodesPanel_) {
        for (const auto& node : headlessNodesPanel_->knownNodes()) {
            if (node.verified)
                known[node.nodeUuid] = diagram::NodeAddress{node.nodeName, node.endpoint, node.dataEndpoint, node.dataSecurity};
        }
    }
    return known;
}

QString MainWindow::embeddedNodeUuidIfIdentified()
{
    if (!headlessNodesPanel_ || !runner_) return {};
    const auto identity = headlessNodesPanel_->nodeTls();
    if (!identity.enabled) return {};
    try {
        runner_->setNodeIdentity(identity);
        return QString::fromStdString(runner_->embeddedNodeUuid());
    } catch (const std::exception& ex) {
        appendLog(QStringLiteral("[studio] this Studio's embedded node: %1").arg(QString::fromUtf8(ex.what())));
        return {};
    }
}

bool MainWindow::diagramIsPlaced() const
{
    if (!diagramEditor_ || !diagramEditor_->scene()) return false;
    const auto nodes = diagramEditor_->scene()->elementNodes();
    return std::ranges::any_of(nodes, [](const auto& node) { return !node->element().placement.empty(); });
}

auto MainWindow::embeddedRunPart(QString& problem) -> std::optional<EmbeddedRunPart>
{
    if (!headlessNodesPanel_) {
        problem = QStringLiteral("the Headless Nodes tool window is not available.");
        return std::nullopt;
    }
    const auto identity = headlessNodesPanel_->nodeTls();
    EmbeddedRunPart part;
    try {
        runner_->setNodeIdentity(identity);
        const auto embedded = runner_->embeddedNodeUuid();
        auto known = knownNodeAddresses();
        known[QString::fromStdString(embedded)] = diagram::NodeAddress{QStringLiteral("this Studio"), {}};
        auto deployment = diagram::deploymentDiagram(diagram::DiagramDocument::fromJson(currentDocument()), known);
        const auto placed = s7::deployment::placed_nodes(deployment);
        if (std::ranges::find(placed, embedded) == placed.end()) {
            problem = QStringLiteral("no element is placed on this Studio's embedded node. Deploy runs the diagram on its nodes; "
                                     "choose “this Studio” as an element's deployment node to run that part here.");
            return std::nullopt;
        }
        const auto errors = s7::deployment::plan_deployment(deployment);
        if (!errors.empty()) {
            problem = QString::fromStdString(errors.front());
            return std::nullopt;
        }
        for (const auto& pair : s7::deployment::explicit_boundaries(deployment)) {
            if (pair.producer.node_uuid == embedded) {
                problem = QStringLiteral("NetSink '%1' on this Studio has consumers on other nodes, but Studio's embedded node "
                                         "serves no streams; place the producing side on a headless node.")
                              .arg(QString::fromStdString(pair.producer.element));
                return std::nullopt;
            }
            if (std::ranges::any_of(pair.consumers, [&](const auto& end) { return end.node_uuid == embedded; }))
                part.received.push_back(pair);
        }
        if (!part.received.empty() && !identity.enabled) {
            problem = QStringLiteral("this Studio's NetSources need its node certificate: set the node cert and key files in the "
                                     "Headless Nodes tool window.");
            return std::nullopt;
        }
        part.schema = s7::deployment::extract_node_schema(deployment, embedded);
        // A NetSource here receives from a NetSink in this diagram, which Run checks is
        // deployed; one whose producer is outside the diagram cannot be checked.
        for (const auto& value : part.schema.at("elements").as_array()) {
            const auto& element = value.as_object();
            const auto type = std::string_view(element.at("type").as_string());
            if (type != "NetSource" && type != "NetFrameSource" && type != "NetArraySource") continue;
            const auto id = std::string_view(element.at("id").as_string());
            const bool paired = std::ranges::any_of(part.received, [&](const auto& pair) {
                return std::ranges::any_of(pair.consumers, [&](const auto& end) { return end.node_uuid == embedded && end.element == id; });
            });
            if (!paired) {
                problem = QStringLiteral("%1 '%2' on this Studio has no sink with its stream_id in this diagram; Run receives "
                                         "only from a producer placed in the diagram and already deployed.")
                              .arg(QString::fromUtf8(type.data(), qsizetype(type.size())),
                                   QString::fromUtf8(id.data(), qsizetype(id.size())));
                return std::nullopt;
            }
        }
        part.deployment.dataPeers = s7::deployment::producer_endpoints(deployment, embedded);
        part.deployment.pairedBoundaries = !part.received.empty();
        part.notes << QStringLiteral("Running the %1 element(s) placed on this Studio; the other nodes run their parts once deployed.")
                          .arg(part.schema.at("elements").as_array().size());
        part.diagram = std::move(deployment);
    } catch (const std::exception& ex) {
        problem = QString::fromUtf8(ex.what());
        return std::nullopt;
    }
    return part;
}

void MainWindow::checkProducersThenRun(EmbeddedRunPart part)
{
    if (part.received.empty()) {
        startLocalRun(std::move(part));
        return;
    }
    const auto tls = headlessNodesPanel_->clientTls();
    if (!tls.enabled) {
        runPanel_->append(QStringLiteral("Cannot start run: checking the producers needs the Studio certificate (Headless Nodes)."));
        toolWindows_->show(runDock_);
        return;
    }
    // Each NetSource here receives from a node that must already run the
    // pair's NetSink in its deployed diagram.
    struct Check {
        s7::deployment::RuntimeNode node;
        std::string sink;
        std::string stream;
    };
    std::vector<Check> checks;
    const auto nodes = s7::deployment::parse_runtime_nodes(part.diagram);
    for (const auto& pair : part.received) {
        const auto node = std::ranges::find(nodes, pair.producer.node_uuid, &s7::deployment::RuntimeNode::node_uuid);
        checks.push_back({node != nodes.end() ? *node : s7::deployment::RuntimeNode{pair.producer.node_uuid, {}, {}},
                          pair.producer.element, s7::wire::to_string(pair.stream_id)});
    }
    auto problems = std::make_shared<QStringList>();
    auto shared = std::make_shared<EmbeddedRunPart>(std::move(part));
    runPanel_->append(QStringLiteral("Checking the producers of this Studio's NetSources..."));
    toolWindows_->show(runDock_);
    startNetworkTask(
        [checks, service = networkService_, tls, problems](const std::atomic_bool& cancelled) {
            for (const auto& check : checks) {
                const auto where = QStringLiteral("NetSink '%1' on node %2").arg(QString::fromStdString(check.sink),
                                                                                QString::fromStdString(check.node.node_uuid).left(8));
                if (check.node.endpoint.empty()) {
                    problems->append(where + QStringLiteral(": the node is not known (Headless Nodes)."));
                    continue;
                }
                try {
                    const auto deployed = service->fetchDeployedDiagram(check.node, tls, cancelled);
                    bool runs = false;
                    if (deployed.found && deployed.diagram.is_object()) {
                        const auto& schema = s7::deployment::diagram_schema(deployed.diagram.as_object());
                        for (const auto& value : schema.at("elements").as_array()) {
                            const auto& element = value.as_object();
                            const auto* params = element.if_contains("params");
                            const auto* id = params && params->is_object() ? params->as_object().if_contains("stream_id") : nullptr;
                            const auto* placement = element.if_contains("node");
                            runs = runs || (element.at("id").as_string() == check.sink && id && id->is_string() &&
                                            s7::wire::to_string(s7::wire::parse_stream_id(std::string(id->as_string()))) == check.stream &&
                                            placement && placement->is_string() && placement->as_string() == check.node.node_uuid);
                        }
                    }
                    if (!runs) problems->append(where + QStringLiteral(" is not deployed: deploy the diagram first."));
                } catch (const std::exception& ex) {
                    if (cancelled.load()) throw;
                    problems->append(where + QStringLiteral(": ") + QString::fromUtf8(ex.what()));
                }
            }
        },
        [this, problems, shared, current = documentGuard()] {
            if (!current()) {
                appendLog(QStringLiteral("[run] Diagram or run settings changed during producer checks. Run again."));
                return;
            }
            if (!problems->isEmpty()) {
                for (const auto& problem : *problems) runPanel_->append(QStringLiteral("Cannot start run: ") + problem);
                toolWindows_->show(runDock_);
                return;
            }
            startLocalRun(std::move(*shared));
        });
}

void MainWindow::deployToNodes()
{
    if (schemaTabs_ && !schemaTabs_->commitAll()) {
        appendLog(QStringLiteral("[studio] Apply or undo the pending schema-tab edits before continuing."));
        return;
    }

    if (!diagramEditor_ || !diagramEditor_->scene() || !headlessNodesPanel_) {
        return;
    }
    refreshWireTypeLabels();
    if (const auto problem = diagramProblem(); !problem.isEmpty()) {
        statusBar()->showMessage(QStringLiteral("The diagram cannot be deployed: %1").arg(problem), 8000);
        toolWindows_->show(problemsDock_);
        return;
    }
    auto known = knownNodeAddresses();
    // Studio's embedded node takes part when elements are placed on it: it is
    // paired and planned, and runs its part with Run (ADR-030).
    s7::deployment::DeployOptions options;
    if (const auto identity = headlessNodesPanel_->nodeTls(); identity.enabled && !runner_->isRunning()) {
        try {
            runner_->setNodeIdentity(identity);
            const auto embedded = runner_->embeddedNodeUuid();
            known[QString::fromStdString(embedded)] = diagram::NodeAddress{QStringLiteral("this Studio"), {}};
            options.local_node = s7::deployment::DeployOptions::LocalNode{embedded, runner_->embeddedNodeInfo()};
        } catch (const std::exception& ex) {
            appendLog(QStringLiteral("[deploy] this Studio's embedded node is not available: %1").arg(QString::fromUtf8(ex.what())));
        }
    }
    boost::json::object deployment;
    try {
        deployment = diagram::deploymentDiagram(diagram::DiagramDocument::fromJson(currentDocument()), known);
        if (s7::deployment::placed_nodes(deployment).empty()) {
            QMessageBox::information(this, QStringLiteral("Deploy"),
                                     QStringLiteral("No element is placed on a node. Choose a node in each element's properties "
                                                    "(nodes come from the Headless Nodes tool window)."));
            return;
        }
    } catch (const std::exception& ex) {
        QMessageBox::warning(this, QStringLiteral("Deploy"), QStringLiteral("The diagram cannot be deployed: %1").arg(ex.what()));
        return;
    }
    const auto tls = headlessNodesPanel_->clientTls();
    if (!tls.enabled) {
        QMessageBox::warning(this, QStringLiteral("Deploy"),
                             QStringLiteral("Deployments need the Studio certificate: set CA, certificate and key in "
                                            "the Headless Nodes tool window."));
        return;
    }
    appendLog(QStringLiteral("[deploy] deploying to %1 node(s)...").arg(s7::deployment::placed_nodes(deployment).size()));
    deployPanel_->setRunning(QStringLiteral("Deploying to %1 node(s)...").arg(s7::deployment::placed_nodes(deployment).size()));
    toolWindows_->show(deployDock_);
    auto result = std::make_shared<s7::deployment::DeployResult>();
    startNetworkTask(
        [result, service = networkService_, plan = s7::deployment::DeploymentPlan(std::move(deployment)), tls, options](const std::atomic_bool& cancelled) {
            try {
                *result = service->deploy(plan, tls, cancelled, options);
            } catch (const std::exception& ex) {
                if (cancelled.load()) throw;
                result->errors.push_back(ex.what());
            }
        },
        [this, result, current = documentGuard()] {
            const auto& resultValue = *result;
            QStringList lines;
            for (const auto& node : resultValue.nodes) {
                lines << QStringLiteral("%1 %2: %3%4")
                             .arg(QString::fromStdString(node.node_uuid).left(8), QString::fromStdString(node.endpoint),
                                  QString::fromStdString(node.status),
                                  node.message.empty() ? QString() : QStringLiteral(" — ") + QString::fromStdString(node.message));
            }
            for (const auto& error : resultValue.errors) {
                appendLog(QStringLiteral("[deploy] error: %1").arg(QString::fromStdString(error)));
            }
            for (const auto& line : lines) {
                appendLog(QStringLiteral("[deploy] ") + line);
            }
            if (!current()) {
                appendLog(QStringLiteral("[deploy] Diagram changed during deployment. Placement left unchanged."));
            } else if (!resultValue.diagram.empty()) {
                // Keep the placement; streams are explicit boundary elements of the diagram.
                document_.setDeployment(resultValue.diagram.at("runtime_nodes").as_array());
                refreshPlacementLabels();
            }
            std::vector<ui::DeployPanel::NodeRow> rows;
            QMap<QString, QString> names;
            if (headlessNodesPanel_) {
                for (const auto& known : headlessNodesPanel_->knownNodes()) {
                    names[known.nodeUuid] = known.nodeName;
                }
            }
            for (const auto& node : resultValue.nodes) {
                const auto uuid = QString::fromStdString(node.node_uuid);
                rows.push_back({names.value(uuid, uuid.left(8)), QString::fromStdString(node.endpoint), QString::fromStdString(node.status),
                                QString::fromStdString(node.message)});
            }
            std::vector<QString> errors;
            for (const auto& error : resultValue.errors) {
                errors.push_back(QString::fromStdString(error));
            }
            if (resultValue.committed) {
                appendLog(QStringLiteral("[deploy] committed %1 revision %2")
                              .arg(QString::fromStdString(resultValue.deployment_id))
                              .arg(resultValue.revision));
                statusBar()->showMessage(
                    QStringLiteral("Deployed revision %1 to %2 node(s)").arg(resultValue.revision).arg(resultValue.nodes.size()), 8000);
                deployPanel_->setResult(QStringLiteral("Deployed revision %1 of %2 to %3 node(s).")
                                            .arg(resultValue.revision)
                                            .arg(QString::fromStdString(resultValue.deployment_id))
                                            .arg(resultValue.nodes.size()),
                                        true, rows, errors);
            } else {
                deployPanel_->setResult(QStringLiteral("Deployment failed: nothing was committed."), false, rows, errors);
                toolWindows_->show(deployDock_);
            }
        });
}

void MainWindow::openDeployedDiagram()
{
    if (!headlessNodesPanel_) {
        return;
    }
    auto nodes = headlessNodesPanel_->knownNodes();
    nodes.erase(std::remove_if(nodes.begin(), nodes.end(), [](const auto& node) { return !node.verified; }), nodes.end());
    if (nodes.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Open Deployed Diagram"),
                                 QStringLiteral("No verified node is known yet. Add a secure seed in the Headless Nodes tool window and refresh."));
        return;
    }
    QStringList labels;
    for (const auto& node : nodes) {
        labels << QStringLiteral("%1  %2  (%3)").arg(node.nodeName, node.endpoint, node.nodeUuid.left(8));
    }
    bool accepted = false;
    const auto chosen =
        QInputDialog::getItem(this, QStringLiteral("Open Deployed Diagram"), QStringLiteral("Node"), labels, 0, false, &accepted);
    if (!accepted) {
        return;
    }
    const auto node = nodes.at(static_cast<int>(labels.indexOf(chosen)));
    const auto tls = headlessNodesPanel_->clientTls();
    struct ConfigurationReply
    {
        ui::DeployedDiagram response;
        QString error;
    };
    auto reply = std::make_shared<ConfigurationReply>();
    startNetworkTask(
        [reply, node, tls, service = networkService_](const std::atomic_bool& cancelled) {
            try {
                reply->response = service->fetchDeployedDiagram(
                    s7::deployment::RuntimeNode{node.nodeUuid.toStdString(), {}, node.endpoint.toStdString()}, tls, cancelled);
            } catch (const std::exception& ex) {
                reply->error = QString::fromUtf8(ex.what());
            }
        },
        [this, node, reply, current = documentGuard()] {
            if (!current()) {
                appendLog(QStringLiteral("[network] Diagram changed while fetching the deployed diagram. Open it again."));
                return;
            }
            const auto& response = reply->response;
            const auto& error = reply->error;
            if (error.isEmpty() && !response.found) {
                QMessageBox::information(this, QStringLiteral("Open Deployed Diagram"),
                                         QStringLiteral("%1 has no deployed diagram: %2")
                                             .arg(node.nodeName, QString::fromStdString(response.message)));
                return;
            }
            if (!error.isEmpty()) {
                QMessageBox::warning(this, QStringLiteral("Open Deployed Diagram"), QStringLiteral("Request failed: %1").arg(error));
                return;
            }
            if (!confirmDocumentReplacement())
                return;
            try {
                if (!loadDiagramJson(response.diagram,
                                     QStringLiteral("deployed on %1, revision %2").arg(node.nodeName).arg(response.revision)))
                    return;
                document_.clearPath();
            } catch (const std::exception& ex) {
                QMessageBox::warning(this, QStringLiteral("Open Deployed Diagram"), QString::fromUtf8(ex.what()));
            }
        });
}

} // namespace s7studio
