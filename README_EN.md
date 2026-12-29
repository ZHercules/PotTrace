<p align="center">
  <img src="docs/assets/pottrace-logo.png" alt="PotTrace logo" width="192" height="192">
</p>

# PotTrace

[简体中文](README.md) · **English**

PotTrace tracks local video playback in **PotPlayer and mpv on Windows 11 x64**. See how often you open each movie, how long you watch and which scenes you replay. Each player keeps its own local history. Studio adds real-time face and body effects in the video window.

**[Download the v0.4.2 pre-release and checksums](https://github.com/ZHercules/PotTrace/releases/tag/v0.4.2)** · [Choose a package](#choose-a-package) · [PotPlayer setup](#potplayer-setup) · [mpv setup](#mpv-setup) · [Compatibility](#compatibility) · [Studio](#studio) · [How tracking works](#how-tracking-works) · [Troubleshooting](#troubleshooting) · [❤️ Support PotTrace](#support-pottrace) · [Build and test](#build-and-test)

> **Update directly from v0.3.3, v0.3.4, v0.4.0 or v0.4.1. A successful upgrade to v0.4.2 is irreversible.** Back up the database and exit the player, panel and tray app. Choose [Update or a full installer](#updating-an-existing-installation) for the same player, Windows build, components and Lite / Full edition.

> The update preserves history and settings. Privacy protection is off by default. You can choose what to record and which entries guests can see. Keep your offline recovery code in a separate safe place. [Maintenance](docs/maintenance.md) · [v0.4.0 upgrade tests](docs/v0.4.0-upgrade-validation.md)

### Changes in v0.4.2

- **Layered makeup.** Open Beauty → Portrait → Makeup in Studio. Set lipstick, foundation, blush, eye shadow, highlight and contour independently. Lipstick offers five application styles and ten finishes. Save one look locally or switch to classic makeup. [Controls and test results in Chinese](docs/studio-makeup-validation.md)
- **Face and body.** Combine face and body effects. Tracking now handles more head turns, brief occlusions and partially visible bodies. Changes to jaw, shoulder and limb contours help limit distortion. Nose shading fades before the tip, and fine hair crossing the lips keeps its color. [Effect tests in Chinese](docs/studio-effects-60.md)
- **Playback.** Studio caches tracking results separately from rendered frames. On compatible PotPlayer D3D11 playback, pre-rendering targets four seconds of tracking and two seconds of finished frames. Slider changes can reuse tracking. Actual buffering depends on frame size, load and available memory. mpv uses its own queue. [Buffering and limitations in Chinese](docs/studio-installed-prerender.md)

**Privacy password and recovery code**　Privacy passwords require 15 to 128 characters. The wizard distinguishes invalid length, empty fields and mismatched passwords. Use **Copy recovery code** to copy the complete code. During first-time setup the code remains visible when switching apps. During a reset, switching away after copying hides the wizard. Return and re-enter the new password within 60 seconds. [Privacy guide (Chinese)](docs/privacy-playback-development.md#首次设置与重设密码)

**More features**　Search individual sessions and organize them in batches with favorites, tags and lists. Studio includes a [body mesh](docs/studio-body-grid.md) and improves [pre-rendering and frame buffering](docs/studio-installed-prerender.md), [playback speed changes and body contours](docs/potplayer-speed-and-contours.md).

## Language

All packages include English and Simplified Chinese interfaces.

- Open **语言 / Language** in the history window. Choose **English**, **简体中文** or **System**. By default, Chinese Windows display languages select Simplified Chinese. Other languages select English.
- The history window and tray menu switch immediately. An open Studio panel picks up the same preference automatically. PotTrace saves the choice in `settings.json`. Movie titles, paths and history stay intact.
- For **PotPlayer**, start setup with **Install.cmd** for English or **快速安装.cmd** for Chinese. The selector at the top right of the component manager changes the setup language independently.

| English launcher | Chinese launcher | Purpose |
| --- | --- | --- |
| `Install.cmd` | `快速安装.cmd` | Install or upgrade |
| `Manage.cmd` | `组件管理.cmd` | Change or repair components |
| `Check.cmd` | `兼容性检测.cmd` | Run read-only compatibility checks |
| `Uninstall.cmd` | `快速卸载.cmd` | Remove PotTrace and keep history |

## Choose a package

Choose the column for your player. Standard tracks playback. Studio also offers face and body effects. Choose Lite if you already have the [.NET 10 Desktop Runtime x64](https://dotnet.microsoft.com/en-us/download/dotnet/10.0), or Full for offline setup.

| Edition | PotPlayer download | mpv download | Requirements |
| --- | --- | --- | --- |
| Standard Lite | [PotPlayer Standard Lite](https://github.com/ZHercules/PotTrace/releases/download/v0.4.2/v0.4.2-win11-x64-potplayer-dev-standard-lite.zip) | [mpv Standard Lite](https://github.com/ZHercules/PotTrace/releases/download/v0.4.2/v0.4.2-win11-x64-mpv-dev-standard-lite.zip) | Tracking. Requires .NET 10 Desktop Runtime x64. |
| Standard Full | [PotPlayer Standard Full](https://github.com/ZHercules/PotTrace/releases/download/v0.4.2/v0.4.2-win11-x64-potplayer-dev-standard-full.zip) | [mpv Standard Full](https://github.com/ZHercules/PotTrace/releases/download/v0.4.2/v0.4.2-win11-x64-mpv-dev-standard-full.zip) | Tracking with the runtime included. |
| Studio Lite | [PotPlayer Studio Lite](https://github.com/ZHercules/PotTrace/releases/download/v0.4.2/v0.4.2-win11-x64-potplayer-dev-studio-lite.zip) | [mpv Studio Lite](https://github.com/ZHercules/PotTrace/releases/download/v0.4.2/v0.4.2-win11-x64-mpv-dev-studio-lite.zip) | Tracking and effects. Supply the runtime, graphics library and required models. |
| Studio Full | [PotPlayer Studio Full](https://github.com/ZHercules/PotTrace/releases/download/v0.4.2/v0.4.2-win11-x64-potplayer-dev-studio-full.zip) | [mpv Studio Full](https://github.com/ZHercules/PotTrace/releases/download/v0.4.2/v0.4.2-win11-x64-mpv-dev-studio-full.zip) | Tracking and effects with the runtime, graphics library and offline models included. |

You need an existing copy of the matching player. Download the corresponding `.zip.sha256` file from the [release page](https://github.com/ZHercules/PotTrace/releases/tag/v0.4.2). GitHub's **Source code** archives are for developers.

## Updating an existing installation

| Goal | PotPlayer | mpv |
| --- | --- | --- |
| Update a regular v0.3.3, v0.3.4, v0.4.0 or v0.4.1 installation with the same components and Lite / Full edition | [Update](https://github.com/ZHercules/PotTrace/releases/download/v0.4.2/v0.4.2-win11-x64-potplayer-dev-update.zip) | [Update](https://github.com/ZHercules/PotTrace/releases/download/v0.4.2/v0.4.2-win11-x64-mpv-dev-update.zip) |
| Move from v0.4.2 Standard to Studio in the same Lite / Full edition | [Upgrade](https://github.com/ZHercules/PotTrace/releases/download/v0.4.2/v0.4.2-win11-x64-potplayer-dev-upgrade.zip) | [Upgrade](https://github.com/ZHercules/PotTrace/releases/download/v0.4.2/v0.4.2-win11-x64-mpv-dev-upgrade.zip) |
| Windows cannot start the regular build because CET support is incomplete | [Win10 Studio Full installer](https://github.com/ZHercules/PotTrace/releases/download/v0.4.2/v0.4.2-win10-x64-potplayer-dev-studio-full.zip) · [Update from the v0.3.3, v0.3.4, v0.4.0 or v0.4.1 compatibility build](https://github.com/ZHercules/PotTrace/releases/download/v0.4.2/v0.4.2-win10-x64-potplayer-dev-update.zip) | No separate package |

**Windows 10 compatibility build** only for the CET startup issue. The history and effects windows run without CET hardware stack protection. System and player protection settings stay unchanged. Keep the regular build if it works on your system.

1. Back up your database. Exit the player, tray app and effects panel. For an older installation, download the matching ZIP above and verify its checksum. Use a complete installer for first use, switching Lite / Full or repairing an unrecognized installation.
2. Extract and run **Update.cmd** or **Upgrade.cmd**. Select the installed player. For mpv, select the portable copy containing `Data`. To update and add Studio, run Update first and then Upgrade.
3. Review the changes before applying. Setup reuses files with matching hashes and asks before downloading missing resources. For offline use, place the resource ZIPs listed in the preview alongside the extracted maintenance folder. Updates to v0.4.2 are permanent.

## Compatibility

### Requirements and optional settings

Untested player builds show a warning. A renderer setting mismatch allows Studio installation. Opening effects shows the required settings until the renderer matches.

- **PotPlayer x64** builds outside the 1.7.x series can proceed after setup verifies player identity, the active profile and filter registration. Play a local video after setup to check tracking.
- **mpv x64** builds can have development suffixes or custom version labels. Even if setup shows “Unknown version”, it can proceed once it verifies player identity, loads the C plugin and receives a reply from the tracking host.

- **Configure environment** is unchecked by default. It enables tracking, resumes recording and selects Detailed mode. Selecting Beauty also configures the renderer.
- Close the player, panel and tray app. In the extracted package, run **Manage.cmd** and choose **Restore environment**. Components and history stay installed. Tracking and effects follow the restored settings. Uninstall also restores settings still managed by this option.
- For PotPlayer, open **F5 → Video → Video Renderer**. Select built-in Direct3D 11, or default EVR for 1.7.22859.0. For mpv, see [portable settings](docs/mpv.md#english).

### Diagnostics and repair

Both players include **Check.cmd** for read-only checks and **Manage.cmd** for troubleshooting. Setup runs a self-test before finishing. You can export a redacted JSON report. Exit the player, tray app and panel before repairing files.

| Player | Choose a target | Optional repairs |
| --- | --- | --- |
| mpv | Select the trusted original `mpv.exe` before setup or the portable copy afterwards. The check loads the C plugin on a private pipe. Studio also checks output support, graphics files and models. | Use a matching package to restore components and required global options. Undo one repair at a time. The original player, profiles and `Data` stay intact. [Instructions](docs/mpv.md#checks-and-repairs) |
| PotPlayer | Select the target player to check the runtime, installed files, filter registration and INI or registry profile. | Keep the installed selection and use **Repair files**. Renderer changes have a separate confirmation and undo. |

**mpv** requires an x64 build with C plugin support. The playback reference is 0.42.0. Studio uses gpu-next, D3D11 and 8-bit SDR. Use one Studio window at a time.

**PotPlayer** — Check the file version of `PotPlayer64.dll` in the player folder. Studio supports local SDR video. Its D3D11 path accepts 8-bit BGRA or RGBA frames from the confirmed video window.

| PotPlayer x64 | Studio renderer | Settings and installation in v0.4.2 |
| --- | --- | --- |
| 1.7.23172.0 | Built-in Direct3D 11 | Keeps the current user's registry settings and renderer. Setup checks the registered player path and hashes of the launcher and core DLL. First installation requires an empty private external filter list. |
| 1.7.22859.0 | Default EVR | Requires an existing `PotPlayerMini64.ini` in UTF-16LE with a BOM. Setup registers the capture filter in the profile. Uninstall removes that registration. |

PotTrace v0.4.2 also accepts an existing UTF-16LE INI on 1.7.23172.0. Studio effects require `VideoRen2=15` under `[Settings]`. Live playback validation for that configuration is pending.

Run **Check.cmd** to inspect a player without changing it. **Manage.cmd** shows the reason for each failure and can export a redacted local report. Renderer repair is optional and creates a separate backup. Review the target first. Other players using the same registry profile may be affected. Use **Undo repair** to reverse the change. Uninstalling does not undo renderer repair. [Installation details in Chinese](docs/installation.md)

## Quick start

Verify the ZIP before extracting it. Keep the matching checksum in the same directory. In PowerShell, substitute your downloaded filename. A result of `True` means the hash matches.

```powershell
$zip = '.\v0.4.2-win11-x64-potplayer-dev-standard-lite.zip'
$expected = ((Get-Content -LiteralPath "$zip.sha256" -Raw) -split '\s+')[0]
(Get-FileHash -Algorithm SHA256 -LiteralPath $zip).Hash -eq $expected
```

### mpv setup

1. Extract the mpv package, run **Install.cmd** and choose the original `mpv.exe`. Select components and click **Create portable copy**. The new `PotTrace-mpv-Standard` or `PotTrace-mpv-Studio` folder leaves the original player and file associations intact. Studio Lite accepts the `studio/offline` directory from PotPlayer Studio Full.
2. Open a local video with **mpv.exe in the new folder**. Use **Ctrl+Alt+P** for history. Detailed tracking is enabled by default. You can also add a Start menu shortcut.
3. With Studio in the foreground, press **Ctrl+Alt+M** for the panel, **Ctrl+Alt+B** to toggle effects and hold **Ctrl+Alt+O** to compare. Pausing tracking keeps the preview available.

mpv samples local video at roughly 100 ms intervals. It excludes URLs, UNC paths, images and audio-only files.

### Customize shortcuts

In current source builds, type a new combination and save it. To undo your changes, restore defaults and save again.

| Action | Default | Where to change it |
| --- | --- | --- |
| Open playback statistics | `Ctrl+Alt+H` for PotPlayer or `Ctrl+Alt+P` for mpv | Statistics settings |
| Show the panel, toggle effects, hold to compare | `Ctrl+Alt+M`, `Ctrl+Alt+B`, `Ctrl+Alt+O` | Studio panel → Settings → Studio shortcuts |
| Undo, redo | `Ctrl+Z`, `Ctrl+Y` | Studio panel → Settings → Studio shortcuts, active in the panel only |

Combine Ctrl, Alt, Shift or Win with a letter, digit or F1–F11. Start menu shortcuts have no global hotkey. If another app or Windows has claimed the combination, choose a different one.

### Upgrading an existing mpv copy

Back up the database from the File menu. Exit the player, tray app and panel before changing components.

| Existing copy | Steps |
| --- | --- |
| Managed v0.3.3, v0.3.4, v0.4.0 or v0.4.1 copy with `app/mpv-managed.json` | Run **Manage.cmd** in the target package, select the portable copy’s `mpv.exe`, review the version and components, then apply. This preserves Data and the private channel ID. |
| Older copy without the marker | Install from the original mpv into a new directory and restore the backup. Keep the old copy until you verify the new one. Never create a marker manually or copy `mpv.id`. |

Check for updates manually from the history window or manager. Update to v0.4.2 before adding Studio. **Uninstall.cmd** keeps history by default and requires extra confirmation to delete data. [Maintenance guide](docs/mpv.md#components-and-maintenance) · [Playback validation in Chinese](docs/mpv-parity-validation.md)

## Studio

For mpv, follow [mpv setup](#mpv-setup). For PotPlayer, exit the player and tray app, then run **Manage.cmd** from a Studio package. A new installation selects tracking only. Select **Basic beauty** to enable **Precision face**, then select **Body** or **Person sync** as needed.

Studio Lite requires the folder containing the official [ReShade 6.9.0 Addon](https://reshade.me/) installer. Setup verifies and extracts the x64 library without running that installer. Put the models in the same folder or explicitly allow downloads. Studio Full supplies the offline assets.

Open a local SDR movie with tracking enabled. Choose **Beauty & body** in the history window or use **Ctrl+Alt+M** with the player focused. **Ctrl+Alt+B** toggles effects. Hold **Ctrl+Alt+O** for the original. If a key is busy, check the panel for the alternate shortcut, such as **Ctrl+Alt+Shift+M**. Close the panel to restore the original.

| Component | Controls |
| --- | --- |
| Basic beauty | GPU smoothing, lightening and skin warmth based on color, without AI models |
| Precision face | Enable Portrait for skin, face shape, features, makeup and face retouch. Adjust face size, slimming, width, jaw, cheekbones, face length, V shape and chin length. Adjust eyes, nose, mouth, brows and ears independently. Use six makeup layers on D3D11 SDR or classic lip color, blush and eye shadow. Mesh edits support undo and redo. |
| Body | Additional body smoothing and lightening. Adjust head size, torso, waist, legs, arms, leg length, neck length, shoulders, bust and hips. Open Manual retouch and show the body mesh to position a brush, then move, expand or shrink the area. |
| Person sync | Temporary letters such as A, B and C identify people within the current movie. Manual edits can return after a cut. Sliders apply globally. Changing movies clears person data. |

Choose a category under Beauty or Body. Switching pages keeps slider values and edits. Leaving Retouch stops the brush from intercepting clicks on the video. Use the buttons at the bottom to compare the original or reset Beauty and Body independently.

Effect sliders run from −100 to +100. Teal marks positive values and orange marks negative values. Double-click to reset to zero. Negative smoothing emphasizes texture and negative lightening darkens skin. With the Body model installed, Beauty skin settings apply to visible skin on the face and body. Body skin settings add to this adjustment below the face, with the total limited to the same range. Without the Body model, Portrait targets only the face.

Makeup amount controls are signed. Zero turns off the layer, and negative values reverse the adjustment. Finish strength ranges from 0 to 100. Setting it to zero keeps the color. Saving a look stores settings locally without images or face data. EVR keeps classic makeup.

Body adjustments work on one person at a time. Ambiguous or occluded regions are skipped. Ear positions are estimated from the face outline. Bust and hip regions are estimated from shoulder and hip landmarks. Person sync applies to face retouch only.

Studio uses player signals to identify the current movie and video window. Statistics locks, recording preferences, directory rules and hiding history leave Studio unchanged. Turn effects off in Studio or use the effect toggle shortcut. Playback and paused previews depend on the supported renderer. HDR is unsupported.

Fast turns, occlusion and uncertain tracking can temporarily reduce or disable individual adjustments. At high frame rates, automatic shaping can locate subjects in the background and verify contours in the current picture. Regular playback aligns the previous confirmed displacement field using local motion to reduce jitter. Each frame keeps its own image and masks. On PotPlayer’s built-in D3D11 renderer, automatic adjustments briefly delay the current picture to even out frame timing. The target delay is at most 25 ms and the audio clock stays unchanged. Playback takes priority when an effect misses its deadline. Studio never opens a second copy of the movie. Supported Studio installations offer a pre-rendering checkbox in Settings, off by default. PotPlayer can request more buffers the next time you open a video. mpv Studio includes a private runtime. Unsupported formats or clocks fall back to live processing. See [setup, buffer depth and timing tests](docs/studio-installed-prerender.md). See the [dynamic reserve, playlist and occlusion tests](docs/studio-dynamic-reserve-validation.md), [frame consistency tests](docs/studio-continuity-validation.md) and [measurements and limits](docs/studio-motion-validation.md).

**Privacy.** PotTrace keeps video frames, face features and manual strokes out of the history database. Person features stay in memory for the current movie. The bundled MediaPipe notice says it may send performance and usage metrics to Google. Review this before opting into AI components. Standard and Basic beauty work without MediaPipe.

## How tracking works

A movie counts as opened once it is the current item for **more than 10 seconds** of confirmed playing or paused time. Previously confirmed playback for that session then counts too. Queued and preloaded items do not count.

| Metric | Rule |
| --- | --- |
| Opens | The default grouping key is the full filename including extension, ignoring case. Files of the same name in different folders share totals. |
| Time played | Counts actual elapsed playback. Six seconds at 2× adds six seconds while advancing about twelve seconds in the movie. Pauses only contribute to the open threshold. |
| Segments | A detailed segment requires **more than five continuous seconds** of playback. Shorter intervals and exactly five seconds still count toward total time in a valid session. |
| Sessions | Pauses, seeks, loop resets, buffering, file changes and observation gaps split segments. Speed changes stay within a segment and appear in JSON exports. |
| Playback heat | Counts each qualifying pass over a movie position, including replays within one session. The line samples once per second. |

Play seven seconds, pause six, seek to the beginning and replay seven seconds. Detailed mode records one valid open, about fourteen seconds played and two segments. The repeated opening has two views.

## Viewing history

Select a movie and open **Detailed → Overview** for time played, valid opens and source count under the current filter. **Sessions** lists individual visits.

- **Time of day** overlays all viewing dates on one 00:00–24:00 axis. Unwatched time has 15% opacity. Repeated viewing at the same clock time increases opacity. Select an overlap to find the original session by date.
- **Playback heat** plots views against movie position. Hover to see counts or expand **Most watched**. Watching the opening one day and the ending the next, both at 20:00, gives two visits at that hour and one view of each scene.

Both charts start in **Compact** mode. When empty space reaches 30%, the chart trims the ends and folds long gaps according to available width. The thresholds are 15 minutes for the clock and 60 seconds for movie position. Hover over `//` for gap length or click to expand. Each chart remembers its view independently. Counts stay unchanged.

### Manage movies and sources

- **Rename** with **F2**. The display title is used for search and export. The original filename remains searchable and the file stays in place. Choose **Restore original name** to undo.
- **Merge movies** from the context menu after Ctrl-selecting rows. Review all dates, select sources, choose a title and primary source, then confirm. Each session remains separate.
- **Manage sources** lets you locate files, change the primary source, verify contents or unlink a source.

Merging combines opens and time played. Heat is combined automatically only for verified sources with identical SHA-256 hashes. Use **Verify selected → Save verification**. If an offline source has the same timeline, select **All sources → Combine all sources by movie position**. This updates the chart and most-watched ranges for the current view. Different edits may show different scenes at the same position.

### Data and upgrades

PotPlayer uses `%LocalAppData%\PotTrace` by default. Each portable mpv copy uses its own `Data` folder. History lives in `pottrace.db` and preferences in `settings.json`. Filter by title and opening date or exclude folders under Settings.

- **File → Export filtered history** exports all matching sessions. You can also export a selected movie. CSV gives session totals. JSON includes recorded segments and events. Check filenames and private paths before sharing.
- **File → Back up database** makes a backup. Restoring pauses tracking and retains a `pottrace.db.before-restore-<id>` copy.
- Date filters select whole sessions. The detailed source filter also affects export and deletion for a selected movie. Check the source and session counts before deleting. A deleted active session stays deleted for the rest of that open.

**PotPlayer upgrades** — Back up the database before upgrading. Exit both programs and install the new package over the same player. The installer compares versions offline. For releases older than v0.3.3, follow the previous instructions to reach v0.3.4 first. Both the UI and the command line block downgrades. **Components** opens the original package folder. Run **Manage.cmd** and reapply the selection to repair files. Uncheck Basic beauty to return to Standard.

**After updating** use the current package to repair files or install a newer release. Keep your backups. Restoring a database or undoing a repair does not switch program versions.

Use **Check for updates** in the history window to check GitHub manually, confirm a download and verify the matching maintenance package. You can also import a ZIP offline with its matching `.zip.sha256` file. Startup and playback never trigger update checks. The check sends no history or local settings.

## Troubleshooting

**Connected but no history?** For mpv, use the new executable and keep configuration and automatic script loading enabled. For PotPlayer, check the extension, capture toggle, pause state and excluded folders. Confirm the current filename in the window, then play continuously for about 15 seconds.

**Totals but no segments?** Select Detailed capture before reopening the movie. Simple sessions have no segment history. Detailed sessions need a continuous interval over five seconds.

**How accurate is the start time?** On the verified 1.7.23172.0 D3D11 profile the collector compares path, position and stream observations to distinguish the current movie from a preloaded episode. An immediate pause before the first frame can undercount initial time. Accuracy below 0.1 seconds is not guaranteed. Very short seeks may fall between samples. Real sleep and wake cycles and long runs still need validation.

## Support PotTrace

If PotTrace helps you find a favorite scene or keep track of what you watch, consider buying me a coffee. Your support helps fund new features, compatibility testing for PotPlayer and mpv, and ongoing maintenance.

Sponsorship is optional, and any amount is welcome. All features are free to use. You can also [star PotTrace on GitHub](https://github.com/ZHercules/PotTrace) or [report a bug or suggest a feature](https://github.com/ZHercules/PotTrace/issues).

### Sponsor acknowledgments

Thank you to the sponsors listed here and to everyone who chose to remain anonymous.

- **Cyclotrimethylenetrinitramine**

## Build and test

mpv uses a C plugin. See the [mpv build and test instructions](docs/mpv.md#构建与验证--build-and-test). For PotPlayer, AngelScript provides playback callbacks and a DirectShow filter observes the connected video stream. An x64 bridge sends events through a named pipe. The tracking engine acknowledges events after SQLite commits them. WPF reads the saved history.

Use Windows x64, .NET SDK 10.0.404 or a compatible patch in the same feature band, Visual Studio 2026 C++ build tools, Windows SDK, CMake, CTest, Python, Windows PowerShell and Pester 3.4.0. Run from the repository root.

```powershell
python probes/DirectShowProbe/fetch_baseclasses.py
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\scripts\build.ps1 -Configuration Release
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\scripts\test.ps1
python -m unittest discover -s tests/probes
.\scripts\dotnet.ps1 test tests/PotTrace.BeautyPreview.Tests -c Release
.\scripts\publish.ps1 -Product Standard -Version 0.4.2-local
```

For Studio, prepare the [image processing dependencies](probes/BeautyProbe/README.md) and the [pinned ReShade SDK](https://github.com/crosire/reshade/tree/18deaa52de0c425a78b329e9cb3c497281cd00ec). Set `$include` to its include directory and `$setup` to the pinned ReShade Addon installer. Use a clean output directory.

```powershell
python probes/BeautyProbe/models.py fetch --person
python probes/BeautyProbe/models.py verify --person
.\scripts\publish.ps1 -Product All -Edition Both -Version 0.4.2 -ReShadeInclude $include -OfflineSetup $setup
./scripts/publish-mpv.ps1 -Product All -Edition Both -Version 0.4.2 -ReShadeInclude $include -OfflineSetup $setup
python tests/packaging/verify_mpv_editions.py 0.4.2
python scripts/check-package-paths.py --index
```

Packaging writes ZIP files such as `v0.4.2-win11-x64-potplayer-dev-studio-lite.zip` and their SHA-256 sidecars to `artifacts`. It checks manifests, paths, runtimes and collector consistency. Keep third-party binaries, models and personal test media out of Git.

For the dedicated PotPlayer Windows 10 build, pass `-Product Studio -Edition Full -Win10Compat` with the same version and asset arguments. See the [maintenance package build instructions](docs/maintenance.md) for Update, Upgrade and resource indexes.

Use extracted packages and a test player for the [Standard](tests/packaging/Verify-Release.ps1), [Studio](tests/packaging/Verify-Studio.ps1), [component manager](tests/packaging/Verify-Manager.ps1), [language](tests/packaging/Verify-Language.ps1) and [compatibility](tests/packaging/Verify-Compatibility.ps1) checks. The Studio checks default to a 1.7.22859.0 INI. For 1.7.23172.0 use `-Registry` for process-local registry redirection or `-D3D11Ini` for a separate INI.

```powershell
.\tests\packaging\Verify-Language.ps1 -Executable "$standard\app\PotTrace.exe"
.\tests\packaging\Verify-Manager.ps1 -Package $studio -PlayerDirectory $player
.\tests\packaging\Verify-Studio.ps1 -Standard $standard -Studio $studio -PlayerDirectory $player -Assets $assets
.\scripts\dotnet.ps1 run --project .\tools\PotTrace.Simulator -- --scenario .\tools\PotTrace.Simulator\scenarios\pause-only.json
```

The [mpv Lite tests](tests/packaging/Verify-MpvLite.ps1) cover missing runtimes, asset validation and isolated history directories. HDR and extended playback still need validation on both players.

The [mpv diagnostic tests](tests/packaging/Verify-MpvDiagnostics.ps1) cover the handshake, file locks, successive repairs, undo and privacy. The [manager tests](tests/packaging/Verify-MpvManager.ps1) check both languages and protect the original player.

The v0.3.1 PotPlayer checks covered all four archives, isolated upgrades, component conflicts, rollback and history retention. EVR playback checks used short SDR samples. See [D3D11 validation](probes/BeautyProbe/README.md#studio-内置-d3d11) and [tracking limits](docs/stable-validation.md) for tested scenarios. When reporting an issue, include the player file version, renderer, settings source, capture mode and reproduction steps. Redact private paths from logs.
