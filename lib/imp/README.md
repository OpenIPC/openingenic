<!-- SPDX-License-Identifier: MIT -->
# libimp, libalog, libsysutils, libaudioProcess

Source for the three libraries of Ingenic's SDK that a camera program links with: `libimp.so` (picture, sound, encoder,
overlay), `libalog.so` (log) and `libsysutils.so` (clock, keys, ADC, cipher and the like). They have the same names and the
same functions as the closed ones, and use the same kernel drivers. A program does not have to be built again. For programs
that are linked statically there are `libimp.a`, `libalog.a` and `libsysutils.a`.

`audioprocess/` holds a fourth one, `libaudioProcess.so`. libimp opens it when a program switches on noise suppression, echo cancelling, gain
control or the high-pass filter. It is built on its own, has other licences (MIT and BSD) and its own `README.md`.

| File | Holds |
|---|---|
| `DIFFERENCES.md` | where the libraries behave otherwise than the closed ones |
| `ORIGIN.md` | where the code comes from, and what came from others |

## Chips

| `SOC` | Behaves as libimp | Video encoder |
|---|---|---|
| `t10`, `t20` | 3.12.0 | H.264, JPEG |
| `t21` | 1.0.33 | H.264, JPEG |
| `t23` | 1.1.0 | H.264, JPEG |
| `t30` | 1.0.5 | H.264, H.265, JPEG |
| `t31` | 1.1.6 | H.264, H.265, JPEG |
| `t40`, `t41` | 1.2.0 | H.264, H.265, JPEG |

Layouts and numbers in the interface differ from version to version. A program made for another version of the closed
library than the one in the table may not work.

**Not supported: programs built for another version of the SDK**, for example 1.3.0 for T23, 1.3.x for T40, or 1.2.5 and later for
T41. They expect other functions and structures.

## State

| Chip | On a camera | Compared with the closed library under emulation |
|---|---|---|
| T31 | yes: 2.6 hours in a camera program with the first version of this pull request: a recording decoded every 4.6 minutes, 20 pictures a second, no errors, no kernel messages, memory of the process from 5040 to 5096 kB and level for the last 1.8 hours, 4 restarts in one process before it; most of a day with an earlier state; H.265 and H.264 at once, 12 s; test programs | yes |
| T23 | yes: H.264 and JPEG, overlay, sound; 8.5 hours in a camera program without a fault, 6 restarts in one process | yes |
| T21 | yes: two streams of H.264 in a test program; H.264, JPEG and sound in a camera program, 6 restarts in one process; 5.6 hours of 1920x1080 H.264 and sound in one process, a recording decoded about every 10 minutes: 35 of 35 checks without an error, no kernel messages, memory of the process from 4908 to 5248 kB in 3.5 hours and level after that | yes |
| T20 | yes: short runs only: two streams in a test program with bind and unbind; H.264 1920x1080 and sound in a camera program, the device ID; the rate of pictures at 1080p was too low and is corrected, see below | yes |
| T10, T30, T40, T41 | **never** | yes |

Two sensors on T23, with Ingenic's driver for them (`tx-isp-t23-double`), ran under emulation only: four streams of H.264, all
pictures right.

The static libraries: for all chips a program with every function was linked, and started under emulation. On T23 a program with
two and one with four streams ran under emulation.

Under emulation both libraries run the same program on top of stand-ins for the drivers; the calls to the drivers, the
memory given to them and the results are compared. This does not show whether the hardware makes a right picture of it.
On T31, H.265 in the main and H.264 in the second stream were compared with the closed library for 12 seconds. Test programs for
capture, the ISP and the overlay gave the same results with both libraries, apart from two faults of the closed one: it draws
wrong pictures when the overlay's memory is nearly full, and it hangs when a channel with a delay of 5 pictures is switched off.
These T31 programs ran with an ISP driver built from source, not with Ingenic's.

On T21 all three libraries ran. The test program had streams of 1920x1080 and 640x360 and bound and unbound them 14 times while they
ran; the use of memory stayed level. In the camera program, with 1920x1080, pictures and their number were as with the closed library.

On T20 an earlier state gave 8.3 pictures a second at 1080p with one buffer, where the closed library gave 10.6 to 12.4. The rate
control was too slow and is corrected. With the correction a T20L camera gave 12.5 pictures a second in two runs of 8 seconds, the
closed library 12.4 in two others, without decoding errors. This was another camera with another sensor than before. It was dark, so
the sensor itself gave only 12.5: the rate at 25 pictures a second is not measured. The quality of the picture was not judged, as
the scene showed only noise.

The long runs on T31 and T21, and the runs on T20 for the rate of pictures, were with the first version of this pull request. Since then
errors with several threads and after failed calls were corrected in the graph of modules, the audio input and output and the ISP part;
these corrections were tested under emulation, and in short runs in a camera program on T31 and T23: recordings without decoding
errors, a snapshot, the streams started again 6 times in one process, no kernel messages. On T23 the restarts were with the sound
switched off; with sound they fail in that camera program with the closed library, too. The faults themselves were provoked under
emulation only, those of T40 and T41 with a simulated driver. T20 and T21 have not run with the corrections on a camera. The long
run on T23 was with a slightly older state still.

