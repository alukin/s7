// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission

#include "model_run_controller.hpp"

#include <utility>
#include <limits>
#include <stdexcept>
#include <s7/rate.hpp>

namespace s7studio::ui {

long ModelRunController::computeTicks(int hours, int minutes, int seconds, double dt)
{
    if (hours < 0 || minutes < 0 || seconds < 0)
        throw std::invalid_argument("Run duration components must be nonnegative.");
    return computeTicks(3600.0 * hours + 60.0 * minutes + seconds, dt);
}

long ModelRunController::computeTicks(double runtimeSeconds, double dt)
{
    if (runtimeSeconds == -1) return -1;
    const auto ticks = s7::Rate::from_seconds(dt).complete_steps(runtimeSeconds);
    if (ticks > static_cast<std::uint64_t>(std::numeric_limits<long>::max()))
        throw std::overflow_error("Run duration exceeds the supported step count.");
    return static_cast<long>(ticks);
}

ModelRunController::ModelRunController(s7studio::ISchemaRunner* runner)
    : runner_(runner)
{
}

void ModelRunController::run(const boost::json::value& runtimeJson,
                             const double dt,
                             const RunDuration& duration,
                             std::vector<RunProbe> probes) const
{
    if (!runner_) {
        return;
    }

    const long ticks = computeTicks(duration.hours, duration.minutes, duration.seconds, dt);
    const double seconds = 3600.0 * duration.hours + 60.0 * duration.minutes + duration.seconds;
    runner_->run(runtimeJson, dt, ticks, std::move(probes), seconds);
}

void ModelRunController::run(const boost::json::value& runtimeJson,
                             const double dt,
                             const RunExecutionConfig& config,
                             std::vector<RunProbe> probes) const
{
    if (!runner_) {
        return;
    }

    const auto ticks = computeTicks(config.runtimeSeconds, dt);
    runner_->run(runtimeJson, dt, ticks, std::move(probes), ticks < 0 ? std::nullopt : std::optional{config.runtimeSeconds});
}

void ModelRunController::pause() const
{
    if (runner_) {
        runner_->pause();
    }
}

void ModelRunController::resume() const
{
    if (runner_) {
        runner_->resume();
    }
}

void ModelRunController::stop() const
{
    if (runner_) {
        runner_->stop();
    }
}

void ModelRunController::reset() const
{
    if (runner_) {
        runner_->reset();
    }
}

auto ModelRunController::actionState() const -> RunActionState
{
    RunActionState state;
    if (!runner_) {
        return state;
    }

    const auto lifecycle = runner_->state();
    state.runEnabled = !runIsActive(lifecycle);
    state.pauseEnabled = lifecycle == RunState::Running && runner_->canPause();
    state.resumeEnabled = lifecycle == RunState::Paused;
    state.stopEnabled = lifecycle == RunState::Running || lifecycle == RunState::Pausing
        || lifecycle == RunState::Paused;
    state.resetEnabled = lifecycle != RunState::Preparing && lifecycle != RunState::Prepared;
    return state;
}

} // namespace s7studio::ui
