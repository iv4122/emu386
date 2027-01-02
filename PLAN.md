# x86 PC emulator for Android: plan

**Goal:** a PC emulator written from scratch that runs Windows on an Android phone, in this order:

1. **Stage A:** Windows 98 SE
2. **Stage B:** USB
3. **Stage C:** Windows 2000, then Windows XP
4. **Stage F:** the phone's microphone and camera in the guest. Added on 2027-01-02, and moved before stage D
5. **Stage D:** 3D acceleration
6. **Stage E (optional):** Windows XP x64

**Order of the milestones from here on:** M17 (microphone), M18 (camera), M14 (Voodoo 2), then M15 (SVGA 3D), if the speed measured in M14 speaks for it. M10 (real USB devices) and M16 (XP x64) are optional and come last.

**Results:** the Android app, plus **ready-to-boot hard disk images with each system already installed**. In the app you choose which image to boot from.

**Test phone:** moto g power 2026, Android 16, Dimensity 6300 (2x Cortex-A76 2.4 GHz + 6x Cortex-A55 2.0 GHz), 8 GB RAM.
**Status:** M0 to M6 passed 2026-12-31, M7 (ARM64 JIT) and M8 (800x600, sound, network) on 2027-01-01. M9 (USB, final Windows 98 images) and M11 (Pentium III, ACPI, faster JIT) too. M12 (Windows 2000) as well, and M13 (Windows XP) on 2027-01-02. M10 (real USB devices) is optional and waits. M17 (microphone) and M18 (camera in Windows XP) work too; only the tests with a real voice and a real picture are missing. Next is M14 (Voodoo 2). Version 20, 2027-01-02. The log of all rounds of work is in [PROGRESS.md](PROGRESS.md).

Items marked *(estimate)* are my engineering estimates and are measured in the milestone named next to them.

## 1. Why this order

| Step | Must come after | Reason |
|---|---|---|
| Windows 98 | - | Lowest requirements (486DX/66, 16 MB), and it proves the CPU, disk and video |
| JIT | Windows 98 on the interpreter | A crash then points to the JIT and not to a device bug |
| USB | Windows 98 | Gives every later Windows a pointer that follows the finger exactly. The controller must also be in the machine before 2000/XP are installed (see "hardware freeze") |
| CPU upgrade + ACPI | JIT | 2000/XP and 3D both need it. **ACPI has to exist before 2000/XP are installed:** Microsoft does not support switching a non-ACPI install to ACPI, it needs a reinstall |
| Windows 2000 | CPU upgrade + ACPI | Same kernel family as XP but lighter (133 MHz, 64 MB) and has no product activation, so it is the better first NT target |
| Windows XP | Windows 2000 | Needs 233 MHz and 64 MB at minimum, so it needs the fastest JIT |
| 3D: Voodoo 2 | CPU upgrade (fast floating point) | 3D games are limited by CPU and FPU speed before graphics |
| 3D: VMware SVGA 3D | Windows 98 **and** XP working | One device serves both Windows families, but each has its own driver to test |
| Windows XP x64 *(optional)* | Everything else | Needs a 64-bit guest CPU, which is close to a second CPU project, and offers little that 32-bit XP does not |

**One step can move:** Voodoo 2 (M14) does not depend on 2000/XP. If Windows 98 games matter more to you than XP, it can go straight after M11.

## 2. What the later stages change in the early ones

These are cheap to design in now and expensive to add later.

| Early milestone | Change |
|---|---|
| M2 chipset | Build the full multi-function south bridge layout (IDE, USB, power management) with proper PCI interrupt routing. Unused functions stay hidden |
| M2 memory map | Up to 1 GB guest RAM and large PCI memory windows for 3D cards |
| M2 disk | A realistic completion delay. The Windows 2000 installer has a bug that fills the disk with logs if write interrupts come too early |
| M2 disk images | The original image is never written to. Changes go to a separate file, so an installed system can always be reset to clean |
| M3 display | The screen is composed on the GPU from a command queue, so a 3D card can later draw into the same picture |
| M3 save states | Versioned, with one section per device, because the hardware keeps growing. Each one is tied to its exact disk state |
| M1, M3, M4 | Leave room for 64-bit registers and addresses in the decoder, save states and TLB, in case Stage E is done |
| M4 CPUID, clock counter | Report a complete, consistent processor (name, family, caches, clock speed), because CPU-Z has to work in every Windows image |
| M4 paging | Include write protection in kernel mode (WP) and 4 MB pages (PSE), as in a real Pentium. Global pages (PGE) and PAE belong to the processor of the second profile and come in M11 |
| M7 JIT | Reserve host SIMD registers and design the three floating-point modes of section 5 from the start |

**Hardware freeze.** The emulator has two fixed machine profiles, and each virtual disk remembers its own. A profile does not change once Windows is installed on it. For the same reason, **the final image of a system is made only when all hardware of its profile exists**: Windows 98 after M9, Windows 2000 in M12.

| | `win98` profile | `nt` profile (2000, XP) |
|---|---|---|
| CPU shown to the guest | Pentium | Pentium III class |
| Power/firmware | APM, no ACPI | ACPI, single CPU, no APIC |
| RAM / disk default | 128 MB / 4 GB | 512 MB / 10 GB |
| Video | Cirrus GD5446 | Cirrus GD5446, later VMware SVGA II |
| Sound | Sound Blaster 16 | AC'97 |
| USB | UHCI (USB 1.1) | UHCI (USB 1.1) |

3D cards are added as an explicit user choice on top of a profile. Stage E would add a third profile, `nt64`: 64-bit CPU with SSE2, ACPI with APIC, 1 GB RAM.

## 3. Definition of done

- **Stage A:** Windows 98 SE installs on the phone from the user's ISO; Explorer, Paint and Solitaire work; touch, on-screen keyboard and sound work; a session survives Android killing the app.
- **Stage B:** the pointer lands exactly where the finger touches; a virtual USB stick works; at least one real USB device plugged into the phone works in the guest.
- **Stage C:** Windows 2000 and XP install, boot, shut down cleanly, and are usable for simple programs.
- **Stage F:** programs in Windows 98, 2000 and XP hear the phone's microphone; Windows XP sees the phone's camera. Both only if the user has switched them on for this PC.
- **Stage D:** a Glide and a Direct3D game from about 1998 are playable in Windows 98; a simple Direct3D 9 or OpenGL program runs accelerated in XP.

- **Every stage:** the finished hard disk images below exist, and the user can pick any of them in the app and boot from it.

### Hard disk images

| Image | Made in | Contents |
|---|---|---|
| `freedos` | M2, new in M8 | FreeDOS 1.4, with the Sound Blaster set up for games. Free software, so it can ship inside the app |
| `freedos-checkit` | M3 (done) | The `freedos` image plus the CheckIt diagnostic program, started with `checkit`. For your own use |
| `win98-test` | M5, new in M8 (done) | Windows 98 SE for development. Replaced by the next two in M9 |
| `win98-clean`, `win98-ready` | M9 (done) | Windows 98 SE on the finished `win98` profile, made by `tools/make_windows98_image.sh` |
| `win2000-clean`, `win2000-ready` | M12 (done) | Windows 2000 Advanced Server SP4 (the CD provided) |
| `winxp-clean`, `winxp-ready` | M13 (done) | Windows XP Professional SP3 |
| `winxp64-clean`, `winxp64-ready` | M16 *(optional)* | Windows XP Professional x64 SP2 |
| `win98-voodoo` | M14 | `win98-ready` plus Voodoo 2 card and drivers |
| `win98-3d`, `winxp-3d` | M15 | The ready images plus VMware SVGA 3D and drivers |

