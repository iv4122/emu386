# x86 PC emulator for Android

Goal: run Windows 98, then 2000/XP, on an Android phone with an emulator written from scratch.
See [PLAN.md](PLAN.md) and [PHONE_REQUIREMENTS.md](PHONE_REQUIREMENTS.md).

## Build and test

**Core, on the PC** (x86-64 and ARM64 together, in Ubuntu 24.04 under WSL):
```
wsl -d Ubuntu-24.04 -- sh /mnt/c/work/_386emu/tools/get_sst386.sh   # once, 600 MB of CPU tests
wsl -d Ubuntu-24.04 -- sh /mnt/c/work/_386emu/tools/test.sh         # about half a minute
wsl -d Ubuntu-24.04 -- sh /mnt/c/work/_386emu/tools/test.sh full    # every CPU test on every build
```
It needs clang, lld, cmake, ninja, nasm, qemu-user and the ARM64 cross libraries.

**Phone app** (Git Bash; JDK 17 is not on the PATH, so it is named here):
```
export JAVA_HOME="$LOCALAPPDATA/Programs/jdk-17"
./gradlew :app:assembleDebug
tools/phone_m0.sh        # install, quick test, save the report
tools/phone_m0.sh 600    # with the 10-minute heat test
```

`local.properties` must contain `sdk.dir`, the path of the Android SDK.

## Private files

`files/` (CD images, product keys) and all disk images are ignored by git and must stay that way.
