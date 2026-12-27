# Cuboid (working name)

Object-audio composer for DAWs. Objects can sit anywhere in the room cube: the corner (-1, -1) really is the corner,
not the nearest point on a sphere.

- **Cuboid Sender** (VST3; AU on macOS) goes on a track. Position, size and gain, all automatable; a stereo track becomes two
  objects. It can also feed a bed channel.
- **Cuboid Composer** (VST3, Standalone; AU on macOS) goes on the master. It shows and monitors every source (binaural to
  9.1.6), records the master, encodes it, and imports existing masters into REAPER.

| | Formats |
|---|---|
| Master, read and write | DAMF (`.atmos` + `.atmos.metadata` + `.atmos.audio`), ADM BWF (`.wav`) |
| Encode, with your own DEE 6.7 | DD+ (`.ec3`, `.eb3`), TrueHD (`.thd`) and AC-4 (`.ac4`), with Atmos |
| Import into a DAW | REAPER 7: from Composer, or as an `.rpp` file |

This is an independent project, not affiliated with or endorsed by Dolby. No Dolby software is included.

## Build

CMake 3.24+ and a C++20 compiler: Command Line Tools on macOS 11+, GCC 11+ on Linux x86_64, Visual Studio 2022 on
Windows x86_64. Linux packages are listed in `.github/workflows/build.yml`. On Windows run this in Git Bash and leave out
`-G Ninja`; builds then need `--config Release`, and ctest `-C Release`.

    ./scripts/bootstrap.sh        # fetches JUCE and Catch2 into external/
    cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build build
    ctest --test-dir build

Plugins land in `build/plugins/*_artefacts/Release/` and are not installed automatically. `-DCUBOID_UNIVERSAL=ON` builds for
both Mac processors, and `./scripts/package.sh build <name>` makes an archive.

GitHub Actions builds and tests Linux and Windows on every push, and macOS too when started by hand or for a tag `v*`,
which also makes a release with all three archives.

## Install

| | VST3 folder |
|---|---|
| macOS | `~/Library/Audio/Plug-Ins/VST3` (AU: `~/Library/Audio/Plug-Ins/Components`) |
| Windows | `C:\Program Files\Common Files\VST3` |
| Linux | `~/.vst3` |

The Mac builds are not notarised. After downloading one run `xattr -dr com.apple.quarantine <file>` on each plugin.

## Use

1. Put Cuboid Composer on the master and Cuboid Sender on each track. Both must have the same **Session** name.
2. Place objects in Sender. Its track output is muted by default, because Composer plays the sound.
   Sender takes the signal before the track fader, so use Sender's gain.
3. In Composer choose a file and formats, press **Arm**, and render or play the project at 48 kHz.
   Masters can also be 96 kHz, but encoding needs 48.

If Composer stays silent, turn on **Lookahead**: some hosts run the master before the tracks.
`Arm Export` is also a plugin parameter, so a script can arm a take before rendering.

**Standalone** is the Composer as a program of its own: it plays what the Senders in a DAW on the same computer send to its
session. It has no transport, so masters are exported from the plugin.

**Import:** in REAPER, Composer > *Import master...* makes one track per object with position automation, or, with
*voices*, one track per continuous sound. The audio is referenced, not copied.

## Command line

`build/cli/cuboid` without arguments lists all commands, and `cuboid encode` all encoding options.

    cuboid test-master out.atmos                    # visits every corner
    cuboid convert in.atmos out.wav                 # DAMF <-> ADM BWF
    cuboid info in.wav
    cuboid import in.atmos out.rpp [--voices]
    cuboid measure in.atmos
    cuboid encode in.atmos out.ec3 out.thd --drc none
    cuboid compare a.atmos b.atmos

## Encoding

- DEE is looked up in `$CUBOID_DEE_DIR`, then `deew/dee` in `~/Library/Application Support`, `%LOCALAPPDATA%` or `~/.config`; `dee_shim` in
  `$CUBOID_DEE_SHIM`, then beside or above DEE.
- `dee_shim` is needed for 7.1 and Blu-ray DD+, TrueHD with DRC none, and object metadata as authored.
- Loudness is measured once for all formats. DEE cannot read Atmos input from a pipe, so it reads the master file twice.
- Defaults follow deew, with DRC none. DD+ and AC-4 lose their first 5.3 and 42.7 ms to stay in sync;
  `--keep-codec-delay` turns that off.
- TrueHD needs about 9 GB of temporary space per hour next to the output.

## Known limits

- Tested in REAPER 7.86 only: `.rpp` import, offline render and export. The import button, live playback, the AU
  versions and other DAWs have not been tried. On Linux only the automated tests have run, with a stand-in for DEE:
  no DAW and no real DEE yet. The Windows version compiles, but its tests have not run, so treat it as untested.
- Monitoring is not Dolby's renderer: size is approximate, snap always takes the nearest speaker, binaural is our own.
- Objects are moved in Sender; Composer's view is read-only.
- DAMF cannot store object names or binaural "mid". Our ADM reads as 24 fps in Dolby's tools (timing is not affected).
- An export can run up to one render block past the end of the project.

## Licence

No licence has been chosen for this code yet. JUCE is AGPLv3 or commercial, which applies to any plugin you distribute.
