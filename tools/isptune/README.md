# isptune

Changes the picture tuning of a T31 camera while its video runs, on the camera
itself: no SDK, no PC program, no restart. It works with Ingenic's driver and
with the one in this repository.

The tuning is the file `/etc/sensor/<sensor>-t31.bin`, 1095 arrays for day and
the same for night. Their names are in
[tiziano-tparams.h](../../kernel/isp/t31/tiziano-tparams.h).

```sh
isptune list 'adr_*'               # arrays with their present values
isptune set 'top_bypass[7]' 0      # change one value, at once in the picture
isptune changes                    # what was changed
isptune reset                      # drop it
isptune save                       # keep it: into the tuning file
```

`isptune diff A.bin B.bin` prints the changes that make tuning A into tuning B,
and `isptune load FILE` makes such changes in the running camera. So a vendor's
tuning can be tried block by block:

```sh
isptune diff /etc/sensor/jxq03-t31.bin vendor.bin > all.txt
grep -E ' (awb_|bcsh_)' all.txt > colour.txt
isptune load colour.txt
```

## Where to look

| Arrays | What they do |
|--------|--------------|
| `top_bypass` | 1 switches a block off: `[6]` lens shading, `[7]` local tone mapping (`adr_*`), `[9]` colour matrix (`ccm_*`), `[11]` defog, `[16]` colour and saturation (`bcsh_*`) |
| `gamma_rgb_lut_saddr` | the brightness curve, 129 points up to 4095; a lower start gives more contrast |
| `ae_at_list` | the brightness that exposure aims at, from bright scenes to dark |
| `awb_*` | white balance |
| `bcsh_ccmmatrix_d`, `_t`, `_a` | colour matrix for daylight, mixed light and lamps, rows red, green, blue; 1024 is 1.0, and for a negative number add 16384 to it: -1024 is 15360 |
| `bcsh_smin*`, `bcsh_smax*` | saturation, 1024 is 1.0 |
| `sdns_*`, `mdns_*` | noise reduction: in one frame, and over time |
| `y_sp_*`, `dmsc_*` | sharpening, demosaicing |

Arrays of 9 mostly go by sensor gain, or by exposure: the first value is for
bright light, the last for the dark.

## Good to know

- A change goes to the set in use, day or night. When the camera switches
  between them, changes that were not saved are gone from the picture, but they
  stay in the list, `/tmp/isptune.txt`.
- Restart the video program after `save`. Until then the driver goes back to
  the tuning of its start when day and night change; `reset` brings the saved
  one back.
- To go back to the firmware's file, use
  `cp /rom/etc/sensor/<sensor>-t31.bin /etc/sensor/` and restart the camera.
- Some arrays can be read but not changed, and `load` leaves them out with a
  message: measured values such as `ae_result` or `awb_ct`, the black level
  (`gb_blc_*`), which the driver has in other units than the file, and five
  `mdns_*` arrays on cameras whose driver saves memory (`isp_memopt=1`).
- The driver sets switches 0, 1, 3, 19, 23 and 25 to 30 of `top_bypass` itself.
- If the camera's tuning file is not `/etc/sensor/<sensor>-t31.bin`, give its
  path to `save` and `reset`.

## Building

```sh
make CROSS_COMPILE=mipsel-openipc-linux-musl- LDFLAGS='-static -s'
```
