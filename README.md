# Subtick Input Engine

<img src="logo.png" width="128" alt="Subtick Input Engine logo">

**Subtick Input Engine (SIE)** is a Geode mod by SoOn... for players who want more predictable control over short taps, quick releases and rapid changes of direction in Geometry Dash.

**[Download the latest release](https://github.com/SoOn9Ji/Subtick-Input-Engine/releases/latest)** · Windows · Geometry Dash 2.2091 · Geode 6.1.0

## What does “subtick” mean?

Imagine tapping and releasing your key between two physics updates. In Wave, the time you hold the key determines how far you travel before turning. SIE uses separate timestamps for the press and the release so the game can process both at different points within the same physics step. That timing within a step is called *subtick timing*.

- **Wave and Mini Wave** — the interval between a press and a release helps determine where you change direction.
- **Ship** — the duration of a short hold affects how long you apply thrust.
- **Changing FPS** — one timing profile covers 60, 120, 240, 480, 720 and 960 FPS. No preset switching is required.

SIE changes how the game processes input. It can affect trajectories and collisions. The time it takes to see a response still depends on frame timing and your display. Check your leaderboard’s rules before submitting a run.

## Install on Windows

1. Open [Releases](https://github.com/SoOn9Ji/Subtick-Input-Engine/releases/latest) and download **`soon.subtick-input-engine.geode`** under **Assets**. Skip the source archives.
2. Disable Click Between Frames, Click Between Ticks, other input timing mods and the game's built-in step input options. Close Geometry Dash.
3. Open the Geometry Dash installation folder. Remove any older PulseArc or Ultimate Input Engine packages from `geode/mods` and copy the downloaded file into that folder.
4. Start the game, open Geode and check that **Enable SIE** is on. Leave **Record diagnostics** off for regular play.

This release is distributed through GitHub and has not been reviewed by the Geode Index.

## Report a problem

[Open an issue](https://github.com/SoOn9Ji/Subtick-Input-Engine/issues/new) with your FPS cap, input device, level, other active mods and steps to reproduce the problem. For timing issues, you can turn on **Record diagnostics** before entering a level. Exit the level to finish saving the local CSV files, then switch recording off. Review files before sharing them publicly.

## Build on Windows

Set `GEODE_SDK` to the SDK checkout. Use CMake with an x64 MSVC toolchain and Geode CLI on PATH.

    cmake -S . -B build -A x64
    cmake --build build --config Release

Run the offline comparison tests with Node.js from the repository root using `node tests/check96.cjs`.

## Credits

Includes modified code from [Click Between Ticks](https://github.com/wayago-dev/click-between-ticks) by wayago. See [third-party notices](THIRD_PARTY_NOTICES.md) and the [original MIT license](src/subtick/LICENSE). Development and artwork used generative AI.
