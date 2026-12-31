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
