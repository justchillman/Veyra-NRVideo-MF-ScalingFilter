# Merge of upstream Veyra 2.2.7 for 2.2.7-mf.1 (branch `feature/upstream-2.2.7`, from `main` 014c174f = 2.2.6-mf.5)

A real `git merge` of upstream tag `v2.2.7` (41c34fad), not a selection. Merge base 4be50a12 (2.2.5 line); 35 files conflicted. The fork now has all of upstream 2.2.6 and 2.2.7 in its history,
so the next upstream version can be merged the same way. Upstream is read only; its tags are kept as `refs/upstream-tags/*` (local).

## How conflicts were settled
- Parts the fork had already ported from 2.2.6 (presets, NR tiers, deinterlacer, AC-3 after seek, stale move marker): the fork's version stays (it holds review fixes upstream does not have), plus upstream's 2.2.6 -> 2.2.7 changes.
- `GpuOverlayPass` / `OverlayComposite.hlsl`: three layers (danmaku/chat is new) and HDR overlay nits from upstream; the fork's blur keeps its own four descriptors behind the layers' twelve and its 16 root constants.
- `VfgAmdDmlBackend`: upstream's version (native DirectML is used on AMD only) with the fork's non-spinning ORT thread, `VEYRA_VFG_DML_NO_GRAPH_REPLAY=1` and the retry with plain ORT when graph replay is refused.
- Capture queries run in upstream's separate probe process. `--media-foundation` (last argument) asks it for the Media Foundation list.
- `i18n/catalog.json`: upstream's 11 languages plus the fork's 59 strings, Polish added (machine-written, not reviewed by a native speaker).
- Kept as the fork had it: no PS5/Xbox streaming, update check of this repository only, no in-app installer, README files.

## Fixed on the way
- Capture profiles (new from upstream) did not know the backend: a profile saved with Media Foundation could not be loaded while DirectShow was selected, and the other way round. The profile's format key decides now (test added).
- `CineBar.qml` still referred to the removed console stop button (a QML ReferenceError since the fork removed it).

## Validation (RTX 4080, 60 Hz display, LCC5046B with a live signal)
- Unit/integration tests that run without external fixtures pass; every other test ends as it does in the 2.2.6-mf.5 build (missing arguments, fixtures or runtimes). QML quick tests: 565 pass, 21 fail, all of them ask for the PS5 stop button this fork does not have.
- Real 60 Hz gate, VFG 2x, 4K30 clip, 30 s, interleaved: 2.2.6-mf.5 passed 1/3 (low1 = 30 fps in the other two), this build 3/3; scan-out drops 0 in all six.
- LCC5046B 2560x1440 60 fps, about 40 s per run, full screen: MF NV12 + VFG, DirectShow NV12 + VFG, MF NV12 + NR + SR 4K + SMAA + VFG, MF MJPEG + NR + VFG: all pass, capture drops and capture age like 2.2.6-mf.5.
- The packaged player opened a 4K30 clip with a copy of the user's 2.2.6-mf.5 settings: no warning or error in the log.
- Capture profile saved and reloaded ten times from the real card, with the other backend selected in between.

## Not validated
AMD hardware; HDR capture; online links (Bilibili/YouTube/Twitch), IPTV and danmaku; recording across a fullscreen change; G-SYNC/VRR; the translation of a real game by eye; long runs; latency to the screen.
