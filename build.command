#!/bin/bash
set -e
cd "$(dirname "$0")"

echo "=============================================="
echo "  Lucky — AU / VST3 builder (legacy Mac)"
echo "=============================================="
echo ""

if ! command -v cmake >/dev/null 2>&1; then
  echo "ERROR: cmake not found."
  echo "  Install CMake.app and run:"
  echo "  sudo ln -sf /Applications/CMake.app/Contents/bin/cmake /usr/local/bin/cmake"
  exit 1
fi

if ! xcode-select -p >/dev/null 2>&1; then
  echo "ERROR: Xcode Command Line Tools not found."
  echo "  Run:  xcode-select --install"
  exit 1
fi

if [ "$1" = "clean" ]; then
  echo "Removing build/ ..."
  rm -rf build
fi

echo "Configuring (Release)..."
cmake -B build -DCMAKE_BUILD_TYPE=Release

echo ""
echo "Building (downloads JUCE 6.1.6 on first run)..."
cmake --build build --config Release -j "$(sysctl -n hw.ncpu 2>/dev/null || echo 4)"

echo ""
echo "=============================================="
echo "  Build finished."
echo "=============================================="
echo ""
echo "AU  →  ~/Library/Audio/Plug-Ins/Components/Lucky.component"
echo "VST3→  ~/Library/Audio/Plug-Ins/VST3/Lucky.vst3"
echo ""

if command -v auval >/dev/null 2>&1; then
  echo "Running auval..."
  auval -v aufx Luck Lcky || echo "auval reported issues (plugin may still work in Logic)."
fi

echo ""
echo "Next: Quit Logic, reopen, insert Audio Units → Lucky Audio → Lucky"
echo ""
