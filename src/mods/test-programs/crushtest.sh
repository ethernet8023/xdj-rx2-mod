#!/bin/sh
# crushtest.sh — checks the sound of the bitcrush without a player. Needs a C compiler only.
cd "$(dirname "$0")" || exit 1
T=$(mktemp -d); cc -O2 -Wall -o "$T/t" crushtest.c -lm && "$T/t"; r=$?; rm -rf "$T"; exit $r
