# Zephyra Hub

Standalone desktop manager for Zephyra Engine. Apache-2.0. See [Native Hub 0.2 preview](#native-hub-02-preview) for the lightweight C++17 desktop build.

## Legacy Qt build

Build with `cmake -S . -B build -DHUB_LEGACY_QT=ON -DCMAKE_BUILD_TYPE=Release`, `cmake --build build -j4` and `ctest --test-dir build`. Install with `cmake --install build --prefix dist`. Supply the platform Qt runtime, plugins, TLS backend and libarchive. For a local test use **Open local catalog** and choose the generated index.json alongside its ZIP files. Only load catalogs from trusted sources. Catalogs authorize executable installation and the hash protects against archive corruption, not a compromised catalog.

A schema 1 catalog lists packages with unique id, host (linux-x64 or windows-x64), kind (engine, toolchain or hub), version, url, bytes, unpacked, sha256 and dependencies (IDs). Toolchains also specify target and engine. Archives contain the installation tree at their root. Online catalogs use the official Pages origin and official GitHub release URLs. No public binary feed is required for local testing.

Each major.minor line has its own slot. Patches replace that line and retain one previous installation. Close running editors first. Select compatible plugins before engine installation. Reinstall plugins after an engine replacement if omitted. Project folders are separate. Hub updates run from versioned folders and the original executable forwards to the activated version. Use **Update Hub** after loading a newer catalog.

## Verification

Run `build/package-tests /absolute/path/to/index.json` to install matching local packages in a temporary folder and export the demo for each installed target. Run `QT_QPA_PLATFORM=offscreen build/zephyra-hub --smoke` for a Linux startup check. Installation runs in a background worker. Cancelling an extraction discards staging files and leaves the active version intact.

## Library and assets

Choose **Library** for installed versions, project search and opening a project. **Launch editor** opens the project browser where new projects are created. Hub reads the editor's recent project list on focus and merges it with manually added projects. Place an optional `Thumbnail.png` in the project directory for its tile.

Select the project and matching engine, then open **Assets**. The catalog snapshot comes from the selected installation. **Refresh assets** queries the public asset catalog. **Install into project** downloads the selected archive. **Install local ZIP** uses the same checks offline. Packages must match the host and exact installed engine version, and the project must belong to that engine line. A legacy file without version metadata uses the selected engine. Dependency-bearing asset bundles are currently excluded. Close the project before installation and reopen it to refresh the editor index.

For Windows, install to a fresh directory and run `cmake -DPREFIX=C:/msys64/ucrt64 -DOUT=C:/path/to/dist -P WindowsBundle.cmake` using a dedicated MSYS2 environment with one Qt installation. Run the staged executable with `--smoke` outside the development PATH. Keep the notices with local test packages.

## Native Hub 0.2 preview

Use the native C++17 build for current local tests. It uses Dear ImGui and
Zephyra's platform and HTTPS implementations. The earlier Qt build remains
available for comparison. Native Windows packages require no Qt, libarchive
or MinGW runtime DLLs. Linux uses system X11, OpenGL, libcurl and libcrypto 3.
Both require a working desktop OpenGL 3.3 driver.

The native Windows executable embeds the UTF-8 application manifest. Startup
from a Russian/Japanese installation path with a separate Unicode settings
directory passed under Wine. Native Windows hardware validation remains open.

Build the matching Zephyra Engine targets `zephyra` and `imgui` first, then run

```sh
cmake -S . -B native-build -DENGINE=/absolute/Zephyra-Engine -DSDK=/absolute/Zephyra-Engine/build -DCMAKE_BUILD_TYPE=Release
cmake --build native-build -j3
cmake --install native-build --prefix dist
```

Use the same compiler and architecture for both builds. For MinGW use the
POSIX thread variant. Choose **Browse** to select the local index, then
**Open local catalog** in Engines & Plugins. Only open trusted indexes.
Select optional toolchains before installing. In Updates, module packages
require a matching modular engine. Close any running editor or game before
updating. Hub checks both launchers after a module swap and restores the old
file if either check fails. Roll back swaps in the previous file.

Use `--smoke` for a short window test. With a trusted local catalog,
`--check-packages /absolute/path/index.json` installs compatible packages
in a temporary directory and runs the module checks. The native interface
and its translations are still under development. Online engine packages
depend on the availability of an official feed.

Native Hub checks the numeric module catalog field `abi` against the installed
engine's `modules.abi` before downloading a replacement. Legacy entries default
to ABI 1. Install the full engine package when changing ABI (the current contract uses Windows ABI 3 and Linux ABI 2).

The root build defaults to the native frontend. Pass
`-DHUB_TEST_CATALOG=/absolute/path/to/index.json` at configure time to
include the trusted local installation test alongside the window smoke
test. Run `ctest --test-dir native-build --output-on-failure` with a
working OpenGL display. The legacy Qt workflow uses `-DHUB_LEGACY_QT=ON`.

### Offline recovery

Hub serializes library updates with an OS lock. The lock releases when
the process exits. On startup Hub recovers interrupted directory swaps,
restores the last verified module and preserves an unverified replacement
under the .unverified suffix. Automatic staging cleanup applies only to
directories marked by the installer. An older unmarked lock needs manual
inspection with every Hub instance closed.

Use **Roll back** on an engine or an installed toolchain with a compatible
backup. Module rollback remains in Updates. An updated Hub becomes active
after it presents its first frame. Run `zephyra-hub --test-recovery` for
isolated filesystem tests without starting the UI.

For module update validation, run `--test-module-updates <engine-folder>
<compatible-player-library> <incompatible-layout-library>` with trusted local
fixtures. This installs a different ABI-compatible player module, checks both
launchers, compares unaffected binaries byte-for-byte and verifies rollback of
an incompatible candidate. Optional CMake `HUB_TEST_ENGINE`, `HUB_TEST_UPDATE`
and `HUB_TEST_BAD_LAYOUT` paths enable the same check in CTest.

## Test-only 5.4 / 5.6 packages

Development archives are published as **TEST ONLY prereleases**, never stable
releases. The engine repository's test build includes an offline bundle containing
Linux/Windows engine and Hub ZIPs plus a local `index.json`. Extract the bundle,
start the Hub for your OS, choose **Open local catalog** and select that index.
Install the engine into its own version directory; keep the Hub and engine apart.
Public downloads: [engine test builds](https://github.com/VLPLAY-Games/Zephyra-Engine/releases)
and [Hub test builds](https://github.com/VLPLAY-Games/zephyra-hub/releases).
Physical Windows validation remains separate from Wine tests.

## Online catalog (0.2.2)

Refresh Online discovers published engine releases containing `index.json`,
including clearly labelled TEST ONLY prereleases. It resolves relative catalog
ZIP names against that release's uploaded assets and rejects missing assets,
size mismatches and untrusted origins. The raw repository snapshot and GitHub Pages are fallbacks when the
public GitHub API is unavailable or rate-limited. A failed refresh preserves the
previous catalog and reports the failing endpoint. The release catalog includes
prebuilt export plugins for both desktop hosts and Switch; AOT compiler kits
remain a separate optional installation.


## Desktop UX in 0.3.0

Choose an installation library in Engines & Plugins; its path is displayed before download and earlier locations remain discoverable. Launching the editor minimizes Hub to the taskbar without terminating it. Online engine/asset catalogs refresh at startup; Update Hub is offered only for a newer version. Native file/folder dialogs are preferred, with an internal fallback.

Windows native AOT is an optional `aot-windows-native` package, separate from prebuilt cross exporters. Install it for the selected engine, then enable C11 AOT in Build Game for Windows (native). Matching Release/Debug and Mixed/2D/3D players are supported. The desktop module ABI is Linux 10 / MinGW Windows 11 in this test checkpoint; install complete matching engine packages.

Automated checks cover launch arguments (including no project), Unicode installation paths, persisted discovery across locations, online catalog validation, recovery and package installation. All distributed development builds remain TEST ONLY prereleases.

Interface translations now use the matching engine SDK built-in catalog (English, Russian and Japanese). Rebuild the engine SDK before rebuilding this Hub revision. Native package lifecycle and recovery tests cover patch updates, parallel minor lines, rollback, cancellation/retry and nested AOT kit recovery; Windows metadata replacement uses atomic replacement of existing files.

The current catalog has 1,399 built-in English/Russian/Japanese rows. Language selection persists across application restarts; captions retain stable widget identities when switching languages. Package diagnostics translate at display time while filenames and external diagnostic details remain unchanged. `--smoke-interface` runs the shared bundled-font and composition/commit fixture; physical OS IME checks remain part of platform acceptance.
