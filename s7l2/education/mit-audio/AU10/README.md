# AU10 · Pitch shifting and time stretching

From a writable copy of this folder, open [the transform diagram](transform.s7diagram) in Studio, open **Playback and overlap-add**, and run the 0.25 s profile. The 48 kHz mono fixture contains a 1,500 Hz tone, a linear chirp from 650 toward 2,600 Hz, and two one-sample markers 20 ms apart. Silence around the signals gives both transforms room to start and finish. The left output uses linear playback resampling. The right uses overlapping short frames, called grains.

1. **Stretch.** The saved **Source advance** is 0.5 input samples per output sample. Both channels take twice as long to traverse the fixture. The marker separation increases to 40 ms. Count tone cycles in the scope. The left channel plays at 750 Hz. With **Grain pitch ratio** at 1, the right channel retains the 1,500 Hz tone.
2. **Shift.** Change **Grain pitch ratio** to 1.5, save a copy, reopen it and rerun. The right tone rises to 2,250 Hz while the marker separation stays at 40 ms. The left channel remains at 750 Hz. Set **Source advance** to 1 to hear the pitch change at the original duration.
3. **Inspect artifacts.** Restore the saved settings and zoom in on the isolated markers. A short frame can contain the same transient as its neighbor. The saved right output spreads an impulse across a 193-sample span. Change **Synthesis hop** from 192 to 64 samples and the span falls to 65. Try a hop of 160. Adjacent copies of the tone are now half a cycle apart and cancel at their equal-weight crossovers. Listen to the chirp as it passes through different phase relationships.

## How the graph reads each sample

Let n be the output index, s the source advance, p the grain pitch ratio, H the synthesis hop and L the output reference delay. The linear path reads the input at s(n−L). Noninteger positions use the two adjacent samples and linear interpolation. Its pitch ratio is s and its duration ratio is 1/s. Both WAV channels remain at 48 kHz.

A grain starting at output index gH reads from input position s(gH−L). Inside the grain, its input position advances by p per output sample. Each grain lasts 2H samples. Its triangular window rises from zero to one in the first H samples and falls back to zero during the next H. Two grains overlap at each tick and their weights sum to one. The graph uses the sample index modulo H to form the windows and compute each tap's current read position. It implements each read as an explicit causal delay into the incoming stream. No frame scheduler is required.

The saved L is 576 output samples (12 ms). It sets the mapping of the linear read position and the grain anchors. Individual granular arrivals also depend on the windows and source content. A changing-duration transform accumulates a lead or lag between its read head and the incoming samples. These profiles process finite recordings with an 8,192-sample history per tap. The compression experiment uses s = 1.25, H = 128 and L = 3,072 to keep all reads causal through the end of the run. Removing that lookahead allowance requires a future sample and faults the graph. These finite settings do not establish an indefinitely sustainable live transform.

## Measurements

| Source advance | Grain pitch | Hop | Marker spacing | Playback tone | Overlap-add tone |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 0.5 | 1 | 192 | 40 ms | 750 Hz | 1,500 Hz |
| 0.5 | 1.5 | 192 | 40 ms | 750 Hz | 2,250 Hz |
| 1 | 1.5 | 192 | 20 ms | 1,500 Hz | 2,250 Hz |
| 1.25 | 1 | 128 | 16 ms | 1,875 Hz | 1,500 Hz |

The [verifier](check_transform.py) independently resamples the input, constructs each whole triangular grain and adds its contributions into an output array. It checks all stereo samples through the final PCM rounding, tone periods, chirp zero crossings, and marker spacing and spread. The identity case checks both channels against the complete delayed input. Simulated duplex tests repeat the saved, pitch-edited and compression profiles at three capture chunk sizes.

To verify a Studio export after the 1.5 pitch edit, run the command below with the saved source advance, hop and delay. To run all profiles, pass the absolute path to the runtime executable instead.

```sh
python3 check_transform.py --check-output output.wav 1.5
```

This original S7 lab applies sample conversion and short-time analysis topics from MIT 6.341, Fall 2005, lectures 4–5, 10–11 and 21–22. [MIT lecture notes](https://ocw.mit.edu/courses/6-341-discrete-time-signal-processing-fall-2005/pages/lecture-notes/). The guide uses CC-BY-4.0. The diagram, fixture and verifier use GPL-3.0-or-later, Oleksiy Lukin and S7 contributors.
