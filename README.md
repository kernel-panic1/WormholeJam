# Wormhole Jam

Wormhole Jam is an audio plugin for a band playing together over the
internet: a VST3 for any DAW, or a standalone app with no DAW at all. Each
player's part goes to every other player's Jam peer to peer over UDP (AOO and
Opus), on one clock the show keeps, and one Jam chosen by the room mixes the
band for the listeners. It measures its track's level, bands and hits for the
pictures drawn from the sound.

It is the open half of [Wormhole](https://github.com/kernel-panic1)'s band
plugin. Its other half, Wormhole Show, runs on the conductor's PC and is not
published.

## Licences

- `jam/` - Wormhole Jam's own code: **GNU AGPLv3** (`LICENSE.md`,
  `jam/NOTICE.md`).
- `common/` - the code Jam shares with Wormhole Show: **MIT**
  (`common/LICENSE`).
- JUCE 9 under its AGPLv3 option, Opus and AOO, each fetched by CMake at a
  pinned tag under its own licence.

Copyright (C) 2026 Piotr Lenarcik.

## Getting it

Windows builds - the VST3 and the standalone - are on this repository's
[Releases](../../releases), each built from the source at its tag.

## Building it

CMake 3.22 or newer and a C++17 compiler; JUCE, Opus and AOO are fetched at
the tags `CMakeLists.txt` pins.

```
cmake -S . -B build
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

`-DJAM_PLUGIN=OFF` builds only the plain C++ in `common/lib` and `jam/lib`
and their tests, with no JUCE, on any compiler. The tests read the fixtures
in `fixtures/`, written from Wormhole's own definitions of the features, the
band keys, the local line and the band's mix, so the plugin is held to the
same bytes as the rest of Wormhole.

## How this repository is kept

This is a one-way mirror: the source of truth is Wormhole's own repository,
and each commit here is one *Sync from Wormhole* of `plugin/common`,
`plugin/jam` and the fixtures. Nothing is pushed here by hand.

Pull requests are welcome all the same: one sent here is built by this
repository's CI for review, then applied upstream with its author credited,
and comes back here on the next sync (it is closed rather than merged).
Once outside contributions are regular, Jam moves into this repository for
good and Wormhole takes it as a submodule.
