# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later

"""Steps the running graph and swaps in deployed ones (the C++ GraphHost and serving loop).

A deployed graph with a model-time step dt runs on a UTC grid: step n is due
at origin + n * dt, origin being its activation time. A node that falls behind
runs the missed steps at once. A graph without dt (and the startup graph) steps
at the node's step_rate_hz, or not at all when that is 0.

Steps run in a worker thread, so that a NetSink or NetSource may block (backpressure,
waiting for data) while the event loop keeps serving connections. A failed step (for
example a stream fault) stops stepping; RECOVER_STREAM resumes it. A replaced graph
releases its streams once its running step has finished, so the new graph continues them.
"""
import asyncio
from dataclasses import dataclass, field

from collections.abc import Mapping
from fractions import Fraction

from s7core.element import Element
from s7core.graph import Graph
from s7core.rate import rate_from_step_ns, schema_rate

from .clock import utc_now_ns
from .elements import NODE_ELEMENT_TYPES
from .net import attach_streams

BEHIND_REPORT_NS = 50_000_000
MAX_STEPS_PER_TURN = 1000  # then yield, so control requests are still served while catching up


@dataclass
class Staged:
    graph: Graph
    step_ns: int | None  # model-time step; None: untimed
    data_peers: list = field(default_factory=list)  # transport.DataPeer: producer nodes of its consumed streams


