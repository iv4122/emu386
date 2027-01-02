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
| 10 | M6: Windows 98 on the phone | done, **M6 passed** |
| 11 | M7: compiler for ARM64 | done, **M7 passed**, with one goal only partly reached |
| 12 | M8: 800x600 in color, sound, network | done, **M8 passed** |
| 13 | M9: USB, final Windows 98 images | done, **M9 passed** |
| 14 | M11: Pentium III, ACPI, faster compiler | done, **M11 passed** |
| 15 | M12: Windows 2000 | done, **M12 passed** |
| 16 | M13: Windows XP | done, **M13 passed** |
| 17 | M17: the phone's microphone | done, one check left for the user: a real voice |
| 18 | M18: the phone's camera in Windows XP | done, one check left for the user: a real picture |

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

---

## Iteration 10 - Windows 98 on the phone (M6) (2026-12-31)

**Done**
- **The image made on the PC runs in the app.** `tools/pack_image.py` packs an image folder into a .zip, and the app imports it: 4 GB disk,
  108 MB file, 14 s. It starts, is used with finger and touch keyboard, and shuts down through the Start menu.
- **Windows 98 installs on the phone**, in two ways: with the command-line program (`tools/make_windows98_image.sh --phone`), and in the app itself
  (`tests/win98/install_in_app.py`, which waits for each page of the setup by comparing pictures and then presses the keys).
- **New disk dialog:** the CD to install from can be chosen right there. The PC then starts from the CD first.
- **`tools/phone_windows98.sh`** is the check of this milestone: starts in a row, app killed in the middle of a word, power cut, CPU-Z, disk.
- Touchpad: for Windows it no longer speeds up quick movements, because Windows does that itself. Before, the pointer overshot.
- The list of PCs keeps a picture of the running system. Before, it was black after a shutdown.
- App version 0.6.

**Findings**
- *The app needed twice as long as the command-line program.* Three reasons, found by measuring one after the other:
  1. *Windows' own programs took the slow path for every memory access.* Windows 98 gives each 32-bit program a data segment that "grows down", so that
     accesses near address 0 are caught. My quick check knew only normal segments and sent all others the long way, with a walk through the page
     tables each time. In such a program, 32 of 100 instructions did that. Now the quick check knows both kinds: 130 instead of 32 million
     instructions/s in that phase.
  2. *The time control left 15% unused and reacted slowly.* Then the core was idle for moments, and Android lowered its clock.
  3. *More work, not less speed:* on the first start of a day, Windows makes a backup of its registry. The command-line runs always had the same date, so
     they never showed it. The new option `--now` does.
- *Two wrong turns:* I first suspected unaligned accesses. They were slow too and are fast now, but that changed nothing here. Only counting the reasons showed the
  real one. And my first measurements ran on a disk that had not been shut down cleanly, so they included ScanDisk.
- *The checked build found my mistake:* unaligned addresses were passed on as pointers that must be aligned. Fixed; the finished program is the same.
- **The installation is repeatable to the last bit.** The guest's clock counts instructions, so the same steps give the same disk. That makes the checksum of an
  installed disk a very strong test: 117,530 million instructions, and one wrong result anywhere would change it.

**Results**

| Check | Result |
|---|---|
| 10 starts and shutdowns in a row, in the app | 10 of 10. Desktop after 9.1 to 9.5 s (7 times) or 11.7 s (3 times) |
| First start of a day | 12.1 s, before the speed work 22 to 24 s |
| Installation in the app, from the CD | complete in 21.4 minutes, CPU-Z included. Disk clean, no errors |
| Installation with the command-line program, on the phone | 27.6 minutes, 71 million instructions/s, at the same time as the one in the app |
| Its disk, compared with the PC (old core, new core) | **equal to the last bit**, all three: SHA-256 `7a420ed8...` |
| The app is ended in the middle of a word | back after 0.8 s, the word is finished, Notepad opens |
| Power cut | Windows checks its disk by itself, desktop after 21 s |
| Disk after all of this | marked clean, no errors |
| CPU-Z in the app, from the shortcut on the desktop | Intel Pentium P54CS, steady 200.00 MHz |
| 10 starts on the PC with the new core | 10 of 10, disk clean |
| PC tests in three builds | 11 of 11 passed in each, 3 min 13 s |
| M3 check of the app | 27 of 27 |
| CheckIt | 15 of 15 sessions, on PC and phone |
| Temperature during two installations at once | 29 °C at the surface, no slowing down |

**Known limits:** 640x480 in 16 colors, no sound, no network: that is M8. If Android ends the app while it is *in front* (or the battery dies), that is a power cut
for the PC inside. Windows then checks its disk. In the background the session is always saved first.

**For M7, already measured:** 88% of all instructions of a Windows start run with segments that begin at 0, so compiled code can do without most segment checks.
A block has 3 instructions on average, so jumps between blocks have to be very cheap. About 60 forms of instructions make up 90% of the work.

**M6 passed.** Next is M7: the compiler for ARM64.

## Iteration 11 - The compiler for ARM64 (M7) (2026-12-31)

**Done**
- **A compiler (JIT)** that turns the PC's x86 code into machine code of the phone: `core/jit/jit.cpp`, with its own small assembler, `core/jit/a64.h`.
  It is on by default. A block of code is compiled after it has run 32 times; before that, and for rare instructions, the interpreter does the work.
  Both can hand over to each other at every instruction.
