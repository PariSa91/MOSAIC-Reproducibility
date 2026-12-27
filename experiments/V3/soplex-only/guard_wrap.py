"""Wrap any CRC-2 policy .cc in the MOSAIC V3 LRU set-dueling guard.  usage: python3 v3/guard_wrap.py in.cc out.cc   (run from repro/)
Then: g++ -O2 --std=c++11 -w -I inc -o exe out.cc harness_strict.cc"""
import sys, os
d = os.path.dirname(os.path.abspath(__file__))
open(sys.argv[2], "w").write(open(f"{d}/guard_head.h").read() + open(sys.argv[1]).read() + "\n" + open(f"{d}/guard_tail.h").read())