- **Every Windows image has CPU-Z installed and working, with a shortcut on the desktop.** This includes the clean, test and 3D images. Details below.
- **clean** = straight after setup, plus CPU-Z. **ready** = drivers installed, 800x600 in 16-bit color, sound, USB pointer.
- Installs are done on the PC build, which is faster, and the same image then runs on the phone.
- **An image is finished when** it was shut down cleanly, passes the Windows disk check, boots 10 times in a row on both the PC and the phone, and passes the CPU-Z check.
- **The Windows images are for your own use.** They are made from your CDs and contain your product keys, so they are never committed to git, bundled in the app or published. Setup uses a neutral user name.

### CheckIt in the DOS image

CheckIt by TouchStone was sold commercially, and I found no sign that it became free. So it follows the same rule as Windows: **you supply it** (received: versions 2.1 and 3.0, in `files/`; the image uses 3.0), and it goes only into your own `freedos-checkit` image. The `freedos` image that ships with the app stays without it.

**The CheckIt check:** it starts, shows the right processor, memory and drives, and its tests of memory, interrupt and DMA controllers, timers, clock, disks, video, keyboard and mouse find no error. This is also a good outside test of our PC hardware.

**Passed 2026-12-31, on the PC and on the phone**, with the same pictures. It found three bugs that my own tests had missed, see [PROGRESS.md](PROGRESS.md). `tools/make_checkit_image.sh` makes the image, `tests/checkit/run.sh` and `tools/phone_checkit.sh` repeat the check. The coprocessor tests passed in M4. Serial and parallel ports are not planned.

### CPU-Z in the Windows images

| Images | CPU-Z version |
|---|---|
| All Windows 98 images | Vintage Edition 1.04, made for Windows 95/98 (installed in M5, works). `tools/get_cpuz.sh` downloads it and makes the CD |
| Windows 2000 | 2.15 (March 2025), the newest one that finds all its functions there. Found by comparing what each version needs with what the Windows CD has (M12). Its search for updates is off |
| Windows XP | 2.19, 32-bit (M13). Versions 3.x need Windows 7 |
| Windows XP x64 | The newest 2.x that runs there, 64-bit if possible |

**The CPU-Z check**, on the PC and on the phone:
1. A double-click on the desktop shortcut opens CPU-Z without an error message.
2. The CPU, Caches, Mainboard and Memory tabs open. They show the processor, chipset, BIOS and memory size of the emulated PC.
3. The clock speed it shows is steady, and CPU-Z closes normally.

A screenshot of the CPU tab is kept for every image. The memory module tab (SPD) may stay empty: it needs an extra chip on the board, which is added only if CPU-Z fails without it.

### Screenshots

Every milestone adds useful or interesting pictures to `docs/screenshots`, from the phone wherever possible, for documentation, examples and demos. They never show notifications, product keys or personal data.

Not in scope: Windows Vista and later, other 64-bit systems, several guest CPUs, Play Store release.

## 4. Decisions

| Topic | Choice | Why |
|---|---|---|
| Core language | C++20, no Android dependencies | Same core runs in fast PC tests and in the app through the NDK |
| App | Kotlin, thin UI over JNI | Only display, input, audio, files, USB permission and lifecycle |
| CPU execution | Interpreter first, ARM64 JIT second | The interpreter stays as the correctness reference |
| Chipset | i440FX + PIIX3 IDE/USB + PIIX4 power management | Supported by SeaBIOS, known to all three Windows versions |
| BIOS | SeaBIOS, unmodified, and SeaVGABIOS with small fixes in `firmware/vgabios.patch` and `firmware/vgabios-cirrus.patch` (LGPL) | ACPI tables are ours, passed in through its table loader |
| Disk image | Raw `.img` plus a small `machine.json` (system, profile, RAM, cards). Packed as one `.zip` for copying | Raw works with other tools. Zip shrinks the empty space, so a 4-10 GB disk copies as its real contents |
| 2D video | Standard VGA, or Cirrus GD5446 (M8) | Drivers ship with Windows |
| Sound | Sound Blaster 16 with OPL3 (M8) for DOS and Windows 98, Intel AC'97 (M12) for Windows 2000 and XP | Each system brings the driver for its card |
| Cards | Chosen for each image in `machine.json` and in the settings. Images from before M8 keep the old ones | Windows only has to find new hardware when you want it to |
| Network | NE2000-compatible PCI (RTL8029), through NAT, off by default | These Windows versions get no security updates |
| USB | UHCI first. EHCI (USB 2.0) only if M10 shows it is needed | UHCI works in all three |
| 3D, first | **3dfx Voodoo 2** | Games talk almost directly to the card, which suits a slow emulated CPU. One device covers Glide, early Direct3D and OpenGL games |
| 3D, second | **VMware SVGA II with 3D** | Publicly documented, with MIT-licensed headers. Guest drivers exist: SoftGPU for 98, VMware Tools for XP. We write a device, not Windows drivers |

Bochs, QEMU, 86Box and VirtualBox are used only as external programs to compare behavior against. No code is copied from them.

**Alternative:** if you only need these systems running, porting QEMU or DOSBox-X is much less work. This plan assumes writing our own is the point.

## 5. Architecture

```
Android app (Kotlin): screen, touch, keyboard, files, USB permission, lifecycle
        | JNI
Host layer: GLES renderer, Oboe audio, file descriptors, libusb, clock
        |
Machine profile -> event scheduler, memory map, port I/O, save states
   |-- CPU: decoder -> interpreter | ARM64 JIT, soft MMU + TLB, x87/MMX/SSE
   |-- Chipset: PIC, PIT, DMA, CMOS/RTC, 8042, PCI, IDE/ATAPI, floppy, ACPI
   |-- USB: UHCI -> virtual tablet, keyboard, stick | real devices
   |-- Video: VGA, Cirrus, SVGA II     3D: Voodoo 2, SVGA 3D
   '-- Audio: SB16 + OPL3, AC'97       Net: RTL8029 + NAT
```

**Threads:** the phone has two fast cores. One runs the guest CPU, the other the renderer. Audio, disk and the software 3D rasterizer use the six small cores.

**Time:** the guest clock follows real time in the app. PC tests use an instruction-count clock, so every run is repeatable and two traces can be compared line by line.

**Choosing the disk to boot from**

The app opens with a list of images: name, system, size, last screenshot. Tap one to boot from it.

| Setting | Options |
|---|---|
| Boot hard disk (C:) | Any image in the list. One can be the default and start directly |
| Second hard disk | Another image, for example to copy files between systems |
| CD and floppy | An `.iso` or floppy image. Can be changed while running |
| Boot order | Hard disk, CD, floppy |
| Image actions | Import (`.zip` or `.img`), new empty disk, duplicate, reset to clean, export, delete |

