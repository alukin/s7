// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission

#pragma once

#include <QPoint>
#include <QPointF>
#include <QString>

#include <memory>

namespace s7studio::diagram {

class DiagramScene;
class SignalWire;

// Presents actions for an existing wire and applies the selected scene edit.
void showWireContextMenu(DiagramScene& scene, SignalWire& wire, QPointF scenePos, QPoint screenPos);

// Whether `wire` runs between elements placed on different runtime nodes, the
// case for an explicit network boundary.
[[nodiscard]] bool crossesNodes(const DiagramScene& scene, const SignalWire& wire);

// "Insert Network Boundary": replaces a wire between elements on different
// nodes by an explicit boundary pair (S7_Architecture_Overview.md, "Explicit
// Network Boundaries"), as one undoable edit: a NetSink (NetArraySink for an
// array) on the driving element's node fed by the driver, and a NetSource
// (NetArraySource) with the same new stream_id on the consumer's node feeding
// the input. Both are typed with the driver's resolved type. A sink the driver
// already feeds, and that stream's source on the consumer's node, are reused.
// Returns the problem, or an empty string when the boundary was inserted.
[[nodiscard]] auto insertNetworkBoundary(DiagramScene& scene, const std::shared_ptr<SignalWire>& wire) -> QString;

} // namespace s7studio::diagram
