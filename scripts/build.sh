#!/bin/bash
# Build and install the plugin for the Flatpak build of OpenRGB.
set -eu

SDK="${1:-org.kde.Sdk//6.10}"
PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PLUGIN_DIR="${HOME}/.var/app/org.openrgb.OpenRGB/config/OpenRGB/plugins"
PLUGIN_FILE="${PLUGIN_DIR}/OpenRGBMagicHomePlugin.so"

# Mount only the project directory. The build writes to build/ and needs no
# other part of the home tree.
flatpak run --command=bash --filesystem="${PROJECT_DIR}" "${SDK}" -lc \
    'cd "$1" && cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && ninja -C build' \
    _ "${PROJECT_DIR}"

# Replace the installed module through a rename, so a running OpenRGB never
# sees a partially written file.
mkdir -p "${PLUGIN_DIR}"
install -m 0755 "${PROJECT_DIR}/build/OpenRGBMagicHomePlugin.so" "${PLUGIN_FILE}.new"
mv -f "${PLUGIN_FILE}.new" "${PLUGIN_FILE}"

echo "Installed to ${PLUGIN_FILE}"
