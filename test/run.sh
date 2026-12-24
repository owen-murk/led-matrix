#!/bin/sh
# All laptop tests. Needs `pio pkg install` (or a build) once for the libraries.
cd "$(dirname "$0")/.." && mkdir -p build || exit 1
clang++ -std=c++17 -O1 -g -w -fsanitize=undefined -fno-sanitize-recover -I test/hostsp -I .pio/libdeps/matrix/ArduinoJson/src \
  test/test_spotify.cpp src/spotify.cpp src/renew.cpp -o build/test_spotify && ./build/test_spotify || exit 1
.venv/bin/python -W ignore test/test_render.py && .venv-pio/bin/python test/test_tools.py && (cd renew && npm test -- --run)