- **Compiled code does exactly the same as the interpreter**, and counts the same instructions. So the guest's clock, interrupts and disks are equal too.
- The interpreter became faster as well: 83 instead of 68 million instructions/s in the Windows start.
- **App 0.7:** new setting *Processor*: compiler, or interpreter only. If something goes wrong, this shows whether the compiler is the reason.
- **`tests/test_jit.cpp`:** random programs run with the compiler and with the interpreter, and everything is compared. `tools/phone_cli.sh test` does it on the phone.
- **`tests/jit_mutants.sh`:** puts 48 errors into the compiler, one at a time, and checks that the test finds each of them.
- `tools/test.sh` now runs the processor tests for ARM64 with every block compiled at once.

**How it works, in short**
- The 8 registers of the guest stay in registers of the phone's processor. Flags are only worked out if something reads them.
- Jumps between blocks lead directly from one piece of compiled code to the next. Other jumps go through a table.
- Memory is accessed directly after a check of 5 instructions. Code that changes itself is noticed, and its blocks are dropped.
- The memory for compiled code has two views, one to write and one to run. It is never writable and executable at the same address.

**Findings**
- *My random test was much weaker than it looked.* It said "all equal" for thousands of programs. Then I put errors into the compiler on purpose, and 13 of 48 were not
  found. The reason: two of three programs ended after some 20 instructions with an exception, or hung in a loop of 3 instructions. Now they go on in another place after
  an exception. That gives 10 times as many jumps between blocks and 30 times as many exceptions. The better test found **two real errors** at once:
  1. POPF that ends single-step mode did not end it. This would have hit debuggers and some copy protections.
  2. After STI or MOV SS, a time slice could end some instructions too late, if exactly one instruction was left and something else had just happened.
  Windows had installed without a difference before, so a complete installation alone would not have shown either of them.
- *Windows' start is hard to speed up.* Most of its code runs only a few times, and a large part of the time it only waits: it reads the timer chip 13.6 million times and the
  state of the screen 1.5 million times. Each of these leaves the compiled code.
- *Windows forgets its address translations all the time.* So the table of jumps keeps its entries and only checks that the page is still in the same place.

**Results**

| Check | Result |
|---|---|
| Complete Windows 98 installation on the phone, 117,530 million instructions | **The disk is equal to the interpreter's to the last bit**, SHA-256 `7a420ed8...`. 14.3 minutes, 137 million instructions/s; the interpreter of M6 needed 27.6 minutes |
| Random programs on the phone, compiler against interpreter | 60,000 programs, 490 million instructions, 1.16 million exceptions: all equal |
| Errors put into the compiler on purpose | 48 of 48 found. With the first version of the test, 13 of 48 were missed |
| PC tests in three builds | 13 of 13 passed in each. For ARM64, the processor tests run with every block compiled at once |
| The app 0.7 on the phone, `tools/phone_app.sh` | 27 of 27 |
| Windows start on the phone, command-line program | 600 million instructions in 3.6 to 3.7 s, **160 to 175 million/s**. Interpreter now 83, at the end of M6 68 |
| Calculations on the phone | 1,080 (16-bit) and 1,470 (32-bit) million/s, **6 to 8 times** the interpreter |
| Windows 98 in the app, `tools/phone_windows98.sh` | 10 of 10 starts. Desktop after **5.5 to 6.9 s**, with M6 9 to 12 s. The session survives the end of the app, the disk has no errors, CPU-Z works |
| CheckIt on the phone, `tools/phone_checkit.sh` | 15 of 15 runs, the same pictures as with the interpreter |
| Heat test, 10 minutes at full load | No loss: 1,084 and 1,473 million/s at the start, 1,084 and 1,472 at the end. Android reports no heat |

**The goal "at least 4 times faster" is met for calculations, but not for the start of Windows.** That is about 2 times as fast as today's interpreter, and 2.4 times as fast as M6.

**My mistake:** I installed the new app while a PC was running in it on the phone, opened by hand. For Windows that was a power cut. I had asked the app for its state, but in
the same command as the installation. Now every script that installs or ends the app looks first, and refuses if a PC is running.

**M7 passed.** Next is M8: 800x600 in 16-bit color, sound, network.

## Iteration 12 - 800x600, sound and network (M8) (2027-01-01)

**Done**
- **Graphics card Cirrus Logic GD5446** (`core/devices/cirrus.cpp`, `blitter.cpp`): up to 1024x768 in color, with the part that draws and moves rectangles by itself.
  Windows 98 has the driver on its CD. Our image starts in 800x600 with 16-bit color.
- **Sound Blaster 16** (`sb16.cpp`) with the **OPL3 FM synthesizer** (`opl3.cpp`) and the PC speaker. The phone plays it through AAudio with at least 40 ms in reserve. After
  4 seconds of silence the app closes the sound output, which saves power.
- **Network card Realtek RTL8029** (`rtl8029.cpp`) with a small router of our own (`core/net/nat.cpp`). Programs in the PC reach the internet through the phone's connection,
  without special rights on the phone. The network is off until you switch it on for a PC.
- **Each image says which cards it has** (`machine.json`, and three new lines in the settings of the app). Images from before keep their old hardware.
- **New images:** `win98-test` with drivers for all three cards, `freedos` and `freedos-checkit` with the Sound Blaster set up for games.
- **App 0.8.** New tests: drawing (20,000 random operations against a simple second version), sound queue, router, sound in DOS, network in DOS.
- **`tools/phone_cli.sh sound`** starts an image in real time with a counting loudspeaker and reports every gap.

**Findings**
- *Sound was choppy while Windows started on the phone* (reported by the user). The cause was not the sound, but the clock of the PC. The number of instructions per second was
  corrected only ten times a second. When Windows went from light to heavy work, the PC's clock fell up to 400 ms behind, and only 40 ms of sound are in reserve. Now the speed
  is corrected every millisecond, from what the phone did in the last few milliseconds and from how late the clock is.
