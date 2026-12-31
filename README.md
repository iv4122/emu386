# x86 PC emulator for Android

Goal: run Windows 98, then 2000/XP, on an Android phone with an emulator written from scratch.
See [PLAN.md](PLAN.md), [PROGRESS.md](PROGRESS.md), [PHONE_REQUIREMENTS.md](PHONE_REQUIREMENTS.md) and the [screenshots](docs/screenshots/README.md).

**Now:** an Android app with a list of PCs. It runs FreeDOS with touch keyboard and mouse, and continues where you left off.
The processor is a complete Pentium with coprocessor, and a small Linux starts. **Windows 98 installs from its CD and runs in the PC version**
of the emulator. Next is Windows 98 on the phone (M6).

| | | | |
|---|---|---|---|
| ![List of PCs](docs/screenshots/app-list.png) | ![FreeDOS](docs/screenshots/app-freedos.png) | ![Linux](docs/screenshots/app-linux.png) | ![CheckIt](docs/screenshots/app-checkit-benchmark.png) |

Windows 98 in the PC version, with CPU-Z:

![Windows 98 with CPU-Z](docs/screenshots/pc-m5-cpu-z.png)

## Build and test

**Core, on the PC** (x86-64 and ARM64 together, in Ubuntu 24.04 under WSL):
```
wsl -d Ubuntu-24.04 -- sh /mnt/c/work/_386emu/tools/get_sst386.sh   # once, 600 MB of CPU tests
wsl -d Ubuntu-24.04 -- sh /mnt/c/work/_386emu/tools/get_freedos.sh  # once, 590 MB of FreeDOS media
wsl -d Ubuntu-24.04 -- sh /mnt/c/work/_386emu/tools/get_test386.sh  # once, 4 MB, test of protected mode and paging
wsl -d Ubuntu-24.04 -- sh /mnt/c/work/_386emu/tools/get_linux.sh    # once, 38 MB, two small Linux CDs
wsl -d Ubuntu-24.04 -- bash /mnt/c/work/_386emu/tools/make_freedos_image.sh   # once, after the first build: images/freedos
wsl -d Ubuntu-24.04 -- sh /mnt/c/work/_386emu/tools/test.sh         # about one minute
wsl -d Ubuntu-24.04 -- sh /mnt/c/work/_386emu/tools/test.sh full    # every CPU test on every build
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
The image contains your product key. Keep it to yourself.

**Command line on the phone** (Git Bash): `tools/phone_cli.sh build`, `push`, `run`, `clean`.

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
