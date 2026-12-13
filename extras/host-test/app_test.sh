#!/bin/sh
# Runs the Widgeter app's Bluetooth code against the real device engine. Needs the app folder and esbuild with
# @noble/hashes installed somewhere on NODE_PATH.
#   APP=/path/to/WidgeterProject NODE_PATH=/path/to/node_modules ./app_test.sh
set -e
cd "$(dirname "$0")"
HERE=$(pwd)
[ -x ./sim ] || { echo "build ./sim first (./build.sh)"; exit 1; }
esbuild app_test.src.js --bundle --platform=node --format=cjs --alias:APP="$APP" --outfile=/tmp/app_test.bundle.js --log-level=warning
HOST_TEST_DIR="$HERE" node /tmp/app_test.bundle.js
