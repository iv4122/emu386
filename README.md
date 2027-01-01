# x86 PC emulator for Android

Goal: run Windows 98, then 2000/XP, on an Android phone with an emulator written from scratch.
See [PLAN.md](PLAN.md), [PROGRESS.md](PROGRESS.md), [PHONE_REQUIREMENTS.md](PHONE_REQUIREMENTS.md) and the [screenshots](docs/screenshots/README.md).

**Now:** an Android app with a list of PCs. It runs FreeDOS with touch keyboard and mouse, and continues where you left off.
The processor is a complete Pentium with coprocessor. **Windows 98 installs from its CD and runs on the phone**, about 6 seconds from the
start to the desktop: a compiler turns the PC's code into ARM64 code. Next are 800x600 in 16-bit color, sound and network (M8).

| | | | |
|---|---|---|---|
| ![List of PCs](docs/screenshots/app-list.png) | ![Windows 98](docs/screenshots/phone-m6-start-menu.png) | ![Linux](docs/screenshots/app-linux.png) | ![CheckIt](docs/screenshots/app-checkit-benchmark.png) |

Windows 98 on the phone, held sideways, with CPU-Z:

![Windows 98 with CPU-Z](docs/screenshots/phone-m6-sideways.png)

## Windows 98 in the app

You need your own Windows 98 CD as an ISO file, and its product key. Either way works:

- **Install on the phone** (20 to 30 minutes): tap **+**, then **New empty disk**. Choose the system *Windows 98* and, at *Install from CD*, your ISO file.
  Start the new PC. In the menu of the CD choose *2. Boot from CD-ROM*, then *1. Start Windows 98 Setup from CD-ROM*. The first time, the setup
  prepares the disk and starts the PC again: choose the same two entries once more. After that it goes on from the disk by itself.
- **Bring an image from the PC:** make it with the script below, pack it with `python tools/pack_image.py images/win98-test win98.zip`,
  copy the file to the phone, then tap **+** and **Import a disk**.

The picture is a touchpad: one finger moves the mouse, a tap clicks, a tap with two fingers is the right button, tap and move drags.
For the Start menu use Ctrl+Esc or the Win key of the keyboard in the app. Going back pauses the PC; shut Windows down before you export it.

## Build and test

**Core, on the PC** (x86-64 and ARM64 together, in Ubuntu 24.04 under WSL):
```
wsl -d Ubuntu-24.04 -- sh /mnt/c/work/_386emu/tools/get_sst386.sh   # once, 600 MB of CPU tests
wsl -d Ubuntu-24.04 -- sh /mnt/c/work/_386emu/tools/get_freedos.sh  # once, 590 MB of FreeDOS media
wsl -d Ubuntu-24.04 -- sh /mnt/c/work/_386emu/tools/get_test386.sh  # once, 4 MB, test of protected mode and paging
wsl -d Ubuntu-24.04 -- sh /mnt/c/work/_386emu/tools/get_linux.sh    # once, 38 MB, two small Linux CDs
wsl -d Ubuntu-24.04 -- bash /mnt/c/work/_386emu/tools/make_freedos_image.sh   # once, after the first build: images/freedos
wsl -d Ubuntu-24.04 -- sh /mnt/c/work/_386emu/tools/test.sh         # about one minute
wsl -d Ubuntu-24.04 -- sh /mnt/c/work/_386emu/tools/test.sh full    # every CPU test on every build, about 15 minutes
wsl -d Ubuntu-24.04 -- bash /mnt/c/work/_386emu/tests/jit_mutants.sh  # puts errors into the compiler, the test must find them
```
It needs clang, lld, cmake, ninja, nasm, qemu-user, mtools, dosfstools, p7zip-full and the ARM64 cross libraries.

**Start a system on the PC** (Ctrl+] quits; `--help` shows all options):
```
wsl -d Ubuntu-24.04 -- bash -c 'cd /mnt/c/work/_386emu && ~/build/emu386/x64/emu386 images/freedos'
```
Everything the guest changes is kept in `images/freedos/changes.emu`. `emu386 reset images/freedos` makes the system clean again.

**CheckIt, a diagnostic program as an outside check** (needs your own copy of version 3.0 in `files/`):
```
wsl -d Ubuntu-24.04 -- bash /mnt/c/work/_386emu/tools/make_checkit_image.sh   # once: images/freedos-checkit
wsl -d Ubuntu-24.04 -- bash /mnt/c/work/_386emu/tests/checkit/run.sh          # all its tests, 40 seconds
tools/phone_checkit.sh FOLDER                                                 # the same on the phone, with pictures (Git Bash)
```

**Windows 98** (needs your own CD image `files/Windows 98 Second Edition.iso` and your product key in `files/win98se.txt`):
```
wsl -d Ubuntu-24.04 -- sh /mnt/c/work/_386emu/tools/get_cpuz.sh                 # once, CPU-Z from its maker
wsl -d Ubuntu-24.04 -- bash /mnt/c/work/_386emu/tools/make_windows98_image.sh   # installs it: images/win98-test, about 20 minutes
wsl -d Ubuntu-24.04 -u root -- bash -c 'cd /mnt/c/work/_386emu && bash tests/win98/boots.sh ~/build/emu386/x64/emu386 images/win98-test'   # 10 starts
wsl -d Ubuntu-24.04 -- bash -c 'cd /mnt/c/work/_386emu && bash tests/win98/programs.sh ~/build/emu386/x64/emu386 images/win98-test build/win98'  # CPU-Z, ScanDisk
```
The image contains your product key. Keep it to yourself. The same on the phone (Git Bash, and Python with Pillow):
```
wsl -d Ubuntu-24.04 -- bash /mnt/c/work/_386emu/tools/make_windows98_image.sh --phone images/win98-phone   # installs it with the command-line program
python tests/win98/install_in_app.py PICTURES CPUZ.iso   # installs it in the app. PICTURES come from make_windows98_image.sh
tools/phone_windows98.sh windows-98-se                   # the app: 10 starts, app killed, power cut, CPU-Z. About 5 minutes
```

**Command line on the phone** (Git Bash): `tools/phone_cli.sh build`, `test` (compiler against interpreter), `push`, `run`, `clean`.

**Phone app** (Git Bash; JDK 17 is not on the PATH, so it is named here):
```
export JAVA_HOME="$LOCALAPPDATA/Programs/jdk-17"
./gradlew :app:assembleDebug   # FreeDOS goes into the app if images/freedos has been made
tools/phone_app.sh       # install, then check the app on the phone, about one minute
tools/phone_m0.sh        # speed test from M0
tools/phone_m0.sh 600    # with the 10-minute heat test
```

`local.properties` must contain `sdk.dir`, the path of the Android SDK.

## Private files

`files/` (CD images, product keys) and all disk images are ignored by git and must stay that way.
