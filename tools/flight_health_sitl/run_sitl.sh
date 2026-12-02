#!/usr/bin/env bash
# Start ArduCopter SITL (prebuilt binary from firmware.ardupilot.org) at CMAC, Canberra.
# SERIAL0 -> TCP 5760 (link_relay.py -> QGC), SERIAL1 -> TCP 5762 (health_scenario.py)
set -e
DIR="${SITL_DIR:-$(cd "$(dirname "$0")" && pwd)/sitl}"
mkdir -p "$DIR" && cd "$DIR"
if [ ! -x arducopter ]; then
    curl -fL -o arducopter https://firmware.ardupilot.org/Copter/stable/SITL_x86_64_linux_gnu/arducopter
    chmod +x arducopter
fi
if [ ! -f copter.parm ]; then
    curl -fL -o copter.parm https://raw.githubusercontent.com/ArduPilot/ardupilot/Copter-4.7.3/Tools/autotest/default_params/copter.parm
fi
exec ./arducopter --model + --speedup 1 --defaults copter.parm \
     --home -35.363261,149.165230,584,353 "$@"
