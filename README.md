# fap-cpp

A C++ rewrite of [fish-audio-preprocess](https://github.com/fishaudio/audio-preprocess),
trimmed down to the four commands that matter for [Navigator-Audio-Toolkit](https://github.com/AliceNavigator/Navigator-Audio-Toolkit).

The commands behave like the Python originals,
byte-identical output files for `loudness-norm` and `slice-audio-v2`.

**Note**: when `loudness-norm` triggers the peak ceiling, the original fap clips directly; 
this version adds a hard limiter to avoid direct clipping, applied only to the overloaded portions. 
If no overload occurs, the output remains byte-identical.

## Commands

| Command | What it does |
| --- | --- |
| `length <INPUT_DIR>` | total / average / max / min duration and average sample rate |
| `frequency <INPUT_DIR>` | Praat `To Pitch (ac)` pitch detection plus a note histogram (`.wav` only) |
| `loudness-norm <INPUT_DIR> <OUTPUT_DIR>` | ITU-R BS.1770-4 loudness normalisation + peak ceiling, 16-bit PCM output |
| `slice-audio-v2 <INPUT_DIR> <OUTPUT_DIR>` | OpenVPI style silence slicing, 16-bit PCM output |

```
fap.exe --help          # getting started
```

## Requirements

- Windows x86-64 with AVX2 (the build targets `-march=x86-64-v3`)
- MSYS2 UCRT64 with the packages below
- If the toolchains live elsewhere, set `CXX`, `CLANGXX`, `CMAKE`, `NINJA`,
  `PKGCONFIG` and `LLVM_PROFDATA`.

MSYS2 packages:

| Package | Needed for |
| --- | --- |
| `mingw-w64-ucrt-x86_64-gcc` | everything |
| `mingw-w64-ucrt-x86_64-cmake` | third-party libraries |
| `mingw-w64-ucrt-x86_64-ninja` | third-party libraries |
| `mingw-w64-ucrt-x86_64-pkgconf` | third-party libraries |
| `mingw-w64-ucrt-x86_64-clang` | `/clang`, `/pgo` |
| `mingw-w64-ucrt-x86_64-llvm-tools` | `/pgo` |

Verified with GCC 16.2.0, clang 23.1.5 and CMake 4.5.0.

## Building

```bat
build.bat            rem no PGO (default)
build.bat /pgo       rem profile-guided, needs pgo\ - see below
```

Output is `bin\fap.exe`. The first build also compiles every third-party
library from the sources in `third_party\src\`, which takes a few minutes;
`build\deps` caches the result, so later builds skip straight to the fap
sources. Delete `build\deps` to rebuild the libraries.

By default GCC compiles everything and does the final LTO link, so a single
toolchain is enough. `/clang` additionally compiles `slicer.cpp` with clang++
(about 4% faster `slice-audio-v2`); mixing the two compilers makes the linker
print a few "duplicate section" warnings, which are harmless.

The prebuilt release binaries are built with `/clang /pgo`.

### Third-party libraries

libsndfile and the codec libraries it needs (FLAC, Ogg Vorbis, Opus, mpg123,
LAME) are vendored as complete upstream sources and compiled from scratch on
every build machine — no prebuilt archive is checked in. Versions, licences and
checksums are in [third_party/README.md](third_party/README.md), along with the
notes on how each one is configured.

### Profile-guided optimisation

The release binaries are built with PGO, which is worth roughly 3-7% on
`frequency` and about 1% on the other commands.

To build with PGO in your own checkout:

```bat
rem 1. put audio under train_data\ :
rem    set-a\  a few hundred short clips (5-20 s)
rem    set-b\  a few hundred short clips (5-20 s)
rem    set-c\  a handful of multi-minute files
rem 2. train (~5 min: instrumented build, runs the workload, merges profiles)
train.bat
rem 3. build with the freshly generated profile
build.bat /pgo
```

A bit over an hour of audio is enough; the workload mix matters more than the total size.

## Verifying a build

```bat
verify.bat -Reference <another fap.exe> -Data <audio dir>
```

Compares the two binaries on the given audio: note histogram for `frequency`,
log output for `length`, file hashes for `loudness-norm` and `slice-audio-v2`,
and the `--help` text of every command.

## Licence

Apache License 2.0, see [LICENSE](LICENSE). This is a derivative work of
fish-audio-preprocess, which is licensed under Apache-2.0: the original
copyright notice and licence are retained, and [NOTICE](NOTICE) records the
changes.

The slicing algorithm derives from [openvpi/audio-slicer](https://github.com/openvpi/audio-slicer)
(MIT); its notice is reproduced in `third_party/licenses/openvpi-audio-slicer-MIT.txt`.

The libraries under `third_party/` keep their own licences: libsndfile, mpg123
and LAME are LGPL, FLAC / Vorbis / Opus are BSD-3-Clause. Their sources ship
with the project and `build.bat` rebuilds them, so a binary linked statically
against the LGPL libraries can always be relinked against a modified copy — see
[third_party/README.md](third_party/README.md).

## Acknowledgements

- [fish-audio-preprocess](https://github.com/fishaudio/audio-preprocess) - the
  original Python tool this project is rewritten from
- [Praat](https://www.fon.hum.uva.nl/praat/) (Paul Boersma) - the `To Pitch (ac)`
  algorithm that `frequency` implements
- [praat-parselmouth](https://github.com/YannickJadoul/Parselmouth) - the Python
  binding used by the original
- [openvpi/audio-slicer](https://github.com/openvpi/audio-slicer) - the slicing
  algorithm that `slice-audio-v2` follows
- [pyloudnorm](https://github.com/csteinmetz1/pyloudnorm) - the BS.1770-4 meter
  used by the original
- [libsndfile](https://libsndfile.github.io/libsndfile/) and the codec libraries
  under `third_party/`
