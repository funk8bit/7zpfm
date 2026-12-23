#!/bin/sh
# Builds 7zpfm from this source tree.
# Usage: ./build.sh [debug|release] [macos|qt|gtk]
#   The build type defaults to release; the client defaults to macos on macOS, qt elsewhere.
#   macos  build-macos-<type>/swift/7zpfm.app (release: arm64 and x86_64; debug: the build machine's)
#   qt     build-qt-<type>/qt/7zpfm   (the Qt client, for KDE and other desktops)
#   gtk    build-gtk-<type>/gtk/7zpfm (the GTK client)
# Install a Linux client with: cmake --install build-<client>-<type> --prefix <prefix>
set -eu
usage() { echo "usage: ./build.sh [debug|release] [macos|qt|gtk]" >&2; exit 2; }
case ${1:-release} in debug) type=Debug ;; release) type=Release ;; *) usage ;; esac
name=$(echo "$type" | tr '[:upper:]' '[:lower:]')
if [ "$(uname -s)" = Darwin ]; then client=${2:-macos}; else client=${2:-qt}; fi
cd "$(dirname "$0")"
jobs=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)
build=build-$client-$name
case $client in
  macos)
    [ "$type" = Release ] && arch='arm64;x86_64' || arch=$(uname -m)
    cmake -S . -B "$build" -DCMAKE_BUILD_TYPE=$type "-DCMAKE_OSX_ARCHITECTURES=$arch" -DCMAKE_OSX_DEPLOYMENT_TARGET=11.0
    cmake --build "$build" --target zpf_swift_app -j "$jobs"
    echo "built $build/swift/7zpfm.app" ;;
  qt|gtk)
    cmake -S . -B "$build" -DCMAKE_BUILD_TYPE=$type -DZPF_LINUX_FRONTEND=$client
    cmake --build "$build" --target "zpf_fm_$client" -j "$jobs"
    echo "built $build/$client/7zpfm" ;;
  *) usage ;;
esac
