---
name: Bug report
about: Report a bug in axkdeck or axklib
title: "[BUG] "
labels: ''
assignees: bendecaf

---

**Describe the bug**
A clear and concise description of what happened.

**To Reproduce**
Steps to reproduce the behavior:
1. Open '...' (e.g. HDS/HDA image, ISO, floppy image, or physical media)
2. Switch to '...' (Device view / Files view)
3. Click on '...'
4. See error / unexpected behavior

**Expected behavior**
A clear and concise description of what you expected to happen.

**Logs (captured at Debug or Trace level)**
> **Important:** Please raise the log level **before** reproducing the issue, otherwise detailed diagnostic events will not be captured.
>
> 1. Click **Logs...** in the bottom status bar to open the **axkdeck - Logs** window.
> 2. Set **Level** to **Debug** (or **Trace** for low-level I/O or timing issues).
> 3. *(Optional)* Click **Clear view** (broom icon) so the log starts cleanly before your test.
> 4. Reproduce the issue while the Logs window stays open.
> 5. Click **Save logs** (save icon) → **Save view...** (or **Save all logs...**) and attach the file here, or paste the relevant lines in a code block below.
>
> *(If the bug happens at startup before the Logs window can be opened, launch from a terminal with `AXKDECK_LOG_LEVEL=debug`.)*

```text
Paste logs here or attach the saved log file above.
```

**Screenshots**
If applicable, attach screenshots or screen recordings showing the problem.

**System & Environment (please complete the following):**
- **axkdeck version / build:** *(click the `axkdeck` logo in the top-left corner → **About axkdeck**)* [e.g. `0.6.0` / `0.6.1-pre-...`]
- **Package / install method:** [e.g. `.deb`, `.rpm`, AppImage, macOS `.dmg`, Windows installer, built from source]
- **OS & distribution:** [e.g. Debian 13 (Trixie), Fedora 45, macOS 15.x, Windows 11 24H2]
- **Architecture:** [e.g. x86_64 / amd64, ARM64 / Apple Silicon]
- **Linux desktop / session (if on Linux):** [e.g. KDE Plasma / GNOME, Wayland / X11]
- **Connection mode:** [Local desktop app / Remote `axklib-server` in browser (specify browser & version)]

**Media / Hardware Context (if applicable):**
- **Image / sampler format:** [e.g. Yamaha A3000/A4000/A5000 HDS/HDA, CD-ROM ISO, FAT floppy, TX16W, SU700, EX5]
- **Physical media / adapter (if relevant):** [e.g. SCSI2SD, ZuluSCSI, BlueSCSI, CF/SD USB reader]
- **Audio interface & sound server (if audio-related):** [e.g. RME Fireface UCX II, PipeWire Pro Audio / PulseAudio / JACK, sample rate & buffer/quantum]
- **External tools (if ConvertWithMoss-related):** [e.g. ConvertWithMoss version, source/target format]

**Additional context**
Add any other context about the problem here (e.g. whether it happens on all images/samples or only a specific one, or whether it worked in an earlier version).
