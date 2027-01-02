# How long it takes

All times are measured on a real phone. Nothing here is an estimate.

| Phone | System | Installation | Start | Shutdown |
|---|---|---|---|---|
| moto g power 2026, Android 16 | Windows 98 SE | 13.9 min | 6.6 to 7.7 s | 8.7 to 9.8 s |
| moto g power 2026, Android 16 | Windows 2000 Advanced Server SP4 | 9.2 min | 21.4 to 23.1 s | 21.6 to 21.9 s |
| moto g power 2026, Android 16 | Windows XP Professional SP3 | 24.4 min | 30.3 to 36.0 s | 12.5 to 13.8 s |

Measured on 2027-01-02 with version 0.12. The first of the 10 starts was the slowest each time.

**What the numbers mean**

- **Installation:** from the empty disk to the first desktop, CPU-Z included, until Windows has switched the PC off. A script answers all questions at once,
  with the command-line program on the phone. By hand it takes longer, by the time you need for the answers.
- **Start:** in the app, from the tap on the PC until its desktop is there and Windows has nothing left to do. The shortest and the longest of 10 starts in a row.
- **Shutdown:** in the app, from the last key in the Start menu until the PC is off. Also the shortest and the longest of 10.

A session that was paused goes on much faster than a start, see [PROGRESS.md](../PROGRESS.md).

**Another phone:** install the app, bring the images to it, and connect it with USB debugging. In Git Bash:
```
tools/phone_cli.sh build                                       # once
wsl -d Ubuntu-24.04 -u root -- bash /mnt/c/work/_386emu/tools/make_windowsxp_image.sh --phone FOLDER   # prints the time of the installation
tools/phone_windows.sh windows-xp                              # prints a line for this table: start and shutdown
```
The same with `make_windows98_image.sh`, `make_windows2000_image.sh` and the other images.
