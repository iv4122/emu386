#!/bin/sh
# Builds core/machine/dsdt.inc from core/machine/dsdt.asl. Needs iasl (package acpica-tools) and cpp, because the preprocessor of iasl
# is not good enough. The result is in git.
here=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d) && cpp -P -nostdinc -undef -x assembler-with-cpp "$here/core/machine/dsdt.asl" "$work/dsdt.asl" && cd "$work" || exit 1
iasl -p dsdt dsdt.asl > log 2>&1 || { head -${1:-40} log; echo "dsdt.inc was NOT built"; exit 1; }
grep -E -B2 "^(Warning|Remark)|Compilation" log
{ echo "// Made by tools/build_acpi.sh from dsdt.asl"; od -An -v -tx1 -w24 dsdt.aml | sed 's/ \([0-9a-f][0-9a-f]\)/0x\1,/g'; } > "$here/core/machine/dsdt.inc"
ls -l dsdt.aml
rm -rf "$work"
