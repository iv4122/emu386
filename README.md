# x86 PC emulator for Android

Goal: run Windows 98, then 2000/XP, on an Android phone with an emulator written from scratch.
See [PLAN.md](PLAN.md), [PROGRESS.md](PROGRESS.md), [PHONE_REQUIREMENTS.md](PHONE_REQUIREMENTS.md), [how long everything takes](docs/TIMES.md) and the [screenshots](docs/screenshots/README.md).

**Now:** an Android app with a list of PCs. It runs FreeDOS with touch keyboard and mouse, and continues where you left off.
The processor is a complete Pentium with coprocessor. **Windows 98 installs from its CD and runs on the phone**, about 6 seconds from the
start to the desktop: a compiler turns the PC's code into ARM64 code. It runs in 800x600 with 16-bit color, with sound, network and
a USB pointer: you touch what is on its screen. **Windows 2000 and Windows XP run too**, on a second, newer kind of PC with a Pentium III and ACPI.

| | | | |
|---|---|---|---|
| ![List of PCs](docs/screenshots/app-list.png) | ![Windows 98](docs/screenshots/phone-m8-windows98.png) | ![Linux](docs/screenshots/app-linux.png) | ![CheckIt](docs/screenshots/app-checkit-benchmark.png) |

Windows 98 on the phone, held sideways, with CPU-Z:

![Windows 98 with CPU-Z](docs/screenshots/phone-m6-sideways.png)

And Paint, drawn with the finger:

![Paint in Windows 98](docs/screenshots/phone-m9-paint.png)

## Windows 98 in the app

You need your own Windows 98 CD as an ISO file, and its product key. Either way works:

- **Install on the phone** (20 to 30 minutes): tap **+**, then **New empty disk**. Choose the system *Windows 98* and, at *Install from CD*, your ISO file.
  Start the new PC. In the menu of the CD choose *2. Boot from CD-ROM*, then *1. Start Windows 98 Setup from CD-ROM*. The first time, the setup
  prepares the disk and starts the PC again: choose the same two entries once more. After that it goes on from the disk by itself.
  When Windows is ready, take the CD out or set *Start from* to the hard disk. Otherwise the menu of the CD waits 10 seconds at every start.
- **Bring an image from the PC:** make it with the script below, pack it with `python tools/pack_image.py images/win98-ready win98.zip`,
  copy the file to the phone, then tap **+** and **Import a disk**.

**Touch:** tap what you want to click, tap twice for a double click, hold (or tap with two fingers) for the right button, move the finger to drag,
move two fingers up or down to scroll. Until Windows has started, and in DOS, the picture is a touchpad instead: one finger moves the mouse, a tap clicks,
tap and move drags. If you prefer the touchpad in Windows too, choose it in the menu.
For the Start menu use Ctrl+Esc or the Win key of the keyboard in the app. Going back pauses the PC; shut Windows down before you export it.

## Windows 2000 in the app

The same two ways, with your own CD and product key. Tried with Windows 2000 Advanced Server SP4, in English.

- **Install on the phone:** tap **+**, then **New empty disk**, choose the system *Windows 2000* (this gives the newer PC, with 512 MB of memory and
  a disk of 10 GB) and your ISO file, and start it. The setup asks everything itself. Press F8 for the licence, and accept its suggestions for
  partition and file system. Later it asks for your name, the product key and a name for the computer. On the page with the clock, take away the tick at
  *daylight saving changes*: the clock of the phone already includes them.
- **Bring an image from the PC:** as with Windows 98, from `images/win2000-ready`.

Windows 2000 finds the drivers for all cards on its CD. To switch the PC off, shut Windows down, or use *Power button: shut down* in the menu of the app.
Its login window asks for Ctrl+Alt+Del, which is in the menu too.

## Windows XP in the app

Again the same two ways. Tried with Windows XP Professional SP3, in English.

- **Install on the phone:** tap **+**, then **New empty disk**, choose the system *Windows XP* and your ISO file, and start it. Press Enter, F8 for the
  licence, and choose one of the *NTFS* lines; *(Quick)* is enough for a new disk. After two questions about the screen come a few pages of questions.
  At the end, open *Date and Time* in the Control Panel and take away the tick at *daylight saving changes* on the page *Time Zone*:
  the clock of the phone already includes them.