class Executor:
    """types: the element types graphs may use; streams: the node's stream table (None: no peers)."""

    def __init__(self, step_rate_hz: float = 0.0, log=print, *,
                 types: Mapping[str, type[Element]] = NODE_ELEMENT_TYPES, streams=None):
        self.step_rate_hz = step_rate_hz
        self.log = log
        self.types = types
        self.streams = streams
        self.graph: Graph | None = None
        self.step_ns: int | None = None
        self.origin_ns = 0
        self.lag_ns = 0
        self.max_lag_ns = 0
        self.stopped = False  # a step failed
        self.rebases = 0  # grid rebases after recoveries (skipped slots)
        self.pending: tuple[Staged, int] | None = None
        self._wake = asyncio.Event()
        self._watches: list[str] = []
        self._last_watch_ns = 0
        self.network = None  # transport.DataEndpoint, when the node has one
        self._retired: list[Graph] = []  # replaced graphs whose streams are released after their last step
        self._step_running = False

    # ---- DeploymentHost ---------------------------------------------------------

    def stage(self, node_schema: dict, step_ns: int | None, data_peers=()) -> Staged:
        """Compiles without running; raises SchemaError for a fragment that does not build or validate.

        The diagram's model-time step, exact in nanoseconds, seeds the rate of every element
        that pins none and must equal the rate of every element that pins one (GraphHost::stage);
        a deployed graph never carries the node's step rate."""
        rate = rate_from_step_ns(step_ns) if step_ns else schema_rate(node_schema)
        graph = self.build(node_schema, rate)
        if step_ns:
            graph.require_model_time_rate(rate)
        return Staged(graph, step_ns, list(data_peers))

    def build(self, schema: dict, rate: Fraction | None) -> Graph:
        """A graph of this node's element types, its stream ends on this node's stream table."""
        graph = Graph(schema, rate, types=self.types)
        attach_streams(graph, self.streams)
        return graph

    def activate(self, staged: Staged, activate_at_ns: int | None) -> None:
        """Runs the staged graph from activate_at_ns (the previous one runs until then), or at once."""
        self.pending = None
        if activate_at_ns is not None and activate_at_ns > utc_now_ns():
            self.pending = (staged, activate_at_ns)
            self.log(f"runtime.deployment.scheduled activate_at_ns={activate_at_ns}")
        else:
            # A commit that arrives late catches up on the grid of activate_at_ns.
            self._swap(staged, activate_at_ns if activate_at_ns is not None else utc_now_ns())
        self._wake.set()

    def execution_state(self) -> str:
        return "stepping" if self._period_ns() and not self.stopped else "not_stepping"

    def timing(self) -> dict:
        steps = self.graph.steps if self.graph else 0
        if self.graph and self.step_ns:
            return {"pacing": "grid", "period_ns": self.step_ns, "origin_utc_ns": self.origin_ns, "steps": steps,
                    "lag_ns": self.lag_ns, "max_lag_ns": self.max_lag_ns, "rebases": self.rebases}
        pacing = "rate" if self.graph and self.step_rate_hz > 0 else "none"
        return {"pacing": pacing, "step_rate_hz": self.step_rate_hz, "steps": steps}

    # ---- running ------------------------------------------------------------------

    def run_startup(self, graph: Graph) -> None:
        self._swap(Staged(graph, None), utc_now_ns())

    def watch(self, element_ids: list[str]) -> None:
        self._watches = element_ids

    def resume(self) -> None:
        """After RECOVER_STREAM: a stopped graph steps again, at the next slot of its grid; the
        slots missed while stopped are skipped, not caught up (RuntimeService::serve)."""
        if self.stopped:
            self.stopped = False
            self.log("runtime.execution.resumed")
            period = self._period_ns()
            if period and self.graph is not None:
                slot = max(0, -(-(utc_now_ns() - self.origin_ns) // period))   # the next slot due
                if slot > self.graph.steps:
                    skipped = slot - self.graph.steps
                    self.origin_ns += skipped * period   # step graph.steps lands on that slot
                    self.rebases += 1
                    self.log(f"runtime.execution.grid_rebased skipped_steps={skipped}")
        self._wake.set()

    def _swap(self, staged: Staged, origin_ns: int) -> None:
        if self.graph is not None:
            self._retired.append(self.graph)
            self._release_retired()
        self.graph, self.step_ns, self.origin_ns = staged.graph, staged.step_ns, origin_ns
        self.lag_ns = self.max_lag_ns = 0
        self.rebases = 0
        self.stopped = False
        self.log(f"runtime.graph.active name={staged.graph.name} elements={len(staged.graph.elements)} "
                 f"pacing={self.timing()['pacing']}")
        if self.network is not None:
            try:
                self.network.set_data_peers(staged.data_peers)
            except ValueError as error:
                self.log(f"runtime.transport.error={error}")

    def _release_retired(self) -> None:
        if not self._step_running:
            for graph in self._retired:
                graph.close()
            self._retired.clear()

    def _period_ns(self) -> int | None:
        if self.graph is None:
            return None
        if self.step_ns:
            return self.step_ns
        return round(1e9 / self.step_rate_hz) if self.step_rate_hz > 0 else None

    async def run(self) -> None:
        while True:
            now = utc_now_ns()
            if self.pending and now >= self.pending[1]:
                staged, at = self.pending
                self.pending = None
                self._swap(staged, at)
            period = self._period_ns()
            wait_ns = 500_000_000
            if period and not self.stopped:
                graph = self.graph
                if self.origin_ns + graph.steps * period <= now:
                    self._step_running = True
                    try:
                        await asyncio.to_thread(self._run_due, graph, now, period)
                    finally:
                        self._step_running = False
                        self._release_retired()
                if self.graph is graph:
                    wait_ns = min(wait_ns, max(0, self.origin_ns + graph.steps * period - utc_now_ns()))
                else:
                    wait_ns = 0
            if self.pending:
                wait_ns = min(wait_ns, max(0, self.pending[1] - utc_now_ns()))
            self._report_watches(now)
            self._wake.clear()
            try:
                await asyncio.wait_for(self._wake.wait(), wait_ns / 1e9)
            except asyncio.TimeoutError:
                pass

    def _run_due(self, graph: Graph, now: int, period: int) -> None:
        """Worker thread: the steps due by now (at most MAX_STEPS_PER_TURN), while this graph is active."""
        due = self.origin_ns + graph.steps * period
        ran = 0
        while due <= now and ran < MAX_STEPS_PER_TURN and self.graph is graph and not self.stopped:
            if not self._step(graph, now - due):
                break
            ran += 1
            due += period

    def _step(self, graph: Graph, lag_ns: int) -> bool:
        try:
            graph.step()
        except Exception as ex:
            self.stopped = True
            self.log(f"runtime.execution.stopped=error step={graph.steps} error={ex}")
            return False
        if self.step_ns:
            if lag_ns > self.step_ns and lag_ns > BEHIND_REPORT_NS and self.lag_ns <= BEHIND_REPORT_NS:
                self.log(f"runtime.execution.behind lag_ms={lag_ns / 1e6:.1f}")
            self.lag_ns = lag_ns
            self.max_lag_ns = max(self.max_lag_ns, lag_ns)
        return True

    def report_final_watches(self) -> None:
        """The watched outputs once more when the node stops (the last periodic line can be old)."""
        self._report_watches(utc_now_ns(), force=True)

    def _report_watches(self, now: int, force: bool = False) -> None:
        if not self._watches or self.graph is None or (not force and now - self._last_watch_ns < 1_000_000_000):
            return
        self._last_watch_ns = now
        values = " ".join(f"{e}={self.graph.sample(e):.6g}" for e in self._watches if e in self.graph.elements)
        if values:
            model_time = f" t={self.graph.steps * self.step_ns / 1e9:.6g}s" if self.step_ns else ""
            self.log(f"watch step={self.graph.steps}{model_time} {values}")