- *The repair uncovered a second problem:* shutting Windows down by keys failed now and then. Programs release Ctrl in the same moment when they press Esc. Windows 98, busy right
  after its start, then looks at Ctrl too late and the Start menu stays closed. I repeated the first key press from a saved state: 13 of 40 failed. Now Ctrl, Alt, Shift and the
  Windows key stay down for 20 ms after the last other key: 0 of 40.
- *The new test for this found a mistake in my repair:* keys still waiting when the PC was paused could be missing in the saved session.
- *Three of my tests were wrong, not the emulator.* One took the text of a typed command for its answer. One called the blue Windows 98 desktop an error, but Windows seems to
  change to it by itself: I saw it once in over 100 starts on the PC, with nothing pressed, and the disk was clean. The third first goes back to the original disk, which is
  empty if Windows was installed in the app. It now refuses such an image.
- *Windows' Sound Blaster driver is strict.* It asks the chip for undocumented internal values and refuses the card if one is wrong.
- *The BIOS for the Cirrus card left the screen black in 800x600 under Windows.* One bit in its tables was wrong; the fix is `firmware/vgabios-cirrus.patch`.
- *With a network card, Windows asked for a password at every start.* A setting in our image turns this off.
- *A new PC of the kind "Other" had 64 MB, too little for the Linux test CD.* It gets 128 MB now.

**Results**

| Check | Result |
|---|---|
| Complete Windows 98 installation with the new cards, 117,595 million instructions | PC with the interpreter and phone with the compiler: **the same disk to the last bit**, SHA-256 `72b7785a...`. 13.6 and 14.3 minutes |
| The same with the old hardware | **The same disk as in M7**, `7a420ed8...`: older images work exactly as before. 11.8 minutes on the PC |
| Installation in the app, from the CD | Complete, in 800x600 with sound, disk clean. I had to help twice: my script was stopped halfway because the PC ran out of memory, and it did not know one page. The script is corrected, but has not run in one go since |
| PC tests in three builds | 19 of 19 passed in each |
| Random programs on the phone, compiler against interpreter | 20,000, all equal |
| Windows 98 in the app, `tools/phone_windows98.sh` | 10 of 10 starts, desktop after **5.8 to 7.3 s**, **no gap in the sound**, the session survives the end of the app, disk clean, CPU-Z 199.96 MHz |
| Sound in Windows | The Microsoft Sound (8 s) and MIDI through the FM synthesizer: no gap |
| Sound while Windows starts | Before: 3 gaps, together about 470 ms, in every start. Now: 0, also on the slow cores of the phone |
| The app 0.8, `tools/phone_app.sh` | 34 of 34, among them five kinds of sound in DOS without a gap |
| Network on the phone | Windows: Internet Explorer opens http://example.com. Linux: address, names, ping and a download of 1 MB |
| Device Manager | All cards found, no device with a problem |
| CheckIt on the phone | 15 of 15 runs |

**Known limits:** MIDI port and recording are silent. The network has IPv4 only and accepts no connections from outside.

**M8 passed.** Next is M9: USB.

## Iteration 13 - USB and the final Windows 98 images (M9) (2027-01-01)

**Done**
- **USB 1.1 controller** of the PIIX3 chip (`core/usb/uhci.cpp`) with two sockets. In the first one is always a **tablet** (`hid.cpp`): it says where the finger is,
  not how far it has moved. In the second one can be a **USB stick** (`stick.cpp`) with a disk image in it, or for tests a keyboard.
- **The pointer goes where you touch.** Tap to click, hold for the right button, move to drag, two fingers to scroll. As long as the system in the PC has no driver
  for the tablet, the picture is a touchpad as before. You can also choose the touchpad for good.
- **USB stick in the app**: in the settings of a PC, or put in and pulled out while it runs. The original file is never changed, like all disks.
- **Each image says whether it has USB** (`machine.json`). Images from before keep their old hardware; saved sessions of version 0.8 go on.
- **Final images `win98-clean` and `win98-ready`**, both made in one go by `tools/make_windows98_image.sh`. They replace `win98-test`.
- **App 0.9.** New tests: `test_usb` plays a driver (also with mistakes, damaged sessions and 20,000 random packets), Linux with tablet, keyboard and stick,
  DOS started from the stick, and real taps on the glass of the phone.

**Findings**
- *Windows 98 refused the controller at first.* Its driver does not accept the first revision of this chip. Now it is the second one.
- *The pointer was always one step behind.* The BIOS clears a bit that lets USB interrupts through, and Windows relies on it being set. It no longer matters.
- *Clicks went to the old place.* If one message says "moved" and "pressed", Windows 98 presses first. Now these are two messages.
- *The wheel of a USB tablet does nothing in Windows 98, but that of the old mouse does.* A small test program of my own showed it. Both are connected, so the
  wheel now goes through the old mouse. Before that I had believed for a while that no wheel works at all, because I had turned it up at the top of a page.
- *That repair broke something else:* after the wheel had turned, touches moved the arrow but no longer clicked. Windows keeps the wheel in mind until the old mouse
  says something else. Now an empty message follows. I saw it only while taking pictures for the documentation; the tests check it now.
- *Drawing in Paint showed that lines ended too early.* The app let go of the button where the finger had last moved, not where it left the glass.
- *One of my checks said "ok" although the wrong program had opened.* It now looks whether the window on the picture is really CPU-Z.
- *USB sticks:* Windows 98 finds the stick, but its CD has no driver for it. DOS (through the BIOS) and Linux read and write it.
- *Linux needs `tsc=reliable` here.* Without ACPI it compares its clock with the old timer chip and may end in a storm of timer interrupts. ACPI comes in M11.
- *This PC ran out of memory during the work.* Both installations and the tests were stopped after 10 minutes and had to start again.

**Results**

