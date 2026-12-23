# Lucky — macOS AU for Logic Pro

Vocal processing chain (high-pass, gate, de-esser, compressor, EQ, saturation, tempo-synced delay, reverb) with four presets: **Pop**, **Rap**, **Pod**, **Lo-Fi**.

Scratch-ticket UI. Built with JUCE 8. **Audio Unit** (Logic) + **VST3**. Universal binary (Apple Silicon + Intel).

---

## Requirements

| Tool | How to get it |
|------|---------------|
| macOS 11+ | — |
| Xcode / Command Line Tools | App Store, or `xcode-select --install` (open Xcode once) |
| CMake | `brew install cmake` |
| Internet | First build downloads JUCE |

---

## Build

```bash
cd Lucky
chmod +x build.command
./build.command
```

Clean rebuild:

```bash
./build.command clean
```

---

## Install locations

| Format | Path |
|--------|------|
| **AU** (Logic) | `~/Library/Audio/Plug-Ins/Components/Lucky.component` |
| **VST3** | `~/Library/Audio/Plug-Ins/VST3/Lucky.vst3` |

---

## Load in Logic Pro

1. Quit Logic completely, then reopen.
2. Insert **Lucky** (Audio FX → Audio Units → Lucky Audio).
3. If it does not appear: **Logic → Settings → Plug-in Manager** → search “Lucky” → enable / **Reset & Rescan**.
4. Unsigned build may need **System Settings → Privacy & Security → Allow Anyway**.

---

## Parameters

| Control | Range |
|---------|--------|
| Low Cut | 20–300 Hz |
| Gate | −80–0 dB |
| De-ess Freq / Amount | 4–10 kHz, 0–100% |
| Comp Threshold / Ratio | −40–0 dB, 1–10 |
| Warmth / Presence / Air | ±12 dB |
| Reverb | 0–100% |
| Output | ±12 dB |
| Delay Time | 1/4, 1/8D, 1/8, 1/8T, 1/16 |
| Delay Mix | (via presets) |

---

## Project layout

```
Lucky/
├── CMakeLists.txt
├── build.command
├── README.md
└── Source/
    ├── Plugin.cpp
    └── ui.html
```
