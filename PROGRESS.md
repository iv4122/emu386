# Progress log

One entry per iteration: a round of work that ends with a checked result. Newest at the bottom.
The plan and the exit check of every milestone are in [PLAN.md](PLAN.md).

| Iteration | Milestone | Status |
|---|---|---|
| 1 | M0: build skeleton, speed and JIT memory tests | done |
| 2 | M0: measurements on the phone, heat test | done, **M0 passed** |
| 3 | M1: 386 processor, real mode | done, **M1 passed** |
| 4 | M2: BIOS, FreeDOS media, 32-bit protected mode basics | done |
| 5 | M2: PC hardware, disk images, FreeDOS on PC and phone | done, **M2 passed** |
| 6 | CheckIt as an outside check, project on GitHub | done |
| 7 | M3: Android app | done, **M3 passed** |
| 8 | M4: complete Pentium processor with coprocessor, Linux | done, **M4 passed** |
| 9 | M5: Windows 98 on the PC, `win98-test` image | done, **M5 passed** |

---

## Iteration 1 - M0: skeleton and test programs (2026-12-31)

**Done**
- Git repository with `files/` (CD images, keys) and all disk images ignored from the first commit.
- Build for PC, ARM64 and Android; test app `org.emu386.app`.
- Test programs: interpreter speed, upper limit for a JIT, four ways to get JIT memory, phone hardware report.

**Findings**
- Keeping instructions decoded nearly doubles the interpreter's speed (162 to 310 million/s on the PC).

**Result:** tests pass on x86-64 and ARM64. Commit `5de1923`.

## Iteration 2 - M0: measurements on the phone (2026-12-31)

**Done**
- Ran the test app on the moto g power 2026, including 10 minutes at full load.

**Findings**
- All JIT memory methods work in a real app. The JIT will use `memfd` with two views.
- No slowdown after 10 minutes, battery at 27 °C.

**Results**

| Check | Phone | Needed |
|---|---|---|
| Interpreter with decoded cache | 177 million instructions/s | 100 |
| Upper limit for a JIT | 3340 million instructions/s | - |
| JIT memory in an app | works | yes |

**M0 passed.** Commit `82e1647`.

## Iteration 3 - M1: 386 processor, real mode (2026-12-31)

**Done**
- Processor core in `core/cpu`: decoder, instruction handlers, memory access, interrupts, self-modifying code.
- Test runner for tests recorded on a real 386EX, our own direct tests, and random programs run two ways.

**Findings**
- First full run: 2,655 of 1,758,699 tests failed. They showed about ten undocumented habits of the real chip
  (for example, POPA keeps registers it has already loaded when it faults). All are now copied.
- The recorded tests check one instruction at a time. The random programs found a bug they cannot see: a taken `INTO`
  made the instruction count wrong, which would have made the emulated clock drift.

**Results**

| Check | Result |
|---|---|
| Tests from the real chip | 1,758,699 of 1,758,699 pass on x86-64, ARM64 and the build with memory checks |
| Random programs | 1,500 programs, 6.8 million instructions, same result both ways |
| Speed on the PC | 430 million instructions/s |
| Speed on the phone | not measured yet |

**M1 passed.** Commit `a7b278a`.

## Iteration 4 - M2: BIOS, FreeDOS media, 32-bit protected mode basics (2026-12-31)

**Done**
- SeaBIOS and its VGA BIOS built from unmodified sources; FreeDOS 1.4 media downloaded and checked.
- Protected mode without privilege changes, and the 486 instructions.

**Findings**
- SeaBIOS switches to 32-bit protected mode right after power-on, but the plan had protected mode only in M4. The
  segment part therefore moved into M2. Paging, V86, tasks and privilege levels stay in M4.
- SeaBIOS uses `WBINVD`, a 486 instruction. The emulated processor is a 486 until M4 makes it a Pentium.
- FreeDOS memory managers of the EMM386 kind (JEMM) need V86 and paging, so until M4 the FreeDOS image starts without one.
- Windows' own `curl` rejects the certificate of the FreeDOS mirror because its certificate list is old. The certificate
  is valid in Ubuntu, so the download runs there and is compared with the published SHA-256 sums.

**Result:** all 1,758,699 processor tests still pass.

## Iteration 5 - M2: PC hardware, disk images, FreeDOS on PC and phone (2026-12-31)

**Done**
- The machine: chipset, interrupts, timers, DMA, clock, keyboard and mouse, floppy, IDE disk and CD, VGA.
- Disk images whose original is never written. Changes go to a second file and can be thrown away.
- Program `emu386` for the PC: terminal view, and a command mode for automatic runs. It also runs on the phone.
- `tools/make_freedos_image.sh` makes the `freedos` image without help: it runs the FreeDOS installer in the emulator.
- New automatic tests: protected mode, 486 instructions, disk images, all ways to boot, graphics modes.
- First pictures in `docs/screenshots`. New in the plan, as you asked: CPU-Z in every Windows image, CheckIt in the DOS
  image, screenshots at every milestone.

