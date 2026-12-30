# Subtick Input Engine

<img src="logo.png" width="160" alt="Subtick Input Engine">

A Windows input mod for Geometry Dash 2.2091 by SoOn... Built with Geode SDK 6.1.0. Uses timestamps to schedule presses and releases within physics steps.

## Install

1. Download soon.subtick-input-engine.geode from Releases.
2. With the game closed, remove older PulseArc or Ultimate Input Engine packages from geode/mods. Disable other input timing mods.
3. Copy the new package into geode/mods. Start the game and check that Enable SIE is on. Leave Record diagnostics off for normal play.

Subtick movement can change trajectories and collisions. Check leaderboard rules before submitting a run. Diagnostics are stored locally. This release has not been reviewed by the Geode Index.

## Build on Windows

Set GEODE_SDK to the SDK checkout. Use CMake with an x64 MSVC toolchain and Geode CLI on PATH.

    cmake -S . -B build -A x64
    cmake --build build --config Release

Run the offline comparison tests with Node.js from the repository root using node tests/check96.cjs.

## Credits

Includes modified code from Click Between Ticks by wayago. See [third-party notices](THIRD_PARTY_NOTICES.md) and the [original MIT license](src/subtick/LICENSE). Development and artwork used generative AI.
