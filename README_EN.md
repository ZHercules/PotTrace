# PotTrace

[简体中文](README.md) · **English**

PotTrace tracks local video playback in **PotPlayer and mpv on Windows 11 x64**. See how often you open each movie, how long you watch and which scenes you replay. Each player keeps its own local history. Studio adds real-time face and body effects in the video window.

**[Download v0.3.2 and checksums](https://github.com/ZHercules/PotTrace/releases/tag/v0.3.2)** · [Choose a package](#choose-a-package) · [PotPlayer setup](#potplayer-setup) · [mpv setup](#mpv-setup) · [Compatibility](#compatibility) · [Studio](#studio) · [How tracking works](#how-tracking-works) · [Troubleshooting](#troubleshooting) · [❤️ Support PotTrace](#support-pottrace) · [Build and test](#build-and-test)

**New in this development release** — mpv gets portable Standard and Studio editions, both available as Lite and Full. PotPlayer adds compatibility checks, redacted diagnostic reports, optional renderer repair with undo and manual update checks. Both players get bilingual controls and dark menus, date fields and calendars.

## Language

All eight packages include English and Simplified Chinese interfaces.

- Open **语言 / Language** in the history window. Choose **English**, **简体中文** or **System**. By default, Chinese Windows display languages select Simplified Chinese. Other languages select English.
- The history window and tray menu switch immediately. An open Studio panel picks up the same preference automatically. PotTrace saves the choice in `settings.json`. Movie titles, paths and history stay intact.
- For **PotPlayer**, start setup with **Install.cmd** for English or **快速安装.cmd** for Chinese. The selector at the top right of the component manager changes the setup language independently.

| English launcher | Chinese launcher | Purpose |
| --- | --- | --- |
| `Install.cmd` | `快速安装.cmd` | Install or upgrade |
| `Manage.cmd` | `组件管理.cmd` | Change, repair or roll back components |
| `Check.cmd` | `兼容性检测.cmd` | Run read-only compatibility checks |
| `Uninstall.cmd` | `快速卸载.cmd` | Remove PotTrace and keep history |

## Choose a package

Choose the column for your player. Standard tracks playback. Studio also offers face and body effects. Choose Lite if you already have the [.NET 10 Desktop Runtime x64](https://dotnet.microsoft.com/en-us/download/dotnet/10.0), or Full for offline setup.

| Edition | PotPlayer download | mpv download | Requirements |
| --- | --- | --- | --- |
| Standard Lite | [PotPlayer Standard Lite](https://github.com/ZHercules/PotTrace/releases/download/v0.3.2/v0.3.2-win11-x64-potplayer-dev-standard-lite.zip) | [mpv Standard Lite](https://github.com/ZHercules/PotTrace/releases/download/v0.3.2/v0.3.2-win11-x64-mpv-dev-standard-lite.zip) | Tracking. Requires .NET 10 Desktop Runtime x64. |
| Standard Full | [PotPlayer Standard Full](https://github.com/ZHercules/PotTrace/releases/download/v0.3.2/v0.3.2-win11-x64-potplayer-dev-standard-full.zip) | [mpv Standard Full](https://github.com/ZHercules/PotTrace/releases/download/v0.3.2/v0.3.2-win11-x64-mpv-dev-standard-full.zip) | Tracking with the runtime included. |
| Studio Lite | [PotPlayer Studio Lite](https://github.com/ZHercules/PotTrace/releases/download/v0.3.2/v0.3.2-win11-x64-potplayer-dev-studio-lite.zip) | [mpv Studio Lite](https://github.com/ZHercules/PotTrace/releases/download/v0.3.2/v0.3.2-win11-x64-mpv-dev-studio-lite.zip) | Tracking and effects. Supply the runtime, graphics library and required models. |
| Studio Full | [PotPlayer Studio Full](https://github.com/ZHercules/PotTrace/releases/download/v0.3.2/v0.3.2-win11-x64-potplayer-dev-studio-full.zip) | [mpv Studio Full](https://github.com/ZHercules/PotTrace/releases/download/v0.3.2/v0.3.2-win11-x64-mpv-dev-studio-full.zip) | Tracking and effects with the runtime, graphics library and offline models included. |

You need an existing copy of the matching player. Download the corresponding `.zip.sha256` file from the [release page](https://github.com/ZHercules/PotTrace/releases/tag/v0.3.2). GitHub's **Source code** archives are for developers.

## Compatibility

**mpv** requires the full 0.42.0 x64 build with C plugin support. Studio uses gpu-next, D3D11 and 8-bit SDR. Use one Studio window at a time.

**PotPlayer** — Check the file version of `PotPlayer64.dll` in the player folder. Studio supports local SDR video. Its D3D11 path accepts 8-bit BGRA or RGBA frames from the confirmed video window.

| PotPlayer x64 | Studio renderer | Settings and installation in v0.3.2 |
| --- | --- | --- |
| 1.7.23172.0 | Built-in Direct3D 11 | Keeps the current user's registry settings and renderer. Setup checks the registered player path and hashes of the launcher and core DLL. First installation requires an empty private external filter list. |
| 1.7.22859.0 | Default EVR | Requires an existing `PotPlayerMini64.ini` in UTF-16LE with a BOM. Setup registers the capture filter in the profile. Uninstall removes that registration. |

PotTrace v0.3.2 also accepts an existing UTF-16LE INI on 1.7.23172.0. Studio requires `VideoRen2=15` under `[Settings]`. Live playback validation for that configuration is pending.

Run **Check.cmd** to inspect a player without changing it. **Manage.cmd** shows the reason for each failure and can export a redacted local report. Renderer repair is optional and creates a separate backup. Review the target first. Other players using the same registry profile may be affected. Use **Undo repair** to reverse the change. Uninstalling does not undo renderer repair. [Installation details in Chinese](docs/installation.md)

## Quick start

Verify the ZIP before extracting it. Keep the matching checksum in the same directory. In PowerShell, substitute your downloaded filename. A result of `True` means the hash matches.

```powershell
$zip = '.\v0.3.2-win11-x64-potplayer-dev-standard-lite.zip'
$expected = ((Get-Content -LiteralPath "$zip.sha256" -Raw) -split '\s+')[0]
(Get-FileHash -Algorithm SHA256 -LiteralPath $zip).Hash -eq $expected
```

### mpv setup

1. Extract the ZIP and run **Install.cmd**. Supply the folder containing `mpv.exe` or its path. Setup creates `PotTrace-mpv-Standard` or `PotTrace-mpv-Studio` and keeps the original player and file associations intact. Studio Lite can import the `studio/offline` folder from PotPlayer Studio Full. See the [mpv guide](docs/mpv.md#english) for other options.
2. Open local videos with **mpv.exe in the new folder**. Press **Ctrl+Alt+P** for history. Detailed tracking is enabled by default. With Studio in the foreground, use **Ctrl+Alt+M** for the panel, **Ctrl+Alt+B** to toggle effects and hold **Ctrl+Alt+O** to compare.
3. Each copy keeps its own `Data` directory. For updates, install to a fresh directory and use the File menu to back up and restore history. To uninstall, exit the player and tray app, back up `Data` and remove only that copy.

The mpv preview tracks local video at roughly 100 ms intervals. It excludes URLs, UNC paths, images and audio-only files. Check the release page manually for updates.

### PotPlayer setup

1. Extract the entire ZIP. Run **Check.cmd** for a read-only compatibility check. Exit PotPlayer and the PotTrace tray app. Run **Install.cmd** and select the target `PotPlayerMini64.exe`.
2. Open **Preferences (F5) → Extensions → Playback Statistics** in PotPlayer and enable **PotTrace**.
3. Press **Ctrl+Alt+Shift+H** or search for **PotTrace** in the Start menu. In **Settings**, enable playback tracking. For segments and charts, choose **Detailed** under **Capture mode** and save before opening the movie.
4. Play a local video continuously for about 15 seconds and close it. Search by filename and choose **Apply / Refresh**. Expect one additional open and about 15 seconds of playback.

**Capture mode controls what gets saved.** The Simple and Detailed buttons in the main window change the view. A change to capture mode starts with the next session.

| Task | How |
| --- | --- |
| Open history | **Ctrl+Alt+Shift+H** can start the app. While it is running, use **Ctrl+Alt+H** or the shortcut you set in Settings. |
| Pause tracking | Choose **Pause tracking**. This persists across restarts. Closing the window hides it in the tray. |
| Exit | Choose **Exit PotTrace** in the tray. Reopen PotPlayer or launch PotTrace to reconnect. |
| Uninstall | Close both programs, run **Uninstall.cmd** and choose the original player. Setup removes the application, plugin, shortcuts and PotTrace filter registration. It keeps history and settings by default. |

## Studio

For mpv, follow [mpv setup](#mpv-setup). For PotPlayer, exit the player and tray app, then run **Manage.cmd** from a Studio package. A new installation selects tracking only. Select **Basic beauty** to enable **Precision face**, then select **Body** or **Person sync** as needed.

Studio Lite requires the folder containing the official [ReShade 6.9.0 Addon](https://reshade.me/) installer. Setup verifies and extracts the x64 library without running that installer. Put the models in the same folder or explicitly allow downloads. Studio Full supplies the offline assets.

Open a local SDR movie with tracking enabled. Choose **Beauty & body** in the history window or use **Ctrl+Alt+M** with the player focused. **Ctrl+Alt+B** toggles effects. Hold **Ctrl+Alt+O** for the original. If a key is busy, check the panel for the alternate shortcut, such as **Ctrl+Alt+Shift+M**. Close the panel to restore the original.

| Component | Controls |
| --- | --- |
| Basic beauty | GPU smoothing, brightness and skin warmth without AI models |
| Precision face | Smoothing, face slimming and resizing, eye enlargement, face mesh, manual edits, undo and redo |
| Body | Head size, waist, leg width and length, smoothing and lightening. Unreliable pose estimates skip affected adjustments. |
| Person sync | Temporary letters such as A, B and C identify people within the current movie. Manual edits can return after a cut. Sliders apply globally. Changing movies clears person data. |

Use one player instance and keep the filename in its title. Studio needs a confirmed session and video window. Pausing immediately after opening a file can delay the connection. Playback and paused previews depend on the supported renderer. HDR is unsupported. Occlusion, profile views and fast motion can affect tracking.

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

### Data, upgrades and rollback

PotPlayer uses `%LocalAppData%\PotTrace` by default. Each portable mpv copy uses its own `Data` folder. History lives in `pottrace.db` and preferences in `settings.json`. Filter by title and opening date or exclude folders under Settings.

- **File → Export filtered history** exports all matching sessions. You can also export a selected movie. CSV gives session totals. JSON includes recorded segments and events. Check filenames and private paths before sharing.
- **File → Back up database** makes a backup. Restoring pauses tracking and retains a `pottrace.db.before-restore-<id>` copy.
- Date filters select whole sessions. The detailed source filter also affects export and deletion for a selected movie. Check the source and session counts before deleting. A deleted active session stays deleted for the rest of that open.

**PotPlayer upgrades** — Back up the database before upgrading. Exit both programs and install the new package over the same player. The installer compares versions offline. The UI asks before a downgrade. The command line warns and continues. **Components** opens the original package folder. Run **Manage.cmd** and reapply the selection to repair files. Uncheck Basic beauty to return to Standard.

**Roll back** restores the previous application, graphics components and shortcuts while preserving current data. Previous versions and models use disk space until uninstall. Use a current uninstaller for Studio. Versions 0.2.0 and 0.2.1 share a database format. Opening a v0.1.0 database creates `pottrace.db.before-v2-<id>` before migration. To go back across a schema change, save the full current data folder and pair the old program with its pre-upgrade database.

The PotPlayer history window includes **Check for updates**. It queries [GitHub Releases](https://github.com/ZHercules/PotTrace/releases) on demand, including prereleases, and shows the matching package name. No automatic checks run at startup or during playback. The query sends no viewing history or local configuration. Downloads and installation remain manual.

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
.\scripts\publish.ps1 -Product Standard -Version 0.3.2-local
```

For Studio, prepare the [image processing dependencies](probes/BeautyProbe/README.md) and the [pinned ReShade SDK](https://github.com/crosire/reshade/tree/18deaa52de0c425a78b329e9cb3c497281cd00ec). Set `$include` to its include directory and `$setup` to the pinned ReShade Addon installer. Use a clean output directory.

```powershell
python probes/BeautyProbe/models.py fetch --person
python probes/BeautyProbe/models.py verify --person
.\scripts\publish.ps1 -Product All -Edition Both -Version 0.3.2 -ReShadeInclude $include -OfflineSetup $setup
./scripts/publish-mpv.ps1 -Product All -Edition Both -Version 0.3.2 -ReShadeInclude $include -OfflineSetup $setup
python tests/packaging/verify_mpv_editions.py 0.3.2
python scripts/check-package-paths.py --index
```

Packaging writes ZIP files and SHA-256 sidecars to `artifacts`. It checks manifests, paths, runtimes and collector consistency. Keep third-party binaries, models and personal test media out of Git.

Use extracted packages and a test player for the [Standard](tests/packaging/Verify-Release.ps1), [Studio](tests/packaging/Verify-Studio.ps1), [component manager](tests/packaging/Verify-Manager.ps1), [language](tests/packaging/Verify-Language.ps1) and [compatibility](tests/packaging/Verify-Compatibility.ps1) checks. The Studio checks default to a 1.7.22859.0 INI. For 1.7.23172.0 use `-Registry` for process-local registry redirection or `-D3D11Ini` for a separate INI.

```powershell
.\tests\packaging\Verify-Language.ps1 -Executable "$standard\app\PotTrace.exe"
.\tests\packaging\Verify-Manager.ps1 -Package $studio -PlayerDirectory $player
.\tests\packaging\Verify-Studio.ps1 -Standard $standard -Studio $studio -PlayerDirectory $player -Assets $assets
.\scripts\dotnet.ps1 run --project .\tools\PotTrace.Simulator -- --scenario .\tools\PotTrace.Simulator\scenarios\pause-only.json
```

The [mpv Lite tests](tests/packaging/Verify-MpvLite.ps1) cover missing runtimes, asset validation and isolated history directories. HDR and extended playback still need validation on both players.

The v0.3.1 PotPlayer checks covered all four archives, isolated upgrades, component conflicts, rollback and history retention. EVR playback checks used short SDR samples. See [D3D11 validation](probes/BeautyProbe/README.md#studio-内置-d3d11) and [tracking limits](docs/stable-validation.md) for tested scenarios. When reporting an issue, include the player file version, renderer, settings source, capture mode and reproduction steps. Redact private paths from logs.