**Findings**
- FreeDOS started on the second try. The first stopped because SeaBIOS measures the size of the IDE controller's address
  with all 32 bits, and our register only had 16.
- DOS programs often write right next to code or into it. Searching all decoded code of the page on each write made the
  FreeDOS installer 5 times slower (16.1 s instead of 3.2 s). Each block of code can now be removed directly, and blocks
  that fell out of the cache no longer stay in the list.
- One installer window shows "D?" instead of a question. Bochs shows the same broken text, so it is a bug in the
  installer's own tool and not in the emulator.
- The Bochs BIOS packaged by Ubuntu crashes in a loop. Its older "legacy" BIOS works, and so `tools/bochs_compare.sh` uses it.
- PC and phone end in exactly the same state after the same input: same guest time, same registers.
- CPU-Z: the Vintage Edition 1.04 is made for Windows 95/98, 2.x versions run on XP, 3.x needs Windows 7. Windows 2000 is
  not confirmed anywhere. CheckIt was a paid product, so you need to supply it.

**Results**

| Check | Result |
|---|---|
| Floppy 720 KB, 1.2 MB, 1.44 MB; CD with and without floppy emulation; hard disk | all start |
| Boot choice with three drives present | follows the order given |
| 10 boots in a row with clean switch-off | PC yes, phone yes |
| File system written by the guest, checked with Linux' `fsck` | no errors |
| Original image after all tests | unchanged (SHA-256) |
| Program killed 25 times during writes | no finished write lost |
| Protected mode, 52 lines of results | equal to Bochs |
| Speed while starting FreeDOS | PC 237, phone 111 million instructions/s |

**Known limits:** no JEMM before M4; a sudden power loss of the whole phone can damage the newest disk changes; mouse
movement, disk DMA and a second hard disk are written but not tested yet.

**M2 passed.** Commit `3aa10ce`. The full test run (three builds) takes about one minute.

## Iteration 6 - CheckIt, project on GitHub (2026-12-31)

**Done**
- The project is on GitHub as a public repository, `iv4122/emu386`. CD images, product keys, disk images and CheckIt
  are not in it. Checked before the push: no keys, no private addresses.
- New private image `freedos-checkit`: FreeDOS plus CheckIt 3.0, installed by its own installer from two 360 KB floppies.
- The CheckIt check runs by itself: 15 sessions at the same time, 73 pictures, on the PC and on the phone.
- The `emu386` program can move the mouse and hold a key down.
- All CheckIt screens are saved, single and as contact sheets.

**Findings: CheckIt found three bugs that my own tests had missed**
- *CPU Interrupt Bug*: after `MOV SS` the processor must not stop for tracing before the next instruction. Ours did,
  like the first 8088 chips. The tests from the real chip don't cover tracing across two instructions. Fixed, with a new test.
- *Black screen in mode 07h*: SeaVGABIOS resets a VGA register at the colour address only, but monochrome modes have it
  at another address. Fixed with a small patch in `firmware/`.
- *Screen jumps up one line*: SeaVGABIOS scrolls after a beep if the cursor is hidden below the screen. Same patch.

Also missing until now: a key that is held down did not repeat. The keyboard does that itself now, with the speed the guest asks for.

**Results**

| CheckIt 3.0 | Result |
|---|---|
| System found | 80486, 640 KB + 64 MB, VGA, 268 MB hard disk, 1.2 MB floppy, mouse: all correct |
| Memory, processor, protected mode, DMA and interrupt controllers | passed |
| Clock: time, date, alarm, elapsed time | passed |
| Hard disk: controller, linear, butterfly and random reads | passed |
| Floppy: random reads and writes | passed |
| Video: memory, 8 pages, 5 text modes, 10 graphics modes, palettes, pure colours | passed, checked by eye |
| Keyboard: keys, repeat, lights. Mouse: buttons, all four edges | passed |
| Phone | all passed in 33 s, all 73 pictures identical to the PC |
| Not tested | coprocessor (comes in M4), serial and parallel ports and joystick (not built) |

CheckIt shows nonsense for the hard disk type in its CMOS table (-15229 cylinders). It looks the type up in a table that only
old BIOSes had; the disk itself is found and tested correctly.

## Iteration 7 - Android app (M3) (2026-12-31)

**Done**
- **The app**: list of PCs with picture and state, touch keyboard, touchpad mouse, settings, import, export, duplicate, reset,
  delete, new empty disk, CD and floppy change while running. FreeDOS is part of the app (11.7 MB in total).
