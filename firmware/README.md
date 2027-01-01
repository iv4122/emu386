# BIOS and VGA BIOS

| File | What | SHA-256 starts with |
|---|---|---|
| `bios.bin` | SeaBIOS rel-1.17.0, 128 KB, with `bios.patch` | `8f0eda13` |
| `bios-nt.bin` | The same BIOS for the second kind of PC (profile `nt`, for Windows 2000 and XP): with ACPI and memory types | `be2a1aec` |
| `vgabios.bin` | SeaVGABIOS from the same sources, with `vgabios.patch`, for the plain VGA card | `4fd131b8` |
| `vgabios-cirrus.bin` | The same for the Cirrus Logic GD5446, with `vgabios.patch` and `vgabios-cirrus.patch` | `1b7e1c41` |

Built from https://github.com/coreboot/seabios, commit `b52ca86e094d19b58e2304417787e96b940e39c6`,
with the settings in `bios.config`, `bios-nt.config`, `vgabios.config` and `vgabios-cirrus.config`. `tools/build_firmware.sh` repeats the build and gives the same files.

`bios.patch` (2026-12-31) changes three things:
- **Power switch:** the BIOS switches the PC off through emu386's port 8900h. Without it the BIOS only stops the processor,
  and that does not work under a DOS memory manager.
- **Floppy controller:** SeaBIOS leaves it in reset when it is not in use. Windows 98 asks it for a sign of life and gets none,
  so it installs no floppy controller. Now it is only in reset for a moment.
- **Names:** the BIOS tables say "emu386" instead of "Bochs", with a date from 1999. CPU-Z shows them.

One setting matters for Windows 98: `CONFIG_PNPBIOS` is off. SeaBIOS announces a Plug and Play BIOS but answers "not supported"
to every question. Windows 98 trusts it, does not look for the PCI bus itself and shows "Plug and Play BIOS" with an error.

**ACPI.** The tables of the `nt` PC do not come from SeaBIOS. The machine makes them (`core/machine/acpi.cpp`) and hands them to the BIOS, which puts
them into memory. The part that describes the devices is `core/machine/dsdt.asl`. `tools/build_acpi.sh` turns it into `dsdt.inc`, which is in git.

`vgabios.patch` changes two things in the VGA BIOS (2026-12-31), both found with CheckIt:
- Monochrome modes such as 07h stayed black, because a register was reset at the colour address only.
- A beep scrolled the screen when the cursor was hidden below the last line.

`vgabios-cirrus.patch` (2026-12-31): the tables for the large modes left the screen switched off (bit 5 of sequencer register 1).
The picture in 800x600 stayed black under Windows 98, whose driver keeps that bit. Twelve tables now say 01h instead of 21h.

SeaBIOS is licensed under the GNU LGPL version 3. Anyone who gets these files must also be able to get the sources above, these patches
and the licence texts, `COPYING` and `COPYING.LESSER` in this folder. The app has to show this in its "About" page.
