// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission

#include "document_session.hpp"

int main()
{
    s7studio::DocumentSession session;
    const auto plant = s7studio::diagram::DiagramDocument::fromJson(boost::json::object{{"name", "plant"}, {"dt", 0.004}});
    session.openDiagram(plant, QStringLiteral("plant.json"));
    if (session.path() != QString{} || session.runtimeSeconds() != 60.0 || !session.clearScopesBeforeRun() ||
        session.frequencyHz() != 250.0) return 1;

    s7studio::diagram::DiagramDocument diagram;
    diagram.runtimeSchema = boost::json::object{{"name", "network"}};
    diagram.description = QStringLiteral("A deployed model");
    diagram.runConfiguration = {{"runtime_seconds", 12.5}, {"clear_scope_traces", false}};
    diagram.dt = 0.002;
    diagram.runtimeNodes = {boost::json::object{{"node_uuid", "node-a"}}};
    session.openDiagram(diagram, QStringLiteral("network.s7diagram"));
    if (session.description() != diagram.description || session.runtimeSeconds() != 12.5 ||
        session.clearScopesBeforeRun() || session.frequencyHz() != 500.0) return 2;
    if (session.complete({}).runtimeNodes != diagram.runtimeNodes) return 3;

    const auto savePoint = boost::json::object{{"revision", 1}};
    session.markSaved(savePoint);
    if (session.modified(savePoint) || !session.modified(boost::json::object{{"revision", 2}})) return 4;
    auto replacement = session;
    replacement.openDiagram(s7studio::diagram::DiagramDocument::fromJson(boost::json::object{{"name", "another"}}), {});
    if (replacement.frequencyHz() != 1000.0 || replacement.runtimeSeconds() != 60.0 ||
        !replacement.runtimeNodes().empty() || replacement.modified(savePoint)) return 8;
    session.setDeployment({boost::json::object{{"node_uuid", "node-b"}}});
    if (session.complete({}).runtimeNodes == diagram.runtimeNodes) return 5;
    const auto savedRunConfiguration = session.complete({}).runConfiguration;
    session.setKeepSdrActiveForNextRun(true);
    if (!session.keepSdrActiveForNextRun() || session.complete({}).runConfiguration != savedRunConfiguration) return 6;
    session.reset();
    if (!session.path().isEmpty() || !session.runtimeNodes().empty() ||
        session.runtimeSeconds() != 60.0 || !session.clearScopesBeforeRun() || session.keepSdrActiveForNextRun()) return 7;
    return 0;
}
