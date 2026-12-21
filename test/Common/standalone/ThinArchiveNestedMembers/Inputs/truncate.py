#!/usr/bin/env python3
# Removes the last <count> bytes of <file>.
#
# Usage: truncate.py <file> <count>
import sys

path, count = sys.argv[1], int(sys.argv[2])
data = open(path, "rb").read()
open(path, "wb").write(data[:-count])
