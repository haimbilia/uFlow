#!/bin/sh
# Linux host test. Supply the released GameTDB.ufplugin as the first argument.
set -eu
provider=$(realpath "${1:?Pass the path to GameTDB.ufplugin}")
root=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$root"
sh tools/build-media-plugin-host.sh "$work/lib"
c++ -std=c++20 -O1 -ffunction-sections -fdata-sections -DUFLOW_HOST_PREVIEW -DUFLOW_PLUGIN_COMMIT_TEST \
    "-DUFLOW_PLUGIN_CA=\"$root/app/content/updates/cacert.pem\"" -Iapp/source -Itests/stubs \
    tests/media_plugins_test.cpp app/source/media_plugins.cpp app/source/library.cpp app/source/media.cpp \
    -Wl,--gc-sections,--wrap=rename "$work/lib/libuflow-plugin.a" -lcurl -lpng -lturbojpeg -lz -pthread -o "$work/check"
cd "$work"
export UFLOW_GENERAL_PLUGIN_FIXTURE="$root/examples/plugins/LibraryBookmark.ufplugin"
export UFLOW_TOOLS_PLUGIN_FIXTURE="$root/examples/plugins/LibraryTools.ufplugin"
shift
./check "$provider" "$@"