- Hard disks can only be changed while the machine is off.
- The image decides the machine profile. If `machine.json` is missing, the app asks which system is inside.
- An image can only be used in one place at a time.
- Each image keeps its own save state, so you can switch between Windows 98 and XP and continue where you left off.
- The PC build has the same choice on the command line.

**JIT outline**
- Translate basic blocks, cached by physical address + CPU mode, and chain them directly.
- Keep the 8 guest registers in fixed host registers, and compute flags only when something reads them.
- Inline the TLB lookup, with a slow path for I/O, page faults and pages holding translated code.
- Keep a table from host address to guest EIP, so faults are reported at the exact instruction.
- Detect ARM features at run time. These cores are ARMv8.2, so newer flag instructions are missing.
- Two kinds of code (M11): small code that shares its memory accesses, and written-out code for what runs all the time. The start of a system
  runs much code only a few times, and is slowed down by what does not fit into the processor's instruction cache.

**Floating point**

| Guest mode | How it runs | Used by |
|---|---|---|
| x87, ordinary numbers, every precision | Short functions for compiled code (`core/cpu/fpu_fast.cpp`), **exact to the last bit** | Nearly everything |
| x87, the rest: NaN, infinity, exceptions, sine and so on | Exact 80-bit software (our own, `core/cpu/float80.cpp`) | Rare cases |
| SSE | Exact software (`core/cpu/float32.cpp`), called by the interpreter | XP-era programs, 3D drivers |

**Changed in M11:** the plan was to use the phone's own floating-point unit for 24 and 53 bits. But its results differ in rare cases, and then the phone would no longer do the same
as the PC, which is the strongest test of this project. The short functions are exact, and calculations run almost twice as fast as before. The phone's unit, also for SSE, comes back into
question with the 3D games of stage D.

**Layout:** `core/` (cpu, jit, mem, devices, usb, video3d, machine), `host/` (desktop, android), `app/`, `firmware/`, `tests/`, `tools/`.

## 6. Milestones

Each one ends with a pass/fail check. The next does not start until it passes, unless marked optional.

| # | Milestone | Exit check | New code *(estimate)* | My writing time *(estimate)* |
|---|---|---|---|---|
| | **Stage A: Windows 98** | | | |
| M0 | Toolchain and risk tests | JIT memory works in a real APK on the phone; interpreter-loop speed and GPU features recorded | 0.5k lines | 2 min |
| M1 | 386 interpreter, real mode | All non-revoked 80386 single-step tests pass, exceptions listed by name | 5k | 22 min |
| M2 | PC hardware, disk images, DOS boots (on PC) | SeaBIOS starts FreeDOS from floppy, disk and CD; the boot image is chosen on the command line; the original image stays unchanged. **Result: `freedos` image** | 5.5k | 24 min |
| M3 | Android app shell and image list | The same FreeDOS image runs on the phone with touch keyboard and save state; with three images in the list, the chosen one boots each time; import, reset and export work | 3k | 13 min |
| M4 | Rest of protected mode (privilege levels, tasks), paging, V86, x87, Pentium | test386.asm passes; x87 matches the PC's real CPU; an i386 Linux boots to a shell | 5k | 22 min |
| M5 | **Windows 98 on the PC build** | Full install from ISO, then 10 clean reboots in a row; CPU-Z check. **Result: `win98-test` image** | 1.5k | 7 min |
| M6 | Windows 98 on the phone | The image made on the PC boots; a fresh install on the phone also completes; session survives the app being killed | 1k | 4 min |
| M7 | ARM64 JIT | Matches the interpreter in lockstep over a full Windows 98 boot; at least 4x faster | 7k | 30 min |
| M8 | Comfort | 800x600 in 16-bit color, SB16 sound, network | 3.5k | 15 min |
| | **Stage B: USB** | | | |
| M9 | Virtual USB | Linux, then Windows 98, detect the tablet, keyboard and stick; touch is exact; CPU-Z check. **Result: final `win98` images** | 2.5k | 11 min |
| M10 | Real USB devices *(optional)* | A mouse or gamepad plugged into the phone works in the guest, without root | 1.5k | 7 min |
| | **Stage C: Windows 2000 and XP** | | | |
| M11 | Pentium III class CPU, ACPI, JIT round 2 | SSE/MMX match the PC's real CPU; Linux boots with ACPI; 400 million instructions/s sustained for 10 minutes | 5k | 22 min |
| M12 | AC'97 sound, then **Windows 2000** | Installs with the ACPI HAL on the PC, then the phone; 10 clean reboots; clean power-off; CPU-Z check. **Result: `win2000` images** | 2k | 9 min |
| M13 | **Windows XP** | Same checks as M12; boot time on the phone recorded; switching between the 98, 2000 and XP images works. **Result: `winxp` images** | 0.5k | 2 min |
| | **Stage F: microphone and camera** | | | |
| M17 | **The phone's microphone** | A tone that goes into the sound card is recorded exactly, by DOS or Linux and by Windows; Sound Recorder in Windows 98, 2000 and XP on the phone records what is spoken. Off unless switched on for a PC, and silent as soon as the app is not visible. The images stay as they are | 1k | 4 min |
| M18 | **The phone's camera in Windows XP**, as a USB webcam | First a short trial: does XP SP3 accept a standard USB camera with its own driver? If not, this is decided again. Then XP shows the picture of the front or back camera, the speed is measured, and off means off as in M17 | 2.5k | 11 min |
| | **Stage D: 3D** | | | |
| M14 | **Voodoo 2** | 3dfx driver test programs and two real games run in Windows 98; GPU output matches the software rasterizer. **Result: `win98-voodoo` image** | 5k | 22 min |
| M15 | **VMware SVGA II + 3D** | The developer kit's sample programs run; then Direct3D/OpenGL in 98 (SoftGPU) and XP (VMware Tools). **Result: `win98-3d` and `winxp-3d` images** | 8k | 35 min |
| | **Stage E: 64-bit** *(optional)* | | | |
| M16 | 64-bit CPU, APIC, then **Windows XP x64** | 64-bit instructions match the PC's real CPU; 64-bit Linux boots; XP x64 installs and passes the M12 checks. **Result: `winxp64` images** | 9k | 39 min |

**About the time:** the last column is how long I (Claude) take to generate that code, allowing for writing it about three times over. It totals about 4 and a half hours, plus 40 minutes if Stage E is done. It leaves out debugging analysis, builds, test runs, Windows installs and your steps on the phone. **M5, M7, M12 and M15** will be mostly debugging, and I can't put an honest number on that, so progress there is judged by the exit checks.

### M0 in detail
1. Install the build tools listed in section 9, create the git repository (with `files/` and all disk images ignored from the first commit) and the build skeleton.
2. **JIT memory test, in an APK rather than an adb shell binary** (their SELinux rules differ). Try in order: anonymous memory switched RW to RX with `mprotect`, then a `memfd` mapped twice as ART does. Android blocks some variants (`execmod`).
3. **Speed test:** a small dispatch loop with TLB lookups on a Cortex-A76 core for 10 minutes, to include thermal throttling.
4. Record page size, CPU features, big-core numbers, OpenGL ES and Vulkan versions, and USB host support.

