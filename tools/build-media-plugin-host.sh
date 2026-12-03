#!/bin/sh
# Build the same VM used by the console for the Linux host preview and tests.
set -eu
out=$1
mkdir -p "$out"
for file in app/vendor/lua/*.c; do
    c++ -std=c++20 -O2 -x c++ -include app/source/plugin_lua_build.hpp -c "$file" -o "$out/$(basename "$file" .c).o"
done
c++ -std=c++20 -O2 -c app/vendor/tinyxml2/tinyxml2.cpp -o "$out/tinyxml2.o"
cc -O2 -c app/vendor/monocypher/monocypher.c -o "$out/monocypher.o"
ar rcs "$out/libuflow-plugin.a" "$out"/*.o
