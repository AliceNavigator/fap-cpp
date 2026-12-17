# Third-Party Libraries

Everything under `src/` is an unmodified upstream release tarball, extracted in
place. Nothing in this directory is prebuilt: `build.bat` compiles all of it
from source into `build/deps` on first use, using `CMakeLists.txt` here.

| Library | Version | Licence | Archives | Upstream |
| --- | --- | --- | --- | --- |
| libsndfile | 1.2.2 | LGPL-2.1 | `libsndfile.a` | https://github.com/libsndfile/libsndfile/releases/tag/1.2.2 |
| FLAC | 1.5.0 | BSD-3-Clause | `libFLAC.a` | https://github.com/xiph/flac/releases/tag/1.5.0 |
| libogg | 1.3.6 | BSD-3-Clause | `libogg.a` | https://github.com/xiph/ogg/releases/tag/v1.3.6 |
| libvorbis | 1.3.7 | BSD-3-Clause | `libvorbis.a`, `libvorbisenc.a` | https://github.com/xiph/vorbis/releases/tag/v1.3.7 |
| libopus | 1.5.2 | BSD-3-Clause | `libopus.a` | https://github.com/xiph/opus/releases/tag/v1.5.2 |
| mpg123 | 1.33.7 | LGPL-2.1 | `libmpg123.a` | https://www.mpg123.de/ |
| LAME | 3.100 | LGPL-2.0 | `libmp3lame.a` | https://lame.sourceforge.io/ |

Tarball checksums, as downloaded:

```
3799ca9924d3125038880367bf1468e53a1b7e3686a934f098b7e1d286cdb80e  libsndfile-1.2.2.tar.xz
f2c1c76592a82ffff8413ba3c4a1299b6c7ab06c734dee03fd88630485c2b920  flac-1.5.0.tar.xz
5c8253428e181840cd20d41f3ca16557a9cc04bad4a3d04cce84808677fa1061  libogg-1.3.6.tar.xz
b33cc4934322bcbf6efcbacf49e3ca01aadbea4114ec9589d1b1e9d20f72954b  libvorbis-1.3.7.tar.xz
65c1d2f78b9f2fb20082c38cbe47c951ad5839345876e46941612ee87f9a7ce1  opus-1.5.2.tar.gz
31d0e35a4ca567ec9b5ebda6c3062bb4435d6d3eacd6ef0d95cadd7854dc03ee  mpg123-1.33.7.tar.bz2
ddfe36cab873794038ae2c1210557ad34857a4b6bdc515785d1da9e175b1da1e  lame-3.100.tar.gz
```

## Licence texts

`licenses/` holds a copy of each library's licence text, taken verbatim from the
corresponding `src/` tree. The authoritative copy always lives next to the
sources (`src/*/COPYING`, `src/flac-1.5.0/COPYING.Xiph`); `licenses/` exists so
the set can be read without walking seven source trees.

The slicing algorithm is the exception: it is a reimplementation of
[openvpi/audio-slicer](https://github.com/openvpi/audio-slicer) (MIT), whose
notice is `licenses/openvpi-audio-slicer-MIT.txt`.

## Building

`third_party/CMakeLists.txt` is a superbuild: each library is an
`ExternalProject_Add` configured and built in its own tree under
`build/deps-build`, then installed into `build/deps`. Only C sources are
compiled, always with `-O3 -march=x86-64-v3`, so the libraries match the
instruction set the rest of the project targets.

Three things are worth knowing if you touch this:

- **CMake 4.x rejects old policy minimums.** libogg, libvorbis and libsndfile
  declare `cmake_minimum_required` below 3.5, so every sub-build is configured
  with `-DCMAKE_POLICY_VERSION_MINIMUM=3.5`.
- **FLAC is built static.** Its headers mark the API `dllimport` by default,
  which cannot resolve against a static archive, so libsndfile is compiled with
  `-DFLAC__NO_DLL`.
- **LAME has no CMake build of its own.** `cmake/lame/` compiles the archive
  from the upstream sources listed in `libmp3lame/Makefile.am`, using the
  hand-written `config.h` next to it in place of the one `configure` would
  generate. mpg123 likewise has no top-level CMakeLists; its maintained one
  lives in `src/mpg123-1.33.7/ports/cmake`.

`build.bat` points `PKG_CONFIG_LIBDIR` at `build/deps/lib/pkgconfig` so the
configure steps cannot silently pick up a system-wide copy of the same library.

## Relinking against modified LGPL libraries

libsndfile, mpg123 and LAME are LGPL, and `fap.exe` links them statically. The
LGPL allows that as long as recipients can rebuild the binary against a modified
version of those libraries. That is what this directory provides: complete
sources, unmodified, plus the build scripts that turn them into the archives
linked into `fap.exe`.

To exercise it, edit anything under `src/`, delete `build/deps`, and run
`build.bat`. The resulting `bin/fap.exe` uses your modified library. No object
files are withheld and no other step is required.