| Check | Result |
|---|---|
| Complete Windows 98 installation with USB, both images | PC with the interpreter and phone with the compiler: **the same disks to the last bit**, `win98-clean` SHA-256 `e01792f3...`, `win98-ready` `9b490ed3...`. 16.5 and 15.6 minutes. One change came after that, the empty message after the wheel. The installation uses only the keyboard |
| `win98-clean` and `win98-ready` on the PC | 10 of 10 starts each, disk clean, ScanDisk finds no error, CPU-Z 200.00 MHz |
| The same two in the app, `tools/phone_windows98.sh` | 10 of 10 starts each, desktop after **6.5 to 8.4 s**, no gap in the sound, the session survives the end of the app, disk clean, CPU-Z opens by touch |
| Touch | **The arrow is exactly where the finger is**, at 10 of 10 places, with the phone upright and on its side. On the PC at 97 places, except for the top line of the screen, where Windows itself puts it one line lower, also with the old mouse |
| Linux | Finds and uses tablet, keyboard and stick; reads 8 MB from the stick, writes 4 MB |
| Windows 98 | Finds and uses tablet and keyboard. Finds the stick, but has no driver for it |
| DOS | Starts from the stick, or uses it as drive D |
| Sessions | A Windows session saved in the middle of a drag goes on exactly like one that was never interrupted |
| PC tests in three builds | 21 of 21 passed in each |
| The app 0.9, `tools/phone_app.sh` | 38 of 38 |
| Load while Windows is idle | 16.3% of one core with USB, 16.1% without |

**Known limits:** no driver for USB sticks on the Windows 98 CD. Windows 98 offers no standby on this PC. Real USB devices plugged into the phone would be M10.

**M9 passed.** With it, stage A (Windows 98) is complete in its final form. Next is M10 (real USB devices, optional) or M11 (newer processor and ACPI for Windows 2000 and XP).

## Iteration 14 - Pentium III, ACPI, faster compiler (M11) (2027-01-01)

**Done**
- **A second kind of PC**, `--profile nt`, for Windows 2000 and XP: Pentium III with 500 MHz and ACPI. The PC for Windows 98 stays as it was, and so does its BIOS file, to the byte.
  Each image remembers its kind (`machine.json`).
- **Processor:** MMX, SSE, conditional moves, FCOMI, quick system calls (SYSENTER), global pages, large physical addresses (PAE), and the special registers of this processor.
  New: `core/cpu/simd.cpp`, `float32.cpp`, `msr.cpp`.
- **ACPI:** power management of the PIIX4 chip (`core/devices/power.cpp`), tables that the machine makes itself (`core/machine/acpi.cpp`, `dsdt.asl`), a BIOS that passes them on
  (`firmware/bios-nt.bin`). There is a power button that asks the system to shut down; so far only as the command `power` of the PC program.
- **Compiler, second round:**
  - *Small code.* Memory accesses share common pieces. Only what runs all the time gets its own, written-out code. The program looks every 20,000 instructions where it is.
  - *Jumps* to other blocks find them without a look at the block itself, which was mostly not in the cache.
  - *More instructions* compiled: bit tests, CMOV, CMPXCHG, XADD, signed division, double shifts, POP to memory, LAHF, SAHF.
  - *x87:* short functions for ordinary numbers (`core/cpu/fpu_fast.cpp`), exact to the last bit. They leave everything unusual to the old code.
- **Tests:** `test_simd` against the real processor of this PC; the quick x87 functions against the exact ones; the random programs for the compiler now have x87 and all new
  instructions, and say where a difference begins; Linux with ACPI; `tools/phone_cli.sh speed` for 10 minutes of work on the phone.

**Findings**
- *The start of a system is slow because of its size, not its instructions.* While Linux starts, the phone's processor misses its instruction cache about once for every 6 instructions of the PC
  (Windows 98: every 5). That is why the compiler now makes small code first, and written-out code only for what runs all the time.
- *Two single instructions stood out* in the profile of small programs: both only waited for memory. The tables are now arranged so that this no longer happens.
- *The phone's own floating-point unit was the plan, but I did not use it.* It would not always give the same last bit as the PC. The short exact functions make a calculation
  with many sines in awk almost twice as fast.
- *Linux ignored the power management chip at first:* it only believes registers at port 600h.
- *The test found an old habit of the interpreter:* storing a 64-bit x87 number looked through the page tables each time. Now it is done like all other accesses.
- *My first 10-minute run did not count.* The script waited a moment between two portions of work, so only 460 of the 600 seconds were work. Now the next portion is always ready.
- *Another error was in the new code:* a number of 8 bytes at the end of 64 KB goes on at the beginning in 16-bit programs. The random test could not see it, because its segments
  always began at the edge of a page. I found it by reading the code; now the test finds it too.

**Results**

| Check | Result |
|---|---|
| MMX, SSE and so on against this PC's real processor | 556 instructions with 20,000 tests each: **equal**. The same checksum on ARM64 |
| Linux with ACPI (Tiny Core 15.0 and 16.2) | Starts without `tsc=reliable`, checks its clock with the ACPI timer, switches off by itself, the power button works, a saved session goes on |
| Compiler against interpreter, on the phone | 24,000 random programs with the final compiler, 144,000 shortly before, all equal |
| Errors put into the compiler on purpose | 73 of 73 found |
| Complete Windows 98 installation, interpreter on the PC and compiler on the phone | **The same disks as in M9, to the last bit**: `win98-clean` SHA-256 `e01792f3...`, `win98-ready` `9b490ed3...` |
| PC tests in three builds, longest variant (`tools/test.sh full`) | 23 of 23 passed in each |
| The app, `tools/phone_app.sh` | 38 of 38 |
| The new kind of PC in the app | Linux starts, sees the Pentium III and ACPI, and switches the PC off |
| Windows 98 in the app, `tools/phone_windows98.sh` | 10 of 10 starts, desktop after 6.5 to 10.2 s (nine of them at most 8.0), the session survives the end of the app, touch exact at 10 of 10 places, disk clean, CPU-Z opens |