- **Sessions**: the whole machine is saved when you leave, and continues later. Tied to the exact disk contents.
- **Real time**: the guest clock follows the real one, and the guest speed adapts to what the phone can do.
- **Power loss**: disk changes that never reached the storage are dropped after a restart instead of becoming garbage.
- **Checks**: `tools/phone_app.sh` tests the app on the phone in about a minute. New PC tests for save states, real time and power loss.

**Findings: the phone found what the PC tests could not**
- *"The saved state is damaged"*, only on the phone: I set a file buffer after the first read. The PC's C library allows that,
  Android's forgets what it had read ahead. Fixed.
- *Crash when changing from one PC to another*: Android keeps the old screen for a moment, so two threads drew with the same
  buffer. Now each has its own. The late "I am closed" of the old screen also paused the new PC. Fixed.
- *Two-finger tap* was taken for a movement if the fingers were not level. Fixed.
- FreeDOS packs from 256 MB to 7 MB, so it can be part of the app.

**Results**

| Check | Result |
|---|---|
| M3 check on the phone | all passed, 69 s |
| PC tests in three builds | 8 of 8 passed in each |
| Interrupted sessions on the PC | 62, always with the same end |
| Continue a session after a forced stop | 0.8 to 0.9 s, including the start of the app |
| CheckIt mouse test by touch | passed |

**Speed: why CheckIt had shown the same numbers on the PC and on the phone.** The tests use a clock that counts instructions, so that
every run is repeatable. In the app the clock is real:

| CheckIt 3.0 | Test clock (PC and phone) | App on the phone, real time |
|---|---|---|
| Dhrystones | 45,214 | **117,629** |
| "MHz" as CheckIt estimates it | 629 | **1446** |
| Compared to an IBM PC-XT | - | 342 times (processor), 404 times (math) |

The app runs 52 to 121 million instructions per second, depending on what the guest does.

**Known limits:** FreeDOS entries with JEMM need paging (M4), and the app says so. No real USB or Bluetooth mouse yet. DOS programs that
wait in a loop keep one core busy.

**M3 passed.**

---

## Iteration 8 - The complete processor (M4) (2026-12-31)

**Done**
- **Privilege levels, call gates, hardware tasks, virtual 8086 mode, paging** with 4 KB and 4 MB pages, debug registers.
- **Coprocessor (x87)**: own 80-bit arithmetic with whole numbers only, so PC and phone give the same results to the bit.
- **Pentium instructions**: CPUID, clock counter, model-specific registers, CMPXCHG8B. The guest sees a Pentium at 200 MHz.
- **Linux boots to a shell** on the PC, on the phone and in the app. It is now part of the tests.
- **FreeDOS with memory managers**: start menu entries 1 to 3, which had stopped with a message until now.
- **App 0.4** with the new processor. Sessions saved by version 0.3 continue on the same screen; checked on the phone.
- The CheckIt check also runs the coprocessor tests and waits for the end of the speed test. All pictures taken again on the phone.

**Findings: every outside reference found something**
- *This PC's real processor* (x87): about ten small differences, for example the order of error checks, reserved bits of the control
  word, results of FPREM and FSCALE for extreme numbers, and an undocumented instruction.
- *Bochs* (protected mode): the I/O permission map was ignored in virtual 8086 mode, a task switch did not clear local breakpoints,
  the resume flag was missing after a task gate, and a fault in a half-loaded task used the wrong stack.
- *Linux*: a quarter of the time went into decoding, because the table for decoded code was too small for an operating system. A 16 times
  larger table made the boot faster: from about 130 to 153 million instructions/s on the PC.
- *JEMM*: switching FreeDOS off crashed inside the BIOS. The BIOS had only "interrupts off, then HLT" to switch off. A memory manager
  catches HLT and waits with interrupts on, so the timer destroyed the BIOS's stack. The processor was right; the PC had no power
  switch. Now it has one, and the DOS test starts and switches off with all three memory managers.
- *The memory-checked build*: one overflow in the conversion to decimal numbers.
- The BIOS files had contained the build time and the name of the PC. Now every build gives the same files, without them.

**Results**

| Check | Result |
|---|---|
| test386.asm, as 386 and as Pentium | passes to the end, 44,926 result lines equal to the reference |
| x87 against the real i7-11800H | 384 instructions, 76.8 million tests, all passed; same checksum on ARM64 |
| Protected mode against Bochs | 392 result lines equal |
| Linux boot, 1.9 billion instructions | PC 12.3 s, phone 22.7 s; math, sorting, CD checksum correct, no kernel error |
| CheckIt | 15 of 15 sessions on PC and phone; system board 9 of 9 |
| Speed starting FreeDOS | PC about 200, phone 107 million instructions/s (M2: 237 and 111) |
| PC tests in three builds | 11 of 11 passed in each, 143 s |
| M3 check on the phone, with app 0.4 | all passed |