- **Bring an image from the PC:** from `images/winxp-ready`.

To switch the PC off, use *Turn Off Computer* in the Start menu, or *Power button: shut down* in the menu of the app. *Hibernate* works too.

## Cards: graphics, sound, network, USB

Each PC has its own cards, in its *Settings*. New PCs get a Cirrus Logic GD5446 (up to 1024x768 in color), sound and USB. The sound card is a
Sound Blaster 16, in a PC for Windows 2000 or XP it is an Intel AC'97.

- **Network** is off until you switch it on, because these old systems get no security updates. It uses the phone's connection. Windows finds the
  card at the next start, and may ask for its CD once. Nothing from outside can connect to the PC.
- **Microphone:** the PC can record with the phone's microphone, for example with *Sound Recorder* in Windows 98, 2000 and XP. It is off until you
  switch it on for this PC, in its *Settings* or in the menu while it runs, and Android asks you too. Even then the app opens it only while
  a program in the PC records, and never while the PC is not on the screen. Nothing has to be set in Windows.
- **Camera, only in Windows XP:** the PC can have a USB camera, which shows what the camera on the back or the front of the phone sees. Choose it in the
  *Settings* or in the menu while the PC runs (*Camera…*), and Android asks you too. The first time, Windows needs a minute or two to install its own driver.
  Then the camera is in *My Computer* as *USB Video Device*, and programs such as *Windows Movie Maker* can use it, with up to 30 pictures a second in
  640x480. The app opens the phone's camera only while a program in the PC wants pictures, and never while the PC is not on the screen. The PC has one
  free USB socket: either a stick or the camera. Older Windows has no driver for such a camera.
- **DOS:** games find the Sound Blaster at port 220h, IRQ 5, DMA 1 and 5.
- **USB** brings the pointer that follows your finger, and a socket for a **USB stick**: a disk image (.img) that you choose in the *Settings* or
  put in while the PC runs. DOS and Linux can read and write it. **Windows 98 finds the stick, but has no driver for it on its CD.**
  For Windows 98, take a second hard disk or a CD instead.
- **A Windows 98 from before version 0.9** works as before, with the touchpad. To get the USB pointer, shut Windows down, switch on *USB* in its
  *Settings*, put the Windows 98 CD in the drive and start. Windows asks for the drivers, one after the other. Make a copy of the PC first (*Duplicate*).
- **A Windows 98 from before version 0.8** keeps its old VGA card and has no sound. To change it, shut Windows down, choose the new cards in
  *Settings* and put the Windows 98 CD in the drive. Windows installs the drivers. Then open Device Manager, remove the old VGA card under
  *Display adapters*, and start again. Make a copy of the PC first (*Duplicate*).

