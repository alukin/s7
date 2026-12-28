// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission

#include "diagram/wire_context_menu.hpp"

#include "diagram/diagram_geometry.hpp"
#include "diagram/diagram_scene.hpp"
#include "diagram/net_model.hpp"
#include "diagram/wire_removal_planner.hpp"
#include <s7/diagram_deployment.hpp>

#include <QGraphicsView>
#include <QInputDialog>
#include <QLineEdit>
#include <QLineF>
#include <QMenu>
#include <QMessageBox>

#include <algorithm>
#include <unordered_map>

namespace s7studio::diagram {

bool crossesNodes(const DiagramScene& scene, const SignalWire& wire)
{
    const auto driver = NetModel::driverOf(wire);
    const auto consumer = wire.downstream.isInput() ? wire.downstream.node.lock() : nullptr;
    const auto source = driver ? scene.elementNode(driver->element) : nullptr;
    return source && consumer && !source->element().placement.empty() && !consumer->element().placement.empty() &&
           source->element().placement != consumer->element().placement;
}

auto insertNetworkBoundary(DiagramScene& scene, const std::shared_ptr<SignalWire>& wire) -> QString
{
    if (!wire || !crossesNodes(scene, *wire)) {
        return QStringLiteral("The wire does not run between elements on different nodes.");
    }
    for (const auto& other : scene.signalWires()) {
        if (other->upstream.isJunction() && other->upstream.wire.lock() == wire) {
            return QStringLiteral("Other wires branch off this wire: insert the boundary on the wire into the input.");
        }
    }
    const auto driver = *NetModel::driverOf(*wire);
    const auto consumer = wire->downstream.node.lock();
    auto schema = NetModel(scene).schemaJson("network-boundary");
    if (const auto dt = scene.modelTimeStep(); dt > 0.0) schema["dt"] = dt;
    const auto plan = s7::deployment::insert_network_boundaries(
        schema, [&](const std::string& from, std::size_t output, const std::string& to, std::size_t input) {
            return from == driver.element && output == static_cast<std::size_t>(driver.port) &&
                   to == consumer->id() && input == static_cast<std::size_t>(wire->downstream.index);
        });
    if (!plan.errors.empty()) return QString::fromStdString(plan.errors.front());
    if (plan.added_connections.empty()) return QStringLiteral("The selected wire has no functional connection.");

    DiagramChange change = WireRemovalPlanner(scene.signalWires()).plan({}, {wire});
    const auto input = wire->downstream.port();
    const QPointF at = input ? input->scenePos() : consumer->scenePos();
    const auto& producerPlacement = scene.elementNode(driver.element)->element().placement;
    std::unordered_map<std::string, std::shared_ptr<ElementNode>> newNodes;
    for (const auto& value : schema.at("elements").as_array()) {
        const auto& element = value.as_object();
        auto id = std::string(element.at("id").as_string());
        if (std::ranges::find(plan.inserted, id) == plan.inserted.end()) continue;
        ElementNode::Element spec{std::move(id), std::string(element.at("type").as_string()),
                                  element.at("params").as_object(), nullptr,
                                  std::string(element.at("node").as_string()), {}};
        auto node = std::make_shared<ElementNode>(std::move(spec));
        const bool sink = node->element().placement == producerPlacement;
        node->setPos(snap(at + (sink ? QPointF(-16 * kGridStep, -4 * kGridStep) : QPointF(-8 * kGridStep, 0))));
        newNodes.emplace(node->id(), node);
        change.addedNodes.push_back(std::move(node));
    }
    const auto findNode = [&](const std::string& id) {
        const auto added = newNodes.find(id);
        return added != newNodes.end() ? added->second : scene.elementNode(id);
    };
    for (const auto& connection : plan.added_connections) {
        auto added = std::make_shared<SignalWire>();
        // Preserve the selected wire's branch point when feeding a new sink.
        added->upstream = connection.from_element == driver.element
            ? wire->upstream
            : WireEnd::onPort(findNode(connection.from_element), PortDirection::Output, static_cast<int>(connection.from_port));
        added->downstream = WireEnd::onPort(findNode(connection.to_element), PortDirection::Input,
                                           static_cast<int>(connection.to_port));
        change.addedWires.push_back(std::move(added));
    }
    scene.applyChange(change, QStringLiteral("Insert network boundary"));
    return {};
}

void showWireContextMenu(DiagramScene& scene, SignalWire& wire, const QPointF scenePos, const QPoint screenPos)
{
    const auto shared = scene.sharedWire(&wire);
    if (!shared) {
        return;
    }
    const auto route = wire.pointsAbsolute();
    QMenu menu;
    auto* add = menu.addAction(QStringLiteral("Add Bend Here"));
    QAction* remove = nullptr;
    int nearBend = -1;
    for (int index = 0; index < wire.userBends.size(); ++index) {
        if (QLineF(wire.userBends[index], scenePos).length() <= kWireHandleHit + 2.0) {
            nearBend = index;
        }
    }
    if (nearBend >= 0) {
        remove = menu.addAction(QStringLiteral("Remove Bend"));
    }
    QAction* reroute = nullptr;
    if (!wire.userBends.isEmpty()) {
        reroute = menu.addAction(QStringLiteral("Re-route (Remove Hand-Placed Bends)"));
    }
    menu.addSeparator();
    // A probe taps the net's driving output (the same output every wire of
    // this net shares), not this particular wire segment (doc/
    // S7_Numerical_Modeling_Test_Plan.md section 1.1: a probe reads an
    // element's output port, never a graph element of its own).
    const auto driver = NetModel::driverOf(wire);
    QAction* addProbeAction = nullptr;
    QAction* renameProbeAction = nullptr;
    QAction* removeProbeAction = nullptr;
    QString probeName;
    if (driver) {
        const auto probe = std::ranges::find_if(scene.probes(), [&](const auto& candidate) { return candidate.point == *driver; });
        const bool hasProbe = probe != scene.probes().end();
        if (hasProbe) {
            probeName = probe->name;
        }
        addProbeAction = hasProbe ? nullptr : menu.addAction(QStringLiteral("Add Probe Here"));
        renameProbeAction = hasProbe ? menu.addAction(QStringLiteral("Rename Probe...")) : nullptr;
        removeProbeAction = hasProbe ? menu.addAction(QStringLiteral("Remove Probe")) : nullptr;
    }
    auto* instrument = driver ? menu.addAction(QStringLiteral("Connect Signal Statistics")) : nullptr;
    QAction* boundary = nullptr;
    if (crossesNodes(scene, wire)) {
        menu.addSeparator();
        boundary = menu.addAction(QStringLiteral("Insert Network Boundary"));
    }
    menu.addSeparator();
    auto* erase = menu.addAction(QStringLiteral("Delete Wire"));
    const auto* chosen = menu.exec(screenPos);
    if (chosen == add) {
        const QPointF point = nearestOnRoute(scenePos, route);
        int segment = 0;
        for (int index = 0; index + 1 < route.size(); ++index) {
            if (onSegment(point, route[index], route[index + 1])) {
                segment = index;
                break;
            }
        }
        auto bends = wire.userBends;
        bends.insert(bendsBefore(route, bends, segment + 1), point);
        scene.setUserBends(shared, bends);
    } else if (remove && chosen == remove) {
        auto bends = wire.userBends;
        bends.removeAt(nearBend);
        scene.setUserBends(shared, bends);
    } else if (reroute && chosen == reroute) {
        scene.setUserBends(shared, {});
    } else if (instrument && chosen == instrument) {
        const auto at = nearestOnRoute(scenePos, route);
        auto id = std::string("signal_statistics");
        for (int suffix = 2; scene.elementNode(id); ++suffix) id = "signal_statistics_" + std::to_string(suffix);
        auto meter = std::make_shared<ElementNode>(ElementNode::Element{std::move(id), "SignalStatistics", {}, nullptr,
                                                                       {}, QStringLiteral("Signal Statistics")});
        meter->setPos(snap(at + QPointF(4 * kGridStep, -4 * kGridStep)));
        auto branch = std::make_shared<SignalWire>();
        branch->upstream = WireEnd::onWire(shared, at);
        branch->downstream = WireEnd::onPort(meter, PortDirection::Input, 0);
        DiagramChange change;
        change.addedNodes.push_back(std::move(meter));
        change.addedWires.push_back(std::move(branch));
        scene.applyChange(change, QStringLiteral("Connect Signal Statistics"));
    } else if (addProbeAction && chosen == addProbeAction) {
        scene.addProbe(*driver, QStringLiteral("%1_%2").arg(QString::fromStdString(driver->element)).arg(driver->port));
    } else if (renameProbeAction && chosen == renameProbeAction) {
        // Same dialog and rule as Recorded Signals > Rename...: an empty name is ignored.
        auto* parent = scene.views().isEmpty() ? nullptr : scene.views().front();
        bool accepted = false;
        const auto name = QInputDialog::getText(parent, QStringLiteral("Rename Probe"), QStringLiteral("Name"),
                                                QLineEdit::Normal, probeName, &accepted);
        if (accepted && !name.isEmpty() && !scene.renameProbe(*driver, name)) {
            QMessageBox::warning(parent, QStringLiteral("Rename Probe"),
                                 QStringLiteral("A probe named \u201C%1\u201D already exists.").arg(name));
        }
    } else if (removeProbeAction && chosen == removeProbeAction) {
        scene.removeProbe(*driver);
    } else if (boundary && chosen == boundary) {
        if (const auto problem = insertNetworkBoundary(scene, shared); !problem.isEmpty()) {
            Q_EMIT scene.statusMessage(problem);
        }
    } else if (chosen == erase) {
        scene.deleteWire(shared);
    }
}

} // namespace s7studio::diagram
