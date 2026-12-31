# BIOS and VGA BIOS

| File | What | SHA-256 starts with |
|---|---|---|
| `bios.bin` | SeaBIOS rel-1.17.0, 128 KB | `045aee62` |
| `vgabios.bin` | SeaVGABIOS from the same sources | `253da46c` |

Built from the **unmodified** sources of https://github.com/coreboot/seabios, commit `b52ca86e094d19b58e2304417787e96b940e39c6`,
with the settings in `bios.config` and `vgabios.config`. `tools/build_firmware.sh` repeats the build.

SeaBIOS is licensed under the GNU LGPL version 3. Anyone who gets these files must also be able to get the sources above
and the licence text (`COPYING` and `COPYING.LESSER` in the SeaBIOS sources). The app has to show this in its "About" page.
