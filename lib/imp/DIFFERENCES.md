<!-- SPDX-License-Identifier: MIT -->
# Differences from the closed libraries

For programmers who use the libraries. In valid use they behave alike: return codes, structures, order of the calls to the
drivers, log texts. What is listed here was changed on purpose. "Closed" is the closed library of the same chip in the
version README.md names.

## All chips, whole library

- **Wrong arguments give an error, not a crash**: NULL, negative or too large channel, group, device and pool numbers, calls
  before `IMP_System_Init()`.
- **After an error the state is as before**: no lock stays held, no memory, file or thread is left over, and the call can be
  repeated.
- **Waiting calls end** when their channel is stopped or destroyed; the closed library hangs in several such cases.
- `IMP_System_Init()` a second time without `IMP_System_Exit()` returns 0, starts the time stamps at 0 again and does nothing
  else. Closed: every part starts once more, memory is taken again, overlay regions are lost.
- `IMP_System_Exit()` ends channels that still exist: encoder, decoder, motion detection, overlay.
- Only `IMP_*` and `IMPPixfmtToString` are exported, and three `dsys_func_*` that do nothing but check their arguments.
  Internal functions such as `AL_*`, `buf_list_*` or `VBM*` are not.
- The debug server and the switches and dumps by files in `/tmp` are left out.
- File names and line numbers in the log are those of this source; some messages are missing or complete where the closed
  one lacks an argument.
- The hidden marks that the closed encoders put into picture or stream are left out.

## System and memory

- Names of pools are cut if too long; `IMP_Encoder_SetPool()` and `GetPool()` refuse channel 32.
- An allocation near 2 GB is refused. An unknown address given back changes nothing.
- T21 has `IMP_FlushCache()` and `IMP_Alloc_Dump_To_File()`, T23 `IMP_MemPool_Release()`, `IMP_System_MemPoolFree()` and the
  `ClearPoolId` functions; the closed libraries of these versions do not.
- T10, T20: raw pictures that do not fit into the reserved memory are refused.
- T40, T41: the copy of a frame for a second channel no longer overwrites the first one's.
- T41: `IMP_FlushCache()` with less than 1 MiB flushes the whole cache. Closed: with kernel 4.4 the kernel crashes, as its driver takes
  the program's address for a physical one. *Shown in the kernel's source, not on a camera.*

- A group can be destroyed while others bind it, send it frames or wait for it: who waits for a place in its queue comes back, and the
  frame is given back. Closed: a wait without end, or a crash.

## ISP

- `IMP_ISP_Open()` after a failed one tries again; closed: it returns 0 without a device.
- `IMP_ISP_DisableSensor()` without `EnableSensor`, or twice, does no harm; closed: the sensor cannot be used any more.
- After a driver error Get functions give 0, not what was on the stack.
- An own exposure or white balance algorithm that the driver refused is not started, stopped or closed.
- T30: noise reduction gets a new address after the sensor was switched off and on; closed: the ISP writes to memory given back.
- T40: threads of the second camera can be stopped; camera 3 is refused where there are only 0 to 2.
- T41: tuning can be used again after `Close` and `Open`. `RowControl` a second time with a larger picture is an error.
  Raw pictures without the size of the sensor are an error.

- `IMP_ISP_DisableTuning()` while other threads use the tuning: their calls end as usual or with an error. It waits up to a
  second for them. Closed: a crash, or the call reaches another file.
- T40, T41: after an error in `IMP_ISP_AddSensor()` or `EnableSensor()` what was done is taken back, and the call can be repeated.
  Closed: the driver keeps the sensor or the stream, and `DelSensor` and `DisableSensor` refuse (T40).
- T40, T41: `IMP_ISP_DisableSensor()` stops the sensor it is called for. Closed: the one the driver names, which can be another one
  after sensors were added or deleted in another order. *These two: with a simulated driver only.*

Kept: `Close` with a sensor still added keeps its memory. `SetMask` changes the caller's colours to YUV.

## Frame source

- `IMP_FrameSource_DisableChn()` ends although the sensor delivers nothing. Closed, with musl: it hangs.
- `GetFrame` without a depth returns -1 and sets the pointer to NULL. Closed: 0, and the pointer is not touched.
- `GetFrame` and `GetTimedFrame` return with an error when depth or channel are switched off meanwhile.
- `SnapFrame`: nothing is written after a timeout; one wrong dimension is an error; never more than asked for is written.
- `SetMaxDelay` below the current delay lowers the delay. An unknown fifo type is refused.
- If the driver stops answering, the channel waits between its attempts and logs about once a minute.
- T10 to T30: `SetChnAttr` refuses an extension type for a physical channel, as `CreateChn` does.
- T23: a scaled RGB or HSV extension channel gets tables of the right size. Closed: a crash, for example with 640x352 from 1280x720.
- T21, T23: if the driver refuses new attributes of a running channel, the old ones stay.
- T10, T20: `DisableChn` waits until nobody holds a frame. The source chosen with `SetSource` stays after `CreateChn`.
- T40, T41: frames come back after an error of the 2D unit; `GetFrameEx` ends when the channel is switched off.
- T41: `QueueBuffer` refuses a frame twice or one that is not of this channel.

