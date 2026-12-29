export const audio:Record<string,string>={
 AU01: `A stereo WAV file can sound plausible even when the channels have been swapped. Use a short signal with deliberately different values on the two channels to catch that error.

## Predict the output

The input contains 17 stereo frames at 48 kHz. The first signed 16-bit pair is −32768 on the left and 32767 on the right. The next pair is 1 and −9. With a direct connection from source to sink, every pair should survive in order.

## Run the offline check

1. Keep [stereo.wav](stereo.wav) beside [identity.s7diagram](identity.s7diagram) in a writable copy of AU01.
2. Open the diagram and run its saved profile. The sink writes **output.wav** in the diagram folder.
3. Compare the two WAV files. On Linux, run \`cmp stereo.wav output.wav\` in that folder. The supplied fixture should give no output and exit successfully.

A matching file confirms the sample path for this fixture. To measure acoustic or device latency, you would need a separate loopback experiment.

[See the WAV verification procedure](../VERIFICATION_MATRIX.md#au01-offline-evidence).`,
 AU02: `What is the smallest delay you can observe in a digital audio graph? Compare two stereo paths using the supplied test provider at 48 kHz.

## Follow the first two frames

Open [the sample pairs](stereo.pcm16.txt). With [identity](identity.s7diagram), frame zero is (−32768, 32767). With [one Delay on each channel](delay.s7diagram), the first output is (0, 0) and the original pair appears at frame one. The last silent input frame lets the final nonzero pair emerge.

## Verify the timing

From a configured source build in the s7l2 directory, run the offline regression.

~~~sh
cmake --build build --target s7audio_duplex_smoke
ctest --test-dir build -R '^s7audio_duplex_smoke$' --output-on-failure
~~~

One sample takes 1/48000 s, about 20.83 µs. The test changes the read size between 1, 4 and 7 frames. The delay should stay at one sample in each case. This measures model delay. Audio interfaces and operating system buffers add their own latency.

[Read the offline verification record](../VERIFICATION_MATRIX.md#au02-offline-evidence).`
};
