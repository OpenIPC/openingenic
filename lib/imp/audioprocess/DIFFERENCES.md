<!-- SPDX-License-Identifier: MIT -->
# Differences from the closed library

In valid use the samples and the messages are the same. What is listed here was changed on purpose. "Closed" is the closed library of
the same chip in the version README.md names.

## Library

- Only `audio_process_*` is exported. Closed: some 1600 functions of WebRTC and C++ too.
- Needs the C and the math library, not `libstdc++` and `libgcc_s`.

## Echo canceller (`audio_process_aec_*`)

- **Two handles at once**, T10 to T31 except T23: each has its own state. Closed: the second replaces the first, whose memory is lost, and
  both handles work on the second.
- **Two handles at once**, T23, T40, T41: both share the first one's state until the last is freed, and may be used by different threads.
  Closed: the first free destroys it for both, and there is no lock.
- A handle that is NULL or not from `create` gives -1, as in the closed library.
- `create` returns NULL if memory is missing. Closed: a handle with which the next call crashes.
- A rate with an odd number of samples in 10 ms, such as 22050 Hz, gives the error for a wrong rate. Closed: bus error.
- A rate below 100 Hz does nothing. Closed: division by zero.
- `set_ifun_arg1`, the band for double-talk detection (T10, T20, T21, T30), is limited to 64. Closed: reads outside of the array.
- Values in `webrtc_profile.ini` are cut at 100 characters. Closed: writes past the end of the buffer.
- T40, T41: at 48 kHz nothing is lost. Closed: each `create` at this rate loses a block of memory.
- T23, T41: recordings (`AEC_PATH`) are opened once. Closed: a second `create` opens them again and loses the first.
- Second generation (T23, T31, T40, T41): the double-talk detection of the first one is left out. The closed library still has its code,
  but no setting switches it on.

## Gain control, noise suppression, high-pass filter

- `create` returns NULL if memory is missing. Closed: crash.
- NULL as handle gives -1 or does nothing. The high-pass filter gives -1 for NULL as samples. Closed: crash.
- `audio_process_agc_get_config()` fills the caller's structure. Closed: it fills a copy, the caller gets nothing.

## Suppression of howling (`audio_process_hs_*`, T23 and T41)

- NULL as handle gives -1, and 128 samples or fewer pass without a search for tones. Closed: the program is ended.

## Kept

- Adaptive analog gain control (`set_mode=kAdaptiveAnalog`) gives error -11 for each block and leaves the samples without processing: nobody
  tells the library the level of the microphone. `enable_drift_compensation=true` does the same from the second block on.
- Second generation: `set_suppression_level` is read but has no effect.
- The high-pass filter in the echo canceller cannot be switched off.
- The result of `audio_process_aec_process()` is written to `io->in`; `io->out` is not written.
- The suppression of howling takes all samples as 8 kHz. With more than 14 tones at once its filter reads its memory twice.