**M0 results** (2026-12-31): passed

| Check | PC (i7-11800H) | Phone |
|---|---|---|
| Speed test program gives the right answer | yes, x86-64 and ARM64 | yes |
| Interpreter, decoding every time | 162 million instructions/s | 93 million/s |
| Interpreter with decoded cache | 310 million/s | **177 million/s** (needed 100) |
| Upper limit for a JIT (native code, memory through the TLB) | 6500 million/s | 3340 million/s |
| JIT memory in a real app | - | **works**: `mprotect` switching, `memfd` and ASharedMemory with two views, and RWX |
| Slowdown after 10 minutes at full load | - | **none**, battery at 27 °C |
| Changing already translated code | - | 0.2 µs with two views, 4.5 µs with `mprotect` switching |
| Graphics, USB host | - | OpenGL ES 3.2, Vulkan 1.3, USB host supported |
| Memory page size, ARM features | - | 4 KB; atomics and half-precision yes, FlagM and JSCVT no |

- The decoded cache nearly doubles the speed, so M1 uses it.
- The JIT uses `memfd` with two views: fast to patch, and never writable and executable at the same address.
- The test covers few instruction types, so the real interpreter will be slower than 177. The estimate of 50-100 for M6 stays.

If no JIT memory method works, Stage A continues on the interpreter, and **Stages C and D are dropped**: they are not realistic without a JIT.

### M1 results
Passed on 2026-12-31. The core is in `core/cpu` (about 1,950 lines, less than the 5k estimated).

| Check | Result |
|---|---|
| Single-step tests recorded on a real 386EX, 941 files | **1,758,699 of 1,758,699 passed** on x86-64, on ARM64 (qemu) and in a build with memory checks. 1 test is revoked by its authors |
| Exceptions to list by name | **None** |
| Random programs, run in decoded blocks and again one instruction at a time | 1,500 programs, 6.8 million instructions, same result. They include code that overwrites itself, faults, tracing and interrupts |
| Direct tests | Self-modifying code, code across a page border, STI/HLT, MOV SS, interrupted REP, tracing, double fault, shutdown, system instructions |
| Speed on the PC, same program as in M0 | 430 million instructions/s; the M0 model reaches 365 in the same run |
| Speed on the phone | Measured in M2: 111 million instructions/s |

- The tests skip the flags that Intel calls undefined, using the masks that come with the suite. The core does not copy those flags from the real chip.
- The suite has no tests for LGDT, LIDT, SGDT, SIDT, SMSW, LMSW and MOV to/from CR, DR and TR. Our own direct tests cover these.
- The core needs clang, because each instruction ends in a guaranteed tail call. The Android NDK uses clang anyway.
- The benchmark is one small loop. Windows will run slower, so the estimate of 50-100 for M6 stays.

### M2 results
Passed on 2026-12-31. About 4,000 lines instead of the 5.5k estimated.

| Check | Result |
|---|---|
| FreeDOS starts from | 720 KB, 1.2 MB and 1.44 MB floppies, hard disk, CD with and without floppy emulation |
| Boot choice | With floppy, disk and CD present, the order given on the command line decides |
| Installation | The FreeDOS installer partitions, formats and installs from CD onto an empty disk. Linux' `fsck` finds no error |
| `freedos` image | 10 boots in a row with clean switch-off, **on the PC and on the phone** |
| Original image | Same SHA-256 before and after. Changes survive when the program is killed: 25 kills, 11,000 finished writes, none lost |
| Protected mode at one privilege level | 52 lines of results, equal to Bochs |
| VGA | Text and seven graphics modes, checked by picture |
| Speed starting FreeDOS | PC 237, phone 111 million instructions/s |

- **Moved from M4 to M2:** protected mode without privilege changes, and the 486 instructions, because SeaBIOS needs both.
- The `freedos` image starts without a JEMM memory manager, which needs paging. Since M4 its menu entries 1 to 3 work too. Entry 4 stays the normal one, because it is faster and simpler.
- **Power loss of the whole phone:** solved in M3, see below.

### M3 results
Passed on 2026-12-31. The app and its connection to the core are about 2,400 lines.

| Check, on the phone | Result |
|---|---|
| FreeDOS with touch keyboard | Yes, upright and sideways, with Shift, Ctrl and Alt for one key or locked |
| Three images in the list | The chosen one starts each time, also in another order |
| Import (`.zip`, `.img`), export, duplicate, new empty disk, reset, delete | Work. An exported original disk is identical to the byte |
| Session | Continues after leaving the app, after Android has ended it, after a forced stop and after an app update. Less than 1 s |
| Touchpad mouse | CheckIt's mouse test passes: both buttons and all four edges |
| Second hard disk, CD, floppy change while running | Work, also with a saved session |
| Guest clock | Follows real time: 1.00 s in 1.00 s |
| CheckIt 3.0 speed in the app | 117,629 Dhrystones, 2.67 million Whetstones (without coprocessor) |
| Save states on the PC | 62 interruptions of a FreeDOS session, always the same end as without interruption |

**Rules decided in M3**
- **A saved session belongs to the exact contents of its disks.** As soon as the guest writes again, the old session is refused.
  Continuing with other contents would destroy the guest's file system. So there is one session per image, like closing the
  lid of a laptop, and not a collection of save points.
- **Power loss:** the app brings disk changes to the storage every 3 seconds. After a restart of the phone, changes that had not
  arrived there are dropped, so the disk is a few seconds older but never holds garbage. If only the app dies, nothing is lost.
- **Changing memory, second disk, CD or floppy of a paused PC** ends its session. The app asks first.
- **Exports hold the disk, not the session.**

**Known limits:** one PC runs at a time and pauses when you leave the app. A real USB or Bluetooth mouse is not supported yet (M10).
DOS programs that wait in a loop keep one core busy.

### M4 results
Passed on 2026-12-31. The processor is now a Pentium at 200 MHz with coprocessor, about 4,400 lines in `core/cpu`.

| Check | Result |
|---|---|
| test386.asm, as 386 and as Pentium | **Passes to the end** (POST code FF). All 44,926 lines of its arithmetic results are equal to the reference |
| x87 against this PC's real processor (i7-11800H) | 384 instructions, 76.8 million tests. **Basic arithmetic, conversions, flags and errors are equal to the bit.** Sine, logarithm and the like: 90-98 % equal, the rest differs by 1 in the last place, never more |
| Same x87 results on ARM64 | Yes, same checksum |
| Privilege levels, call gates, tasks, virtual 8086 mode, debug registers | 392 lines of results, equal to Bochs |
| i386 Linux (Tiny Core 15.0 with kernel 6.6.8, and 16.2) | **Boots to a shell** on the PC; version 15 also on the phone and in the app. Calculates, sorts and reads the CD correctly, no kernel error |
| Linux boot, 1.9 billion instructions | PC 12.3 s, phone 22.7 s (83 million instructions/s) |
| CheckIt | Finds the coprocessor. System board test: 9 of 9, three of them for the coprocessor |
| FreeDOS with memory managers (JEMMEX, JEMM386) | All three menu entries start, show their memory and switch off |

