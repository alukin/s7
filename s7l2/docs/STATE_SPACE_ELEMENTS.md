# StateSpace and KalmanFilter

Linear state-space elements in `s7core` (added 2026-11-30), F64, with their
matrices as parameters written as arrays of rows. Both follow published
definitions.

## StateSpace

The discrete-time linear model

    x[n+1] = A x[n] + B u[n],   y[n] = C x[n] + D u[n],   x[0] = initial_state,

the form of `scipy.signal.dlsim` and `scipy.signal.dlti`
(https://docs.scipy.org/doc/scipy/reference/generated/scipy.signal.dlsim.html).

- **Ports:** one scalar input per column of B, named by `input_names`, and one
  scalar output per row of C, named by `output_names`.
- **Feedthrough:** with D = 0 (the default) the element is causal memory, like
  `Delay`. It publishes y[0] = C x[0] first, each step stages y[n+1] = C x[n+1],
  and it can close a feedback loop. With any nonzero entry in D it has direct
  feedthrough, and a loop through it needs causal memory elsewhere.
- **Discrete time:** the matrices belong to one sample period. Discretize a
  continuous plant before entering it, for example exactly with
  `scipy.signal.cont2discrete` (zero-order hold). `design_rate_hz`, when given,
  refuses a run at another rate.
- **Limits:** 1 to 32 states, 1 to 16 inputs and outputs. Shapes are checked
  when the element is created; a non-finite input or state is an execution error.
- **ADR-029:** the state is not the published output, so a retry after a
  fault is reported as inexact.

## KalmanFilter

The linear Kalman filter for

    x[n+1] = A x[n] + w[n],   z[n] = H x[n] + v[n],   w ~ (0, Q),   v ~ (0, R),

with the prior x[0] ~ (initial_state, initial_covariance), as in G. Welch and
G. Bishop, *An Introduction to the Kalman Filter*, UNC-Chapel Hill TR 95-041
(https://techreports.cs.unc.edu/papers/95-041.pdf), Tables 1-1 and 1-2.

At step n, with measurement z[n] and the prior (x⁻, P⁻):

    S = H P⁻ Hᵀ + R,   K = P⁻ Hᵀ S⁻¹,   x̂ = x⁻ + K (z − H x⁻),
    P = (I − K H) P⁻ (I − K H)ᵀ + K R Kᵀ          (Joseph form)

It outputs x̂[n] and the variances diag P[n], then predicts the next prior:
x⁻ = A x̂, P⁻ = A P Aᵀ + Q.

- **Joseph form:** keeps P symmetric and positive semidefinite under rounding,
  and is valid for any gain. The shorter (I − K H) P⁻ is algebraically equal
  only for the optimal gain. filterpy's `KalmanFilter.update` uses the same
  form.
- **Ports:** one input per row of H (`measurement_names`). `output_names`
  lists the n estimates, then the n variances; the default fits one state:
  `["estimate", "variance"]`.
- **Not included:** a known control input. Add it to the model by augmenting
  the state, or subtract its effect from the measurement.
- **Checks:** Q, R and the initial covariance must be symmetric with a
  non-negative diagonal. A singular S is an execution error.

## Tests

`s7core_sampling_state_space_smoke` compares both elements, sample by sample,
with fixtures written by `tools/gen_element_reference_fixtures.py` from
independent implementations:
- **StateSpace** against `scipy.signal.dlsim`: two systems, one with D ≠ 0;
  agreement within 1e-12.
- **KalmanFilter** against filterpy's `KalmanFilter`: update, then predict.
  The cases are a scalar random walk at two noise ratios and a two-state
  constant-velocity target; relative agreement within 1e-10.
- **Feedthrough and failures:** a feedback loop through a D = 0 StateSpace
  is valid and runs; a loop through one with D ≠ 0 is refused; a non-square A
  is refused; a singular innovation covariance faults.
