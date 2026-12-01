#!/bin/sh
set -eu

exec python "$(dirname "$0")/gen_rc.py"