- **Speed starting FreeDOS:** PC about 200 (237 in M2), phone 107 (111 in M2) million instructions/s. That is the price of paging and privilege checks.
- **Different from Bochs on purpose,** following Intel's manual: an unknown model-specific register causes a fault, and the fault for a protected debug register saves the resume flag.
- **Not copied from the 386:** flags that Intel calls undefined. Only the last, optional part of test386 looks at them.
- **Not reported to the guest:** the virtual 8086 extensions (VME). They are optional and Windows 98 works without them (confirmed in M5).
- **Switching off** now goes through a small power switch in our hardware. The old way, "interrupts off and HLT", does not work under a memory manager.
- The Linux test needs 96 MB of memory or more. With the app's standard of 64 MB, Tiny Core stops, on the PC too.

### M5 results
Passed on 2026-12-31. Windows 98 SE installs from the original CD and runs. The emulated hardware needed no change, only the BIOS did.

| Check | Result |
|---|---|
| Full installation from the CD | **Complete, by script and without help**, 18 minutes |
| 10 clean starts and shutdowns in a row | **10 of 10**, about 6 s each |
| Disk | Marked clean, no errors. ScanDisk: no errors |
| CPU-Z 1.04 | Opens by double-click; Intel Pentium P54CS, steady 199.99 to 200.00 MHz, 8+8 KB cache, i440FX/PIIX3, 128 MB; the CPU, Caches, Mainboard, Memory, SPD and Graphics pages open; closes normally |
| Device Manager | PCI bus, chipset, floppy, disks, CD and mouse found, no device with a problem, all drives in 32-bit mode |
| Result: `win98-test` image | made by `tools/make_windows98_image.sh`, checked by `tests/win98/boots.sh` |

- **BIOS:** two things kept Windows from finding hardware by itself: an announced but empty Plug and Play BIOS, and a floppy controller left in reset. Both are changed, see [firmware/README.md](firmware/README.md).
- **Clock:** Windows' own change to daylight saving time is switched off in our images, because the clock of the phone or PC already includes it.
- **Next in M8:** Windows runs with 640x480 in 16 colors until it gets a better graphics card, and it has no sound and no network.
- **For M7:** hardware detection is the slowest part (about 65 million instructions/s on the PC). Most of the time goes into page tables.

### M6 results
Passed on 2026-12-31. Windows 98 runs in the app, and it can be installed there from the CD.

| Check | Result |
|---|---|
| The image made on the PC, in the app | **10 starts in a row**, desktop after 9 to 12 s each time; disk clean |
| Installation in the app, from the CD | **Complete in 21.4 minutes**, disk clean, CPU-Z installed |
| Installation with the command-line program on the phone | 27.6 minutes (71 million/s, while the other one ran too). **The disk is equal to the one made on the PC, to the last bit** |
| The app is ended by Android | The session goes on after 0.8 s, in the middle of a word |
| Power cut | Windows checks its disk by itself and starts |
| CPU-Z on the phone | Intel Pentium P54CS, steady 199.99 to 200.01 MHz |
| Speed on the phone | 57-130 million instructions/s, depending on the program |

- **Windows gives every 32-bit program a data segment that grows down.** Such programs ran at a quarter of the speed until the quick memory check knew this kind too.
- **The checksum of an installed disk** (117,530 million instructions) is now the strongest test there is. The JIT has to give the same one.

### M7 results
Passed on 2027-01-01. Code of the PC is compiled into ARM64 code, and does exactly the same as the interpreter.

| Check | Result |
|---|---|
| Complete Windows 98 installation with compiled code, on the phone | **The disk has the same checksum** as with the interpreter. 14.3 minutes instead of 27.6 |
| Random programs, compiler against interpreter | 60,000 on the phone, all equal. 48 of 48 errors put in on purpose were found |
| Windows 98 in the app | 10 starts in a row, **desktop after 5.5 to 6.9 s**, disk clean |
| CheckIt | 15 of 15 runs, the same pictures |
| 10 minutes at full load | No loss of speed, no heat warning |
| "At least 4x faster" | **Calculations: 6 to 8x. Start of Windows: only 2x** (160-175 million/s) |

- **The goal of 4x is not met for the start of Windows.** Most of its code runs only a few times, and for much of the time it waits for the timer chip and the screen.
  M11 (JIT round 2) starts here: faster devices, cheaper compiling, longer blocks.
- **A test has to be tested.** Errors put in on purpose showed that the first random test missed 13 of 48. The better one found two real errors.

### M8 results
Passed on 2027-01-01. Windows 98 runs in 800x600 with 16-bit color, has sound, and reaches the internet through the phone.

| Check | Result |
|---|---|
| Installation with the new cards | **The same disk on the PC and on the phone**, to the last bit |
| Windows 98 in the app | 10 starts in a row, desktop after 5.8 to 7.3 s, no gap in the sound, disk clean |
| Device Manager | Cirrus Logic 5446, Sound Blaster 16, Realtek RTL8029: found, no problem |
| Sound | DOS: speaker, FM synthesizer, 8 and 16 bit. Windows: its start, a sound file, MIDI. All without a gap |
| Network | Internet Explorer on the phone opens a page. Linux: address, names, ping, download |

- **Sound needs a clock that is never late.** The speed of the guest is now corrected every millisecond. Ten times a second was not enough: the sound of the Windows start had gaps.
- **Later:** MIDI port and recording are silent. The network has IPv4 only and accepts no connections from outside.

### M9 results
Passed on 2027-01-01. The pointer of Windows 98 goes to where the finger touches, and the final Windows 98 images exist.

| Check | Result |
|---|---|
| `win98-clean`, `win98-ready` | **The same disks on the PC and on the phone**, to the last bit. 10 starts in a row each on both, disk clean, CPU-Z works |
| Touch in Windows 98 | **Exact**, phone upright and on its side: click, double click, right button, drag, scroll with two fingers |
| Linux | Tablet, keyboard and stick found and used |
| Windows 98 | Tablet and keyboard found and used. The stick is found, but there is no driver for it on the CD |
| USB stick | Works in DOS and Linux, a PC can start from it. In the app it can be changed while the PC runs |
| Cost | Not measurable while Windows is idle |

- **Stage B is done except for its optional part:** "at least one real USB device plugged into the phone works in the guest" is M10.
- **Idea for USB sticks in Windows 98:** its CD has all parts of the driver but one. A small driver of our own could fill the gap. Not planned so far.

### M11 results
Passed on 2027-01-01. There is a second kind of PC with a Pentium III and ACPI, and compiled code is faster.

| Check | Result |
|---|---|
| MMX and SSE against this PC's real processor | 556 instructions with 20,000 tests each, **all equal** |
| Linux with ACPI | **Starts, checks its clock with the ACPI timer, switches off by itself.** The power button works |
| 400 million instructions/s for 10 minutes | **486 million/s on average, never below 459**, no heat warning. The work: Linux packs, sorts, calculates, searches files and starts many small programs, without a pause |
| Windows 98 PC | Unchanged: a complete installation gives the same disks as in M9, on the PC and on the phone |

- **400 million/s does not hold for every kind of work.** The plan did not say which one was meant. Calculations reach 900 to 2,800. But the start of a system runs large amounts of code
  only a few times: 284 when Linux starts, 179 when Windows 98 starts. So Windows 2000 and XP will start slowly, and run well after that.