| CheckIt 3.0 in the app, real time | App 0.3, no coprocessor | App 0.4, three runs |
|---|---|---|
| Whetstones (math) | 2.7 million | **40 to 54 million**, 15 to 20 times faster |
| Dhrystones (whole numbers) | 117,629 | 100,825, about 14 % slower: the price of paging and privilege checks |

**Known limits:** the coprocessor always calculates with 80 bits in software; the fast modes come in M11. Tiny Core Linux needs 96 MB of
memory, more than the app's standard of 64 MB. The tests under ARM64 emulation and with memory checks leave Linux out, because it
would take too long there; Linux on ARM64 was checked on the phone itself.

**M4 passed.**

## Iteration 9 - Windows 98 on the PC (M5) (2026-12-31)

**Done**
- **Windows 98 SE installs from the original CD**, from an empty disk to the desktop: partition, format, copying, hardware detection,
  three restarts, first login. The processor and the devices needed no change for it.
- **`tools/make_windows98_image.sh`** does the whole installation without help and makes the image `win98-test`. M6 and M9 can use it too.
  The product key goes from the file in `files/` straight into the setup page. It is never shown, stored or photographed.
- **CPU-Z 1.04 is installed**, with a shortcut on the desktop. `tools/get_cpuz.sh` downloads it from its maker, checks it and puts it
  on a small CD together with an installation script (`tools/make_cd.py`, `tools/windows/install98.vbs`).
- **`tests/win98/boots.sh`** starts an image again and again, checks that the desktop appears, shuts Windows down through the Start menu
  and looks at the disk afterwards. `tests/win98/programs.sh` does the CPU-Z check and runs ScanDisk.
- New command `idle` for scripts: wait until the guest has nothing more to do. That is how a script sees that Windows has finished starting.
- New Windows PCs get 128 MB of memory, in the app and on the command line. App version 0.5, with the new BIOS.

**Findings: the emulated hardware was fine, the BIOS was not**
- *No PCI bus in Windows.* The Device Manager showed "Plug and Play BIOS" with an error, and neither the PCI bus nor the cards on it.
  SeaBIOS announces a Plug and Play BIOS but answers "not supported" to every question, and Windows then does not look for the PCI bus itself.
  Without this announcement it finds everything.
- *No floppy drive in 32-bit mode.* Windows asked the floppy controller for its status four times, got nothing, and gave up. SeaBIOS keeps the
  controller in reset while it is not in use. Now it wakes the controller again, and Windows installs its driver.
- *A new CD that looked like the old one.* Windows kept showing the old files after a change of CD, because my CD images had identical
  headers. Real CDs differ in date or name. The script now writes a checksum of the contents into the header.
- *My mistake:* two builds of the BIOS had failed without my noticing, because my script filtered the error messages. So the first
  "10 starts" were made with the previous BIOS. All checks below were made with the final one.
- Hardware detection is the slowest part, about 65 million instructions/s. Most of that time goes into page tables. This is a task for M7.

**Results**

| Check | Result |
|---|---|
| Full installation from the CD, by script | complete without help, 117,500 million instructions in 18 minutes (108 million/s) |
| 10 starts and shutdowns in a row | 10 of 10, desktop reached each time; 22 s of guest time, about 6 s of real time each |
| Disk after that | marked clean, no errors (fsck) |
| Windows' own disk check (ScanDisk) | "did not find any errors on this drive" |
| Device Manager | PCI bus, chipset, floppy, disks, CD, mouse found. No device with a problem. "Your system is configured for optimal performance" |
| Floppy in Windows | 200,000 bytes read and written, no differences |
| CPU-Z | opens by double-click; Intel Pentium P54CS, steady 199.99 to 200.00 MHz, 8+8 KB cache, i440FX/PIIX3, 128 MB; the CPU, Caches, Mainboard, Memory, SPD and Graphics pages open; closes normally |
| Start, Shut Down | switches the PC off |
| PC tests in three builds, with the final BIOS | 11 of 11 passed in each, 137 s |
| CheckIt, with the final BIOS | 15 of 15 sessions on PC and phone |
| M3 check on the phone, with app 0.5 | all passed |

**Known limits:** Windows shows 640x480 in 16 colors, because it has no driver for a better card yet (M8). There is no sound and no network (M8).
The image `win98-test` is private, like all Windows images: it contains the product key.

**M5 passed.** Next is M6: Windows 98 on the phone.
