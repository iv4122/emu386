# BIOS and VGA BIOS

| File | What | SHA-256 starts with |
|---|---|---|
| `bios.bin` | SeaBIOS rel-1.17.0, 128 KB | `045aee62` |
| `vgabios.bin` | SeaVGABIOS from the same sources, with `vgabios.patch` | `8e7390c4` |

Built from https://github.com/coreboot/seabios, commit `b52ca86e094d19b58e2304417787e96b940e39c6`,
with the settings in `bios.config` and `vgabios.config`. `tools/build_firmware.sh` repeats the build.

`bios.bin` is unmodified. `vgabios.patch` changes two things in the VGA BIOS (2026-12-31), both found with CheckIt:
- Monochrome modes such as 07h stayed black, because a register was reset at the colour address only.
- A beep scrolled the screen when the cursor was hidden below the last line.

SeaBIOS is licensed under the GNU LGPL version 3. Anyone who gets these files must also be able to get the sources above, this patch
and the licence texts, `COPYING` and `COPYING.LESSER` in this folder. The app has to show this in its "About" page.
