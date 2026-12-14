// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
//
// Opt-in hardware experiment: raw ALSA duplex loopback with the kernel's USB
// low-latency playback mode on or off for this stream only.
//
// snd-usb-audio uses low-latency playback unless the stream is free-wheeling
// (stop threshold above the buffer size; sound/usb/pcm.c,
// lowlatency_playback_available). "ll" sets the stop threshold to the buffer
// size, as PipeWire 1.6 and PortAudio 19.7 do; "free" sets it to the
// boundary. Every whole second the program plays the same 480-frame noise
// burst on both outputs and records both inputs as interleaved S16_LE, for
// alsa_lowlatency_onsets.py. Wire an output to an input with a cable.
//
//   cc -O2 -o alsa_lowlatency_probe tools/hardware/alsa_lowlatency_probe.c -lasound
//   alsa_lowlatency_probe hw:2,0 ll 300 256 run.raw
//
// The device must be free: PipeWire releases an idle (suspended) card.
#include <alsa/asoundlib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
static void die(const char *w, int e) { fprintf(stderr, "%s: %s\n", w, snd_strerror(e)); exit(2); }
#define CK(x, w) do { int e_ = (x); if (e_ < 0) die(w, e_); } while (0)
static void hw(snd_pcm_t *p, unsigned period, unsigned buffer) {
    snd_pcm_hw_params_t *h; snd_pcm_hw_params_alloca(&h);
    CK(snd_pcm_hw_params_any(p, h), "any");
    CK(snd_pcm_hw_params_set_access(p, h, SND_PCM_ACCESS_RW_INTERLEAVED), "access");
    CK(snd_pcm_hw_params_set_format(p, h, SND_PCM_FORMAT_S16_LE), "format");
    CK(snd_pcm_hw_params_set_channels(p, h, 2), "channels");
    CK(snd_pcm_hw_params_set_rate(p, h, 48000, 0), "rate");
    snd_pcm_uframes_t ps = period, bs = buffer;
    CK(snd_pcm_hw_params_set_period_size_near(p, h, &ps, 0), "period");
    CK(snd_pcm_hw_params_set_buffer_size_near(p, h, &bs), "buffer");
    CK(snd_pcm_hw_params(p, h), "hw_params");
    fprintf(stderr, "period %lu buffer %lu\n", ps, bs);
}
int main(int argc, char **argv) {
    if (argc == 2 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h"))) {
        printf("usage: alsa_lowlatency_probe DEVICE ll|free SECONDS PERIOD OUT.raw\n"
               "  DEVICE  ALSA hw device of the interface, e.g. hw:2,0\n"
               "  ll      stop threshold = buffer size (USB low-latency playback on)\n"
               "  free    stop threshold = boundary (free-wheeling, low-latency off)\n"
               "  PERIOD  period in frames (16..2048); the buffer is two periods\n");
        return 0;
    }
    if (argc != 6 || (strcmp(argv[2], "ll") && strcmp(argv[2], "free"))) {
        fprintf(stderr, "usage: alsa_lowlatency_probe DEVICE ll|free SECONDS PERIOD OUT.raw (--help)\n");
        return 2;
    }
    int freewheel = strcmp(argv[2], "free") == 0;
    int secs_arg = atoi(argv[3]), period_arg = atoi(argv[4]);
    if (secs_arg < 2 || secs_arg > 86400 || period_arg < 16 || period_arg > 2048) {
        fprintf(stderr, "SECONDS must be 2..86400 and PERIOD 16..2048\n");
        return 2;
    }
    unsigned secs = (unsigned)secs_arg, period = (unsigned)period_arg, buffer = 2 * period;
    snd_pcm_t *pb, *cp;
    CK(snd_pcm_open(&pb, argv[1], SND_PCM_STREAM_PLAYBACK, 0), "open playback");
    CK(snd_pcm_open(&cp, argv[1], SND_PCM_STREAM_CAPTURE, 0), "open capture");
    hw(pb, period, buffer); hw(cp, period, buffer);
    snd_pcm_sw_params_t *s; snd_pcm_sw_params_alloca(&s);
    CK(snd_pcm_sw_params_current(pb, s), "sw current");
    snd_pcm_uframes_t boundary; CK(snd_pcm_sw_params_get_boundary(s, &boundary), "boundary");
    CK(snd_pcm_sw_params_set_start_threshold(pb, s, boundary), "start");
    CK(snd_pcm_sw_params_set_stop_threshold(pb, s, freewheel ? boundary : buffer), "stop");
    CK(snd_pcm_sw_params(pb, s), "sw");
    CK(snd_pcm_link(cp, pb), "link");
    FILE *out = fopen(argv[5], "wb"); if (!out) return 2;
    int16_t z[2 * 4096] = {0}, buf[2 * 4096];
    CK(snd_pcm_writei(pb, z, buffer), "prefill");
    CK(snd_pcm_start(cp), "start");
    unsigned long total = secs * 48000UL, done = 0, underruns = 0;
    uint32_t rng = 12345;
    while (done < total) {
        snd_pcm_sframes_t n = snd_pcm_readi(cp, buf, period);
        if (n < 0) { fprintf(stderr, "capture error at %lu: %s\n", done, snd_strerror(n)); break; }
        fwrite(buf, 4, n, out);
        snd_pcm_sframes_t av = snd_pcm_avail(pb);
        if (av < 0) { fprintf(stderr, "playback error at %lu: %s\n", done, snd_strerror(av)); break; }
        if ((unsigned long)av >= buffer) underruns++; // Free-wheeling plays on; count it.
        // marker: 480-frame pseudo-random burst on both channels at every whole second
        for (snd_pcm_sframes_t i = 0; i < n; ++i) {
            unsigned long f = done + i; int16_t v = 0;
            if (f % 48000 == 0) rng = 12345; // same burst every second
            if (f % 48000 < 480) { rng = rng * 1664525u + 1013904223u; v = (int16_t)(((rng >> 16) & 0x3fff) - 0x2000); }
            buf[2 * i] = v; buf[2 * i + 1] = v;
        }
        snd_pcm_sframes_t w = snd_pcm_writei(pb, buf, n);
        if (w < 0) { fprintf(stderr, "write error at %lu: %s\n", done, snd_strerror(w)); break; }
        done += n;
    }
    fprintf(stderr, "frames %lu underruns %lu mode %s\n", done, underruns, freewheel ? "free" : "ll");
    snd_pcm_drop(pb); snd_pcm_drop(cp); fclose(out); return 0;
}
