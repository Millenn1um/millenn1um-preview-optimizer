# Installation — Windows x64

Supported test configuration: OBS Studio 33.0.3 on Windows x64. Other releases have not yet been validated.

1. Download the Windows ZIP from the v0.2.1 release page.
2. Exit OBS completely.
3. If updating, back up your existing `millenn1um-preview-optimizer.dll` outside the OBS plugin directory.
4. Extract the ZIP. Copy the included `obs-plugins` folder into your OBS Studio installation directory (normally `C:\Program Files\obs-studio\`). The DLL should end up at `obs-plugins\64bit\millenn1um-preview-optimizer.dll`. Do not keep duplicate copies in plugin directories.
5. Open OBS. Go to **Docks → Millenn1um Preview Optimizer**.
6. Set the preview FPS and resolution. A good starting point is 15 FPS at 640 × 360. Apply the resolution and select **Replace native preview**.
7. Use the **Switch to native preview** / **Switch to optimized preview** button below the preview to change modes. The settings dock can remain closed.

The plugin does not change stream or recording output settings. Exit Studio Mode before enabling the optimized preview. Test a local recording before going live.

## Uninstall / rollback

Close OBS, then remove only `millenn1um-preview-optimizer.dll` or replace it with your backed-up version. Restart OBS and select **Enable Preview** if the native preview is disabled. Your OBS scenes and output settings are not deleted.

The ZIP also contains GPL-licensed source and build instructions. No installer is needed.
