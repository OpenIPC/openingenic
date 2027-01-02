<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/openipc-logo-white.svg">
  <img alt="OpenIPC logo" src="docs/openipc-logo-black.svg">
</picture>

# OpenIngenic

Source code for the kernel modules and media libraries of Ingenic camera SoCs.
Used by [OpenIPC](https://openipc.org/) firmware, and free to use in your own.

Ingenic ships parts of its SDK as binaries: the image processing (ISP) code
inside the drivers, and the libraries a camera program links with. Here they
are source, so they can be read, fixed and built for another kernel. There are
no binary files in this repository. The replacements keep the names and
interfaces of the originals, so they can take their place.

## Supported chips

| Chip | CPU | Largest video | Formats | Memory | Also on the chip |
|------|-----|---------------|---------|--------|------------------|
| T10 | 1 core, 1.0 GHz | 1280x960 | H.264, JPEG | up to 64 MB built in | |
| T20 | 1 core, 1.0 GHz | 2048x2048; 1080p at 40 fps | H.264, JPEG | 64 or 128 MB built in | SIMD128 |
| T21 | 1 core, 1.0 GHz | 1080p | H.264, JPEG | 64 or 128 MB built in | |
| T23 | 1 core, 1.2 to 1.4 GHz | 3 MP at 30 fps | H.264, JPEG | 64 MB built in | two cameras, RISC-V core |
| T30 | 1 core, 1.0 GHz | 2688x2048 | H.265, H.264, JPEG | 64 or 128 MB built in | SIMD128 |
| T31 | 1 core, 1.0 to 1.5 GHz | 2592x1920 at 25 fps | H.265, H.264, JPEG | 64 or 128 MB built in | SIMD128 (not T31L), RISC-V core, fast start |
| T40 | 2 cores, 0.9 to 1.2 GHz | 3840x2160 at 20 fps | H.265, H.264, JPEG | 128 or 256 MB built in, or external | neural network unit, SIMD512, RISC-V core, several cameras |
| T41 | 2 cores, 1.0 to 1.4 GHz | 3840x2160 at 20 fps | H.265, H.264, JPEG | 64 to 256 MB built in, or external | neural network unit (1.2 TOPS), SIMD512, RISC-V core |
| A1 | 2 cores, 1.4 GHz | decodes 3840x2160 at 90 fps | H.265, H.264, JPEG | built in or external | for video recorders: neural network unit (1.4 TOPS), HDMI, VGA, SATA |

The figures are Ingenic's maximum, those of T10 and T21 come from press and
shop texts; versions of a chip (the letters after the
number, as in T31L or T31X) differ in clock, memory and features. All cores are
Ingenic's XBurst, which is MIPS.

## Better than the originals

More than 150 faults of Ingenic's drivers and libraries are fixed here, about
80 in the drivers and 90 in the libraries. A fault that several chips share
counts once. Some examples:

- **Crashes**: unloading the T31 and T40 drivers, calls before the first start
  or after a stop, broken JPEG files, wrong arguments.
- **Hangs**: programs waiting for a picture, a sound block or statistics that
  never come.
- **Picture**: strong noise after a restart in the dark, rows at the bottom that
  drift until the next key frame, a bit rate that creeps up after an hour.
- **Security hardware**: random numbers that were mostly zeros, wrong hashes and
  an RSA engine that never answered on T31, wrong DES results above 16 KB.

The libraries' changes are listed in
[lib/imp/DIFFERENCES.md](lib/imp/DIFFERENCES.md) and
[its counterpart for sound](lib/imp/audioprocess/DIFFERENCES.md), those of the
drivers in the commit messages.

## What is inside

| Directory | What it is | Chips |
|-----------|------------|-------|
| `kernel/isp` | image processing: exposure, white balance, noise reduction, scaling | T10 to T41 |
| `kernel/sensors` | image sensor drivers | T10 to T41 |
| `kernel/audio` | microphone and speaker | T10 to T41 |
| `kernel/avpu` | video encoder | T31, T40, T41 |
| `kernel/misc` | motors, PWM, AES, DES, hash, RSA, random numbers, neural network unit | differs by driver |
| `kernel/gpio`, `kernel/sinfo` | pins, sensor detection | T10 to T41 |
| `kernel/samples` | Ingenic's sample drivers, built only on request ([list](kernel/samples/README.md)) | differs by driver |
| `kernel/vdec`, `kernel/scaler`, `kernel/jpeg` | video decoder, scaler, JPEG | A1 |
| `lib/imp` | `libimp`, `libalog`, `libsysutils`: picture, sound, encoder, overlay, log, system | T10 to T41 |
| `lib/imp/audioprocess` | `libaudioProcess`: noise suppression, echo cancelling, gain control | T10 to T41 |
| `lib/a1`, `tools/a1` | video decoding library and test programs | A1 |

## Licences

**Kernel modules are GPL, libraries are MIT.** Nothing here is proprietary. The
only other licence is BSD, for code of other projects inside `libaudioProcess`:

| Code | Licence | Text |
|------|---------|------|
| `kernel/` | GPL, version 2 | [kernel/LICENSE](kernel/LICENSE) |
| `lib/`, `tools/` | MIT | [LICENSE](LICENSE) |
| `webrtc/`, `apm/`, `ne10/` in `lib/imp/audioprocess` | BSD, 3 clauses | [ORIGIN.md](lib/imp/audioprocess/ORIGIN.md) |

A program of your own, closed ones included, may link with the libraries; keep
the copyright notices. If you ship the kernel modules, you have to offer their
source. Where a file names a licence of its own, that one counts.

### Where the code comes from

- Ingenic's own source, as in its SDKs: most sensor drivers, the samples and
  the outer parts of the drivers.
- Written for this repository, mostly by studying the machine code of
  Ingenic's binaries: the ISP code inside the drivers and most of `lib/imp`.
- Other projects: part of the encoder library is based on Allegro DVT's
  [vcu-ctrl-sw](https://github.com/Xilinx/vcu-ctrl-sw) (MIT), most of
  `libaudioProcess` on WebRTC (BSD). See [lib/imp/ORIGIN.md](lib/imp/ORIGIN.md).

## Building

OpenIPC firmware builds the kernel modules by itself, with the package
[`ingenic-opensdk`](https://github.com/OpenIPC/firmware/tree/master/general/package/ingenic-opensdk).

By hand you need the OpenIPC toolchain in your `PATH` and, for the modules, a
built kernel for the chip:

```sh
# kernel modules
make -C /path/to/linux M=$PWD/kernel SOC=t31 \
    ARCH=mips CROSS_COMPILE=mipsel-openipc-linux-musl- modules

# libimp, libalog and libsysutils
make -C lib/imp SOC=t31 CROSS_COMPILE=mipsel-openipc-linux-musl-
```

Options for the kernel modules:

- `SNS=<name>` builds one sensor driver instead of the default set.
- `SAMPLES="<name> <name>"` adds sample drivers.
- `SOC=t23 DOUBLE=1` builds the T23 drivers for two sensors on one chip.
