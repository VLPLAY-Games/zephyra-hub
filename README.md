# Zephyra Hub

Standalone desktop manager for Zephyra Engine. Apache-2.0. C++17, Qt Widgets and Network (Qt 5.15 or Qt 6), libarchive.

Build with `cmake -S . -B build -DCMAKE_BUILD_TYPE=Release`, `cmake --build build -j4` and `ctest --test-dir build`. Install with `cmake --install build --prefix dist`. Supply the platform Qt runtime, plugins, TLS backend and libarchive. For a local test use **Open local catalog** and choose the generated index.json alongside its ZIP files. Only load catalogs from trusted sources. Catalogs authorize executable installation and the hash protects against archive corruption, not a compromised catalog.

A schema 1 catalog lists packages with unique id, host (linux-x64 or windows-x64), kind (engine, toolchain or hub), version, url, bytes, unpacked, sha256 and dependencies (IDs). Toolchains also specify target and engine. Archives contain the installation tree at their root. Online catalogs use the official Pages origin and official GitHub release URLs. No public binary feed is required for local testing.

Each major.minor line has its own slot. Patches replace that line and retain one previous installation. Close running editors first. Select compatible plugins before engine installation. Reinstall plugins after an engine replacement if omitted. Project folders are separate. Hub updates run from versioned folders and the original executable forwards to the activated version. Use **Update Hub** after loading a newer catalog.

## Verification

Run `build/package-tests /absolute/path/to/index.json` to install matching local packages in a temporary folder and export the demo for each installed target. Run `QT_QPA_PLATFORM=offscreen build/zephyra-hub --smoke` for a Linux startup check. Installation runs in a background worker. Cancelling an extraction discards staging files and leaves the active version intact.
