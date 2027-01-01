<!-- SPDX-License-Identifier: MIT -->
# Origin of the parts

| Directory | From | Licence |
|---|---|---|
| `webrtc/` | WebRTC, with the changes listed below | BSD, 3 clauses: `webrtc/COPYING`, `webrtc/PATENTS` |
| `apm/` | C code derived from C++ files of WebRTC | the same |
| `ne10/` | Ne10, not changed; T23 and T41 only | BSD, 3 clauses: `ne10/LICENSE`; `NE10_fft.c` also has the lines of Kiss FFT |
| the files next to this one | written for this library from the machine code of the closed one | MIT |

A copy of the library in binary form must come with the licence texts of `webrtc/` and, for T23 and T41, `ne10/`.

## WebRTC

The closed libraries were built from the package `webrtc-audio-processing` of freedesktop.org, version 0.2 or 0.3; the sources of the two
are the same.

- Repository: https://gitlab.freedesktop.org/pulseaudio/webrtc-audio-processing.git, tag `v0.3`
- Its commit `34abadd` of 4 November 2015 names the revision of WebRTC: `c8b569e0a7ad0b369e15f0197b3a558699ec8efa`

This was found by building version 0.3 with Ingenic's compiler and comparing function by function. Of 1019 functions that both have, 972
have the same instructions apart from constants on T31, and as many on T30; on T23 it is 792 of 838. For the other chips it follows from
the equal results of the tests.

The C files used are:

    common_audio/                       fft4g.c ring_buffer.c
    common_audio/signal_processing/     copy_set_operations.c division_operations.c dot_product_with_scale.c
                                        randomization_functions.c resample_by_2.c spl_sqrt.c splitting_filter.c
    modules/audio_processing/aec/       aec_core.c aec_rdft.c aec_resampler.c echo_cancellation.c
    modules/audio_processing/agc/legacy/  analog_agc.c digital_agc.c
    modules/audio_processing/ns/        noise_suppression.c ns_core.c
    modules/audio_processing/utility/   delay_estimator.c delay_estimator_wrapper.c

with their headers.

### Changed files

Eight files are changed, all others are as in version 0.3. The changes of six are marked with "Ingenic" and do what the closed libraries do.
`aec/aec_ingenic.h` is new; it holds the settings and chooses by chip.

| File | Change |
|---|---|
| `aec/aec_core.c` | see below |
| `aec/aec_core_internal.h` | 12 partitions of the extended filter instead of 32, its step size 0.6 instead of 0.4, new state |
| `aec/aec_core.h` | `WebRtcAec_SetIngenicConfig()` |
| `aec/echo_cancellation.c`, `aec/include/echo_cancellation.h` | two more levels of suppression, `kAecNlpMore` and `kAecNlpMost` |
| `ns/ns_core.c` | T23, T31, T40, T41: other numbers for the four modes |

Our own changes are marked "Not in WebRTC": `aec/aec_core.c`, `aec/echo_cancellation.c`, `ns/noise_suppression.c` and
`agc/legacy/analog_agc.c` no longer crash if memory is missing when a handle is created.

There are two generations of the echo canceller: the first on T20, T21 and T30, the second on T23, T31, T40 and T41. T10 is treated like
T21 without proof, as no closed library was found.

In `aec/aec_core.c`, all chips:

- The overdrive comes from the settings instead of being calculated from the least gain. It begins at 100 and is held at 10 or more until
  far-end speech is heard for the first time.
- The exponent of the suppression depends on the far-end power of the band, in place of a fixed curve. The gains are smoothed.
- The preferred bands begin at 8 instead of 4, the noise estimate rises by 1.0001 instead of 1.0002 per block.
- The history of the far end begins with bytes of 1 instead of 0.
- Mode 3 leaves the suppression out. Messages for tests.

First generation:

- Double-talk detection, if the settings switch it on: the filter stops and goes back to the last good one.
- Partitions of the filter before the strongest one change with a quarter of the step size.
- T20, T21: no comfort noise, and the overdrive is smoothed with 0.98 and 0.8 instead of 0.99 and 0.9.
- T30, in the newest state of its library: from band 21 on the exponent is 1.25 times as large.

Second generation:

- The step size of the filter falls while only echo is heard, and goes up again when the echo path changes.
- The far-end power decides together with the coherences whether there is near-end speech.
- The far-end spectrum is always used without delay. A second form of the suppression, and other suppression around one band, can be set.
- The noise estimate begins at another value for each band.
- T23, T41: no comfort noise; the coherences are limited to 1.
- T40: the gain during near-end speech depends on the far-end power of the band.

### C++ files that `apm/` was derived from

All in `modules/audio_processing/` and `common_audio/`: `audio_processing_impl.cc`, `echo_cancellation_impl.cc`, `noise_suppression_impl.cc`,
`gain_control_impl.cc`, `high_pass_filter_impl.cc`, `processing_component.cc`, `audio_buffer.cc`, `splitting_filter.cc`,
`three_band_filter_bank.cc`, `channel_buffer.cc`, `sparse_fir_filter.cc`, `resampler/sinc_resampler.cc`, `resampler/push_sinc_resampler.cc`.

They were written again in C for the one case the closed library uses: one channel, the same rate in and out. So the library needs no
`libstdc++`. The high-pass filter of T23, T31, T40 and T41 has other coefficients than WebRTC's.

## Ne10

- Repository: https://github.com/projectNe10/Ne10.git, revision `1f059a764d0e1bc2481c0055c0e71538470baa83` of 15 November 2018
- Files: `modules/dsp/NE10_fft.c`, `modules/dsp/NE10_rfft_float32.c`, and headers from `modules/dsp` and `inc`

The FFT in the suppression of howling comes from Ne10. The revision that Ingenic used is not known, only that it is `d0d1294` of June 2017 or
later. The results were the same in the tests.

## Ingenic's part

`audio_process.c`, `aec.c`, `profile.c` and `howling.c` were written by studying the machine code. Names of the functions, keys of
`webrtc_profile.ini` and the messages are those of the closed library, as programs and users may rely on them.
