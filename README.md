# Kiwami Mahjong Advisor

An in-game DirectX 11 `.asi` Riichi Mahjong advisor overlay mod for **Yakuza Kiwami (Legacy 2019 Steam release, x64)** that reads live table memory directly from `lexus_minigame_release_retail.dll` and recommends discards, calls, Riichi declarations, and defensive tiles.

## Features

- Real-time shanten, ukeire (2-step lookahead at 1-shanten), tenpai wait, furiten, and han/fu/point scoring
- Riichi defense evaluation with Genbutsu (safe), Suji (low), visibility counts, and Dora danger warnings
- Objective modes aligned with Yakuza Kiwami's Completion List:
  - `Auto (Completion)`, `Win Fast / 100k Points`, `Riichi Ippatsu`, `Full Straight (Ittsu)`, `Mangan (5+ Han)`, `Haneman (6+ Han)`
- Open-hand yaku protection (avoids dead 0-yaku open tenpai traps and respects `Kuitan` / `2-Han` rules)
- Live hovered-tile cursor indicator (`Slot #N`, left/right delta, and gold cursor marker in the overlay hand strip)
- Sibling DX11 hook chaining for clean compatibility alongside `KiwamiPoolTrajectory.asi`
- Built-in live memory inspector & invariant verifier (`F10`) with optional JSONL snapshot logging
- Statically linked against the MSVC runtime (`/MT`) — no extra VC++ redistributable DLLs required

## Compatibility

- **Yakuza Kiwami (Legacy 2019 Steam release, x64 DX11)**
- Verified against `lexus_minigame_release_retail.dll` (`TimeDateStamp` `0x5C8A75EC` and `0x5C8A75E9`)
- Requires an x64 ASI loader such as **Shin Ryu Mod Manager** (which ships Ultimate ASI Loader `dinput8.dll`) or standalone **Ultimate ASI Loader x64**.

## Installation

1. Ensure an x64 ASI loader (`dinput8.dll`) is installed in your game's `media\` folder:
   ```text
   <SteamLibrary>\steamapps\common\Yakuza Kiwami\media\
   ```
2. Copy both files into `media\` (or `media\scripts\` / `media\plugins\`):
   - `KiwamiMahjongAdvisor.asi`
   - `KiwamiMahjongAdvisor.ini`
3. Launch *Yakuza Kiwami* and sit at a Mahjong table.

## Hotkeys (while game window is focused)

| Key | Default VK Code | Action |
|---|---|---|
| `F8` | `0x77` | Toggle advisor overlay ON / OFF |
| `F9` | `0x78` | Cycle objective goal |
| `F10` | `0x79` | Toggle memory debug inspector & live verifier |
| `F11` | `0x7A` | Reload `KiwamiMahjongAdvisor.ini` live |

## Configuration (`KiwamiMahjongAdvisor.ini`)

```ini
[General]
Enabled=1
DefaultGoal=0      ; 0=Auto, 1=Win/100k, 2=Riichi Ippatsu, 3=Full Straight, 4=Mangan, 5=Haneman
DebugView=0
LogSnapshots=1
ToggleKey=0x77     ; F8
GoalKey=0x78       ; F9
DebugKey=0x79      ; F10
ReloadKey=0x7A     ; F11
OverlayX=24
OverlayY=24
Opacity=0.88
Scale=1.0

[Completion]
Need10Wins=1
Need5Mangan=1
Need1Haneman=1
NeedRiichiIppatsu=1
NeedFullStraight=1
Need100kPoints=1
```

## Building from Source

### Prerequisites

- Windows x64
- Visual Studio Build Tools / Visual Studio with MSVC x64 C++20 compiler
- CMake 3.20+
- Git (CMake FetchContent downloads MinHook and Dear ImGui v1.91.8)

### Build & Test

```bat
git clone https://github.com/Charlemagnes/kiwami-mahjong-advisor.git
cd kiwami-mahjong-advisor

call "<VS>\VC\Auxiliary\Build\vcvars64.bat"
cmake -B build -G "NMake Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build
build\mahjong_tests.exe
```

This produces `build\KiwamiMahjongAdvisor.asi`, `build\mahjong_tests.exe`, and `build\dx11_smoke_host.exe`.

## Troubleshooting

- Check `KiwamiMahjongAdvisor.log` inside `media\` (next to the `.asi` file).
- Press `F10` at a Mahjong table to inspect raw pointers, scores, `riichi_state`, hovered tile index, and live invariant verifier checks (with a button to dump a JSONL snapshot).

## Credits

- [MinHook](https://github.com/TsudaKageyu/minhook) by Tsuda Kageyu (BSD-2-Clause)
- [Dear ImGui](https://github.com/ocornut/imgui) by Omar Cornut (MIT)

## License

[MIT](LICENSE)
