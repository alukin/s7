// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
#include "analysis/pair_analysis.hpp"
#include "analysis/latest_worker.hpp"
namespace s7studio::analysis {
struct PairRequest { std::shared_ptr<const observation::LiveFrame> frame; PairSettings settings; std::uint64_t revision; };
struct PairWorker::State : LatestWorker<State, PairRequest, PairResult> {
    explicit State(PairKind value) : kind(value) {}
    const PairKind kind;
    std::uint64_t analyzedEpoch = 0;
    PairAnalyzer analyzer;
    PairResult process(const PairRequest& request, std::uint64_t epoch)
    {
        if (analyzedEpoch != epoch) { analyzer.reset(); analyzedEpoch = epoch; }
        PairResult result;
        try { result = analyzer.analyze(kind, *request.frame, request.settings, [&] { return cancelled(epoch); }); }
        catch (const std::exception& ex) { analyzer.reset(); result.message = QStringLiteral("Analysis error: %1").arg(QString::fromUtf8(ex.what())); }
        catch (...) { analyzer.reset(); result.message = "Unknown pair analysis error."; }
        result.kind = kind; result.runId = request.frame->runId; result.generation = request.frame->generation;
        result.frame = request.frame; result.revision = request.revision;
        return result;
    }
};

PairWorker::PairWorker(PairKind kind) : state_(std::make_shared<State>(kind)) { (void)analysisPool(); }
PairWorker::~PairWorker() { cancel(); }
void PairWorker::cancel() { state_->cancel(); }
bool PairWorker::busy() const { return state_->busy(); }
std::uint64_t PairWorker::replacedRequests() const { return state_->replaced(); }
std::optional<PairResult> PairWorker::takeResult() { return state_->take(); }
void PairWorker::submit(std::shared_ptr<const observation::LiveFrame> frame, PairSettings settings, std::uint64_t revision)
{
    if (frame) state_->submit({std::move(frame), std::move(settings), revision});
}
}
