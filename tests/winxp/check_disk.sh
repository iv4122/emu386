#!/bin/bash
# The same quick look at the disk as for Windows 2000, see there. XP calls its folder WINDOWS
WINDOWS=WINDOWS exec bash "$(dirname "$0")/../win2000/check_disk.sh" "$@"
