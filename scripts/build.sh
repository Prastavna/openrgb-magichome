#!/bin/bash
# Build and install the plugin for the Flatpak build of OpenRGB.
set -eu

SDK="${1:-org.kde.Sdk//6.10}"
PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PLUGIN_DIR="${HOME}/.var/app/org.openrgb.OpenRGB/config/OpenRGB/plugins"

flatpak run --command=bash --filesystem=home "${SDK}" -lc \
    "cd '${PROJECT_DIR}' && cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && ninja -C build"

mkdir -p "${PLUGIN_DIR}"
cp "${PROJECT_DIR}/build/OpenRGBMagicHomePlugin.so" "${PLUGIN_DIR}/"

echo "Installed to ${PLUGIN_DIR}/OpenRGBMagicHomePlugin.so"
