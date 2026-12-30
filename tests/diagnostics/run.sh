#!/bin/sh
set -eu
ulimit -c 0
exec python3 tests/diagnostics/check.py