- **The go/no-go question** of section 7 is answered with yes for Windows 2000. For XP, the numbers of M12 will say more.

### M12 results
Passed on 2027-01-01. Windows 2000 Advanced Server SP4 installs from its CD on the PC and on the phone, and there are two images of it.

| Check | Result |
|---|---|
| Installation | Complete without a hand on the keyboard, with the ACPI kernel. **9 minutes on the phone**. The disks from the PC and from the phone are the same to the last bit |
| Cards | All found with drivers from the CD: graphics, AC'97 sound, network, USB. No unknown device |
| Starts | 10 of 10 on the PC for both images, 10 of 10 in the app. Desktop after **21 to 23 s** on the phone |
| Shutdown | Switches the PC off by itself, from the Start menu and with the new power button. CHKDSK finds no error |
| CPU-Z | 2.15 runs: Pentium III, 500 MHz, steady |
| Windows 98 PC | Unchanged: a complete installation gives the same disks as before |

- **Speed for the decision about XP:** the installation runs at 357 million instructions/s on the phone (Windows 98: 141). A start with many new programs, each of them only for a moment,
  reaches about 120. Windows 2000 is ready after 21 to 23 seconds; XP has more to load. So **XP is go**, with the warning of section 7: it will work, and it will start slowly.

### M13 results
Passed on 2027-01-02. Windows XP Professional SP3 installs from its CD on the PC and on the phone, and there are two images of it. Nothing in the virtual PC had to be changed for it.

| Check | Result |
|---|---|
| Installation | Complete without a hand on the keyboard, with the ACPI kernel. **24 minutes on the phone**. The disks from the PC and from the phone are the same to the last bit |
| Cards | All found with drivers from the CD: graphics, AC'97 sound, network, USB. No unknown device |
| Starts | 10 of 10 on the PC for both images, 10 of 10 in the app. Desktop after **30 to 32 s** on the phone, 36 s the first time |
| Shutdown | Switches the PC off by itself, 12.5 to 14 s after the last key. CHKDSK finds no error |
| CPU-Z | 2.19 runs: Pentium III, 500 MHz, steady |
| Change between Windows 98, 2000 and XP | Each goes on exactly where it was, in the middle of a word, after about a second (two rounds) |
| PCs for Windows 98 and 2000 | Unchanged: complete installations on the PC and on the phone give the same disks as before |

- **All times side by side:** [docs/TIMES.md](docs/TIMES.md).

### M17 results

**2027-01-02: everything works except for one check that only a person can make: to speak into the phone.**

