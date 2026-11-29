# s7core test fixtures

| File | Generator | Reference | Used by |
| --- | --- | --- | --- |
| `filter_design_scipy.json` | `tools/gen_filter_fixtures.py` | SciPy 1.18.1 / NumPy 2.5.5: `iirfilter` and `bessel(norm='mag')` with `fs`, `output='sos'`, responses by `sosfreqz` | `s7core_filter_design_smoke` |

Fixtures are generated once and committed; the tests do not need the
generator's dependencies. Regenerate only when the designs or the reference
change, and record the reference versions here.
