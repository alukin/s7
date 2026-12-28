# Parameter sweep experiments in Studio

Each sweep diagram includes its probes and saved parameter ranges or lists. The blue
card shows the target properties, values, and run count. Open the diagram
and click **Run Sweep** in the toolbar, then review the duration, sampling
rate and parameter values. **Time traces** shows samples from
the current run as they arrive. **2D response** and **3D response** use
completed runs for their estimates. Save a completed result with **Save Results…**
and reopen it using **File → Open Sweep Results…**.

The equivalent commands below run from `s7l2/` and write `.s7sweep` files for
the same viewer.

```bash
runtime=./build/s7runtime/s7runtime
output=$(mktemp -d)
```

Use **Time traces** for overlays, **2D response** for an estimate against
one parameter, or **3D response** for estimates over two numeric parameters.
Choose the signal, time range and, for responses, the estimator. **Slice…**
holds other parameters fixed. The 3D tab also offers wireframe and heatmap
views. Single-estimator curves mark the minimum in red and surfaces select
its cell. Use **Group by** to compare settings of another parameter in one plot.

## 1. RC discharge from several initial voltages

Open the [RC sweep diagram](rc.s7diagram). In **Time traces**, select
**voltage**. The same linear decay should scale with the initial voltage.

```bash
"$runtime" simulate --schema examples/sweeps/rc.s7diagram --steps 2000 \
  --sweep 'state:initial_value=[0.5,1,2]' --sweep-file "$output/rc.s7sweep"
```

## 2. Oscillator with an external offset

Open the [oscillator sweep diagram](oscillator.s7diagram). In **Time traces**,
compare **state_1** for negative, zero, and positive input offsets. **state_2**
shows the other integrator output.

```bash
"$runtime" simulate --schema examples/sweeps/oscillator.s7diagram --steps 4000 \
  --sweep 'constant_1:value=[-0.5,0,0.5]' --sweep-file "$output/oscillator.s7sweep"
```

## 3. RLC current versus input level

Open the [RLC sweep diagram](rlc.s7diagram). **Current statistics** is attached
to the current wire. Open it from **Observers** during a regular run to see its
peak magnitude and RMS. A sweep saves its readings for all eight voltages.
In **2D response**, select **Applied voltage** as X. Use **Add curve…** to
select **Current statistics · Peak magnitude** and **Current statistics ·
RMS** and compare their dependencies on the same axes.

```bash
"$runtime" simulate --schema examples/sweeps/rlc.s7diagram --steps 3000 \
  --diagram-sweep --sweep-file "$output/rlc.s7sweep"
```

## 4. Nonlinear pendulum with different starting angles

Open the [pendulum sweep diagram](pendulum.s7diagram). In **Time traces**,
compare the peaks and timing of **theta** at the same timestep.

```bash
"$runtime" simulate --schema examples/sweeps/pendulum.s7diagram --steps 6000 \
  --sweep 'theta:initial_value=[0.25,0.75,1.5]' --sweep-file "$output/pendulum.s7sweep"
```

## 5. First-order plant PID gain surface

Open the [first-order PID sweep diagram](first-order-pid.s7diagram). In
**3D response**, select **output**, **RMSE**, and **reference**. Set the
interval to **6.001–12 s**, X to **controller:kp**, and Y to **controller:ki**.
The nine cells compare tracking error after the load step.

```bash
"$runtime" simulate --schema examples/sweeps/first-order-pid.s7diagram --steps 12000 \
  --sweep 'controller:kp=[0.6,1.2,1.8]' --sweep 'controller:ki=[1,2,3]' \
  --sweep-file "$output/first-order-pid.s7sweep"
```

## 6. DC motor PID at several opposing loads

Open the [DC motor sweep diagram](dc-motor.s7diagram). In **2D response**,
select **current_A**, **Peak magnitude**, and **load:final_value** as X.
Set the interval to **6.001–12 s**. The current is in A and the load in N m.

```bash
"$runtime" simulate --schema examples/sweeps/dc-motor.s7diagram --steps 12000 \
  --sweep 'load:final_value=[0.05,0.1,0.15]' --sweep-file "$output/dc-motor.s7sweep"
```

## 7. One oscillator at three sampling rates

Open [the sampling-rate sweep](oscillator-rate.s7diagram). It runs a 1 Hz sine
at 10, 20 and 40 Hz with two amplitudes. With **Duration (s)** set to 2,
the three rates produce 20, 40 and 80 samples per amplitude. The time traces
use each run's elapsed model time. In **2D response**, use **Sampling rate
(Hz)** as X and group by amplitude. The logarithmic rate view shows
`log₁₀` of the rate in Hz.

```bash
"$runtime" simulate --schema examples/sweeps/oscillator-rate.s7diagram \
  --diagram-sweep --duration 2 --sweep-file "$output/oscillator-rate.s7sweep"
"$runtime" simulate --schema examples/sweeps/oscillator-rate.s7diagram \
  --diagram-sweep --steps 20
```

The fixed-count command produces 20 samples per run. Its run durations
are 2, 1 and 0.5 seconds at the three rates. For command-line rate grids
use `--rates '[10,20,40]'`, `--rates '{"start":10,"stop":40,"factor":2}'`
or an exact fraction such as `"30000/1001"` in the list.

The six parameter sweep examples can be regenerated with
`python3 tools/generate_sweep_examples.py`. For exchange with MATLAB or
other tools, omit `--sweep-file` and redirect stdout to CSV.
`tools/analyze_sweep.py` summarizes that CSV and can compare against a
separate reference CSV with a `time_s` column and matching sample times.

## Change a parameter during one run

Open [the live gain ramp](live-gain-ramp.s7diagram), choose ordinary **Run**,
and open **gain_scope**. A constant `0.1` drives an Euler integrator initialized
to `0.6`. Its output is the gain ramp and feeds one input of `Multiply`. A
constant signal `2` feeds the other input, so the Scope shows the ramp and
twice its value. The same ramp can feed the `kp` port of a PID controller.
This experiment keeps the model's state across the ramp. The sweep examples
above restart the model for each fixed setting.

The [parameter modulation gallery](../modulation/README.md) includes live
PID gain, time constant, oscillator frequency, PWM duty, and damping examples.
