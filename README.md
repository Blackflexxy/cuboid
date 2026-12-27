# Cuboid (working name)

Object-audio composer for DAWs. Objects can sit anywhere in the room cube: the corner (-1, -1) really is the corner,
not the nearest point on a sphere.

- **Cuboid Sender** (VST3, AU) goes on a track. Position, size and gain, all automatable; a stereo track becomes two
  objects. It can also feed a bed channel.
- **Cuboid Composer** (VST3, AU, Standalone) goes on the master. It shows and monitors every source (binaural to
  9.1.6), records the master, encodes it, and imports existing masters into REAPER.

| | Formats |
|---|---|
| Master, read and write | DAMF (`.atmos` + `.atmos.metadata` + `.atmos.audio`), ADM BWF (`.wav`) |
| Encode, with your own DEE 6.7 | DD+ (`.ec3`, `.eb3`), TrueHD (`.thd`) and AC-4 (`.ac4`), with Atmos |
| Import into a DAW | REAPER 7: from Composer, or as an `.rpp` file |

This is an independent project, not affiliated with or endorsed by Dolby. No Dolby software is included.

## Build

macOS on Apple silicon, with CMake 3.24+, Ninja and the Command Line Tools. Xcode is not needed.

    ./scripts/bootstrap.sh        # fetches JUCE and Catch2 into external/
    cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build build
    ctest --test-dir build

Plugins land in `build/plugins/*_artefacts/Release/` and are not installed automatically. To install the VST3s:

    mkdir -p ~/Library/Audio/Plug-Ins/VST3
    cp -R build/plugins/*_artefacts/Release/VST3/*.vst3 ~/Library/Audio/Plug-Ins/VST3/

## Use

1. Put Cuboid Composer on the master and Cuboid Sender on each track. Both must have the same **Session** name.
2. Place objects in Sender. Its track output is muted by default, because Composer plays the sound.
   Sender takes the signal before the track fader, so use Sender's gain.
3. In Composer choose a file and formats, press **Arm**, and render or play the project at 48 kHz.
   Masters can also be 96 kHz, but encoding needs 48.

If Composer stays silent, turn on **Lookahead**: some hosts run the master before the tracks.
`Arm Export` is also a plugin parameter, so a script can arm a take before rendering.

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

- DEE is looked up in `$CUBOID_DEE_DIR`, then `~/Library/Application Support/deew/dee`; `dee_shim` in
  `$CUBOID_DEE_SHIM`, then beside or above DEE.
- `dee_shim` is needed for 7.1 and Blu-ray DD+, TrueHD with DRC none, and object metadata as authored.
- Loudness is measured once for all formats. DEE cannot read Atmos input from a pipe, so it reads the master file twice.
- Defaults follow deew, with DRC none. DD+ and AC-4 lose their first 5.3 and 42.7 ms to stay in sync;
  `--keep-codec-delay` turns that off.
- TrueHD needs about 9 GB of temporary space per hour next to the output.

## Known limits

- Tested in REAPER 7.86 only: `.rpp` import, offline render and export. The import button, live playback, the AU
  versions and other DAWs have not been tried. There is no Windows version.
- Monitoring is not Dolby's renderer: size is approximate, snap always takes the nearest speaker, binaural is our own.
- Objects are moved in Sender; Composer's view is read-only.
- DAMF cannot store object names or binaural "mid". Our ADM reads as 24 fps in Dolby's tools (timing is not affected).
- An export can run up to one render block past the end of the project.

## Licence

No licence has been chosen for this code yet. JUCE is AGPLv3 or commercial, which applies to any plugin you distribute.
