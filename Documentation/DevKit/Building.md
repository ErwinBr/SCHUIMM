# Building the DevKit

Use the [normal C++23 toolchain](../Architecture/Building.md) with CMake 3.25 or newer. The existing presets leave `SCHUIMM_BUILD_DEVKIT` off. Editor Core tests still run when tests are enabled. Engine-only configuration does not fetch or search for wxWidgets.

For a separate build, run these commands from the repository root in a developer shell. Use the x64 Visual Studio 2022 developer prompt on Windows, Apple Clang and Ninja on macOS, or GCC 14 and Ninja on Debian.

```sh
cmake -S . -B Build/kit -G Ninja -DCMAKE_BUILD_TYPE=Release -DSCHUIMM_BUILD_DEVKIT=ON
cmake --build Build/kit --target DevKit EditorTests
ctest --test-dir Build/kit -R '^EditorTests$' --output-on-failure
```

The DevKit target also builds the host compiler and generic development
player, including when the optional standalone tools are disabled. Keep
`Tools/schuimmc` and `Tools/DevelopmentPlayer` beside the actual DevKit
executable (both have `.exe` on Windows). On macOS this directory is
`DevKit.app/Contents/MacOS/Tools`. Move the entire bundle on macOS, or
the executable and its Tools folder together elsewhere. Discovery uses
`fs::executableDirectory()`. No source tree, PATH override or developer shell
is needed for [building games](Playtesting.md). The host OS still needs the
normal desktop libraries and a supported graphics driver.

Launch `Build/kit/bin/DevKit.exe`, `Build/kit/bin/DevKit.app` or `Build/kit/bin/DevKit`. With the existing multi-config presets, add `-DSCHUIMM_BUILD_DEVKIT=ON` at configure time and use the matching Release build preset and `bin/Release`. CI uses that variant. A DevKit-only configuration can turn off `SCHUIMM_BUILD_DEMO`, `SCHUIMM_BUILD_TOOLS` and `SCHUIMM_BUILD_TESTS` and build the `DevKit` target alone.

* Windows requires the desktop C++ workload and Windows SDK. The application manifest requests per-monitor DPI awareness.
* macOS retains the engine deployment target of 10.13. Appearance overrides require 10.14 or newer. Building with a deployment target does not establish that the DevKit has run on that OS.
* On Debian install `libgtk-3-dev`, `libgl-dev`, `libglx-dev`, `libglu1-mesa-dev`, `libopengl-dev` and `libx11-dev` alongside the normal build prerequisites. The display must provide X11 and GLX for the preview. Use `GDK_BACKEND=x11` with Xwayland on Wayland desktops. Native Wayland/EGL is outside this configuration.

## Dependency and licence

[wxWidgets 3.2.9](https://wxwidgets.org/news/2025/12/wxwidgets-3.2.9-released/) is a stable maintenance release. `Applications/DevKit/CMakeLists.txt` uses CMake FetchContent with the official source tarball and a SHA-256 pin. The first enabled configuration needs network access. The static wx libraries use the same toolchain as the application. The optional target enables wxStyledTextCtrl and links bundled Scintilla for JSON and SCHUIMM Script editing. WebView, media controls, SDL and EGL are disabled. The GTK build uses GLX. No global installation is needed.

For offline builds verify `wxWidgets-3.2.9.tar.bz2` against `fb90f9538bffd6a02edbf80037a0c14c2baf9f509feac8f76ab2a5e4321f112b`, unpack it and pass `-DFETCHCONTENT_SOURCE_DIR_WXWIDGETS=/absolute/path/to/unpacked/source`. This override bypasses CMake's archive verification. Use a clean build directory when changing the dependency.

Review the [wxWindows Library Licence 3.1](https://github.com/wxWidgets/wxWidgets/blob/v3.2.9/docs/licence.txt), including its binary distribution exception, before distributing the DevKit. Retain the applicable notices and check the separate terms of the bundled libraries and any changes to wx source. Game releases do not include wxWidgets.

## Assemble a distribution

Engine developers build the Release configuration of `RuntimePackage` on
each target with the same source tree. No wxWidgets is needed for this
step. Set CMAKE_OSX_ARCHITECTURES to x86_64 or arm64 in separate Mac build
trees. The output is `<build>/Runtimes/<target>` with a manifest, player and
notices. Use the supported release baselines in [Export](Export.md), including
Ubuntu 24.04 with GCC 14 for the Linux CI package. Check symbol requirements
with readelf if changing the toolchain. Do not mix packages from unrelated
builds. Keep binaries in ignored build directories.

Collect the four folders under one Packages directory. Configure each host
as above with `-DSCHUIMM_RUNTIMES=/absolute/path/to/Packages`. Build
`DevKitDistribution` in Release. The target checks all four source and
staged packages, then publishes `Distribution/Release/SCHUIMM` inside the
build tree. Move any existing distribution aside first. With tests enabled,
build ExportTests too and run `ctest -R ExportMatrix`. A developer build
may omit packages. It is then unsuitable for distribution.

Windows and Linux ship DevKit and its Tools, Runtimes, Documentation and
Licences directories together. On Mac these are under DevKit.app/Contents/MacOS.
Static wxWidgets and the project generators are built in. Retain the notices.
For Windows release configurations use
`-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded` for both player and host, plus
`-DwxBUILD_USE_STATIC_RUNTIME=ON` for the host, as in CI. Dynamic developer
builds need the matching Visual C++ x64 runtime installed.
The host needs its ordinary graphical desktop and graphics drivers. Linux
requires GTK 3, X11, GLX and the
matching C++ runtime. DevKit-macOS-x64 and DevKit-macOS-arm64 each ship
the matching host tools and all four targets. Intel CI builds run under
Rosetta on an Apple Silicon runner. The target floors of 10.13 and 11.0
describe the release players. The editor also needs compatible wxWidgets
and desktop services. Native Intel and oldest host OS testing remain separate. Verify platform signing requirements before sharing publicly.

The DevKit workflow builds and collects four target artifacts in a single
run, builds each native host, validates the assembled distribution, exports
the three test games and transfers Windows-generated examples to macOS and
Linux and a Linux-generated example to Windows. CI sets SCHUIMM_REVISION
to the checkout SHA across every job. For local builds, set this cache variable
consistently or leave it empty to compare the source and build recipe directly.
Packaging uses readelf on Linux and the MSVC linker import dump on Windows.
A dynamically linked Windows host can build DevKit for development. Complete
distribution assembly rejects VC runtime DLL imports in the host, compiler,
development player and Windows player package. Tar preserves host permissions during CI artifact
transport. It is not a game export option. No automatic public release occurs.