Not tried on any camera, as far as there are records: B pictures, partial frames, the second JPEG core of T41, several sensors,
cancelling of a real echo (see `audioprocess/README.md`), the cipher and ADC functions,
H.265 for more than some seconds, runs of more than a day.

## Known bugs

**T31: overlays in the lower part of the main picture are missing (not fixed).** It happens when the ISP driver is loaded with
`isp_ch0_pre_dequeue_time` other than 0. The driver then hands out a picture of channel 0 before the ISP has written all of it.
The overlay is drawn once, at once, and the ISP writes over whatever lies below the line it has reached. With 20 ms and
1920x1080 that is everything below about line 700. The closed library has the same bug; as this one draws faster, it loses
25 to 40 lines more.

- To avoid it, keep overlays in the upper part of the picture, or load the driver with `isp_ch0_pre_dequeue_time=0` and
  enough memory for two buffers (not tried).
- A longer time does not help: with 30 ms most of the overlay was there, but only half of the pictures were encoded.
- A fix would have to draw the lower part in a second pass, when the picture is complete, and could cost pictures.

## Build

    make SOC=t31 CROSS_COMPILE=mipsel-openipc-linux-musl-
    make SOC=t31 CROSS_COMPILE=mipsel-openipc-linux-musl- strip
    make SOC=t31 CROSS_COMPILE=mipsel-openipc-linux-musl- install DESTDIR=/path/to/rootfs

The result is in `out/t31`, or in the directory given with `O=`. `CFLAGS` replaces `-O2 -g`, `LDFLAGS` is added when linking.
`install` puts the shared libraries into `$(PREFIX)/lib`, by default `/usr/lib`, `install-static` the static ones. Nothing else
than the C library is needed.

Link a program statically with `-limp -lalog -lsysutils -lpthread -lm -ldl`, in this order. Names that the shared libraries hide
begin with `libimp__`, `libalog__` and `libsysutils__` in the static ones, so that they do not meet those of the program. Sound
effects need `dlopen()`, which a fully static program does not have with every C library: with gcc 5.4 and uClibc a
static program with `IMP_AI_*` or `IMP_AO_*` does not link, because the `libdl.a` of that compiler is incomplete.

| Compiler | T10 to T31 | T40, T41 |
|---|---|---|
| gcc 13.3, musl (OpenIPC) | builds, used for all tests | builds, used for all tests |
| gcc 5.4, uClibc 0.9.33 (Ingenic) | builds | builds |
| gcc 7.2, glibc 2.29 (Ingenic) | builds | builds |

Of the two older compilers, only the static libraries of gcc 5.4 for T23 have been run, under emulation.

T40 and T41 run programs with 64-bit FPU registers. The build therefore refuses helpers of libgcc that convert between
64-bit integers and floating point, as they may be made for the other mode. The compiler with glibc needs
`CFLAGS="-O2 -mnan=2008"` for these two chips.

The build also refuses calls to `mmap()`, `lseek()` and other functions with an `off_t`: a program may bring its own ones
with another size of it.

## Trying it on a camera

The way back should not depend on the new library, so first run it from RAM. Nothing is written to flash; after a restart
everything is as before.

1. Look for the version of the closed library, one of the lines of `strings /usr/lib/libimp.so | grep -E '^[0-9]+\.[0-9]+\.[0-9]+$'`,
   and compare it with the table above.
2. Copy the stripped libraries to a directory in RAM, for example `/tmp/imp`.
3. Stop the camera program with its init script. Take care that nothing starts it again, and that a hardware watchdog it
   has opened is still served, else the camera restarts.
4. Start the program by hand with `LD_LIBRARY_PATH=/tmp/imp`.
5. Check that it uses them: `grep -E 'imp|alog|sysutils' /proc/<pid>/maps` must show only `/tmp/imp`.
6. Watch the picture, `dmesg` and the memory (`VmRSS` in `/proc/<pid>/status`) for a while; also stop and start the streams.

`IMP_System_GetVersion()` answers as the closed library does, so it does not tell the two apart. The three libraries can also
be tried one by one.

To go back, stop the program and start it with its init script, or restart the camera.

To keep the new libraries, first save the old files outside of the camera, then copy the new ones over them. To go back, copy
the old ones over the new. Where `/usr/lib` lies on an overlay, removing the new files from the overlay is enough. Whoever
does this on T10, T20, T30, T40 or T41 should have a serial console or another way into the camera.

## Licence

MIT, except for `audioprocess/`, see there. The text is in `LICENSE` in the root of the repository; each file has an SPDX line. Files that name Allegro DVT
are based on its MIT source, see `ORIGIN.md`.