Speed on the phone, in million instructions of the PC per second:

| Work | M9 | M11 |
|---|---|---|
| Linux: gzip | 1,385 | 1,483 |
| Linux: sort | 1,518 | 1,689 |
| Linux: md5sum | 2,236 | 2,833 |
| Linux: awk with sines (x87) | 529 | **977** |
| Linux: find and ls | 432 | **655** |
| Linux: 700 small programs in a row | 330 | **508** |
| Start of Linux | 203 | **284** |
| Start of Windows 98, 16 seconds | 142 | **179** |
| Complete installation of Windows 98 | 138 | 141 |

**The 10-minute test:** Linux on the new PC packs, sorts, calculates, searches files and starts small programs without a pause, for 605 seconds. **486 million/s on average, at the lowest 459**
in 20 seconds. Right after it the outside of the phone had 29 degrees and the processor 33, and Android never reported a heat problem.

**Known limits:** 400 million/s is reached for a mix of work, but not for the start of a system (179 to 284), and a complete Windows installation is hardly faster than before.
The app can already start images of the new kind, but it does not create them yet: first the PC needs its sound card (AC'97), because Windows 2000 must not see its hardware change later.
SSE and MMX are exact but not compiled, so programs that use them a lot will be slow.

**M11 passed.** Next is M12: AC'97 sound, then Windows 2000.

## Iteration 15 - Windows 2000 (M12) (2027-01-01)

**Done**
- **Windows 2000 Advanced Server SP4 installs from its CD and runs**, on the PC and on the phone, without a change to Windows and without any driver from outside. It chooses
  the ACPI version of its kernel, switches the PC off by itself, and finds all cards: graphics, sound, network, USB.
- **New sound card, Intel AC'97** (`core/devices/ac97.cpp`), for the newer PC only. 8,000 to 48,000 Hz, 16-bit stereo; recording gives silence. The Sound Blaster stays for DOS and Windows 98.
- **Images** `win2000-clean` and `win2000-ready`, made by `tools/make_windows2000_image.sh` without a hand on the keyboard: 800x600 in 16-bit color, signs in by itself, CPU-Z on the desktop.
- **CPU-Z 2.15** runs in Windows 2000. Newer versions need functions that it doesn't have.
- **App 0.11:** a new disk for Windows 2000 or XP gets the newer PC (Pentium III, ACPI, 512 MB, 10 GB, AC'97). The menu has a *Power button*: Windows then shuts down by itself.
- **Tests:** `tests/win2000/`, two new tones for the sound test, the registers of the graphics card in all their places, a missing drive, a quiet network.
  `tests/win98/boots.sh` and `tools/phone_windows.sh` (was `phone_windows98.sh`) know both systems. Both installations share `tools/windows/install.sh`.

**Findings**
- *Two errors stopped Windows 2000, and both were old ones of mine.*
  1. *Blue screen 7F while it looked for devices.* It runs the program in the graphics card's ROM in virtual 8086 mode. When that makes an error, the kernel passes it on and returns
     with a number in EIP whose upper half is the segment. The manuals promise a fault for this. Windows relies on there being none, and Bochs gives none either.
  2. *A white screen after the setup.* Its graphics driver waits for the drawing unit through registers at B800:0. Writing them there worked, reading gave FF: busy forever.
     Windows 98 reads them in another place.
- *The start was waiting, not working.* For 6 seconds the processor had nothing to do: Windows asked two drives that don't exist who they are, 3 seconds each. In the newer PC they are refused at once.
- *Our network was too quiet.* Windows 2000 takes a network where nothing arrives for a dead one, so Internet Explorer didn't even try. After one `ping` it worked, and that showed the reason.
  Now the router is heard every 10 seconds.
- *Signing in by itself worked once and then never again:* with an empty password, Windows switches it off. I noticed only because I started the same disk twice.
- *The clock was an hour late, but only at the first start of the finished image.* I saw it in a picture that I took for the documentation, after all tests had passed. Windows had been installed in June
  and changed to winter time by itself, while the clock of the phone had done that already. Now the tick for it is taken away during setup, and both images were made and tested again.
- *Saving a 10 GB disk took a minute,* because empty places were read too, and looked at byte by byte. Now it takes a third of that.
- *Dead ends:* four other answers for the missing drives changed nothing. And I edited a script while it was running, which broke its last line.
- *Three wrong alarms came from my own test on the phone:* it took the sign-in of Windows 2000, which is quiet for two seconds, for the finished desktop; then it tapped beside the icon, because
  the phone lay on its side and the picture had turned back.
- *The images take 1 GB each on the PC, not 10:* the scripts now tell the Windows drive to leave out the empty part of the disk.

**Results**

| Check | Result |
|---|---|
| Complete installation on the phone, with the compiler | 190,629 million instructions in 533 s = **357 million/s**. The settings for *ready*: 22 s more |
| The same on the PC, with the interpreter | **The same disks to the last bit**: `win2000-clean` SHA-256 `4201cb9f...`, `win2000-ready` `852c87b0...`. 210 million/s |
| 10 starts in a row on the PC, `tests/win98/boots.sh` | 10 of 10 for `win2000-clean` and for `win2000-ready`, each with a clean disk afterwards |
| Programs, `tests/win2000/programs.sh` | CPU-Z opens from its shortcut, all pages, 499 to 500 MHz, closes. Device Manager without an unknown device. Sound recorded. CHKDSK finds no error |
| Windows 2000 in the app, `tools/phone_windows.sh` | 10 of 10 starts, desktop after **21.4 to 23.2 s**, no gap in the sound, the session survives the end of the app, touch exact at 10 of 10 places both ways round, CPU-Z opens, starts after a power cut, disk clean |
| Windows 98 in the app, `tools/phone_windows.sh` | 10 of 10 starts, desktop after 6.6 to 11.2 s (eight of them at most 7.0), the session survives the end of the app, touch exact at 10 of 10 places, CPU-Z opens, disk clean |
| Complete Windows 98 installation | **The same disks as in M9 and M11**: `win98-clean` SHA-256 `e01792f3...`, `win98-ready` `9b490ed3...` |
| PC tests in three builds, longest variant (`tools/test.sh full`) | 23 of 23 passed in each |
| Compiler against interpreter, on the phone | 20,000 random programs, all equal |
| The app, `tools/phone_app.sh` | 43 of 43 |
| Saving a 10 GB image, old and new way | The same disk. 53 s before, 19 s now, both measured at the same time |

**Known limits:** the sound card records silence. Internet Explorer 5 opens plain http pages; most of today's sites need encryption that it doesn't know. CPU-Z finds no temperature
and no memory modules, because there are none. Its own speed test gives 0.2 points on the phone.

The power button shuts Windows down in 1.5 s and leaves a clean disk.

**M12 passed.** Next is M13: Windows XP.

## Iteration 16 - Windows XP (M13) (2027-01-01 to 2027-01-02)

**Done**
- **Two images with Windows XP Professional SP3**, `winxp-clean` and `winxp-ready`, made by a script without a hand on the keyboard.
- **It installs from its CD**, tried step by step: first on the PC, and from 38 % of the copying on the phone. It finds the network card by itself, restarts,
  and reaches *Welcome to Microsoft Windows*. Nothing in the virtual PC had to be changed for that.
- **Breakpoints of the debug registers only slow down the page where they are** (`core/cpu/cpu.cpp`, `set_dr()`). Breakpoints on data work as before.
- **Command-line program:** `--date 2008-06-02` sets the clock at the start, and `registers` shows the registers of the processor.
- **CPU-Z 2.19** for XP: `tools/get_cpuz.sh` makes a third CD. The two for Windows 98 and 2000 are the same as before to the last bit.
- **The scripts for the two images** (`tools/make_windowsxp_image.sh`, `tools/windows/settingsxp.vbs`) and the checks for XP (`tests/winxp/`; `boots.sh`, `desktop.py` and `phone_windows.sh` know XP now).
- **`--no-internet`** for the command-line program: a network card with a router, and nothing behind it.
- **The compiler's error with `LES` and `LDS`** is corrected, see below.
- **A table of times** for installation, start and shutdown: [docs/TIMES.md](docs/TIMES.md). `tools/phone_windows.sh` measures the shutdown too now, and prints a line for the table.
- **`tools/phone_switch.sh`:** changes between several PCs in the app and checks that each goes on exactly where it was.

**Findings**
- *Starting XP was slow in one place, and it was not the disk.* From second 15 to 25 of a start, the phone fell to between 20 and 70 million instructions per second. A profile showed that the compiler
  hardly ran at all. While XP starts, a program keeps four breakpoints on code at addresses like 45h and A0h, where there is no code; it seems to be the product activation, which makes debugging hard.
  With any breakpoint the emulator used to run one instruction at a time, everywhere.
- *An old error came to light with the new test:* a breakpoint on the first instruction of its own handler kept `run()` busy for ever, so the PC in the emulator could not even have been switched off.
- *XP doesn't like the year 1999.* "Invalid System Time" appeared at the second start, and the command-line program always starts on the same day in 1999. First I took the clock for being behind the time
  of the installation, but a day later it was the same. With 2008 XP signs in. The app uses the real time.
- *Setup copies slowly for a good reason:* it unpacks DRIVER.CAB from its beginning for every single driver, 30 to 66 seconds each time.
- *XP's first start switches daylight saving time on again,* although setup was told not to. In January the clock was an hour behind. Now the tick is taken away afterwards, in "Date and Time".
  In the trial I first didn't see that, because a hard power cut had skipped "Welcome to Microsoft Windows" there.
- *XP talks to the Internet by itself:* it looks for a connection in its first start, and later asks a time server. The first would make every disk different and tells Microsoft about the installation,
  so it gets a network without Internet. The second would set the clock to the time of California, so it is off in `winxp-ready`.
- *Hibernate works,* without anything done for it: XP writes its memory to the disk, switches the PC off, and is back with its open programs within 15 seconds of guest time.
- *XP keeps the screen mode in another place of the registry* than Windows 2000, under a number that is different for each card. And the scripts of Windows can't read a value with a `\` in its name; WMI can.
- *The display question of XP doesn't listen to the keyboard,* because its window is not the active one. The pointer works.
- *CPU-Z's own speed test gives 0.2 points, on the phone and on the PC alike.* It measures the virtual processor: 100 million instructions per second of its own clock, on any computer. In 2,300 samples during
  the test, only 10 % were in CPU-Z itself, nearly all others in Windows. One and many threads give the same, because there is one processor with one core.
- *A finished installation was thrown away.* The script waited until XP had nothing to do, but on the pages of its first start something moves all the time. The script took that for an error
  and deleted a good disk after 25 minutes. Now it waits for a fixed time there, and says which step failed.
- *Two more false alarms on the phone.* CPU-Z looks at the PC for longer than 10 seconds in XP, and the script took its picture before the window was there. And in the image of Windows 2000 on the phone,
  touch was set to work like a touchpad, so the arrow rightly didn't go to the finger. The scripts wait for the window now, and give their copy the normal kind of touch.
- *My mistakes:* a `timeout` cut off a step of the installation, so that the saved state no longer fitted the disk; now a step works with a copy. And `grep` on the phone doesn't know `\|`, so a check showed nothing.
- *The compiler had a rare error,* as old as the compiler itself and found by chance while testing this on the phone: in one of 20,000 random programs the flags and a port write were different.
  `LES`, `LDS` and the like load an offset and a segment from memory. If the two lie across the end of 64 KB, the processor reads the second one from the beginning of these 64 KB, but the compiled code
  read on behind them. That only happens without a fault in "unreal mode", where segments are larger than 64 KB. Corrected.
- *Twice I thought the test would find this error again, and it did not.* So I put the error back and measured: 0 finds in 9,000 programs. Only with operands placed there on purpose, in segments that don't begin
  at a new page, does it find the error about every 300 programs. It also compares all segments now.
- *One more difference was a fault of the test, not of the compiler.* In one of 24,000 programs the second machine, which should go one instruction at a time, had no breakpoint switched on. So it ran whole blocks,
  they began one instruction later after an `STI`, and it ran past the place where the two should have met. Now at least one breakpoint is always on there.

**Results**

| Check | Result |
|---|---|
| Random programs with breakpoints, `test_jit`, on the PC | 210,000 runs, all equal. 30,000 of them against an interpreter that goes one instruction at a time; 7 of these gave no result, because a repeated instruction was cut into pieces there |
| Three errors put into the new code on purpose | All three found by the test |
| A breakpoint on its own handler, `test_cpu` | Comes back. Without the correction it was still running after 30 s |
| Compiler against interpreter on the phone | First 1 of 20,000 programs differed (number 190015728). After the correction all are equal: 28,000, and 48,000 with the improved test |
| The old compiler error put back, improved test | Found 10 times in 2,900 programs |
| Shared checks for Windows 2000, after their change | Disk clean, CPU-Z opens and closes |
| PC tests in three builds, longest variant (`tools/test.sh full`) | 23 of 23 passed in each |
| Complete installations of Windows 98 and 2000 with the changed core, on the PC and on the phone | **The same disks as before, to the last bit**, all four images |
| Complete installation of Windows XP, 720,859 million instructions | PC with the interpreter and phone with the compiler: **the same disks to the last bit**, `winxp-clean` SHA-256 `44e36ea4...`, `winxp-ready` `dedae0c9...`. 24.4 minutes on the phone (493 million/s), 56 on the PC |
| 10 starts of each XP image in a row, on the PC | 20 of 20. XP reaches its desktop and switches the PC off every time, the disk is clean afterwards |
| CPU-Z 2.19 in XP | Opens from its shortcut and closes. Pentium III, 499 MHz |
| Device Manager and CHKDSK in XP | No unknown device, no error on the disk |
| 10 starts of `winxp-ready` in a row in the app, on the phone | 10 of 10. Desktop after **30.3 to 31.8 s**, 36.0 s the first time. Off **12.5 to 13.8 s** after the last key. No gap in the sound |
| Session of XP after Android has ended the app | Goes on in the middle of a word after 1.3 s |
| Touch in XP | The arrow is where the finger is, at 10 of 10 places, phone upright and on its side |
| CPU-Z in XP in the app, with a double tap on its icon | Pentium III, 500.00 MHz |
| Changing between Windows 98, 2000 and XP in the app, two rounds, `tools/phone_switch.sh` | Each goes on exactly where it was, in the middle of a word, after 0.8 to 1.1 s. All three shut down cleanly afterwards |
| Windows 98 in the app, `tools/phone_windows.sh` | 10 of 10 starts, desktop after 6.6 to 7.7 s, off after 8.7 to 9.8 s. Session, touch, CPU-Z, power cut and disk: all passed |
| Windows 2000 in the app | 10 of 10 starts, desktop after 21.4 to 23.1 s, off after 21.6 to 21.9 s. Session, touch, CPU-Z, power cut and disk: all passed |
| The app itself, `tools/phone_app.sh` | All passed |
| Power cut: the app ended while XP was running | XP starts after 29 s, disk clean |
| Start of the trial XP on the phone, first 40 s of guest time | **13.3 s, before 43.4 s**. 230 to 250 million instructions per second all the time |

**Result:** M13 is passed, and with it stage C. Next are M17 and M18, the phone's microphone and camera, as the user has decided. Then comes M14, the Voodoo 2 card.

## Iteration 17 - The phone's microphone (M17) (2027-01-02)

**Done**
- **Both sound cards can record now** (`core/devices/microphone.{h,cpp}`). Programs in the PC could always record, but they got silence. Now the sound of a microphone arrives there, converted to the
  speed that the program wants. What is too high for that speed is filtered out first, because it would come back as a wrong, lower tone.
- **The volume settings of the cards count:** the switch for the input, its volume, the amplifier and "mute".
- **The phone's microphone** (`host/android/phone_microphone.{h,cpp}`). It is only open while a program in the PC records, and closes a second later. Android shows its green dot only then.
- **Off at first, for every PC.** It is switched on in the *Settings* or in the menu of the running PC, and Android asks too. An imported PC always has it off.
- **Command-line program:** `--microphone FILE.wav` lets the PC hear a sound file.
- **Tests:** four recordings in `tests/sound`, Sound Recorder in three Windows (`tests/windows/record.sh` on the PC, `tools/phone_record.sh` in the app), and five more checks in `tools/phone_app.sh`.
- App version 0.13.

**Findings**
- *Windows 2000 recorded silence at first.* Its driver listens to the line input, not to the microphone input, as long as nobody chooses otherwise. So the phone's microphone is now connected to both inputs
  of this card, and nothing has to be set in Windows.
- *Windows changes the recording a little by itself.* Windows 98 adds one sample every 1/16 of a second. Windows 2000 always records at 48,000 samples/s and makes 222 samples out of 480 where 220.5 would be right, so
  everything is 0.7 % lower. What the card had put into the memory was exact in both cases, so this is not a fault of the emulator. XP is exact.
- *One recording on the phone began 0.1 s too late,* with 639 waves instead of 700. That was my test program: the one before it had left the card's input running in the middle of its list of buffers. Now it resets the card first.
- *My mistakes:* a helper script would have deleted all floppy and CD images of the app if one name had been empty. It was stopped before it ran, and nothing was lost. And I changed the phone's setting "stay awake while charging"
  without looking at it first. It is off now, which is its normal value.

**Results**

| Check | Result |
|---|---|
| Recording in DOS, both cards, three speeds, `tests/sound` | 15 of 15 sound checks passed, in all three builds |
| PC tests in three builds, `tools/test.sh` | 23 of 23 passed in each |
| Sound Recorder on the PC: length and pitch of what it plays | Windows 98: 3.25 s, 699.5 Hz. Windows 2000: 3.25 s, 695.3 Hz. Windows XP: 3.00 s, 700 Hz. 700 Hz were spoken |
| Microphone off, compared with version 0.12 after the same steps with a recording | State (34, 131 and 157 MB) and disk of all three Windows are the same, except for the 8 bytes of a random number |
| Sound Recorder in the app, all three Windows, `tools/phone_record.sh` | Silence when off, the tone when on, it plays it again, and the PC stops listening. No gap in the sound |
| The phone's own microphone during all these tests | Was never opened |
| Android's permission refused, in the settings and at the start of a PC | The setting goes back to off, and the app explains where to change that |
| The app itself, `tools/phone_app.sh` | All passed |
| A real voice | **Not tried yet.** I don't give myself this permission, and I don't record the room |

**Looking ahead to M18:** the CD of Windows XP SP3 has Microsoft's driver for standard USB cameras (`usbvideo.sys`), and setup copies it to the disk. So the first question of M18 has a good answer.

## Iteration 18 - The phone's camera in Windows XP (M18) (2027-01-02)

**Done**
- **The trial came first, as planned:** a USB camera that follows the standard for such devices was plugged into Windows XP on the PC. XP installed it with the driver from its own CD, without the CD, and
  showed the picture in *My Computer*. So the rest was worth doing.
- **A USB camera for the PC** (`core/usb/camera.{h,cpp}`): 320x240, 640x480 and 160x120 as JPEG with up to 30 pictures a second, and four sizes without compression for programs that want that (1 to 15 pictures
  a second, because USB 1.1 carries only 1 MB/s).
- **An own JPEG encoder** (`core/util/picture.{h,cpp}`), and the code that turns and cuts the phone's picture so that it is upright and has the right shape.
- **The phone's camera** (`PhoneCamera.kt`, `host/android/phone_camera.{h,cpp}`): back or front. It is only open while a program in the PC wants pictures and the PC is on the screen. If it can't be used, the PC gets a grey picture.
- **Off at first, for every PC,** like the microphone, and off again after an import. Android asks too. The PC has one free USB socket, so the app says if a stick is in the way.
- **Command-line program:** `--camera test` and the command `stick camera` show a moving test picture.
- **Tests:** 35 new checks in `test_usb`, with an independent JPEG decoder, `tests/windows/camera.sh` on the PC and `tools/phone_camera.sh` in the app.
- App version 0.14.

**Findings**
- *The first installation takes a while.* Together with the camera, Windows installs half a dozen old drivers for television cards, one after the other. On the phone this took about 50 s. Only the first time.
- *The thin black line under the picture* in *My Computer* comes from that window of Windows. In Movie Maker the same picture has none.
- *A mistake from before, found by the way:* if the PC was opened again from outside while its session was just being saved, it started from the beginning instead of going on. The screen had looked for the file
  at the moment when it was being replaced. Now this is decided when the saving is over.
- *A mistake of mine, found while reading the code again:* if the app was left during the half second in which the phone's camera starts, the camera could have stayed open. Now it closes as soon as Android has opened it.
- *`test_net` failed once* while three test runs and the phone tests were busy at the same time. Its clock ran 40 times faster than the real one, so that a slow computer looked like a broken connection. It now goes slower while it waits.

**Results**

| Check | Result |
|---|---|
| The JPEG encoder, read by two other decoders (Pillow and the one in the test) | On average 0.5 to 1.5 of 255 away from the original |
| Windows XP on the PC, `tests/windows/camera.sh` | Installs it, 303 pictures in 10 s, the right colors, the square moves, off when the window is closed |
| Movie Maker on the PC | JPEG 640x480 and YUY2 320x240 work, and it offers the microphone too |
| In the app, `tools/phone_camera.sh` | 320x240: **30.3 pictures a second**, processor of the PC 75 % busy. 640x480: **30.2 pictures a second**, 83 % busy |
| Leave the app, come back | Nobody wants pictures meanwhile, then it goes on |
| Android's permission refused; stick and camera at once | The setting goes back to off and the app says why; refused with an explanation |
| Camera off, compared with version 0.13 after the same steps | State (34, 131 and 157 MB) and disk of all three Windows are the same, except for the 8 bytes of a random number |
| Windows XP starts with the camera plugged in | Yes. Windows 2000 asks for a driver, which it does not have |
| PC tests in three builds, `tools/test.sh` | 23 of 23 passed in each |
| The app itself, `tools/phone_app.sh` | All passed |
| The phone's own camera during all these tests | Was never opened |
| A real picture | **Not tried yet.** I don't give myself this permission, and I take no pictures of the room. So the part that talks to Android's camera has been compiled and read, but never run |
