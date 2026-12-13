#!/bin/sh
# Builds and runs every host test. Needs g++, node and the ArduinoJson 7 sources.
# Usage: ARDUINOJSON=/path/to/ArduinoJson/src ./build.sh
set -e
cd "$(dirname "$0")"
AJ=${ARDUINOJSON:-/home/claude/fw/ArduinoJson/src}
SRC=../../src
FLAGS="-std=gnu++17 -g -fsanitize=address,undefined -Wall -Wextra -I$AJ"

echo "== session engine vs. JS reference client"
g++ $FLAGS -o sim session_sim.cpp $SRC/wdgr_session.cpp $SRC/wdgr_crypto.cpp
node test.js

echo "== Widgeter core with fake Wi-Fi/MQTT/NVS/BLE"
g++ $FLAGS -DWDGR_HOST_STUBS -DARDUINO_ARCH_ESP32 -I$SRC -I../stubs -o core_test core_test.cpp \
  $SRC/Widgeter.cpp $SRC/wdgr_session.cpp $SRC/wdgr_crypto.cpp $SRC/wdgr_identity.cpp $SRC/wdgr_model.cpp $SRC/wdgr_storage.cpp
ASAN_OPTIONS=detect_leaks=0 ./core_test
echo "== WIDGETER_TELEMETRY puts a readable declaration in the binary"
strings -a core_test | grep -q 'WDGR-TELEMETRY-1{"slot":"temp","s":60}' && echo "telemetry marker ok" || { echo "telemetry marker missing"; exit 1; }
strings -a core_test | grep -q 'WDGR-TELEMETRY-1{"slot":"btn","s":60,"b":5}' && echo "event marker ok" || { echo "event marker missing"; exit 1; }

echo "== ESP32-only files syntax check against stand-in headers"
g++ -std=gnu++17 -fsyntax-only -Wall -DARDUINO_ARCH_ESP32 -I$SRC -I../stubs -I$AJ $SRC/wdgr_ble_nimble.cpp
echo "all host tests passed"
