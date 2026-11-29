// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission

#include "diagram/wire_context_menu.hpp"

#include "diagram/diagram_geometry.hpp"
#include "diagram/diagram_scene.hpp"
#include "diagram/net_model.hpp"
#include "diagram/wire_removal_planner.hpp"
#include "wire_type_labels.hpp"

#include <s7/wire_format.hpp>

#include <QGraphicsView>
#include <QInputDialog>
#include <QLineEdit>
#include <QLineF>
#include <QMenu>
#include <QMessageBox>

#include <algorithm>

namespace s7studio::diagram {

namespace {

auto isBoundaryType(const std::string& type, bool sink) -> bool
{
    return sink ? (type == "NetSink" || type == "NetArraySink") : (type == "NetSource" || type == "NetArraySource");
}

auto uniqueId(const DiagramScene& scene, const std::string& base) -> std::string
{
    if (!scene.elementNode(base)) return base;
    for (int n = 2;; ++n) {
        auto id = base + "_" + std::to_string(n);
        if (!scene.elementNode(id)) return id;
    }
}

} // namespace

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
    const auto producer = scene.elementNode(driver.element);
    const auto consumer = wire->downstream.node.lock();
    const auto producerNode = producer->element().placement;
    const auto consumerNode = consumer->element().placement;

    // The driver's resolved type, e.g. "F64" or "F32[4,2]".
    QString typeError;
    QString type;
    for (const auto& label : updateWireTypeLabels(scene, &typeError)) {
        if (label.element.toStdString() == driver.element && label.port == driver.port) type = label.type;
    }
    if (type.isEmpty() || type == QStringLiteral("?")) {
        return QStringLiteral("The type of %1:%2 is not known%3").arg(QString::fromStdString(driver.element)).arg(driver.port)
            .arg(typeError.isEmpty() ? QStringLiteral(".") : QStringLiteral(": ") + typeError);
    }
    if (type.startsWith(QStringLiteral("MJPEG"))) {
        return QStringLiteral("MJPEG frames have no network boundary element.");
    }
    boost::json::object params;
    const auto bracket = type.indexOf(QLatin1Char('['));
    const bool array = bracket >= 0;
    params["type"] = type.left(array ? bracket : type.size()).toStdString();
    if (array) {
        boost::json::array shape;
        for (const auto& extent : type.mid(bracket + 1).chopped(1).split(QLatin1Char(','))) shape.emplace_back(extent.toLongLong());
        params["shape"] = std::move(shape);
    }

    // A sink this driver already feeds keeps its stream; so does that stream's source on the consumer's node.
    std::shared_ptr<ElementNode> sink;
    std::shared_ptr<ElementNode> source;
    for (const auto& other : scene.signalWires()) {
        const auto target = other->downstream.isInput() ? other->downstream.node.lock() : nullptr;
        const auto otherDriver = NetModel::driverOf(*other);
        if (target && otherDriver && *otherDriver == driver && isBoundaryType(target->element().type, true) &&
            target->element().placement == producerNode) {
            sink = target;
        }
    }
    std::string streamId = s7::wire::to_string(s7::wire::random_stream_id());
    if (sink) {
        if (const auto* id = sink->element().params.if_contains("stream_id"); id && id->is_string()) streamId = std::string(id->as_string());
        for (const auto& node : scene.elementNodes()) {
            const auto* id = node->element().params.if_contains("stream_id");
            if (isBoundaryType(node->element().type, false) && node->element().placement == consumerNode && id && id->is_string() &&
                std::string(id->as_string()) == streamId) {
                source = node;
            }
        }
    }
    params["stream_id"] = streamId;

    DiagramChange change = WireRemovalPlanner(scene.signalWires()).plan({}, {wire});
    const auto input = wire->downstream.port();
    const QPointF at = input ? input->scenePos() : consumer->scenePos();
    const auto base = driver.element + (driver.port == 0 ? std::string{} : "_" + std::to_string(driver.port));
    if (!sink) {
        ElementNode::Element element{uniqueId(scene, base + "_send"), array ? "NetArraySink" : "NetSink", params, nullptr, producerNode, {}};
        sink = std::make_shared<ElementNode>(std::move(element));
        sink->setPos(snap(at + QPointF(-16 * kGridStep, -4 * kGridStep)));
        change.addedNodes.push_back(sink);
        auto feed = std::make_shared<SignalWire>();
        feed->upstream = wire->upstream;
        feed->downstream = WireEnd::onPort(sink, PortDirection::Input, 0);
        change.addedWires.push_back(std::move(feed));
    }
    if (!source) {
        ElementNode::Element element{uniqueId(scene, base + "_receive"), array ? "NetArraySource" : "NetSource", params, nullptr, consumerNode, {}};
        source = std::make_shared<ElementNode>(std::move(element));
        source->setPos(snap(at + QPointF(-8 * kGridStep, 0)));
        change.addedNodes.push_back(source);
    }
    auto deliver = std::make_shared<SignalWire>();
    deliver->upstream = WireEnd::onPort(source, PortDirection::Output, 0);
    deliver->downstream = WireEnd::onPort(consumer, PortDirection::Input, wire->downstream.index);
    change.addedWires.push_back(std::move(deliver));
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
