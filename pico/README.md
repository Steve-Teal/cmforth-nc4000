# NC4000 emulator for the Raspberry Pi Pico

`novix.c` is a C port of the reference simulator (`../sim/nc4sim.py`) with the
cmFORTH image (`../cmforth/cmforth_pico.bin`) built in. The NC4000's B port
is on GP0-GP15 and its X port on GP16-GP28 (X9 = GP25, the on-board LED). The
console is the Pico's USB serial port.

| File | Board |
|---|---|
| `novix.uf2` | Raspberry Pi Pico and Pico W (RP2040) |
| `novix_pico2.uf2` | Raspberry Pi Pico 2 (RP2350) |

To install: hold BOOTSEL while plugging the Pico in, then copy the `.uf2` file
to the drive that appears. In the terminal, Ctrl-R resets the NC4000 and
Ctrl-T shows its registers and speed. Pinout, wiring and examples:
`../docs/NC4000_Pico_Quick_Start_and_Wiring_Guide.pdf`.

To build (needs the [Pico SDK](https://github.com/raspberrypi/pico-sdk)):

```
mkdir build && cd build
cmake -DPICO_SDK_PATH=/path/to/pico-sdk -DPICO_BOARD=pico ..    # or pico2
make                                                             # gives novix.uf2
```

If you rebuild the cmFORTH image, regenerate the `cmforth[]` array in
`novix.c` from `cmforth_pico.bin` (16-bit big-endian words, from address 0).
