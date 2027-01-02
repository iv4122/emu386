"""Prints the command that types the product key, for the emulator only: key.py FILE [NAME]. NAME: the beginning of the line it is in"""
import re
import sys

text = open(sys.argv[1], errors="replace").read()
if len(sys.argv) > 2:
    text = "\n".join(line for line in text.splitlines() if line.lower().startswith(sys.argv[2].lower()))
found = set(re.findall(r"\b(?:[A-Za-z0-9]{5}-){4}[A-Za-z0-9]{5}\b", text))
if len(found) != 1:
    sys.exit("there must be exactly one key%s in %s" % (" after the words " + sys.argv[2] if len(sys.argv) > 2 else "", sys.argv[1]))
print("type", found.pop().replace("-", "").upper())
