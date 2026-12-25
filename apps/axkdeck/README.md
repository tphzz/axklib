# axkdeck

`axkdeck` is a desktop-first Yamaha A-series disk and sample workspace. Desktop
builds package `axklib-server` as a loopback sidecar and use its versioned
HTTP/WebSocket API. The Tauri shell owns sidecar lifecycle and protected remote
server settings but contains no duplicate axklib domain implementation.
Production builds contain no scripting runtime or demo-data fallback.

## Physical Devices

The local desktop sidecar can open USB sampler disks and SCSI2SD targets through
the optional native devices module. Remote server profiles do not expose this
feature. **Open** has **Image**, **Device**, **SCSI2SDv6**, and **SCSI2SD XML** tabs.
Device opens an individual USB disk or exposed SCSI2SD target. SCSI2SDv6 reads
the selected card's final two sectors read-only and lists its configured targets;
missing or invalid configurations are rejected. SCSI2SD XML validates an exported
configuration natively before selecting the whole card and a target. Supported
devices default to **Read & write**; select **Read only** for
browsing. Write access requires exclusive-use acknowledgement in **Open**, with
the sampler and other SCSI hosts disconnected, and OS permission when needed.
Normal Save, Import, Delete and Rename actions then commit individual transactions.
To change access mode, eject and reopen the device.

Linux device access uses UDisks2/polkit when permission is required; keep the
system D-Bus, UDisks2 service and desktop polkit authentication agent available.
macOS uses `authopen`; Windows uses UAC. The app itself is not elevated.

After an uncertain write, retain application state and use **Device operation
status** instead of repeating the action. Recovery requires explicit selection;
startup never writes to a device. Unsaved parameter drafts can be explicitly
restored against an unchanged base payload. See
[Native Devices](../../devices/README.md) for limits and recovery details.

## Stack

- Svelte 5 with runes and TypeScript
- Vite 8 (Rolldown) for the standalone web frontend
- Tailwind CSS 4 through its first-party Vite plugin
- Tauri 2 for cross-platform desktop distribution
- pnpm with Corepack for reproducible JavaScript tooling
- C++23 axklib application service and Crow-based `axklib-server`
- HTTP/WebSocket transport for local sidecar and remote Raspberry Pi profiles

## Shared Controls

