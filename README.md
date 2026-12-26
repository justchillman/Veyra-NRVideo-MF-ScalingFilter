> [!IMPORTANT]
> **Unofficial fork / 非官方分支.** This is **Veyra-NRVideo-MF-ScalingFilter**, a fork of [Likely7/Veyra-NRVideo](https://github.com/Likely7/Veyra-NRVideo) 2.2.7 maintained by `justchillman`; it is not the official Veyra and is not endorsed by its author. Download this fork only from [its Releases](https://github.com/justchillman/Veyra-NRVideo-MF-ScalingFilter/releases) and verify `SHA256SUMS.txt` from the same release. For the official product use upstream Releases. Upstream warns that `veyra-nrv[.]com` impersonates Veyra and distributed a trojanized launcher ([incident #264](https://github.com/Likely7/Veyra-NRVideo/issues/264)).

<div align="center">

<img src="assets/veyra-wordmark-sun.gif" alt="Veyra NR · transparent animated wordmark and sun" width="480">

# Veyra

<!-- veyra-creator-and-tutorials:start -->
<p align="center">
  <strong>上游作者 / Upstream creator</strong>：
  <a href="https://x.com/likely2002">X · @likely2002</a>
  &nbsp;|&nbsp;
  <a href="https://www.youtube.com/@Likely7Ai">YouTube · @Likely7Ai</a>
</p>

<p align="center">
  <strong>上游视频教程 / Upstream video tutorials</strong>：
  <a href="https://www.youtube.com/watch?v=ZJ42jzNAbik">English · YouTube</a>
  &nbsp;|&nbsp;
  <a href="https://www.bilibili.com/video/BV1KvsE6bEPw/">中文 · 哔哩哔哩</a>
</p>
<!-- veyra-creator-and-tutorials:end -->

<!-- veyra-main-pr-integration -->
**Veyra-NRVideo-MF 2.2.7-mf.3** · [Download and release notes](https://github.com/justchillman/Veyra-NRVideo-MF-ScalingFilter/releases/tag/v2.2.7-mf.3) · based on [Veyra 2.2.7](https://github.com/Likely7/Veyra-NRVideo/releases/tag/v2.2.7)

**Already using 2.2.5 RadioSub?** Keep your `GameSub` folder. [Upgrade without downloading the libraries again](#radiosub-upgrade).

### Windows Video Player and Game Console Capture

**Media Foundation Capture · AI Super Resolution · Frame Generation · Scaling Filters · Live OCR Translation**

Play local video or preview a game console over HDMI with a capture card. This fork adds SDR tone controls, adjustable debanding, 16 scaling filters and one-key screen translation.

---

<br>

[![Latest Release](https://img.shields.io/github/v/release/justchillman/Veyra-NRVideo-MF-ScalingFilter?style=for-the-badge&logo=github&label=Release)](https://github.com/justchillman/Veyra-NRVideo-MF-ScalingFilter/releases/latest)
[![License](https://img.shields.io/badge/License-GPL--3.0-blue?style=for-the-badge)](LICENSE)

<br>


<br>

[**⬇ Download Latest Release**](https://github.com/justchillman/Veyra-NRVideo-MF-ScalingFilter/releases/latest)
&nbsp;&nbsp;·&nbsp;&nbsp;
[**📖 Upstream User Guide / Wiki**](https://github.com/Likely7/Veyra-NRVideo/wiki)
&nbsp;&nbsp;·&nbsp;&nbsp;
[**🇨🇳 简体中文**](README_CN.md)
&nbsp;&nbsp;·&nbsp;&nbsp;
[**🐛 Report a fork issue**](https://github.com/justchillman/Veyra-NRVideo-MF-ScalingFilter/issues)

</div>

<br>

<p align="center">
  <a href="https://github.com/Likely7/Veyra-NRVideo/blob/main/assets/veyra-2.0.0-promo.mp4">
    <img src="assets/veyra-2.0.0-promo.webp" alt="Veyra 2.0 promo — click to play" width="100%">
  </a>
</p>

<p align="center"><i>One engine. Any source. Real-time enhancement.</i></p>

<br>

<p align="center">
  <img src="docs/images/2.0.0/professional-mode.png" alt="Veyra Professional Mode" width="100%">
</p>

<br>

<p align="center">
  <sub>Open source · GPL-3.0 · Windows 11 · C++ · DirectX 12 · NVIDIA & AMD</sub>
</p>

---


**New-effect cost examples:** RTX5070 standard4K anti-aliasing fixtures: FXAA~0.15ms, SMAA/MLAA~0.30ms. Final single-face mesh beauty:1080p~0.93ms,4K~1.42ms. Costs vary with content/hardware; no local AMD speedup percentage was measured. [Conditions and limits](docs/history/releases/RELEASE_NOTES_2.1.0.md).

**📖 [English User Guide / GitHub Wiki](https://github.com/Likely7/Veyra-NRVideo/wiki)** — installation, software setup, capture card compatibility, troubleshooting, and community-tested solutions. [中文知识库（飞书）](https://qcnv4i7tnd7l.feishu.cn/wiki/space/7688258025282358221?ccm_open_type=lark_wiki_spaceLink&open_tab_from=wiki_home).

## What this fork changes

This fork builds on [Likely7/Veyra-NRVideo](https://github.com/Likely7/Veyra-NRVideo) 2.2.7 and focuses on console capture, preview quality and on-screen translation. Since 2.2.7-mf.1 it contains the full upstream 2.2.6 and 2.2.7 (except console and PC streaming and the in-app installer) and uses the official 2.2.7 package as its base runtime. See the [merge notes](plan/UPSTREAM_2.2.7_MERGE_2026-12-25.md).

- **Capture backend:** Media Foundation is the default for new selections; DirectShow remains available. If a format cannot be opened, select DirectShow manually; the backend does not silently switch.
- **MF formats:** NV12, YUY2, RGB24 and MJPEG are the supported targets, subject to the device and driver. The maintainer reported NV12, YUY2, RGB24 and MJPEG working at 1080p60 on an LCC5046B with VFG 2x, Super Resolution, NR, AA and video denoise enabled; this is not a colour-reference, A/V-sync, latency or long-run test.
- **Capture SDR transfer:** Auto (preserves the existing capture behaviour), sRGB, BT.709 and BT.1886 (ideal-black gamma 2.4). This setting does not apply to video files or override HDR transfer metadata.
- **Scaling Filters:** 16 preview filters with independent 0–200% strength, including Anime4K CNN and retro pixel-art scalers. Works after AI Super Resolution even when the SR output already fills the display. See [Scaling Filters for console capture](#scaling-filters-for-console-capture).
- **Capture SDR debanding:** reduce visible banding in gradients with adjustable strength (0–200%, default 35% when enabled).
- **Live OCR translation and the C shortcut:** translate detected English or Japanese text over its original position, continuously or on demand. See [Live translation and one-shot screen translation](#live-translation-and-one-shot-screen-translation).
- **Performance and stability:** selected 2.2.6 changes include DirectML graph replay for VFG, steadier 2× scheduling for supported fixed-refresh capture, preservation of NR/VFG history during continuous preview-clock corrections, more responsive idle controls and a faster QML cache check. See the [port notes and test limits](plan/UPSTREAM_2.2.6_PERF_PORT_2026-12-20.md) and [capture-backend measurements](#measured-results-capture-backends).
- **More 2.2.6 backports:** NR anti-flicker tier follows the pass that runs, centred chroma siting for YUY2/UYVY/YVYU (also from Media Foundation), a stale move marker no longer pins a fullscreen buffer, interlaced MPEG-2 field handling and AC-3 recovery after a seek for local files, and scoped restore of presets, VFG, enhancement, audio and export choices across restarts. Details: [backport notes](plan/UPSTREAM_2.2.6_COMPAT_PORT_2026-12-21.md).
- **Updates:** each start checks this repository's latest Release once, in the background. If it is newer, a pop-up shows the new version; its button opens the Release page in the browser. Nothing is downloaded or installed by the app, and the launcher's update/cleanup logic stays disabled so an upstream package cannot replace this fork. Versions up to 2.2.6-mf.4 do not have this check.
- **Provenance:** see [MF prototype provenance](docs/MF_PROTOTYPE_PROVENANCE.md) and [release audit](docs/FORK_RELEASE_AUDIT.md).
- **Excluded:** PS5/PS4 Remote Play, Xbox Streaming and Moonlight/Sunshine PC streaming are not included in this fork. A PS5, Xbox or Switch can still be used as an HDMI capture-card source.

### Measured results (capture backends)

One LCC5046B on an NVIDIA RTX 4080 / 4K 60 Hz display, a console game locked at 30 fps (capture at 60 fps), **VFG 2x only** (NR/SR/AA off), Deduplicate **Fixed 60→30**, full-screen, 10 s warm-up then 60 s per run, runs interleaved. These are one machine and one card; treat them as indicative, not as a benchmark.

| Capture mode | Runs | Scan-out | 1% low | Lost frames at display | Capture drops | Process CPU* |
|---|---:|---:|---:|---:|---:|---:|
| **2560x1440 NV12 · MF** | 3 | 59.94 fps | 59.99 | 0, 0, 0 | 0 | 1.17% |
| 2560x1440 NV12 · DirectShow | 3 | 59.96 fps | 59.98 | 4, 1, 0 | 0 | 1.03% |
| **3840x2160 NV12 · MF** | 7 | 59.97 fps | 60.00 | 0 | 0 | 2.0% |
| 3840x2160 MJPEG · DirectShow | 7 | 60.00 fps | 60.00 | 0 | 0 | 5.4% |
| 3840x2160 MJPEG · MF | 3 | 59.09 fps | 30-60 (mean 40) | 0 | 11-57 per 60 s | 13.1% |

\* % of all 20 logical CPUs, test process only, measured over a ~30 s window after warm-up (1% ≈ 0.2 core).

- **2K NV12:** MF and DirectShow both deliver NV12 and behave the same within noise (CPU difference ≈ 0.03 core).
- **Which cards this applies to:** uncompressed NV12 at 3840x2160 60 fps needs about 6 Gbps (746 MB/s) before USB overhead, so a **USB 3.0 / 3.2 Gen 1 (5 Gbps)** card cannot send it raw and offers 4K60 only as compressed MJPEG. This is how the LCC5046B behaves. The Veyra community's [capture card guide](https://github.com/Likely7/Veyra-NRVideo/wiki/Guide-03-Capture-Card-Buying) reports the same rule (USB 3.0 5 Gbps: 4K60 only via MJPEG; USB 3.2 Gen 2 10 Gbps: 4K60 NV12 works) and lists the UGREEN UG701 as a 4K60 MJPEG-only card. Examples by interface from manufacturer pages: Elgato Game Capture **4K S** is USB 3.0 and captures up to 2160p60 ([spec page](https://help.elgato.com/hc/en-us/articles/37196014096017-Elgato-Game-Capture-4K-S-Technical-Specifications)); no raw format fits (NV12 needs about 6 Gbps, YUY2 about 8 Gbps and RGB24 about 12 Gbps at 4K60, all before USB overhead), so its 4K60 capture must be compressed on the card; the spec pages I found do not say which codec (MJPEG is the common UVC choice), and I have not tested this card. Elgato **4K X** is USB 3.2 Gen 2 (10 Gbps) ([spec page](https://help.elgato.com/hc/en-us/articles/23658118721421-Elgato-Game-Capture-4K-X-Technical-Specifications)) and **4K Pro** is PCIe 2.0 x4 ([spec page](https://help.elgato.com/hc/en-us/articles/23710571317517-Elgato-Game-Capture-4K-Pro-Technical-Specifications)); 10 Gbps and PCIe cards can generally deliver 4K60 NV12 directly, so the CPU saving below should not be expected from them. It was only measured on a 5 Gbps card (LCC5046B). Check your own card's mode list.
- **What MF changes on such a card:** with DirectShow, Veyra decodes the card's MJPEG on the CPU. If the card also offers an NV12 mode through Media Foundation, choosing **MF + NV12** moved that work out of the Veyra process in our test and lowered its CPU use (below). Where the decoding happens (driver or Windows) was not determined, and total machine CPU did not measurably change.
- **4K60:** DirectShow uses MJPEG that Veyra decodes on the CPU, whereas MF NV12 uses the Windows MF path. MF NV12 used about **2.6x less CPU in the Veyra process** (≈0.40 vs ≈1.07 core) with the same 60 fps output and no drops.
- **Whole-machine CPU was not lower:** over 4 interleaved pairs, total system CPU was 17.8% (MF NV12) vs 17.5% (DirectShow MJPEG), within run-to-run noise (15-20%). The MJPEG decode work appears to move outside the Veyra process (driver / OS); where it runs was not determined.
- **MF MJPEG at 4K60 is not recommended:** it used the most CPU, dropped 11-57 capture frames per minute and showed a 1% low of 30 fps in 2 of 3 runs. Use MF NV12 or DirectShow MJPEG at 4K60. The cause was not investigated.
- The "capture age" statistic from the test harness (about 33 ms MF NV12 vs 47 ms DirectShow MJPEG at 4K) uses different starting points in the two backends and is **not an end-to-end latency**. An independent PresentMon measurement on the PushFPS 4.5.9 base (not this fork) found MF NV12 about 5-11 ms lower latency than DirectShow MJPEG at 4K60; it has not been repeated on this fork.
- **Latency, driver timestamp → Present return (4K60, same setup, 2 interleaved runs per mode, p50):** MF NV12 **41.8 / 44.4 ms**, DirectShow MJPEG **70.1 / 70.8 ms**, MF MJPEG **85.4 / 85.1 ms** (the last also dropped 31-46 capture frames per run). The split for MF NV12 vs DirectShow MJPEG was about 9 vs 22 ms from the device timestamp to the callback, and about 33-35 vs 47 ms from the callback to Present return (the DirectShow figure includes the CPU MJPEG decode). Method: each sample's device timestamp (MF: `MFSampleExtension_DeviceTimestamp`; DirectShow: sample stream time plus the graph run time, which is approximate by a few ms) is joined to Veyra's frame trace for real frames only, after 12 s of warm-up. This is **not** screen latency: it ends when `Present` returns, and generated frames are not included. DirectShow has no 4K60 NV12 mode on this card, so no NV12 DirectShow row exists. Tools: `scripts/acceptance/capture-latency-ab.py` and `capture-latency-analyze.py` (`VEYRA_TEST_CAPTURE_TS_LOG`, `VEYRA_TEST_PACING_TRACE`).

**Latency, device timestamp → Present return (3840x2160 60 fps, VFG 2x, Deduplicate Fixed 60→30, real frames only; ms, median; two interleaved runs per mode shown as run 1 / run 2)**

| Mode | Device → callback | Callback → Present return | **Device → Present return** | Capture frames dropped |
|---|---:|---:|---:|---:|
| **NV12 · MF** | 9.0 / 8.9 | 32.8 / 35.5 | **41.8 / 44.4** | 0 / 0 |
| MJPEG · DirectShow | 22.5 / 23.4 | 47.5 / 47.4 | **70.1 / 70.8** | 0 / 0 |
| MJPEG · MF | 2.3 / 2.3 | 83.1 / 82.8 | **85.4 / 85.1** | 31 / 46 |

DirectShow has no 4K60 NV12 mode on this card. The DirectShow "device → callback" value is approximate (stream time plus graph start time); the callback → Present column does not depend on it. Present return is not screen latency.

- Audio was off in these runs; A/V sync, colour accuracy, HDR, other cards and other GPUs are untested. Raw data and scripts: `scripts/acceptance/capture-backend-ab.py`, `scripts/acceptance/capture-thread-profile.py` and the `capture-llano-*-vfg` scenarios in `tests/integration/PresentationPacingTests.cpp` (paths in the scripts are specific to the maintainer's machine).

## Upstream base · 2.2.7

- Bilibili, YouTube and Twitch links with a chat overlay, IPTV playlists, recording that continues when fullscreen is left, a G-SYNC/VRR black-screen fix, HDR overlay brightness and capture profiles.
- Rebuilt fixed-refresh frame pacing (`DisplayLockedPacing`) across 60/120/144/180 Hz displays, true DXGI scanout FPS + monitor-agnostic 200 ms 1% low, and eliminated false FG scheduling downgrades.
- Unified NVIDIA and AMD under default-on DirectML + HLSL Performance Optimized VFG with Flash-LDS fused `FGX_Medium` shaders.
- Upstream also includes GameSub, Dolby Vision/HDR, GPU compatibility, OBS virtual camera, CLI/IPC, and 10-language UI changes. This fork excludes PS5, Xbox and PC (Moonlight) streaming.

[Upstream 2.2.7 release notes](https://github.com/Likely7/Veyra-NRVideo/releases/tag/v2.2.7)

## Highlights

**NR controls:** each NR layer's **Enhancement delta → Total strength** now reaches 5. **Picture control** defaults off; enable it and select Automatic or Manual. Automatic values now adapt separately to styles 0/1/2, with an amount slider (0 retains raw strength, 1 applies full correction). The nine manual controls cover hue, chroma, neutral tint, source color retention, lightness retention, shadows, highlights, local compression and temporal stability. **Use this style’s automatic values** provides a manual starting point. Switching modes keeps manual values; turning control off preserves the original residual algorithm. Five extrapolates one inference's residual, and protection reduces the corresponding changes; it cannot promise full gain five with no artifacts on every video. Presets, List/Node sessions, PNGs and video exports share the settings. [Local validation and known limits](docs/history/reports/NR_STRENGTH_PROTECTION_EXECUTION_2026-10-05.md).

- **Rebuilt interface:** Home, Cinema, Professional List, Nodes, Colour, Export and Settings; Simplified/Traditional Chinese, English, Japanese and Korean.
- **Node editing and layered NR:** executable connections, independent NR/colour parameters, separate List/Node configurations, sessions and presets.
- **New export workflow:** editable ordered queue, trimming, MP4/MKV, multiple audio/embedded subtitle tracks, cancellation/retry and completion sound.
- **Enhancement and compatibility:** SF310.9.16 performance/legacy models, NVIDIA original for RTX50 and AMD lmxxf, DLSS/XeSS/FSR options, capture improvements and a persistent OBS Game Capture switch with restart confirmation. Full details are in the Release.

## Install and upgrade

Windows 11 x64 and DirectX 12 are required; GPU and capture drivers are installed separately. The **NVIDIA** package is the tested one. An **AMD** package is provided too, but it **has not been tested on an AMD GPU**: the maintainer has no AMD card, so please [report](https://github.com/justchillman/Veyra-NRVideo-MF-ScalingFilter/issues) how it works for you.

1. Download `Veyra-MF-2.2.7-mf.3-NVIDIA-win64-portable.zip` (or `Veyra-MF-2.2.7-mf.3-AMD-win64-portable.zip`, untested) from [this fork's Releases](https://github.com/justchillman/Veyra-NRVideo-MF-ScalingFilter/releases/latest) and compare its SHA-256 with `SHA256SUMS.txt` (AMD: `SHA256SUMS-AMD.txt`).
2. Extract to a **new folder** and run `Veyra.exe`. Do not extract over an existing Veyra folder.
3. Alternative: use the small overlay ZIP with `Apply-Veyra-MF-Overlay.ps1` and the official upstream 2.2.7 ZIP for the same GPU vendor.

Each full portable uses the official 2.2.7 package for its GPU vendor as its base. `OVERLAY-MANIFEST.json` lists the fork replacements, including the player, launcher, QML, shaders and translations. Upstream and third-party runtimes are included unchanged under their own licences (`app/licenses/`); this fork has not independently audited their redistribution rights. See `FORK-NOTICE.md` in the package.

Start with effects off, check picture/sound, then enable effects individually. High resolution, layered NR and frame generation increase GPU/VRAM requirements.

**The 1.4.4 UI guide is obsolete.** Version 2.0 uses separate settings. Retain the old version for rollback; do not overwrite the new package with old `veyra.ini`, an entire `runtime_local` folder or mixed DLLs.

**Keep your settings when moving to this fork.** There is no Setup installer or in-app updater in this fork. For a new portable folder, copy `runtime_local/user-data-2.0.0` and custom `runtime_local/luts` from the old copy. Settings → About shows the data location for custom paths.

## Using Veyra

For recorded radio shows and podcasts, Veyra can match [prepared subtitles against local audio fingerprints](docs/RADIO_PODCAST_SUBTITLES.md).

### Sources and pages

Home offers files, capture card and screen capture. Files/images can also be dropped into the window. Move to the bottom edge to reveal navigation between Home, Cinema, Professional, Colour, Export and Settings.

**Screen capture** is for viewing video from a window or display. Choose **Continue to capture** in the notice to select a source. Mouse click-through has been removed. For PC games, older titles and emulators, see [Magpie Experimental](https://github.com/SAOG0721/Magpie).

- Cinema prioritises the picture with a floating source/transport/audio/fullscreen bar, optionally hidden in settings.
- Professional List has Picture, Frame generation, Colour, Sound and Display tabs. The order strip locates effects; bottom panels report source/output, GPU stage time and load.
- Click a file's picture to pause/resume; left/right arrows seek five seconds. Double-click or use the fullscreen button. The fullscreen top-edge bar switches Cinema/Professional; **Home** opens quick controls in fullscreen List mode, **Ctrl+L** locks controls. Shortcuts are configurable.
- Enhancement hotkeys: **Ctrl+Alt+PgDown / PgUp** next / previous preset, **Ctrl+Alt+G** cycle the frame generation multiplier (only values the current backend offers), **Ctrl+Alt+F** frame generation, **Ctrl+Alt+S** SR, **Ctrl+Alt+N** all NR layers, **Ctrl+Alt+C** compare on/off. Each change is confirmed on screen (not in recordings, replay or the virtual camera). They can be rebound in Settings → Shortcuts but not cleared; if an older custom binding already uses one of these keys, that action keeps it and the new one starts unbound until you set it. They do nothing while a text field has focus. On keyboard layouts that type letters with AltGr, or with other apps that own Ctrl+Alt hotkeys, rebind them.
- Use Screenshot and the preset menu to save pictures and personal settings. No imposed built-in quality presets.

### List mode

The NR version selector offers RTX20–50 · SF310.9.16, RTX50 · NVIDIA original and RX 7000 / 9000 · AMD NR (experimental; routed to RedDuke/lmxxf by GPU) in both List and Node mode. SF defaults to performance modelB; disable Use performance model for legacyA. The control is disabled for NVIDIA original; AMD0.44 selects Small when enabled(default) and Original when disabled. Model selection is saved per layer. Lecram/oldSF-v2 settings migrate to SF. Unsupported versions remain visible but gray; switching supported versions updates the entire NR chain. AMD NR requires driver HIP 7. Video export uses at most internal 1080p inference and composites to the original output size; this is not native 4K NR and image exports retain the native model pixel budget. Version2.1.1 processes AMD native-HDR NR through an SDR-linear proxy and reconstructs the result over the HDR base ([2.1.1 details](docs/RELEASE_NOTES_2.1.1.md)). See [current runtime identities](docs/history/releases/BUILD_2.1.0.md).

Select List at the top of Professional. Enable SR, NR or RTX Video HDR as needed. Up to four NR layers have independent internal resolution, strength and parameters. The master switch disables all layers and restores their previous enabled states.

List mode's global NR protection region excludes every NR layer inside it while retaining non-NR effects, useful for HUDs/subtitles. Colour controls include basic adjustments, curves, mixer, wheels, LUTs and colour presets.

Choose a supported FG backend/multiplier and check cadence, display sync, low-queue mode and output cap. Original/enhanced comparison temporarily pauses FG; leaving it resumes FG. Submitted FPS is not physical display FPS or end-to-end latency.

### Live translation and one-shot screen translation

- **Live:** In **Live translation**, select the on-screen text source and **Overlay on source** to place translations over the original text. Choose **Whole picture**, a subtitle band or **Custom Area**. The settings dialog outlines the read area on the preview and can be dragged by its title bar. Moving text can be followed, and animated dots mark blocks waiting for translation. Press **S** to hide or show live translations.
- **Languages read on the picture:** English and Japanese (since 2.2.7-mf.3). For Japanese, set **Source language** to **日本語 (Japan)**; **Detect source language** reads English only. Japanese needs the Windows Japanese OCR pack: Veyra offers to install it when it is missing. Vertical text is not supported.
- **Sentences and dialogues:** The lines of a sentence are translated as one text, in every read area, as a caption or over the source. When a dialogue changes faster than it can be translated, its lines are queued and shown in order. For fast dialogue, a subtitle band or **Custom Area** is read more often than **Whole picture**.
- **On demand:** Press **C** to translate the current picture once, even with live translation off. If live OCR is reading part of the picture, **C** skips its area to avoid duplicate boxes. When live OCR is already reading **Whole picture**, **C** is unavailable.
- **Display time:** Adjust **Screen translation display time** separately from the live overlay’s **Keep translation after source disappears** setting. A tap starts the timer when the translation appears. If you hold **C** while it appears, the timer starts when you release the key. Shortcuts can be changed in **Settings → Shortcuts**.

### Scaling Filters for console capture

In **Professional → List → Quality → Scaling Filter**, turn on the switch, pick a filter, and adjust **Strength**. The switch is off by default. Strength is saved per filter: **0%** bypasses it, **100%** is its normal effect, and **200%** emphasizes the effect without increasing the output resolution.

| What you want | Filters |
| --- | --- |
| General scaling | SGSR, BCAS |
| Clearer line art or cel-shaded games | Anime4K (DoG), Anime4K Restore CNN (S), Anime4K Upscale CNN x2 (S) |
| Smoother edges on retro sprites | xBR, xBRZ 2×, ScaleFX 3×, HQ2x, LQ2x, Super Eagle, Super 2xSaI, 2xSaI |
| Preserve a hard pixel look | Sharp Bilinear, Integer, Nearest Neighbor |

**Try it with 1440p60 NV12 capture → AI SR 4K → 4K display:** set **Anime4K Restore CNN (S)** or **Anime4K (DoG)** to **100%** and toggle the switch to compare. The filter can still change the preview when AI SR already fills the display. It does not change the capture format, AI SR target, recordings, replay, virtual camera, or export.

Retro filters work with the pixels available from HDMI, not the game's original render buffer. If the console already scaled the game, the original pixel grid may no longer be recoverable. The Anime4K CNN and retro modes are **SDR-only**; for HDR use **Sharp Bilinear, Integer, or Nearest Neighbor**. Comparison mode and XeSS-owned presentation bypass these filters. See [processing limits and test results](docs/PRESENTATION_SCALING_FILTERS.md).

### Node mode — build a processing chain

Select Nodes at the top of Professional. This is an executable chain editor:

1. Keep a valid connected path from input to output. Right-click blank canvas or choose Add node.
2. Drag an output port to an input port, or click the two ports in order. Drop a node on a wire to insert; drag it away or release with **Alt** held to disconnect.
3. Edit parameters inside nodes. NR/colour nodes have independent settings and supported positions before/after SR. Right-click to delete, duplicate or reset. A duplicate is an independent **disconnected copy** until connected.
4. **Middle-drag to pan, wheel to zoom.** Fit/auto-layout organise the graph. “Draft not running” means invalid/disconnected edits, not that every visible node executes.
5. Optical flow is shared after input; SR is a single instance. RTX Video HDR stays before final FG; select one DLSS/XeSS/FSR backend. This is not an arbitrary branching/mixing graph.
6. List and Node settings, presets and sessions are separate. Returning to List restores its settings and retains the node graph. Switching rebuilds processing and may briefly pause the picture.

**Node mode does not support offline export or List mode's global NR protection region.** Switch to List and verify its effects before exporting; graphs are not silently converted.

### Capture

| Source | Setup |
|---|---|
| Capture card | Select device, resolution, rate, then a supported pixel format and audio input. Close competing apps. Match PQ/HLG/709 and Limited/Full to the signal. Magewell Pro Capture has a dedicated low-latency option. |
| Screen | Select a window/display; avoid recursively capturing Veyra itself. |

Pausing capture freezes the preview while keeping the session, not the host game. Physical hardware and HDR need individual validation.

### Export

Use **List mode**, confirm effects, then open Export. Add/reorder files, edit individual jobs, trim, select MP4/MKV and encoding quality, and keep all or selected audio/subtitle tracks.

Keep all skips unsupported tracks with a notice; explicitly choosing an incompatible track is an error. Pause/cancel/retry and completion sound are available. Defaults are VBR 8 Mbps and closing playback on export to free GPU resources, both adjustable. Live FG does not imply every backend supports offline FG; follow accepted export settings.

### OBS and settings

For OBS Game Capture, enable **Settings → General & appearance → OBS Game Capture compatibility**. Saved immediately: Yes restarts now; No applies next launch. Finish exports before restarting. Software UI rendering simplifies some shadows/blur; video enhancement stays on GPU. Game Capture targets **video**; use Windows 10 (1903+) Window Capture for the whole UI.

**Settings → General & appearance → Resume last source at startup** is opt-in. It restores the movie position or saved capture device, format, rate and audio selection. Startup page is configurable. Use the playback-speed button in Cinema or Professional for 1× / 1.5× / 2× / 3×; this does not speed up live capture/streams or offline exports.

**Monitoring compatibility** defaults to Auto: when RTSS (MSI Afterburner OSD) is running at launch, the interface uses software rendering and its OSD appears on the video only. If RTSS starts later, restart Veyra when prompted. Using RTSS with OBS Game Capture requires RTSS’s “Use Microsoft Detours API hooking” option for Veyra, or use OBS Window Capture.

**Settings:** select a compute GPU, optionally enable RTX50 DLSS performance mode or variable refresh, and view version information. **About → Check for updates** looks for a newer Release of this fork. Douyin Live Companion detection uses a software interface at launch and temporarily caps requested realtime GPU priority at High while it is running, restoring the requested value afterwards.

Settings include language/scale, shortcuts, monitoring GPU, audio devices and component info. Report GPU/driver, media, effects, time and `logs/veyra-qml.log`; include a crash `.dmp` if available. Review private data before sharing.

## Limitations

RTSS compatibility was verified locally with RTSS 7.3.7 on an RTX 5070; GamePP and other overlay/hardware combinations remain unverified. Console/VRR capture still needs field retesting. RTX 30/40 community NR/FG, FSR 4 ML hardware, some NR TDR/VRAM-growth reports and cross-device streaming retain unresolved/unverified cases. See the Release. Community runtimes are not vendor certification or a complete official DLSS 5 integration.

## Architecture

```mermaid
flowchart TD
    UI[Qt Quick / QML pages] --> Bridge[Shared Bridge / settings / sessions / presets]
    Sources[Files / links / capture / screen] --> Source[FrameSource: frames, timestamps, colour]
    Bridge --> Graph[Shared EnhanceGraph: valid chain]
    Source --> Graph
    Graph --> Effects[Multiple NR / single SR / colour / Video HDR]
    Effects --> Live[Live preview: optional final FG]
    Live --> Present[Native D3D12 video window]
    Effects --> Export[List offline export / screenshots]
    Export --> Sink[Encoding and muxing / image files]
    Bridge --> Queue[Export queue: per-job settings snapshot]
    Queue --> Export
```

QML renders UI; native D3D12 renders video. List/Nodes share the engine, disconnected drafts do not execute, and export does not record the preview window.

## Source and build

ANR host source is traceable; beta runtime files are excluded under upstream restrictions.

Developer entry: [current documentation](docs/README.md), [build and validation](docs/DEVELOPMENT.md), [UI code responsibilities](docs/ARCHITECTURE.md). Historical task notes are indexed separately.

Original code: [GPL-3.0](LICENSE) with GPL-3.0 Section 7 additional SDK linking permissions ([NOTICE.md](NOTICE.md)). The retained upstream source and third-party notices must be reviewed for the actual components included in any distribution. [Third-party notices](THIRD_PARTY_NOTICES.md), [upstream 2.2.7 source](https://github.com/Likely7/Veyra-NRVideo/releases/tag/v2.2.7) and this repository for the fork. Source Git excludes proprietary runtimes/models. Release manifests audit publisher files, not hash-lock user DLL replacements.

## Support

For problems specific to this fork (Media Foundation capture, packaging, updater changes), [open an issue here](https://github.com/justchillman/Veyra-NRVideo-MF-ScalingFilter/issues) rather than contacting the upstream author. The links below belong to the **upstream** project and its author.

<p align="center">
  <a href="https://discord.gg/qetVZTRkC"><img src="https://img.shields.io/badge/Discord-Join%20Community-5865F2?style=for-the-badge&logo=discord&logoColor=white" alt="Join Veyra on Discord" height="36"></a>
  &nbsp;&nbsp;
  <a href="https://www.patreon.com/cw/Likely7" title="Patreon 主页 / Creator page"><img src="https://raw.githubusercontent.com/Likely7/Veyra-NRVideo/main/docs/images/support/patreon-home.svg" alt="Patreon 主页 / Creator page" height="36"></a>
  &nbsp;&nbsp;
  <a href="https://www.patreon.com/Likely7/posts/buy-me-coffee-175018110" title="请我喝杯咖啡 · US$5 / Coffee support"><img src="https://raw.githubusercontent.com/Likely7/Veyra-NRVideo/main/docs/images/support/patreon-coffee.svg" alt="☕ 请我喝杯咖啡 · US$5 / Coffee support" height="36"></a>
</p>

<p align="center">
  Patreon 主页查看作者动态；☕ 咖啡按钮直达 US$5 赞助页面。<br>
  Visit the creator page for updates, or open the US$5 coffee support page.
</p>

<p align="center">
  <img src="https://raw.githubusercontent.com/Likely7/Veyra-NRVideo/v1.4.0/docs/images/1.4.0/donate-wechat.jpg" alt="WeChat donation" width="220">
  &nbsp;&nbsp;&nbsp;&nbsp;
  <img src="https://raw.githubusercontent.com/Likely7/Veyra-NRVideo/main/docs/images/community/qq-group-2-20261202.png" alt="Veyra DLSS5 QQ group 2 (1135616840)" width="220">
</p>

The left QR code is for optional WeChat donations. The right QR code joins Veyra DLSS5 QQ group 2 (1135616840).