Kept: T10 to T31, a YUYV extension channel whose size is not that of its source logs an error and still gives the frame, with the old
contents of its memory.

T23, both libraries: with more than 4 pictures of delay no picture comes, and `EnableChn` does not say so (seen on a camera
with Ingenic's driver).

## Overlay and motion detection

- One heap picture without room, or of a format the unit cannot draw, is left out with an error in the log. Closed: all
  covers and pictures of the same pass are missing, or pool pictures are overwritten.
- Picture regions keep their old picture if `SetRgnAttr` fails.
- The pool can be used after a second start. Gaps in it are closed when room is needed, so an address from `GetRgnAttr` is
  valid only until the next drawing.
- Calls can wait for the end of a drawing pass, on partial frames up to the time of a frame.
- NV12 and NV21 pictures of a region are read with 1.5 bytes a pixel, not 4.
- `CreateGroup` twice returns 0 and starts no second thread.
- Several covers in one group each have their own colour. Closed, T21, T23, T40, T41: that of the last one. *Not checked on a camera.*
- T23: `IMP_OSD_UpdateRgnAttrData_ISP()` uses format and sensor of the region. *Not checked on a camera.*
- T10, T20: regions moved over the edge are cut to the frame, not one line and column later.
- T40: a picture that the ISP shows is hidden before its region is destroyed.
- T41: ISP pictures on channel 1 are refused. `GetRgnAttr` writes no more than the SDK's header has (256 bytes; closed: 432).
- Motion detection takes rectangles with exchanged corners as "never motion"; closed: the program ends.
  `setParam` with more than 52 rectangles leaves them as they are; closed: it writes behind its array.
- Base move: on pictures 8 pixels wide, and on T40 and T41, the sums differ from the closed library's vector code, which does
  not give the result of its own C code there. T10, T20: rectangles 9 to 52 are masked rightly.

Not fixed, T31: with `isp_ch0_pre_dequeue_time` other than 0, overlays in the lower part of channel 0 are missing, as with the
closed library, here from 25 to 40 lines further up. See "Known bugs" in `README.md`.

## Encoder, all chips

- `GetStream` called again before `ReleaseStream` gives the next picture. Closed on T21, T31, T40, T41: the same one. A second or
  foreign release is -1. T31, T40, T41: streams can be released in any order.
- `StopRecvPic`, `DestroyChn`: waiting clients come back with an error or the end; a client that was cancelled leaves nothing locked.
- A picture that the core refuses is dropped, and the next one is an IDR. Closed: an assertion ends the program, or a slot is lost.
- A channel that the group has no place for (T31: the fourth; other chips: the third) and one already registered are refused by
  `RegisterChn` with -1. Closed on T31, T40 and T41: 0, but the channel never gets a picture. **A program that takes -1 for fatal
  now stops there.**
- `CreateGroup` twice is -1.

### T31, T40, T41

- `StopRecvPic` gives up after 10 s if the core is dead. `DestroyChn` still waits, as the core may write to the memory.
- B pictures (GOP mode 4) can be used; they come in the order of the stream, and up to 3 wait for their P picture. Closed: the
  first one ends the program. T41: not with the common stream buffer, `CreateChn` refuses it.
  A channel has 5 places for streams more than asked for in this mode, so with only 3 frame buffers all of them can be
  held; closed: frames are dropped instead. Neither gives a further picture then.
- Bit rates below 64 bit/s, GOP and IDR intervals of 0, less than one picture a second and a JPEG quality of 0 are limited;
  closed: a division by zero or an assertion.
- T31, T41, CBR: after a scene that is too much even at the largest QP, the QP falls again within about 2 to 4 seconds, as at most 3 s
  of what came too late are made up for. Closed: it stays at the maximum for minutes, and in a strong overload it falls to the minimum.
- T40, CBR: a picture larger than the whole buffer (3 s of the bit rate) no longer leads to filler data and an ever lower QP.
- VBR keeps its average rate in long runs. Closed: a counter overflows, at 2 and 4 Mbit/s after a little more than an hour, and the rate
  rises by about 12 %. Not changed: after an overload VBR and capped VBR lower the QP only when the
  average since the start is below the target again.
- After the rate was raised while running, a strong overload can still lower the QP for a while, as in the closed library but less.
  *These four: compared and simulated. Only CBR on T31 was tried on a camera, with a scene much too heavy, one library after
  the other: at 256 kbit/s 256 with ours and 274 closed, after raising it to 2048 1022 and 778. The scene moved, so the last two
  say little.*
- T31, T40: the first QP of a channel in bypass mode is its own; closed: one for all channels.
- T41: `encVputype` other than AVPU and IVPU is refused. `SetAvpuBsShare(0)` is refused while a channel uses the buffer.
  Get and Set of the JPEG quality on another type of channel is -1.

### T10, T20, T21, T23, T30

- T23: a GOP of 128 and more works. Closed: the encoding thread hangs in rate control.
- T23, T30, H.264: pictures whose height is no multiple of 16 no longer drift in the last rows until the next IDR (seen on a T23
  camera).
- T10 to T30: with skipped pictures ("black enhance") the pictures after them no longer drift until the next IDR (seen on a T23
  camera).
- T30, H.264: the unit gets the chroma QP offset that the stream names. *Not checked on a camera.*
- T30, JPEG: the unit gets the quantiser table that the header names. H.265: bytes that look like a start code are escaped.
- T10, JPEG: an own quantiser table is not used by the unit, so the header names the built-in one; one line in the log says so.
- T10, T20: the header has the QP of the stream taken when a picture was encoded several times; in smart mode the unit can run
  once more than before for the first picture of a layer. T10: smart mode after VBR no longer encodes everything twice.
- T10, T20: a skip type above the one announced makes the SPS say two references.
- Frame rate 0, GOP 0 and a GOP without an I picture do not divide by zero.
- `GetChnROI` answers for the region asked for, not always for region 0; regions above 7 are refused.
- T10, T20, T21: `GetChnAttr` shows all rate control values set last, not only the mode.
- T21: `PollingStream` keeps its time limit before `StartRecvPic`, too.
- `IMP_Encoder_SetPadFrameAttr()` and `PadFrame()`, which are in no header, are refused.

Kept: T10 in VBR encodes nearly every picture twice. `InsertUserData` loses the last 16 bytes, as the size does not count the
UUID. `GetH264TransCfg` always answers the same. `IMP_Encoder_PollingModuleStream()` is in T23's header, but neither library has it.

## Decoder (T10, T20, T21, T23, T30)

- A broken JPEG gives an error line and no picture of its own; closed: the program ends or memory is overwritten.
- Sizes that are no multiple of 16 come out right. Closed: 1920x1080 lacks 8 lines, 1000x600 is torn (seen on a T23 camera).
- A stream that does not fit into the buffer is refused. `DestroyChn` wakes a waiting thread.
- It takes turns with the encoder in the common stream buffer.

## Sound

- If the driver does not answer, `DisableChn`, `DisableAec` and `DisableAecRefFrame` of AI and DMIC return -1 after 15 s; the call
  can be repeated. Closed: no end, and a flooded log.
- T30: G.711 A-law follows the recommendation. Closed: 896 of 65536 samples get another code, the quiet ones from -7 to -1 among them.
- T40, T41: `IMP_DMIC_Enable()` returns -1 if the audio driver was loaded with `dmic_enable=0`, its default. Closed: the kernel
  crashes. If the driver's parameter cannot be read, ours goes on as the closed one. *Seen under emulation, not on a camera.*
- T31 with musl: `IMP_DMIC_EnableChn()` returns; closed, it hangs. *Under emulation only.*

- `IMP_AO_DisableChn()` while another thread is in `SendFrame` or `FlushChnBuf`: that frame is dropped. Closed: it is written to
  memory already given back.

Kept: `PollingFrame` and `PollingStream` ignore their time limit. `GetStream` of AENC and ADEC with NOBLOCK returns 0 without data.
G.726 of AENC and ADEC has 16 kbit/s, on T23, T40 and T41 32 kbit/s.

## libsysutils

- **`SU_Base_GetDevID()` on T21, T23, T31, T40 and T41 gives all 24 digits.** Closed with uClibc: the same; closed with musl:
  only the last 8. A program on a system with musl that has stored the short number will not find it again; it is the end of the
  long one. T10, T20 and T30 have another, longer format, 4 digits of checksum and 32 of the ID; it is the same as in the closed
  library.
- `SU_Base_GetDevID()` on T10, T20 and T30 reads the eFuse registers if the kernel has no `/proc/jz/efuse/efuse_chip_id`, as with
  OpenIPC's kernels, or if there are only zeros in it; closed: -1, or an ID of zeros. On one camera with a T20 three of the
  four words were 0. The fourth, 0x1354023C, was different on three T20L cameras; that it is on every chip is not proven.
- `SU_CIPHER_*`: `Init` after `Exit` works, no lock is left held after an error, a wrong handle is `INVALID_PARA`.
- `SU_ADC_Init()` twice returns 0; one channel that cannot be opened is no endless loop.
- `SU_Key_OpenEvent()` without a key device is an error.
- `SetTime` and `SetAlarm` set weekday and day of the year to 0; closed: whatever was on the stack.

Kept: `SU_CIPHER_ConfigHandle()` and the calls after it take every handle in range, also one that was never created. A second key cannot be disabled with `SU_Key_DisableEvent()`. `PollingAlarm` returns 0 after a timeout and after an error.

## libalog

- Each thread has its own line buffer, so lines do not mix.
- Long tags, long lines, unusual tag files and rules no longer write behind buffers.
- Up to 16 simulated devices and 16 rules.

Kept: `imp_log_fun()` ignores the options for PID and time.