![Settings](docs/screenshots/app-settings-cards.png)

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
wsl -d Ubuntu-24.04 -- bash /mnt/c/work/_386emu/tools/make_windows98_image.sh   # installs it: images/win98-clean and win98-ready, 15 minutes
wsl -d Ubuntu-24.04 -u root -- bash -c 'cd /mnt/c/work/_386emu && bash tests/win98/boots.sh ~/build/emu386/x64/emu386 images/win98-ready'   # 10 starts
wsl -d Ubuntu-24.04 -- bash -c 'cd /mnt/c/work/_386emu && bash tests/win98/programs.sh ~/build/emu386/x64/emu386 images/win98-ready build/win98'  # CPU-Z, ScanDisk
```
*clean* is Windows as its setup leaves it, *ready* has 800x600 in 16-bit color and a few settings; take this one. Both have CPU-Z on the desktop.
The images contain your product key. Keep them to yourself. The same on the phone (Git Bash, and Python with Pillow):
```
wsl -d Ubuntu-24.04 -- bash /mnt/c/work/_386emu/tools/make_windows98_image.sh --phone images/phone   # installs it with the command-line program
python tests/win98/install_in_app.py PICTURES CPUZ.iso SETTINGS.iso   # installs it in the app. The script says where the three come from
tools/phone_windows.sh windows-98-se                   # the app: 10 starts, app killed, power cut, CPU-Z. About 5 minutes
```

**Windows 2000** (needs `files/Windows 2000 Advanced Server SP4.iso` and `files/win2000.txt` with the key in a line that begins with "Advanced Server",
and the package ntfs-3g):
```
wsl -d Ubuntu-24.04 -u root -- bash /mnt/c/work/_386emu/tools/make_windows2000_image.sh   # images/win2000-clean and win2000-ready, 20 minutes. --phone as above
wsl -d Ubuntu-24.04 -u root -- bash -c 'cd /mnt/c/work/_386emu && bash tests/win98/boots.sh ~/build/emu386/x64/emu386 images/win2000-ready'   # 10 starts
wsl -d Ubuntu-24.04 -- bash -c 'cd /mnt/c/work/_386emu && bash tests/win2000/programs.sh ~/build/emu386/x64/emu386 images/win2000-ready build/win2000'  # CPU-Z, devices, CHKDSK
tools/phone_windows.sh windows-2000                    # the app, as with Windows 98
```
In *ready*, Windows starts right to the desktop, as Administrator with the password `emu386`. In *clean* the password is empty.

**Windows XP** (needs the CD image `files/en_windows_xp_professional_with_service_pack_3_x86_cd_vl_x14-73974.iso` and `files/winxp.txt` with the key in a
line that begins with "x86 VL", and ntfs-3g). On the PC this takes more than an hour, because there is no compiler for PC processors. The phone is faster:
```
wsl -d Ubuntu-24.04 -u root -- bash /mnt/c/work/_386emu/tools/make_windowsxp_image.sh --phone   # images/winxp-clean and winxp-ready, about 30 minutes
wsl -d Ubuntu-24.04 -u root -- bash -c 'cd /mnt/c/work/_386emu && bash tests/win98/boots.sh ~/build/emu386/x64/emu386 images/winxp-ready'   # 10 starts
wsl -d Ubuntu-24.04 -- bash -c 'cd /mnt/c/work/_386emu && bash tests/winxp/programs.sh ~/build/emu386/x64/emu386 images/winxp-ready build/winxp'  # CPU-Z, devices, CHKDSK
tools/phone_windows.sh windows-xp                      # the app, as with Windows 98
```
The user is *User*, without a password.

**The microphone:** `--microphone FILE.wav` lets the command-line program hear a sound file (48000 Hz, 16 bits). Two checks with a tone:
```
wsl -d Ubuntu-24.04 -- bash -c 'cd /mnt/c/work/_386emu && bash tests/windows/record.sh ~/build/emu386/x64/emu386 images build/record'  # Sound Recorder in all three Windows, one minute
tools/phone_record.sh windows-98-se windows-2000 windows-xp   # the same in the app. Nobody listens to the room, the app makes the tone itself
```

**The camera:** `--camera test`, or the command `stick camera` while the PC runs, plugs in a USB camera that shows a moving test picture. Two checks:
```
wsl -d Ubuntu-24.04 -- bash -c 'cd /mnt/c/work/_386emu && bash tests/windows/camera.sh ~/build/emu386/x64/emu386 images build/camera'   # Windows XP installs it and shows the picture
tools/phone_camera.sh windows-xp                       # the same in the app, and the speed. The phone's own camera stays closed
```

**Command line on the phone** (Git Bash): `tools/phone_cli.sh build`, `test` (compiler against interpreter), `push`, `run`,
`sound` (starts an image in real time and counts gaps in the sound), `speed` (Linux works for 10 minutes), `clean`.

**Two kinds of PC.** `--profile win98` (the normal one) is a Pentium with 200 MHz, `--profile nt` a Pentium III with 500 MHz and ACPI.
An image remembers its kind, and it never changes, because an installed Windows does not survive that.

**Phone app** (Git Bash; JDK 17 is not on the PATH, so it is named here):
```
export JAVA_HOME="$LOCALAPPDATA/Programs/jdk-17"
./gradlew :app:assembleDebug   # FreeDOS goes into the app if images/freedos has been made
tools/phone_app.sh       # install, then check the app on the phone, about 90 seconds
tools/phone_m0.sh        # speed test from M0
tools/phone_m0.sh 600    # with the 10-minute heat test
```

`local.properties` must contain `sdk.dir`, the path of the Android SDK.

## Private files

`files/` (CD images, product keys) and all disk images are ignored by git and must stay that way.
