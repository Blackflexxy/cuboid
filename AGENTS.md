# Working on Cuboid

Object-audio composer: Sender (track) -> shared-memory bus -> Composer (master) -> DAMF / ADM BWF -> DEE.
README.md covers use and building. `docs/bus.md` covers the bus.

## Commands

    ./scripts/bootstrap.sh
    cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCUBOID_BUILD_PLUGIN_TESTS=ON
    cmake --build build
    ctest --test-dir build --timeout 200          # core modules
    build/tests/test_dee "case name"              # one module: test_{formats,dee,render,bus,import}

The plugin tests are not in ctest. Find the binaries under `build/plugins`:
`cuboid_plugin_test <dir> [--dee]` (also writes PNGs of the editors: look at them after UI changes) and
`cuboid_import_test <dir> "<Cuboid Sender.vst3>" [master...]`.
Tests against Dolby's tools skip themselves when the tools are absent. Sources are globbed: rerun cmake after adding files.

## Layout

| Path | |
|---|---|
| `core/include/cuboid/` | Interfaces; everything else depends on these. `Scene.h` first |
| `core/src/{formats,dee,render,bus,import}` | One static library each, plain C++20, no JUCE |
| `cli/` | `cmd_*.cpp` register themselves through `Commands.h` |
| `plugins/{common,sender,composer}` | JUCE 9 |
| `tests/<module>`, `plugins/test` | Catch2; headless plugin tests |
| `.github/workflows/build.yml`, `scripts/package.sh` | CI for three systems; tags `v*` make a release |

## Rules

- **Positions are Cartesian**: x, y in -1..1, z in 0..1. Never go through angles or normalise to a sphere; reaching the
  corners is why the project exists. Corners must survive every step as exactly +/-1.
- **Audio thread**: no locks, allocation, file access or exceptions in `processBlock`, `Renderer::process`,
  `BusWriter::publish` or `BusReader::read(wait = 0)`. `read(wait > 0)` is for offline rendering only.
- Channel order is always bed, then objects. Keep an object at a stable index in `BlockInput::objects`.
- Read each bus slot once per block; a second read of the same range returns `Missing`.
- **DEE and dee_shim are the user's own programs.** Run them with an argument array, never a shell. Do not bundle, copy
  or modify them, and do not work around licence errors.
- Do not write "Created using Dolby equipment" or any other claim of Dolby origin into files, and do not use Dolby or
  Fiedler names or look in the UI. Take no code from other vendors' binaries. EAR Production Suite is GPLv3: reference only.
- Keep measured output of Dolby's renderer out of the repository (`tests/render/oracle.py` only prints it).
- Running `deew-macos` may rewrite the user's deew config. Avoid it.
- Do not install plugins or start a DAW unless asked. For REAPER use `-newinst -cfgfile <temp>/reaper.ini`, so the
  user's settings stay untouched.

- **Paths**: `utf8()` and `fromUtf8()` from `cuboid/Path.h`, or `toPath(File)` in plugins; never `path.string()` or a path
  made from `std::string` in `core/` and `plugins/`. On Windows those use the system's code page.
- The repository is public: no personal data, and no files made by Dolby's tools (keep a checksum instead).

## Facts that cost time to find

- DAMF audio is CAF, 24-bit little-endian. Files over 4 GB must be RF64: Dolby's tools reject the BW64 tag.
- Dolby's tools ignore long ramps (`rampLength`, `interpolationLength`), so the writers split them into small steps.
- `dbmd` segment 9 is left out on purpose; the tools reject it with a non-Dolby tool name, and accept the file without it.
- DAMF with binaural "mid" is refused by the tools; it is written as `undefined`.
- Dialnorm for DD+ is the manifest's `multichannel.integrated_loudness`. DD+ and AC-4 encoders cut `-o` at the first `:`.
- A signal to `dee_shim` does not reach DEE; cancel kills the process group.
- In 7.1.4, ceiling positions with |x| or |y| above 0.5 sound the same. That is the format's speaker layout, not a bug.
- JUCE's VST3 wrapper keeps one automation point per block; `SenderVst3.cpp` reads them all.
- JUCE adds `moduleinfo.json` after signing, so `plugins/CMakeLists.txt` signs the VST3s again.
- MSVC aligns to 8192 at most, so the bus layout differs on Windows (`kPage`).
- `*Win.cpp` holds the Windows half of the bus and of `runTool`; `tests/dee/fake_dee.cpp` stands in for DEE everywhere.
- REAPER take channel modes: 3..66 are channels 1..64, 131..194 are 65..128.
