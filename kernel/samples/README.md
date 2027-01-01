# Sample drivers of Ingenic's SDKs

None of these is built by default. Name the ones you need:

    make ... SOC=t31 SAMPLES="motor2 sample_timer"

On a chip that is not listed a sample builds nothing.

| Name             | Module                | Chips                   | What it is                                                 |
|------------------|-----------------------|-------------------------|------------------------------------------------------------|
| `motor2`         | `sample_motor`        | T23, T30, T31, T40      | two stepper motors with limit switches                     |
| `motor3_ms419xx` | `sample_motor`        | T23, T30, T31, T40, T41 | lens motors on an MS419xx (SPI)                            |
| `motor_i2c`      | `sample_motor`        | T23                     | motors on an MS32006 (I2C)                                 |
| `stepper_motor`  | `motor`               | T41                     | two stepper motors without limit switches                  |
| `stepper_motor2` | `motor`               | T41                     | two stepper motors with limit switches                     |
| `sample_timer`   | `sample_timer`        | T30, T31, T40, T41      | a hardware timer with its interrupt                        |
| `timer-t23`      | `timer`               | T23                     | the same for T23, with `/dev/timer`                        |
| `slcd`           | `jzfb`, `lcd-device`  | T23, T30, T31           | frame buffer and a 240x240 panel                           |
| `spi_nand`       | `jz_spi_nand`         | T23, T30, T31           | SPI NAND flash on SSI0                                     |
| `eeprom_at24`    | `eeprom_at24`         | T23                     | I2C EEPROM                                                 |
| `rtc_i2c`        | `rtc_i2c`             | T23                     | BM8563 clock chip: prints the time, sets a fixed date      |
| `dwu`            | `jz_dwu`              | T40                     | reports accesses to a guarded range of the memory          |
| `bus_monitor`    | `bus_monitor`         | T40, T41                | counts and watches accesses on the memory bus              |

- The modules keep the names they have in the SDK, so only one sample with the same module can be built at a time.
  `stepper_motor` and `stepper_motor2` take the place of `misc/motor`, which has the same module name.
- Motor, timer and PWM drivers each take a timer channel: one channel serves only the driver that is loaded first. The timer
  samples use channel 0 (T30, T31 with kernel 3.10) or 3 (all others), `stepper_motor2` uses 3, too.
- Pins and limits are those of the SDK's examples. Change them for your board before you load a motor or display driver.
- `slcd` needs a kernel with `CONFIG_FB`; `spi_nand` and `motor3_ms419xx` need one with SPI.
- `spi_nand` and the MX35LF2GE4AB: this chip probably needs a plane bit in its address, which the driver does not send.
  Check that before you write to one.

## Kernel 7.3

All samples build there, too. Differences:

- The kernel has its own drivers for three of the chips. Describe the chip in the device tree of the board and use those:
  `rtc-pcf8563` instead of `rtc_i2c`, `at24` instead of `eeprom_at24`, `spinand` instead of `spi_nand`. The modules
  `eeprom_at24` and `jz_spi_nand` only tell these drivers where the chip is; the sample's own code is not used.
- `motor_i2c`, `eeprom_at24` and `rtc_i2c` need I2C bus 1, `motor3_ms419xx` and `spi_nand` need SSI0 with the driver
  `spi-ingenic`. Both are off in the device trees: set `status = "okay"`, and for I2C the pins and `clock-frequency`.
- A timer channel that the kernel's PWM driver uses is refused with a message.
- `slcd` needs `CONFIG_FB` and `CONFIG_LCD_CLASS_DEVICE`.