Single-choice dropdowns use `src/lib/components/SelectControl.svelte`, including
workspace sources, physical devices, dialogs, log level and editor choices.
Native `<select>` popups are not used in production: their
[option painting](https://developer.mozilla.org/en-US/docs/Web/HTML/Reference/Elements/option#styling_with_css)
is platform-dependent, even with `color-scheme: dark`. The source-level
`selectConsistency.test.ts` regression enforces this boundary. Editable
autocomplete and Sources multi-select keep their distinct interaction contracts.

`src/app.css` owns the shared palette and typography. Ordinary values use
`--control-text` (`--color-text`, `#c0c8cf`) at `--control-font-size` (11px),
including dialog fields. Popups use `--color-popup` (`#101516`); highlighted rows
use `--color-selection` (`#294958`) with the same normal text color. A checkmark
identifies the committed choice independently of the highlighted row. Editable
autocomplete and diagnostic menus consume these palette tokens too. Accent
badges, muted labels, disabled choices and validation colors remain semantic
exceptions, not alternative control themes. Header and toolbar sizes are explicit
shared variants; caller wrappers own layout and spacing.

Dropdowns retain focus on their labelled combobox trigger. Up/Down, Home/End and
type-ahead highlight enabled options; click, Enter or Space confirms. Escape,
Tab, outside interaction, disabling and removal of the active option dismiss
without changing the controlled value. Owners retain responsibility for async
switch rejection and busy state; the control never selects implicitly during an
options refresh. Typed values are preserved, including zero and empty strings.
Rows with duplicate submitted values need unique keys; enabled matching rows
take precedence over unavailable duplicates. Popup ownership and scaling are
shared through `src/lib/selectPopup.ts`, inside the nearest modal when present.

Rename dialogs use `data-dialog-initial-focus="end"` through `src/lib/modal.ts`:
initial focus places a collapsed caret after the existing name. Duplication and
other forms that intentionally select their defaults retain their own policy.

## Prerequisites

- Node.js 22.12 or newer
- Corepack (`corepack enable`)
- Rust 1.85.x
- CMake 3.22.1 or newer and Ninja
- The [Tauri platform prerequisites](https://v2.tauri.app/start/prerequisites/)
- A configured axklib release build in the monorepo root

Install Rust with `rustup toolchain install 1.85`. Run desktop/Tauri commands
with `RUSTUP_TOOLCHAIN=1.85` (PowerShell: `$env:RUSTUP_TOOLCHAIN = '1.85'`);
this leaves Rust's global default unchanged.

### Native dependencies

Axkdeck packages the `axklib-server` produced by the monorepo native release
build. From the repository root on Linux or macOS:

```bash
git submodule update --init --recursive
./external/vcpkg/bootstrap-vcpkg.sh -disableMetrics
cmake --preset release
cmake --build --preset release --target axklib_server
```

On Windows PowerShell, run the equivalent commands from the repository root:

```powershell
git submodule update --init --recursive
.\external\vcpkg\bootstrap-vcpkg.bat -disableMetrics
cmake --preset release
cmake --build --preset release --target axklib_server
```

Axkdeck is a Cargo/Tauri project and intentionally is not part of the CMake
project. Run `corepack pnpm desktop:build` from `apps/axkdeck`. Its Rust build
script stages the existing native release server and never configures or builds
the C++ project. For a nonstandard native build, set `AXKLIB_SERVER_BINARY` to
the server and `AXKLIB_BUILD_DIRECTORY` to its matching build directory. Metadata
stored elsewhere can be selected with `AXKLIB_VERSION_METADATA_FILE` and
`AXKLIB_PACKAGE_BASENAME_FILE`.

Native release presets enable `AXK_BUILD_DEVICES`. On Windows, building
`axklib_server` also builds `axklib_helper`; desktop packaging requires both
executables from the same native build.

The same Git tag versions axklib and axkdeck. `desktop:dev` and
`desktop:build` read `version_metadata.json` and `package_basename.txt` from the
native build, inject that identity into Tauri, and embed it in the Rust binary.
Recognized bare, `release/`, `feature/`, `features/`, `bugfix/`, and `bugfixes/`
version branches accept `0.3.6` or `v0.3.6`, use semantic version `0.3.6-pre`,
and use source identity `0.3.6-pre-<short-sha>` or
`0.3.6-pre-dirty-<short-sha>`.
The tracked npm and Cargo versions are `0.0.0` placeholders and are not release
version sources. A locally launched desktop refuses a bundled sidecar whose
semantic version or source identity differs, so rebuild the native server after
changing commits.

### Linux

Tauri uses the system WebKitGTK webview on Linux and therefore requires native
development packages in addition to Node.js and Rust. On Debian 12, Ubuntu
22.04, or newer, install the packages recommended by Tauri:

```bash
sudo apt update
sudo apt install \
  libwebkit2gtk-4.1-dev \
  build-essential \
  cmake \
  ninja-build \
  pkg-config \
  curl \
  wget \
  file \
  libxdo-dev \
  libssl-dev \
  libdbus-1-dev \
  udisks2 \
  libayatana-appindicator3-dev \
  librsvg2-dev
```

For Arch, Fedora, openSUSE, Alpine, NixOS, and other distributions, use the
distribution-specific package list in the official
[Tauri Linux prerequisites](https://v2.tauri.app/start/prerequisites/#linux).

After installing the system packages, verify the complete toolchain from
`apps/axkdeck`:

```bash
rustc +1.85 --version
node --version
corepack enable
corepack pnpm install --frozen-lockfile
RUSTUP_TOOLCHAIN=1.85 corepack pnpm tauri info
```

All entries in the `Environment` section of `tauri info` should show as
available before running `corepack pnpm desktop:build`.

#### Linux graphics compatibility

axkdeck disables WebKitGTK's DMABUF renderer by default on Linux. This avoids a
known WebKitGTK graphics-driver incompatibility that can leave a Tauri window
blank or cause it to flicker. The application does not disable accelerated
compositing generally; only the problematic DMABUF rendering path is bypassed.

Users with a known-good Linux graphics stack can opt back into the faster
DMABUF path when launching axkdeck:

```bash
AXKDECK_ENABLE_DMABUF=1 axkdeck
```

See [Tauri's Linux graphics guidance](https://v2.tauri.app/develop/debug/linux-graphics/)
for the upstream symptoms and renderer tradeoffs.

#### Logging

`AXKDECK_LOG_LEVEL` controls desktop console output, not Logs-window capture. Supported values are
`trace`, `debug`, `info`, `warn`, `error`, and `off`; the default is `warn`.
Choose **Level: Debug** or **Trace** in Logs to collect detailed diagnostics without restarting.
Detailed audio playback telemetry is generated at `debug` or `trace`,
including preparation, transfer, decoding, cache, and scheduling timings.
These levels also record image-mutation phases and frontend refresh timings.
Device edits include read, binding-check, write, flush, journal-publication and
recovery-state timings; safety checks remain enabled. For example:

```bash
RUSTUP_TOOLCHAIN=1.85 AXKDECK_LOG_LEVEL=debug corepack pnpm desktop:dev
```

### macOS

Desktop builds require macOS 13.3 or newer and Apple's native build tools.
Install the Xcode Command Line Tools:

```bash
xcode-select --install
```

Full Xcode is only required when targeting iOS. If it is installed instead,
launch it once to complete its setup and accept the license. Then verify the
desktop toolchain:

```bash
xcode-select -p
rustc +1.85 --version
node --version
corepack enable
corepack pnpm install --frozen-lockfile
RUSTUP_TOOLCHAIN=1.85 corepack pnpm tauri info
```

See the official
[Tauri macOS prerequisites](https://v2.tauri.app/start/prerequisites/#macos)
for the Xcode installation options.

Release builds keep build-time Rust dependencies (including procedural macros)
unstripped. This avoids a
[Rust/LLVM Mach-O stripping defect](https://github.com/rust-lang/rust/issues/157750)
that macOS 27 can expose as `E0463: can't find crate` for a macro such as
`zerofrom_derive`, even after debug tests pass. The override is in `Cargo.toml`
and covers both architecture slices and the universal build. Keep it while using
Rust 1.85; the shipped application remains optimized and stripped. A failed
workflow must be started on a ref containing this fix; rerunning an older run
uses its original commit.

### Windows

Windows builds require the Microsoft C++ Build Tools and Microsoft Edge
WebView2:

1. Install the
   [Microsoft C++ Build Tools](https://visualstudio.microsoft.com/visual-cpp-build-tools/)
   and select the **Desktop development with C++** workload.
2. Ensure the
   [WebView2 Evergreen Runtime](https://developer.microsoft.com/microsoft-edge/webview2/#download-section)
   version 111 or newer is installed. WebView2 is already included with current
   Windows releases.
3. Install Rust with the MSVC host toolchain and use Node.js LTS.

Open a new PowerShell terminal and verify the toolchain:

```powershell
$env:RUSTUP_TOOLCHAIN = '1.85'
rustc +1.85 --version
node --version
corepack enable
corepack pnpm install --frozen-lockfile
corepack pnpm tauri info
```

See the official
[Tauri Windows prerequisites](https://v2.tauri.app/start/prerequisites/#windows)
for installer details and troubleshooting.

The packaged NSIS installer checks for WebView2 version `111.0.0.0` or newer.
When an interactive installation finds no runtime or an older runtime, axkdeck
discloses the installed and required versions and asks before continuing. If
accepted, the installer downloads Microsoft's current Evergreen bootstrapper;
the runtime is not bundled in the installer. An unattended `/S` installation
performs the same check and installation without a prompt. A newer installed
runtime is retained, and the shared Evergreen Runtime continues to receive its
normal Microsoft updates.

Tauri desktop packages are native to the build host. The native CI matrix builds
the C++ targets once per platform and then reuses the resulting server for the
matching axkdeck build. Release packaging produces a universal macOS DMG,
separate x64 and ARM64 NSIS installers, and matching DEB and RPM packages.
These installers are attached directly to the GitHub draft release alongside,
but separately from, the native axklib CLI archives. Each installer contains
the matching tested `axklib-server` sidecar. The C++ library remains available
from the repository source rather than as a prebuilt SDK archive.

## Develop

Run the following commands from `apps/axkdeck`. The native release server must
already exist at `build/native/release/apps/server/axklib-server` relative to
the monorepo root, as described under **Native dependencies** above.

```bash
corepack pnpm install --frozen-lockfile
corepack pnpm dev
```

The Vite frontend is available at `http://localhost:5173`.

To launch the desktop shell with the existing native release server:

```bash
RUSTUP_TOOLCHAIN=1.85 corepack pnpm desktop:dev
```

Use `RUSTUP_TOOLCHAIN=1.85 corepack pnpm desktop:dev:fresh` to incrementally
build the native server target before launching the desktop shell.

### Editors

Programs, Samples and Sample Banks have lower-zone editors with compact key
ranges and a separate full **Mapping Editor**. For Sample Banks, **Bank Mapping**
edits bank overrides; **Member Mapping** edits the assigned Samples and saves
changed members atomically. Bank root editing is disabled. Existing Original Key
enable bits (selector 6) are preserved during supported bank edits but still
block format conversion. See [Sample Bank Conversion](../../docs/axklib/sample-formats.md#sample-bank-conversion).

### Interface scale

Desktop builds adjust the webview scale before revealing the interface. Auto
mode uses the active monitor's physical resolution together with its operating
system scale factor, so a 4K display at 100% receives a larger interface while
a display that is already scaled by the operating system is not enlarged
twice. The scale is recalculated when the window moves to another monitor or
the monitor scale changes.

Use the sliders menu beside the panel layout controls to select Auto, 100%,
115%, 125%, or 150%. The selected mode is stored locally and restored on the
next launch. Manual modes remain fixed when the window moves between displays.

### Local workspaces

The sidecar starts without inventing a workspace. On first launch, axkdeck asks
for a directory through the native operating-system folder dialog. Give it a
display name and choose whether image creation and changes are allowed. Use the
workspace button in the application header to add or remove directories later.

The server persists this list in the current user's platform configuration
directory. Missing or inaccessible directories remain visible with their
status instead of silently disappearing. Remote axkdeck connections use a
directory-only browser for the remote host; after selection, ordinary image
and output access remains confined to the configured workspaces.

Open collects an explicit source set of up to 32 files and directories. Add
selected files or the current folder, remove unwanted members, then open the
set. Files spans all admitted members. The native-document selector chooses
Device view without interpreting the first source as the whole workspace.
A-series documents retain their editors and existing write guards. TX16W
documents expose read-only native objects, details and relationships, including
incomplete sets. A physical device opens alone, not as part of a mixed file set.

Recognized A-series object directories remain read-only and support browsing,
preview, audition and package export. Parent directories can contain one bounded
level of related disk folders. Their source kind is the generic `DIRECTORY`;
sampler interpretation belongs to the discovered document.

Opening one sampler object folder does not scan nearby folders. If playback or
package export needs Wave Data continued on another sampler disk, axkdeck asks
for companion disk folders at that point. Select only the folders belonging to
the same disk set, or explicitly use the nearby-folder search. The association
lasts only for the open image session; axkdeck does not copy, merge, or modify
the source folders.

### Create an image or format a device

Select **Create**. The dialog initially shows **Image**; choose its writable
destination with **Browse**, then choose **HD** or **Floppy**. HD creation offers only server-published capacity
and partition combinations. Floppy creation asks only for a filename and always
writes the fixed 1.44 MB Yamaha A-series FAT12 full-format profile. The
background job publishes the image in that exact directory and opens the
completed file.

The floppy option is a blank formatted disk with the Yamaha catalog and marker
files, not a populated authored-volume image. Empty ISO9660 creation is not
offered; use the ISO authoring or conversion workflows when object content is
available.

The other tabs select a physical **Device**, an on-card **SCSI2SDv6** target or
a target described by **SCSI2SD XML**. Selection and inspection are read-only.
The review shows native storage and USB reader identities separately, capacity,
target bounds, detected partitions/signatures and any mounted host volumes.
Partition choices use the selected target's real capacity, with an 8 GiB SFS
limit and an explicit unused suffix. Unknown signatures do not mean empty media.

Unmount host volumes manually in the operating system and inspect again.
Create never dismounts them or provides a mounted-volume override. **Review**
leads to a separate destructive confirmation: verify the physical device/card,
acknowledge exclusive use and permanent data loss, and type the exact displayed
device text before **Erase And Format**. All old data on that target is lost;
untouched bytes do not preserve its old filesystem. This is not secure erasure.

If submission or completion is uncertain, use **Check status**, not another
format. Retain recovery journals. **Device operation status** requires a fresh
read-only connection and a separate typed confirmation for format recovery.
After confirmed formatting, a failed reopen offers **Open**, never another write.

Windows x64 formatting targets blank, unallocated/RAW, and existing Yamaha SFS
cards only without dismounting OS filesystems; disks with Windows volumes,
active carrier MBR partitions, or OS filesystem signatures must be cleared
first. Across all platforms, disks with GPT partition tables are blocked until
both primary and backup GPT headers are cleared. Linux refuses inaccessible
mount metadata or storage-layer consumers and requires a direct read-only
exclusive kernel claim; UDisks-only access may therefore leave formatting
unavailable. Multi-slot USB card readers are supported per disk with a warning
when another card is active on the same reader. Incomplete inspections,
unsupported target layouts and the existing ARM64 write restrictions remain
blocked. See the [device initialization contract](../../docs/device-formatting.md)
for the native policies, journal boundaries and outstanding hardware acceptance.

### Import A-series floppy images and folders

Drop an A3000/A4000/A5000 `.img` or `.ima` onto a writable A-series image,
or choose **Import > Import floppy** on a partition or volume. This works in
Device and Files modes without exporting a portable package first. Files mode
uses the selected directory's corresponding volume, a selected file's parent,
or the active partition when nothing is selected.

Choose one ordinary floppy or the companion images of one disk set, up to
32 members. Content inspection distinguishes A-series, SU700 and TX16W disks;
unrelated disks cannot be combined.
Select the objects to import; required dependencies remain included and locked.
SYSTEM/SYSTEM2 and auxiliary files are shown as excluded, not imported.

The storage picker also accepts unpacked A-series disks: navigate into a disk
folder and choose **Select current folder**, or select the parent folder of one
companion set. Parent-folder recognition uses Yamaha catalogs and disk numbers,
not folder names. Use **Add disks...** to provide missing companions. When source
issues remain, **Import available objects despite source issues** allows import
of complete objects with complete dependencies after acknowledgement; unreadable
or unresolved objects remain excluded. Multiple unrelated sets, duplicate disk
numbers, and mixed image-file/folder selections are rejected. Folder sources must
be in a configured server storage location; client uploads still accept image
files only. When using the bundled desktop server, the storage picker opens
directly without a local/remote choice. Source folders remain unchanged.

Choose **Existing** or **New** for the destination volume, then **Review**.
Resolve naming or Program slot conflicts using the same controls as package
import and choose **Import**. The complete selection is applied atomically.
Clean completion closes the dialog after cleanup and workspace refresh; a
refresh failure offers **Refresh**, not another write. An uncertain outcome
offers **Check status** only when the server job identity is available.
Explicit **Add files** in Files mode remains a raw-file operation where supported.

### Import and export portable packages

Right-click a volume in the image sidebar to import or export an axklib
portable package. Import accepts a package from any configured storage
location. The desktop application can also choose a local package, upload it
in bounded chunks, and remove that temporary upload when the dialog closes.
Axkdeck verifies the package, shows its Program, Sample Bank, Sample, and Wave
Data graph, and presents the exact insertion, reuse, allocation, warning, and
naming-conflict plan before enabling **Import**. Conflict renames are
replanned before application.

Right-click a writable SFS partition and choose **Import packages…** to select
up to 256 `.axkvol` files at once. Axkdeck uses each package's volume placement
hint to propose one new destination volume, adds numeric suffixes where names
would collide, and previews the Program, Sample Bank, Sample, Wave Data, and
Sequence counts for every volume. Destination names remain editable and must be
checked again after a change. Removing a row excludes that entire package. The
confirmed set is applied as one journaled mutation: either every previewed
volume is created or none of them are.

Session import is an atomic, journaled change to the currently open writable
SFS image. The plan is bound to the image revision and retained package
identity; an outdated plan cannot alter the image. After a successful job,
axkdeck refreshes the same image session and restores the first destination
volume.

Volume export creates one `.axkvol` containing the complete admitted object
dependency graph. Programs, Sample Banks, Samples, and Wave Data can also be
selected into one image-wide export basket. The selection remains available
while changing tabs, filters, or volumes. Plain click starts a new selection;
Ctrl/Cmd-click toggles one object, Shift-click replaces the current list's
range, Ctrl/Cmd+Shift-click adds a range, and Ctrl/Cmd+A adds every visible row
in the focused list. The header shows the total and exports or clears the
basket. Right-clicking a selected object exports the complete basket;
right-clicking an unselected object starts a new one-object selection. Up to
1,024 roots can be selected atomically, and shared dependencies are included
once. Homogeneous selections keep their typed package extension; only mixed
root kinds use `.axkpkg`. An export can publish directly to a configured
writable storage location. The desktop application can instead choose a local
destination; the server then retains an owner-scoped package briefly while the
native shell streams it to the selected file and deletes the retained resource
afterward. Remote browser clients use configured server storage because they
cannot write an arbitrary client filesystem path.

The same image-wide basket supports deletion in writable SFS sessions.
Right-click **Delete** or use the header action to preview the complete batch.
The confirmation dialog separates eligible selections from objects blocked by
incoming or ambiguous references, and offers newly unreferenced dependencies as
explicit opt-in cleanup. Blocked objects remain untouched; the eligible subset
is published atomically after the image revision and impact are rechecked.

The Wave Data view adds a broom action for volume-scoped storage cleanup.
It lists only Wave Data that the server can confirm is unreferenced, selects
the candidates by default, and lets the user review or deselect each object.
The dialog reports recoverable bytes and clusters and uses an explicit
**Delete N Wave Data objects** confirmation. Axkdeck repeats orphan discovery
and the normal deletion inspection immediately before starting the job; a
changed or newly referenced candidate returns to review instead of being
deleted. Discovery is capped at 1,024 candidates per pass.

### Settings

Axkdeck stores its per-user settings under its bundle-scoped configuration
directory (`app.axkdeck.desktop`), matching its application state, cache, and
log directory naming:

- `%APPDATA%\app.axkdeck.desktop` on Windows;
- `$XDG_CONFIG_HOME/app.axkdeck.desktop` on Linux, or
  `~/.config/app.axkdeck.desktop` when `XDG_CONFIG_HOME` is unset; and
- `~/Library/Application Support/app.axkdeck.desktop` on macOS.

`settings.json` is the single versioned axkdeck settings document. It groups UI
appearance settings, including interface scale, separately from last-used
directories so future settings remain organized. The local sidecar's configured
storage roots remain operational server data and are stored separately at
`axklib-server/workspaces.json` below the same axkdeck directory. Axkdeck passes
that path explicitly when it starts the sidecar.

```json
{
  "schemaVersion": 1,
  "preferredASeriesGeneration": "A3000",
  "appearance": {
    "interfaceScaleMode": "auto"
  },
  "lastUsedDirectories": {
    "packageExport": null,
    "directoryExport": null,
    "mediaExport": null,
    "allocationExport": null
  }
}
```

An independently launched `axklib-server` does not share the sidecar registry.
It uses its own `tphzz/axklib-server/workspaces.json` configuration path unless
`--workspace-store` or `workspaceStore` explicitly selects another file. The
earlier unreleased filenames and locations are not read or migrated. Logs, WebView profile/cache data, protected credentials, and sidecar operational
state (`server-state/`) live under their platform-specific `app.axkdeck.desktop`
application locations (sharing `~/Library/Application Support/app.axkdeck.desktop`
on macOS).

The Preferences button beside interface scale opens the A-Series settings.
**Preferred A-Series generation** accepts `A3000` (a3k, the initial default)
or `A4000_A5000` (a4k/a5k). It is a local desktop preference even when using a
remote server. Saving preserves interface scale and export directories. Failed
saves leave the published preference unchanged; malformed or unreadable settings
are reported and never replaced by fallback defaults.

Each fresh audio import starts from this preference. Its format can be changed
for that operation without changing Preferences. When assigning Samples to a new
Sample Bank, the highest known generation among the selected Samples takes
precedence; the preference is used only if no selected format is known. Existing
Sample Banks display their stored format and are not converted by assignment.
Package imports, duplication, edits, explicit conversions and other sampler
families retain their existing format rules.

### Diagnostics

Open **Logs...** at the right of the status bar to view retained Application and
Local server logs in a separate, resizable window. The same entry is available
on the startup screen if the server cannot connect. Opening Logs again focuses
the existing window; closing it preserves sources, search and retained history until axkdeck exits.

**Level** controls both capture and display, independently from console environment variables.
It defaults to **Info** and is cumulative:

| Level | Included levels |
| --- | --- |
| Error | Error |
| Warning | Error, Warning |
| Info | Error, Warning, Info |
| Debug | Error, Warning, Info, Debug |
| Trace | Error, Warning, Info, Debug, Trace |

Debug adds phase timings and device I/O counters; Trace adds bounded per-operation activity.
Lowering Level hides retained detail without deleting it. Closing Logs resets Level to Info;
minimizing or changing focus does not. Non-Info local-server settings use a renewable
30-second lease. Remote-server capture is not supported.

**Sources** is the leftmost toolbar control and selects exact subsystems, initially all.
Every record must declare a valid level. Malformed output is reported as an explicit
logging-contract Error with up to 4 KiB of escaped original text, not an inferred severity.
Search is literal and case-insensitive; times are UTC.

**Clear view** hides everything read so far, including from **Save view...**,
without deleting or truncating log files. Reproduce the problem, then copy a
text selection or choose Save view to export every matching retained record
since Clear, not only the displayed page. **Show retained history** removes that
boundary. **Save all logs...** ignores filters and Clear. Both save commands
write a frozen UTF-8 `.log` snapshot through the native save dialog. Existing
redaction is preserved, but review logs for local filenames or other sensitive
details before sharing them.

Selecting text or scrolling away from the bottom pauses Follow latest. New
entries are counted without changing the selected text; resume following to
jump to the latest records. Older/newer controls page through retained history.
The viewer polls only while visible, using pages bounded to 400 records or
1 MiB. It reports expired history, unreadable files and safety limits instead of
silently claiming a complete view. Limits are 32 files, 8 MiB per file, 64 MiB
total retained/decoded text, 250,000 records and 256 KiB per record. Log rotation
can remove old history; Clear view does not change retention.

The viewer reads only this computer's axkdeck and bundled local-server logs.
It does not retrieve remote-server logs or clear files. Browser-only builds do
not expose the desktop Logs entry. Capture settings remain described under
[Logging](#logging).

Development builds open the web developer tools with `F12`. This shortcut is
not enabled in release builds. Desktop/frontend messages and sidecar output are
stored separately as `axkdeck.log` and `axklib-server.log`. Each log rotates at
5 MiB and retains three files in the platform application log directory:

- `%LOCALAPPDATA%\app.axkdeck.desktop\logs` on Windows;
- `${XDG_DATA_HOME:-~/.local/share}/app.axkdeck.desktop/logs` on Linux; and
- `~/Library/Logs/app.axkdeck.desktop` on macOS.

Console output follows `AXKDECK_LOG_LEVEL`; standalone servers use
`AXKLIB_SERVER_LOG_LEVEL`. Neither setting restricts Logs-window capture.
Workspace setup failures remain visible in the Workspaces dialog and include
the server request ID when one is available.

### Startup profiling

Every completed desktop launch writes one structured `desktop_startup_completed`
event at the default `info` log level. It reports native setup, protected-settings
lookup, local-server startup, WebView navigation, frontend initialization, mount,
and first-painted-frame timings. Outcomes are categorical and the event never
contains filesystem paths, server URLs, credentials, user names, host names, or
raw errors. Set `AXKDECK_LOG_LEVEL=debug` to additionally record each fixed
`desktop_startup_milestone` to the console as it occurs. Explicit `warn`, `error`, and
`off` settings suppress the console summary, not retained Info capture.

The built-in timeline begins when Rust enters axkdeck. Use Windows Performance
Recorder (WPR) when the delay may precede that point or involve process startup,
storage, antivirus scanning, WebView2, or DLL loading. Profile a packaged build,
not a Vite development session:

1. Record the axkdeck version and source identity, machine model, CPU, memory,
   storage type, Windows version, WebView2 version, and active security software.
2. Collect at least five first-launch-after-reboot (cold) samples and five
   subsequent (warm) samples with the normal local server.
3. Repeat both sets after launching from PowerShell with
   `$env:AXKDECK_HTTP_SERVER='0'`. This diagnostic comparison disables the local
   sidecar for that process; it is not a normal operating configuration.
4. Keep each startup trace separate and retain the corresponding
   `desktop_startup_completed` log line.

From an elevated PowerShell terminal, first confirm the available WPR profiles,
then capture one launch:

```powershell
wpr -profiles
wpr -start GeneralProfile -filemode
# Launch axkdeck, wait for the workspace to finish its first paint, then:
wpr -stop "$env:TEMP\axkdeck-startup.etl"
```

Run `wpr -cancel` if a capture must be abandoned. In Windows Performance
Analyzer, inspect process lifetime, CPU usage, disk/file I/O, image/DLL loading,
and wait analysis for `axkdeck.exe`, `axklib-server.exe`,
`msedgewebview2.exe`, and the active antivirus process. Correlate those spans
with the structured log milestones:

- delay before `native_entry` is outside the built-in timeline and belongs to
  OS process creation, loading, security scanning, or runtime initialization;
- a long `credentialLookupMs` isolates protected-settings access;
- a long `sidecarStartupMs` isolates local server spawn/readiness;
- a gap between `pageLoadStartedMs` and `pageLoadFinishedMs` isolates WebView
  navigation and asset loading;
- large frontend module-to-mount or mount-to-first-frame intervals isolate
  renderer initialization and painting.

## Verify and build

```bash
corepack pnpm format:check
corepack pnpm contract:check
corepack pnpm version:check
corepack pnpm version:test
corepack pnpm test
corepack pnpm check
corepack pnpm build
cargo +1.85 fmt --manifest-path src-tauri/Cargo.toml -- --check
cargo +1.85 check --locked --manifest-path src-tauri/Cargo.toml
cargo +1.85 test --locked --manifest-path src-tauri/Cargo.toml
cargo +1.85 clippy --locked --manifest-path src-tauri/Cargo.toml --all-targets -- -D warnings
cargo +1.85 clippy --locked --manifest-path src-tauri/Cargo.toml --all-targets --release -- -D warnings
RUSTUP_TOOLCHAIN=1.85 corepack pnpm desktop:build
```

TypeScript and Svelte source is formatted with the project-local
`.prettierrc.json`: four-space indentation, spaces only, and a 120-column
limit. Run `corepack pnpm format` after each frontend implementation pass, then
use `corepack pnpm format:check` to verify the result.

The web build is written to `dist/`. Tauri installers and application bundles
are written below `src-tauri/target/release/bundle/`.

## Architecture

The UI uses one typed transport interface. Desktop mode launches the packaged
`axklib-server` sidecar on a kernel-selected loopback port, consumes and deletes
its owner-only connection file, and uses the same HTTP/WebSocket transport as a
configured remote server. Remote credentials are stored by the operating-system
credential manager. Images and outputs remain inside persisted server
workspaces; client uploads are limited to audio, manifests, and portable packages.
The shell also passes its process ID to the sidecar; the sidecar exits promptly
if an abnormal shell termination prevents the normal authenticated shutdown.

UI components do not contain transport-specific domain models. Persistent files
are selected inside server sandbox roots; browser-local audio, manifests, and
portable packages enter through bounded uploads. Explicit save actions stream
server files or bounded directory archives without moving image ownership into
the browser.

To import audio, open a writable volume and use **Import audio** in the Samples
view. Choose one or more WAV, FLAC, or AIFF files directly from a configured
storage location, or choose files from **This computer** and upload them. Audio
files can also be dragged onto the active workspace or a writable volume in the
Volumes sidebar. All three entry points use the same inspection,
collision-resistant Sample/Wave Data naming, and review flow. Axkdeck stages at
most three files concurrently and shows determinate batch-inspection progress.
Generated names are assigned in source order only after the complete batch has
been inspected, so partially prepared rows are not presented as validation
errors. The review cards show the source format, sampler conversion, generated
names, sampler settings, and non-fatal metadata adjustments before changing the
image. One accepted batch is applied as one atomic image alteration. Mono input
creates one standalone Sample (SBNK) and one Wave Data (SMPL) object; stereo
input creates one Sample linked to left and right Wave Data objects.

Each prepared card has a play/stop action beside its source filename. This is a
client-side source preview that applies the card's current one-shot or forward
loop fields; it does not run the server's final conversion pipeline. Very short
one-shots use the same bounded 500 ms repeat schedule as Wave Data auditioning,
so single-cycle files remain audible. Preview decode failures are row-local and
do not invalidate an otherwise importable file.

Wave Data auditioning uses the server's bounded HTTP range resource to assemble
one complete WAV before playback. The browser decodes that WAV off the audio
render path, keeps a bounded decoded-audio cache, and schedules a native Web
Audio buffer source. Playback never depends on network delivery from the
real-time audio callback. Forward loops use native Web Audio loop points;
reverse modes use one reversed decoded buffer. Interactive playback repeats a
complete forward one-shot at or below 50 ms for 500 ms with bounded fades so
single-cycle and similarly short audio remains audible. This preview-only
schedule does not change the Sample or Wave Data loop metadata.

The versioned operation and DTO boundary is documented in
[`docs/service-boundary.md`](docs/service-boundary.md). The Crow OpenAPI contract
is authoritative for all axkdeck domain behavior.