| Check | Result |
|---|---|
| A tone into both sound cards, recorded by a DOS program at 11,111, 16,000 and 22,050 samples/s, with and without DMA | The right pitch, length and loudness; a second tone that is too high for these recordings is filtered out |
| Sound Recorder in Windows 98, 2000 and XP on the PC | Records the tone and plays it again. The card puts exactly 700 Hz into the memory, for the whole recording |
| The same in the app on the phone, with a tone that the app makes itself | All three record it. Silence while the microphone is off |
| A voice, through the phone's own microphone | **Still to be tried by the user**, who also has to allow it in Android |
| Off unless switched on | Setting for each PC, off at first and after an import. Without Android's permission it stays off, and the app says so |
| Silent as soon as the app is not visible | The PC stops then, and it stops listening a second after each recording (seen with the app's own tone). That the phone's microphone really closes, Android's green dot will show in the test with a voice |
| The images stay as they are | With the microphone off, memory and disk of all three Windows are the same as in version 0.12 to the last byte, even while they record |

### M18 results

**2027-01-02: Windows XP accepts the camera with its own driver and shows the app's test picture at full speed. The picture of the real camera is still to be tried by the user.**

| Check | Result |
|---|---|
| First a trial: does XP SP3 accept a standard USB camera? | Yes, without its CD. The first time the installation takes about 50 s on the phone |
| XP shows the picture of the front or back camera | In *My Computer* and in Movie Maker, with a test picture of the size a phone's camera gives. **The real camera is still to be tried by the user**, who also has to allow it in Android. That part of the code has never run |
| The speed | 30 pictures a second in 320x240 and in 640x480, with 75 and 83 % of the PC's processor |
| Off means off | Setting for each PC, off at first and after an import. Without Android's permission it stays off, and the app says so |
| Closed as soon as the app is not visible or no program in the PC uses it | Seen with the test picture: a second later nobody wants pictures. That the phone's camera really closes, Android's green dot will show in the test with a real picture |
| The images stay as they are | With the camera off, memory and disk of all three Windows are the same as in version 0.13 to the last byte |

## 7. Speed targets

| Stage | Guest speed on the phone *(estimate)* | What to expect |
|---|---|---|
| Interpreter (M6) | **Measured: 57-130 million instructions/s** | Windows 98 is usable: desktop after 9 s, 12 s on the first start of a day |
| JIT (M7) | **Measured: 140-175 million instructions/s in the Windows start, 1,100-1,500 in calculations** (the estimate was 250-500) | Windows 98 comfortable |
| JIT round 2 (M11) | **Measured: 486 million instructions/s for 10 minutes** in a mix of work, 180-280 in the start of a system, 980-2,800 in calculations | Windows 2000 fine; **XP only a little above its minimum** and slow to boot |
| Windows XP (M13) | **Measured: 493 million instructions/s for the 24 minutes of its installation**, about 210 in a start | Usable for simple programs. Desktop after half a minute |
| Voodoo 2 (M14) | - | 640x480 games from about 1998, roughly 15-30 fps |
| XP x64 (M16) | Not estimated | Slower and more memory-hungry than 32-bit XP, which needs half a minute to start. Decided at the end of stage D |
| SVGA 3D (M15) | - | Works, but probably slow. SoftGPU's own figures are 30-100 fps on a desktop i7 with a GTX 1650 |

This is a budget phone. A faster phone would mostly help XP and M15.

**Go/no-go points:** M0 checks the first row. If M11 misses its target, Windows 2000 still goes ahead, and XP and M15 are reconsidered with you.

## 8. Testing

| Level | What | Notes |
|---|---|---|
| Instructions | SingleStepTests/80386, captured from a real 386EX | Its README says only the real-mode set exists so far. Test data in the public domain; downloaded with `tools/get_sst386.sh` because it is 600 MB |
| Protected mode | test386.asm (GPL-3) | Run as a separate ROM image, not linked in |
| Ring-3 code, x87, MMX, SSE | Random 32-bit code run natively on this PC's i7 and compared | A real CPU as the reference, including 80-bit results |
| System behavior | Trace comparison against Bochs | Faults, task switches, V86 |
| JIT | Random programs compared with the interpreter (`tools/phone_cli.sh test` on the phone, `tests/test_jit.cpp` under qemu-aarch64). Errors put in on purpose must be found (`tests/jit_mutants.sh`). Checksum of a complete Windows installation | The interpreter does the same with the same number of instructions |
| USB, ACPI | Linux guest first, Windows second | Linux logs say what went wrong, Windows does not |
| 3D | Software rasterizer as the reference, GPU output compared with it | SVGA II also has bare-metal sample programs in VMware's developer kit |
| Disk images | Checksum of the original before and after use; kill the app during disk writes and check the disk | The original must never change |
| Whole system | Boot FreeDOS, Linux, 98, 2000, XP; compare screenshots | Every new milestone boots all finished images again. Windows images stay local and are never committed |

## 9. What is needed

**Already here:** Android SDK (platform 34, build-tools 34/35, adb), WSL2 Ubuntu 20.04 with gcc and Docker, about 117 GB free on C:.

**Space for the images** *(estimate)*: about 1 GB of real data for Windows 98, 2 GB for 2000 and 3 GB for XP. Clean, ready and 3D versions together need about 17 GB on the PC. On the phone, keep only the ones you use.

**To install in M0**
- Windows: JDK 17, Android NDK, CMake/Ninja (through the SDK), Android platform 36.
- WSL: a separate Ubuntu 24.04 for this project with clang, cmake, ninja, nasm, gdb, qemu-user, bochs. The existing 20.04 stays untouched.

**From you**

| When | What |
|---|---|
| M0 | USB debugging enabled on the phone and a cable (adb sees no device now) |
| received | CheckIt for DOS, in `files/` |
| M5 | Windows 98 SE CD image and product key - **received** |
| M10 | A USB OTG adapter and a USB mouse or gamepad. The phone's port is then busy, so we switch to wireless debugging |
| M12 | Windows 2000 CD image and product key - **received** (Advanced Server). Optional: a Professional CD image, which is lighter |
| M13 | Windows XP CD image and product key - **received**, volume-license edition, so no online activation. You have confirmed that the key belongs to a license you hold |
| M16 | Windows XP x64 CD image and product key - **received**, volume-license edition, same question |
| M14 | 3dfx Voodoo 2 drivers and one or two games you own |
| M15 | VMware Tools for XP |

I won't download Windows, product keys or activation workarounds.

CPU-Z is free, and I download it from its maker, cpuid.com, in M5 (Windows 98), M12, M13 and M16. It goes into the guest on a small CD image.

**Received CD images** (in `files/`, checked 2026-12-31: complete, bootable, and SHA-1 matches publicly listed originals)

| System | Edition | SHA-1 |
|---|---|---|
| Windows 98 | Second Edition, OEM full, English | `fa040cd3f7fd472e9612b1721bc72d7b82538450` |
| Windows 2000 | **Advanced Server** SP4, retail, English | `863f4f267db01615f917473a402e2b61ca9b0c00` |
| Windows XP | Professional SP3, volume license, English | `66ac289ae27724c5ae17139227cbe78c01eefe40` |
| Windows XP x64 | Professional x64 SP2, volume license, English | `cd9479e1dbad7f26b8bdcf97e4aa71cbb8de932b` (found on one site only) |

- **`files/` stays out of git** and out of the app. Product keys are only typed into setup, never copied into logs, scripts or this plan.
- **Advanced Server** has the same kernel, drivers and ACPI support as Professional, so the emulator work is identical. It wants more memory (128 MB minimum, 256 MB recommended for the Server editions), which the 512 MB of the `nt` profile covers. Unneeded server services are switched off in the `ready` image.

## 10. Known traps

| Trap | What we do |
|---|---|
| **Windows 98:** VxD calls are `INT 20h` instructions that Windows overwrites with direct calls at run time | Self-modifying code is handled correctly and cheaply from the first JIT version |
| **Windows 98:** much of USER and GDI is 16-bit protected-mode code | Segment loads, limits and 16-bit stacks are a fast path |
| **Windows 98:** it misses some TLB flushes, which breaks it on some modern CPUs | Modest TLB, flushed fully on CR3 writes in the `win98` profile |
| **Windows 98:** its USB driver refuses the PIIX3 controller if the chip says revision 0 | The controller says revision 1 (M9) |
| **Windows 98:** the BIOS clears the bit that lets USB interrupts through, and Windows does not set it again | The interrupt does not depend on that bit (M9) |
| **Windows 98:** if a tablet moves and presses in one message, Windows presses at the old place | First the movement, then the button, in two messages (M9) |
| **Windows 98:** it ignores the wheel of a USB tablet | The wheel goes through the PS/2 mouse beside it (M9) |
| **Windows 98:** has no built-in driver for USB sticks. It finds the stick and asks for one | Files go in through a CD image or a second hard disk, or a driver you supply |
| **Linux without ACPI:** it compares its clock with the old timer chip, and if that was late once, a storm of timer interrupts stops everything | Start it with `tsc=reliable`. Not needed on the `nt` PC, which has the ACPI timer (M11) |
| **Linux:** it believes the ACPI registers of this chipset only if they are at port 600h | They are there (M11) |
| **Windows 98:** it believes a BIOS that announces Plug and Play, and then does not look for the PCI bus itself | The BIOS does not announce it (M5) |
| **Windows 98:** 32-bit programs have a data segment that grows down, so that accesses near address 0 are caught | Both kinds of segments are on the fast path (M6). The JIT needs it too |
| **Windows 98:** the first start of every day takes longer, because it saves its registry | Time measurements say which kind of start it was; `--now` for scripts (M6) |
| **Windows 98:** its Sound Blaster driver asks the chip for odd internal values and refuses the card if one is wrong | The card gives the answers of the real chip (M8) |
| **Windows 98:** with a network card it asks for a network password at every start | Our images sign in without it (M8) |
| **Windows 98:** right after its start it reacts late, and misses Ctrl if it goes up in the same moment as Esc goes down | Ctrl, Alt, Shift and Win stay down 20 ms after the last other key (M8) |
| **Windows 98:** now and then it changes its plain desktop to the blue one with the logo | It seems to do that by itself, the tests know both (M8) |
| **Windows 98:** an image that gets another graphics card keeps the old one in its list | Remove the old entry in Device Manager, see the README |
| **Windows 98:** it keeps the contents of the old CD if the new one has the same header | `tools/make_cd.py` writes a checksum into the header (M5) |
| **Real USB:** the phone runs most sticks at USB 2.0 speed, which a USB 1.1 controller can't represent | M10 targets mice, gamepads and serial adapters. Sticks use the virtual one, or EHCI later |
| **Real USB:** webcams and audio need isochronous transfers, unproven without root | Not promised in M10 |
| **CPU-Z:** it loads its own driver, which reads processor registers, PCI cards and BIOS tables directly | Unknown processor registers give the normal processor error, not a stop of the emulator. The answers follow a real Pentium or Pentium III |
| **All:** SeaBIOS can't measure an address range whose upper half never changes, and then finds no place for any card | All upper bits of the sound card's ports can be written (M12) |
| **Windows 2000:** when a DOS program in it makes an error, its kernel puts a segment into the upper half of EIP and returns with IRET. The manuals promise a fault for that, but it relies on getting none | We ignore the upper half, as Bochs does (M12). Otherwise: blue screen 7F while it installs devices |
| **Windows 2000:** its Cirrus driver uses the registers of the blitter at B800:0, and waits there for the card | They can now be read there too, not only written (M12). Otherwise: a white screen after the first restart |
| **Windows 2000:** it asks each missing drive who it is, and waits 3 seconds for the answer | The `nt` PC refuses at once, which saves 6 seconds at every start (M12) |
| **Windows 2000:** it takes a network where nothing arrives for a dead one, and Internet Explorer stays offline | The router of the `nt` PC sends a packet to everybody every 10 seconds (M12) |
| **Windows 2000:** signing in by itself works only once if the password is empty | The `ready` image has a password, which Windows types itself (M12) |
| **Windows 2000:** it changes its clock to daylight saving time, although the clock of the phone already includes that. Then it is an hour wrong at the next start. The setting in the registry that helps in Windows 98 does nothing here | The tick is taken away during setup (M12). The same for XP |
| **Windows 2000:** it keeps the screen size for each monitor too, not only for the card | The settings are written to both places (M12) |
| **2000/XP:** frequent address-space switches make the TLB expensive | Global pages stay cached across CR3 writes in the `nt` profile |
| **XP:** while it starts, one of its programs keeps breakpoints of the processor on addresses where nothing ever runs. The emulator went one instruction at a time then, everywhere | Breakpoints only slow down the page where they are (M13) |
| **XP:** it refuses to work when the clock says 1999 ("Invalid System Time") | The command-line program can begin on another day, `--date`. The app uses the present time (M13) |
| **XP:** its first start switches daylight saving time on again, although setup was told not to | The tick is taken away afterwards, in *Date and Time* (M13) |
| **XP:** it asks a time server for the time, and would set the clock to the time zone of the image | Switched off in the `ready` image (M13) |
| **XP:** during setup it looks for servers of Microsoft. Their answers come at any time, so no two disks would be the same | The command-line program has `--no-internet`: a network with a router, and nothing behind it (M13) |
| **XP:** the window "Display Settings" after setup does not get the keyboard | It is clicked (M13) |
| **XP:** activation reacts to hardware changes, and the servers are reported to be shut down (community sources, no official statement found) | Profiles are frozen before install. Snapshot after setup. Check your license type before M13 |
| **XP x64:** needs 64-bit drivers for every device, and does not run 16-bit programs | Only devices with a built-in or available x64 driver. No Voodoo 2 there |
| **SVGA 3D on 98:** the standard SoftGPU build needs a CPU with SSE up to SSSE3 | Either a newer CPU level for that setup, or its non-SSE Windows 95 build, or our own build. Decided in M15 |
| **All:** a page fault can hit in the middle of any instruction | Registers change only after all memory accesses succeeded; REP instructions can resume |
| **All:** setup reboots several times | Automatic snapshot at each reboot |
| **Images:** loading a save state with a different or newer disk destroys the file system | The app refuses a save state that does not match the disk |
| **Images:** a system started on the wrong profile re-detects all hardware or fails to boot | The profile comes from the image, not from a separate setting |
| **Images:** Android deletes the app's files on uninstall | Export to a normal folder, and a warning in the app |
| **Images:** cards formatted as FAT32 can't hold files over 4 GB | Disks are unpacked to internal storage |
| **Images:** a second hard disk can move the CD drive to another letter in Windows 98 | Noted in the app next to that setting |

## 11. Main risks

| Risk | Likelihood | Response |
|---|---|---|
| Debugging Windows takes far longer than the coding | High | Repeatable clock, trace comparison, snapshots; Linux boots first |
| XP is too slow to be pleasant on this phone | High | M11 speed gate before starting it; Windows 2000 as the practical NT system |
| Shader-based Direct3D 9 is slow or incomplete | High | M14 already covers the older games; M15 starts with fixed-function 3D |
| JIT is correct in tests but fails in long sessions | Medium | The app can run a PC with the interpreter only, to compare. Lockstep runs are made with the command-line program |
| New hardware breaks an older Windows | Medium | Frozen profiles, and all earlier systems re-tested at each milestone |
| Phone heats up and slows down | Medium | Sleep when the guest is idle, 10-minute tests |
| Android refuses JIT memory | Low | Settled in M0 |
| Android kills the app in the background | Certain | Save state on pause, from M3 on |

## Sources
- Windows 98 requirements: https://learn.microsoft.com/en-us/previous-versions/cc750587(v=technet.10)
- Windows 2000 and XP requirements: https://kb.iu.edu/d/ahsa and https://kb.iu.edu/d/akma
- HAL can't change from non-ACPI to ACPI (copy of Microsoft KB 309283): https://blog.csdn.net/afterain/article/details/2481691
- Windows 2000 installer disk bug: https://github.com/qemu/qemu/blob/master/qemu-options.hx (`-win2k-hack`)
- CPU-Z for Windows 95/98: https://www.cpuid.com/news/66-cpu-z-vintage-edition.html and https://www.cpuid.com/softwares/cpu-z.html. Versions for XP: https://www.vogons.org/viewtopic.php?p=1426313. Version 3.x needs Windows 7: https://www.techspot.com/downloads/27-cpu-z.html (seen in search results, checked again at download)
- CheckIt was a paid product: https://winworldpc.com/product/checkit/30 and https://dosdays.co.uk/topics/Software/touchstone.php
- XP activation status: https://learn.microsoft.com/en-us/answers/a/12581571
- CD image fingerprints: https://www.jdhodges.com/blog/sha1-crc-md5-windows-isos/ (2000), https://www.neowin.net/news/xp-sp3-integrated-images-on-msdn--technet/ (XP), https://forum.winworldpc.com/discussion/comment/169047 (98)
- Windows 2000 Server memory: https://atmarkit.itmedia.co.jp/fwin2k/insiderseye/20000126win2kadvsv/20000126win2kadvsv.html
- XP x64 needs a 64-bit CPU and 64-bit drivers: https://learn.microsoft.com/en-us/previous-versions/msdn10/bb190528(v=msdn.10); its CD fingerprint: https://iboysoft.com/howto/windows-xp-download.html
- Phone hardware: https://m.gsmarena.com/motorola_moto_g_power_(2026)-ampp-14359.php
- 80386 tests: https://github.com/SingleStepTests/80386
- test386.asm: https://github.com/barotto/test386.asm
- SeaBIOS: https://github.com/coreboot/seabios
- ART's JIT memory: https://android.googlesource.com/platform/art/+/7913cf37c0/runtime/jit/jit_memory_region.cc
- Android `execmod` limit: https://swiftshader.googlesource.com/SwiftShader/+/3f88826b531a81d6097c4e42a92f4f4d2d41ccd4%5E%21/
- USB without root: https://android.googlesource.com/platform/external/libusb/+/refs/heads/android14-release/android/README
- QEMU USB tablet: https://qemu.readthedocs.io/en/master/system/devices/usb.html
- Voodoo 2 in other emulators: https://virtuallyfun.com/2017/06/23/using-voodoo-2-emulation-pcem-86box/
- SoftGPU: https://github.com/JHRobotics/softgpu, CPU needs: https://github.com/JHRobotics/mesa9x
- VMware SVGA developer kit (mirror): https://github.com/prepare/vmware-svga
- From general knowledge, not looked up: which drivers ship inside each Windows version, VMware Tools' 3D support in XP, the Windows 98 traps in section 10 other than the USB mouse reports, the image traps there, and that XP x64 needs an APIC and runs no 16-bit programs. The milestones test them.
