<!-- SPDX-License-Identifier: MIT -->
# libaudioProcess

Source for `libaudioProcess.so` of Ingenic's SDK. libimp opens this library when a program switches on echo cancelling, noise suppression,
gain control, the high-pass filter or, on T23 and T41, the suppression of howling. It has the same functions as the closed one and gives
the same samples. Neither libimp nor the program has to be built again.

Most of it is WebRTC's audio processing of November 2015, with the changes Ingenic made.

| File | Holds |
|---|---|
| `DIFFERENCES.md` | where the library behaves otherwise than the closed one |
| `ORIGIN.md` | where the code comes from, licences, changes to WebRTC |

## State

**On cameras: T31 and T23, short runs only.**

- The closed library and this one got the same made-up signals on the camera's own processor: 50 cases on T31, 51 on T23, at 8 to 48 kHz. All
  samples were equal. This library took 5 to 6 % less processor time in total.
- Live sound from the microphone at 16 kHz through the open libimp: noise suppression, high-pass filter, gain control, echo canceller, all
  four at once and, on T23, the suppression of howling, each for 4 seconds, then switched on and off 20 times. No frame was lost and the
  use of memory stayed level. The levels were like those with the closed libraries. The echo canceller took about 20 % of the processor, as the
  closed one does; the process needed about 1.3 MB less memory.
- The speaker got silence only. **Cancelling a real echo and suppressing real howling were not tried**, and nobody has listened to the result.

The other chips were never tried on a camera. Under emulation (qemu, user mode) the same program ran with the closed library and with this
one, and the samples, return codes and messages were compared.

| `SOC` | Compared with the closed library of | Runs | Equal |
|---|---|---|---|
| `t20` | a camera's firmware | 295 | all but 1 |
| `t21` | a camera's firmware | 295 | all but 1 |
| `t23` | SDK 1.1.0 | 347 | all |
| `t30` | SDK 1.0.5, made with gcc 5.4 | 295 | all but 1 |
| `t31` | SDK 1.1.5 | 345 | all but 1 |
| `t40` | SDK 1.2.0 | 345 | all |
| `t41` | SDK 1.2.0 | 347 | all |

T10: no closed library was found. It is built from the same source as T21 and was **never compared**.

The one run that is not equal uses two handles at once, where this library differs on purpose.

The runs cover 8, 16, 32 and 48 kHz, all modes and levels, silence, tones, noise, signals like speech, echo, echo with near-end speech
and clipping, more than 20 settings files and the case without one, and wrong arguments. The result of each call is compared. These are
the libraries for uClibc. Those for glibc of T23, T31 and T41 went through 84 or 85 of these runs, with the same result.

**The SDK for T30 has three states of this library.** `SOC=t30` is the newest, the one made with gcc 5.4. The library for uClibc made with
gcc 4.7 gives the same samples as `SOC=t21` (83 of 84 runs, the last one being that with two handles). The one for glibc made with gcc 4.7 lies
between them: it lacks the stronger suppression from band 21 on. Against `SOC=t30`, its samples differ by up to 360 (of 32768) in the
runs measured.

What the comparison does not show:

- How it works with a real echo.
- The time it needs on the other chips. Only instructions were counted: the echo canceller with noise suppression and gain
  control takes 93 to 99 % of those of the closed library at 8 to 32 kHz and about 85 % at 48 kHz, the other functions about as many, and the
  suppression of howling 59 to 72 %.
- Rounding on T20, T21 and T41, and T30 with gcc 4.7: these closed libraries use `madd.s`, which the emulator rounds twice. If the FPU of
  a chip rounds once, the closed library gives slightly other samples on it. This library does not use the instruction.
- The math library: where the closed and this one use different ones, `exp()`, `pow()` or `tanh()` may differ in the last digit.

## Build

    make SOC=t31 CROSS_COMPILE=mipsel-openipc-linux-musl-
    make SOC=t31 CROSS_COMPILE=mipsel-openipc-linux-musl- strip
    make SOC=t31 CROSS_COMPILE=mipsel-openipc-linux-musl- install DESTDIR=/path/to/rootfs

`SOC` is `t10`, `t20`, `t21`, `t23`, `t30`, `t31`, `t40` or `t41`. The result is in `out/t31`, or in the directory given with `O=`. `CFLAGS`
replaces `-O2 -g`, `LDFLAGS` is added when linking. The C and the math library are needed, but not `libstdc++`.

| Compiler | T10 to T31 | T40, T41 |
|---|---|---|
| gcc 13.3, musl (OpenIPC) | builds, used for the tests | builds; only gain control and high-pass filter were compared |
| gcc 5.4, uClibc 0.9.33 (Ingenic) | builds, T20, T23 and T31 compared too | builds |
| gcc 7.2, uClibc and glibc 2.29 (Ingenic) | not tried | builds, used for the tests |

Stripped, the library has about 133 kB with the first compiler, the closed one 578 to 734 kB.

T40 and T41 run programs with 64-bit FPU registers; see `../README.md` for what this means for the build. Ingenic's gcc 7.2 needs
`CFLAGS="-O2 -mnan=2008"` for them.

## Settings

The echo canceller reads `/etc/webrtc_profile.ini`; on T23 and T41 the program names the file. A key that is missing keeps its default,
and a line about it is printed, as with the closed library.

| Section | Key | Default | Chips |
|---|---|---|---|
| `AEC` | `AEC_enable`, `enable_metrics`, `enable_delay_logging` | `true` | all |
| `AEC` | `enable_drift_compensation` | `false` | all; `true` gives errors |
| `AEC` | `set_suppression_level`: `kLowSuppression`, `kModerateSuppression`, `kHighSuppression`, `kMoreSuppression`, `kMostSuppression` | `kModerateSuppression` | T10, T20, T21, T30, during double talk only; no effect on the others |
| `AEC` | `set_safe_suppression_value` | 3 | all |
| `AEC` | `aec_mode`: which messages are printed; `can_debug` leaves the suppression out | `user` | all |
| `AEC` | `enable_ifun`, `set_ifun_arg1` (band), `set_ifun_arg2` (power), `set_ifun_arg3` (ratio): double-talk detection | off | T10, T20, T21, T30 |
| `AEC` | `aec_version`, `set_suppression_mode`, `set_far_pow_thd`, `set_mu_min`, `set_mu_decay`, `set_cor_thd1` to `4`, `set_log_interval`, `set_restrain_band_center`, `set_restrain_band_wide`, `set_restrain_factor` | see `aec.c` | T23, T31, T40, T41 |
| `NS` | `NS_enable` | `true` | all |
| `NS` | `set_level`: `kLow`, `kModerate`, `kHigh`, `kVeryHigh` | `kHigh` | all |
| `AGC` | `AGC_enable`, `enable_limiter` | `true` | all |
| `AGC` | `set_mode`: `kAdaptiveAnalog`, `kAdaptiveDigital`, `kFixedDigital` | `kFixedDigital` | all; `kAdaptiveAnalog` gives errors |
| `AGC` | `set_target_level_dbfs`, `set_compression_gain_db` | 3, 1 | all |
| `Set_Far_Frame` | `Frame_V`: gain | 1.0 | all |
| `Set_Near_Frame` | `Frame_V`: gain; `delay_ms` | 1.0; 150 | all |
| `PATH` | `AEC_PATH`: directory for recordings of what goes in and comes out, for tests | none | T23, T41 |

## Licence

Files next to this one: MIT. `webrtc/`, `apm/` and `ne10/`: BSD with 3 clauses, see `ORIGIN.md`.
