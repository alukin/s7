# AU04 · Echo and feedback delay

A single positive impulse enters a 480-sample delay at 48 kHz. The dry signal and the delayed signal both reach the output at unity gain. The **Feedback** gain controls how much of each echo returns to the delay input. The delay starts with zero history.

From the s7l2 directory, open the saved diagram with the fixture directory as the working directory.

```sh
(cd education/mit-audio/AU04 && ../../../build-release/s7studio/s7studio echo.s7diagram)
```

1. Open **Echo response** and run with the saved settings. The WAV contains 1,920 stereo frames. Frame 0 is the dry impulse. Each trip through the delay takes 10 ms.
2. Predict the peaks before inspecting the scope. With feedback at 0.5, the first echo is as large as the dry impulse. The second and third echoes have passed through the feedback gain once and twice.
3. Select **Feedback**, press **F4**, set **factor** to 0, and run again. Both channels should still contain the first echo. To hear or inspect the dry path alone, set **Dry + wet** weights to `[1, 0]` and rerun.

| Zero-based WAV frame | 0 | 480 | 960 | 1,440 |
| --- | ---: | ---: | ---: | ---: |
| PCM16 code, feedback 0.5 | 16,384 | 16,384 | 8,192 | 4,096 |
| PCM16 code, feedback 0 | 16,384 | 16,384 | 0 | 0 |

All other frames are zero. The scope reports amplitude in full-scale units, so PCM16 code 16,384 appears as 0.5. Studio timestamps frame 0 at the end of step 1. Measure echo spacing between peaks.

For input `x[n]`, delayed signal `d[n]`, and feedback gain `g`, the recurrence is `d[n] = x[n−480] + g · d[n−480]` with zero prehistory. The output is `x[n] + d[n]`. Successive echoes decay when the magnitude of `g` is less than one. This fixture ends before the fourth echo.
