// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission

#include "document_session.hpp"

#include <utility>

namespace s7studio {

DocumentSession::DocumentSession()
    : schema_(boost::json::object{{"name", "untitled"}, {"elements", boost::json::array{}}, {"connections", boost::json::array{}}})
{
}

void DocumentSession::openDiagram(const diagram::DiagramDocument& document, QString sourceLabel)
{
    reset();
    schema_ = document.runtimeSchema;
    description_ = document.description;
    sourceLabel_ = std::move(sourceLabel);
    runtimeNodes_ = document.runtimeNodes;
    if (const auto* seconds = document.runConfiguration.if_contains("runtime_seconds"))
        runtimeSeconds_ = seconds->to_number<double>();
    if (const auto* sweep = document.runConfiguration.if_contains("sweep"))
        sweepParameters_ = sweep->as_array();
    if (const auto* rates = document.runConfiguration.if_contains("sweep_rates"))
        sweepRates_ = *rates;
    if (const auto* clear = document.runConfiguration.if_contains("clear_scope_traces"))
        clearScopesBeforeRun_ = clear->as_bool();
    const auto* overflow = document.runConfiguration.if_contains("recording_overflow");
    recordingMayDrop_ = overflow && overflow->is_string() && overflow->as_string() == "drop";
    if (document.dt > 0.0)
        frequencyHz_ = 1.0 / document.dt;
}

void DocumentSession::reset()
{
    *this = DocumentSession{};
}

void DocumentSession::setDeployment(boost::json::array runtimeNodes)
{
    runtimeNodes_ = std::move(runtimeNodes);
}

void DocumentSession::markSaved(boost::json::value document)
{
    savedDocument_ = std::move(document);
    hasSavedDocument_ = true;
}

bool DocumentSession::modified(const boost::json::value& current) const { return hasSavedDocument_ && current != savedDocument_; }

auto DocumentSession::complete(diagram::DiagramDocument document) const -> diagram::DiagramDocument
{
    document.description = description_;
    document.runConfiguration = {{"runtime_seconds", runtimeSeconds_}, {"clear_scope_traces", clearScopesBeforeRun_}};
    if (!sweepParameters_.empty()) document.runConfiguration["sweep"] = sweepParameters_;
    if (!sweepRates_.is_null()) document.runConfiguration["sweep_rates"] = sweepRates_;
    // Written only when chosen, so existing documents keep their bytes.
    if (recordingMayDrop_) document.runConfiguration["recording_overflow"] = "drop";
    document.runtimeNodes = runtimeNodes_;
    return document;
}

} // namespace s7studio
