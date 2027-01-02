#!/bin/bash
# The same checks of programs as for Windows 2000, see there: programs.sh EMU386 IMAGE_FOLDER PICTURES
WINDOWS=windows ICON="39 18" DATE=2008-07-01 START=60 exec bash "$(dirname "$0")/../win2000/programs.sh" "$@"
