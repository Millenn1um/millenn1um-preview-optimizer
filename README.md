# Millenn1um Preview Optimizer

A performance improvement plugin for OBS Studio on Windows. Millenn1um Preview Optimizer reduces preview-rendering workload by replacing the central live preview with an adjustable, frame-limited GPU-only Program preview, without lowering your streaming or recording resolution or frame rate.

**Current release:** v0.2.1 (public preview) · Windows x64

[Download the Windows ZIP](https://github.com/Millenn1um/millenn1um-preview-optimizer/releases/tag/v0.2.1) · [Installation](INSTALL.md) · [Report an issue](https://github.com/Millenn1um/millenn1um-preview-optimizer/issues)

## Features

- Select a preview frame rate from 1 to 60 FPS.
- Set an independent preview resolution, with presets and custom dimensions (160–2560 × 90–1440).
- Toggle between the optimized preview and the original editable preview with one button below the canvas.
- Close the settings dock without stopping the optimized preview.
- Preserve your preferred preview mode and settings across sessions, if enabled.
- No changes to the stream or recording output configuration.

## Quick start

1. Close OBS Studio.
2. Extract the release ZIP and copy the included `obs-plugins` folder into your OBS Studio installation directory.
3. Launch OBS and open **Docks → Millenn1um Preview Optimizer**.
4. Choose 15 FPS and 640 × 360 as a starting point, click **Apply resolution**, then **Replace native preview**.
5. Use the button below the preview to switch back to native preview when editing sources.

See [INSTALL.md](INSTALL.md) for detailed installation and rollback instructions. Bulgarian instructions: [INSTALL-BG.md](INSTALL-BG.md).

## Compatibility and performance

- Windows x64 only. The maintainer has tested the integrated preview and its toggle on OBS Studio 33.0.3. Other versions and hardware are not yet independently validated.
- The optimized preview shows Program output, not the interactive source editor. Switch to native mode to move or resize sources.
- Studio Mode is not supported by the optimized preview. The plugin restores or retains native mode instead.
- The plugin reduces the preview display workload, not scene rendering, browser-source processing, encoding, or other OBS overhead. The amount of in-game FPS improvement varies with the scene, hardware and workload.
- Integration relies on internal Qt widget names; OBS UI changes may require an update. If the expected layout cannot be found, the plugin falls back to native preview.

This is an early public release. Test it with a local recording before using it on a live stream.

## Build from source

Run the manual **Build Preview Optimizer (Windows x64)** workflow, or run `./build-windows.ps1` on Windows with Git, CMake 3.30.5+, Visual Studio 2022 C++ and Windows SDK 10.0.22621. The build uses a pinned revision of the official OBS plugin template (SDK 31.1.1); it builds a plugin DLL without installing it. Source code is included in the release ZIP and in the matching Git tag.

The cadence and aspect-ratio unit tests are in `tests/preview_core_test.cpp`. Windows runtime and wider compatibility testing are still ongoing.

## License and development

GPL-2.0-or-later. See [LICENSE](LICENSE).

This independent community plugin is not affiliated with or endorsed by the OBS Project. It was designed, iterated and tested by Millenn1um with substantial AI-assisted code generation and documentation. It is not listed in the OBS Project's official plugin directory.

Please report reproducible bugs with your OBS version, GPU, steps to reproduce, and a relevant log excerpt (remove any private information before sharing).
