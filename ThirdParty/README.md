# Third-party code

Vendored source code, built by [`CMakeLists.txt`](CMakeLists.txt) as static libraries (or, for
the header-only nlohmann/json, an interface target). Only the
files needed for the build are kept; nothing is downloaded or configured at build time. Upstream
files are unmodified except where noted.

| Library | Version | Used by | Licence | Source archive (SHA-256) |
|---|---|---|---|---|
| zlib | 1.3.2 | libpng | zlib licence ([`zlib/LICENSE`](zlib/LICENSE)) | [`zlib-1.3.2.tar.gz`](https://github.com/madler/zlib/releases/download/v1.3.2/zlib-1.3.2.tar.gz) (`bb329a0a2cd0274d05519d61c667c062e06990d72e125ee2dfa8de64f0119d16`, matches the digest published with the GitHub release) |
| libpng | 1.6.59 | `Source/Resource/Image/PngDecoder.cpp` | PNG Reference Library License v2 ([`libpng/LICENSE`](libpng/LICENSE)) | [`v1.6.59` tag archive](https://github.com/pnggroup/libpng/archive/refs/tags/v1.6.59.tar.gz) (`2540302a1844ad2b2b501977abecfa850f265f97b78f065a712ab4074a89f5b5`, computed on download; no digest is published for tag archives) |
| FreeType | 2.15.0 | `Source/Resource/Font/FontFace.cpp` | FreeType License (FTL, BSD-style with an attribution clause; FreeType is dual-licensed FTL/GPLv2 and SCHUIMM uses it under the FTL) ([`freetype/LICENSE.TXT`](freetype/LICENSE.TXT), [`freetype/FTL.TXT`](freetype/FTL.TXT)) | [`freetype-2.15.0.tar.xz`](https://download.savannah.gnu.org/releases/freetype/freetype-2.15.0.tar.xz) (`93cd47eb719c325107f2d3cf087d06299e944c3b48a40b55537302304dea1dd5`, computed on download; the `.sig` was downloaded but not verified because no GnuPG was available) |
| miniaudio | 0.11.26 | `Source/Audio/Miniaudio/MiniaudioAudioDevice.cpp` | public domain (Unlicense) or MIT No Attribution, at the user's choice ([`miniaudio/LICENSE`](miniaudio/LICENSE)) | [`miniaudio.h` at tag `0.11.26`](https://raw.githubusercontent.com/mackron/miniaudio/0.11.26/miniaudio.h) (`6b376c7fbb1352ba1e0e432ab66069b335ea9405e45cb6c30b97ef0f3c9c3e0e`) and `LICENSE` (`457f1b500e0adf6bc059edddfa78a2f62012e7c3bb43476c20e0bd23b25ba0eb`), computed on download |
| stb_vorbis | 1.22 (as shipped in miniaudio 0.11.26) | `Source/Resource/Audio/VorbisDecoder.cpp` | public domain (Unlicense) or MIT, at the user's choice ([`stb_vorbis/LICENSE`](stb_vorbis/LICENSE), the licence text at the end of `stb_vorbis.c`) | [`extras/stb_vorbis.c` at miniaudio tag `0.11.26`](https://raw.githubusercontent.com/mackron/miniaudio/0.11.26/extras/stb_vorbis.c) (`4c7cb2ff1f7011e9d67950446b7eb9ca044f2e464d76bfbb0b84dd2e23e65636`, computed on download) |
| nlohmann/json | 3.12.0 | `Source/Resource/Json/JsonDecoder.h` (used by the room, animation and actor loaders) | MIT ([`nlohmann/LICENSE.MIT`](nlohmann/LICENSE.MIT)) | [`json.hpp` from the v3.12.0 release](https://github.com/nlohmann/json/releases/download/v3.12.0/json.hpp) (`aaf127c04cb31c406e5b04a63f1ae89369fccde6d8fa7cdda1ed4f32dfc5de63`) and [`LICENSE.MIT` at tag `v3.12.0`](https://raw.githubusercontent.com/nlohmann/json/v3.12.0/LICENSE.MIT) (`46a65cffd1ea955132d95a8dd921640714a8d6b537d2e4e482d31145ae95b603`), computed on download |

Demo asset (not compiled; shipped with the EngineDemo and used by the font tests):

| Asset | Licence | Source (SHA-256) |
|---|---|---|
| Noto Sans Regular, hinted TTF (`Applications/EngineDemo/Assets/Fonts/NotoSans-Regular.ttf`) | SIL Open Font License 1.1 ([`OFL.txt`](../Applications/EngineDemo/Assets/Fonts/OFL.txt), shipped next to the font) | [`fonts/NotoSans/hinted/ttf/NotoSans-Regular.ttf`](https://raw.githubusercontent.com/notofonts/notofonts.github.io/main/fonts/NotoSans/hinted/ttf/NotoSans-Regular.ttf) from the Noto project's distribution repository (`478c558ea716033cd60c03438f628dfa75694dcf6b5f6d505a2f05fd2b4f3823`); `OFL.txt` from `notofonts/latin-greek-cyrillic` (`cee9892f9f0cc8fe882c9e9537ee6a89621d86ee7ceaf70b02e2b2b1c25c061a`) |

zlib, libpng, FreeType and miniaudio are plain C without platform requirements beyond the C
library; nlohmann/json is header-only C++ and uses only the standard library. They are
compiled for macOS 10.13 with availability errors enabled, so a newer system API would fail the
build. miniaudio's CoreAudio backend links CoreFoundation, CoreAudio and AudioToolbox directly.

## What was taken

* **zlib**: the compression and decompression sources (`adler32.c`, `compress.c`, `crc32.c`,
  `deflate.c`, `infback.c`, `inffast.c`, `inflate.c`, `inftrees.c`, `trees.c`, `uncompr.c`,
  `zutil.c`) and their headers. `gzguts.h` is included by `zutil.c`; the `gz*` file API itself is
  not built.
* **libpng**: the library sources (`png*.c` except `pngtest.c` and `example.c`) and headers.
  `pnglibconf.h` is upstream's `scripts/pnglibconf.h.prebuilt`, renamed (the default
  configuration, which includes the simplified `png_image` API).

* **FreeType**: `include/` (public and internal headers) and the `.c`/`.h` files of
  `src/base`, `src/truetype`, `src/cff`, `src/psaux`, `src/pshinter`, `src/sfnt`, `src/smooth`,
  `src/autofit` and `src/psnames`, plus `LICENSE.TXT` and `docs/FTL.TXT`. Only these are
  compiled: `ftbase`, `ftbbox`, `ftbitmap`, `ftdebug`, `ftglyph`, `ftinit`, `ftmm`, `ftstroke`
  (the stroker, for outlined text), `ftsystem`, and the `autofit`, `cff`, `psaux`, `pshinter`,
  `psnames`, `sfnt`, `smooth` and `truetype` modules.
  * `src/cff`, `src/psaux` and `src/pshinter` (OpenType fonts with CFF outlines) were added on
    2026-12-01 from the same `freetype-2.15.0.tar.xz` (its SHA-256 checked against the one
    above), unmodified.
  * Configuration is selected without editing upstream headers.
    `config/schuimm_ftmodule.h` (the module list) is passed as `FT_CONFIG_MODULES_H`, and
    `config/schuimm_ftoption.h` as `FT_CONFIG_OPTIONS_H`. The latter is a copy of
    `ftoption.h` with three changes marked `SCHUIMM`: zlib (gzip fonts) off, OT-SVG off, and
    `TT_CONFIG_OPTION_GPOS_KERNING` on. HarfBuzz, Brotli, bzip2 and libpng support stay off
    (upstream defaults).
  * **Local modification** of `src/sfnt/ttgpos.c`, marked `SCHUIMM`:
    * the basic GPOS kerning reader rejected the whole GPOS table when a lookup of the `kern`
      feature was not a pair adjustment (fonts such as Noto Sans also put contextual lookups
      there), which left those fonts without any kerning. Such lookups are now skipped;
    * the offset-collection pass skips them consistently, so the counted and collected subtables
      match.
    * Re-apply both changes when updating FreeType, or drop them if upstream changes the
      behaviour.
* **miniaudio**: `miniaudio.h` and `LICENSE`. `miniaudio.c` is ours: it defines
  `MINIAUDIO_IMPLEMENTATION` and includes the header. The configuration (`MA_NO_*` feature
  switches and the backend selection: WASAPI, DirectSound, CoreAudio, PulseAudio, ALSA, null) is
  a set of public compile definitions of the `schuimm_miniaudio` target.
* **stb_vorbis**: `stb_vorbis.c`, unmodified, compiled as the `schuimm_stb_vorbis` target with
  `STB_VORBIS_NO_STDIO` and `STB_VORBIS_NO_PUSHDATA_API` (public definitions, so the engine's
  header-only include sees the same API). `LICENSE` is the licence text copied from the end of
  the file. The engine decodes Ogg Vorbis from memory with it, fully or incrementally (streaming).
* **nlohmann/json**: the single-header amalgamation `json.hpp` (as
  `nlohmann/include/nlohmann/json.hpp`) and `LICENSE.MIT`. Configured by interface compile
  definitions of `schuimm_json`: `JSON_HAS_FILESYSTEM=0` and `JSON_HAS_EXPERIMENTAL_FILESYSTEM=0`
  (no `<filesystem>`, which macOS 10.13 lacks), `JSON_NO_IO=1` (no stream operators; the engine
  reads files itself) and `JSON_USE_IMPLICIT_CONVERSIONS=0` (every conversion is explicit, so a
  wrong JSON type cannot slip through a silent conversion).

## Build settings

* Compiled as C99 with the compiler's warnings off; the engine's `-Werror`/`/WX` flags are not
  applied to third-party code. With Clang the warnings are silenced with `-Wno-everything` and,
  on Apple platforms, `-Werror=unguarded-availability-new` is added (it would be silenced by
  `-w`), so third-party calls to APIs newer than macOS 10.13 fail the build.
* libpng's hardware filter optimisations (ARM NEON, Intel SSE, MIPS, PowerPC, LoongArch, RISC-V)
  are disabled with `PNG_*_OPT=0`: they need additional per-architecture sources, and decoding
  small game assets does not need them.
* Each library is linked privately by one engine library (libpng/zlib and FreeType by the
  resource layer, miniaudio by `schuimm_audio_miniaudio`, nlohmann/json by `schuimm_resource_json`, linked privately by `schuimm_animation` and `schuimm_room`):
  engine headers never include their headers. nlohmann/json is compiled as part of the engine's
  own C++23 code, so its include directory is a SYSTEM include (no engine warnings are reported
  for it) and the 10.13 availability check applies to it like to engine code.

## Updating

1. Download the new release archives and verify them (zlib publishes digests and signatures).
2. Replace the files listed above, keeping the licence files.
3. Update the versions and checksums in this file and in the comments in `CMakeLists.txt`.
4. Re-apply the marked local modifications (FreeType) and compare `schuimm_ftoption.h` with the
   new upstream `ftoption.h`.
5. Run the full test suite: `ImageDecoderTests` covers every PNG colour type, `FontFaceTests`
   covers loading, rasterisation and kerning, `AudioTests`/`AudioDeviceSmoke` cover playback, and
   `RoomTests` covers JSON parsing.
