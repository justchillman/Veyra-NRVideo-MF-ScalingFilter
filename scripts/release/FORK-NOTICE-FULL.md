# Veyra-NRVideo-MF fork notice (full portable package)

This is an **unofficial fork** of [Likely7/Veyra-NRVideo](https://github.com/Likely7/Veyra-NRVideo)
2.2.7 (NVIDIA portable package), GPL-3.0-only like upstream (`LICENSE`, `NOTICE.md`). Not
endorsed by the upstream author.

## Contents and licences
Apart from the files listed in `OVERLAY-MANIFEST.json` (fork player, launcher, QML,
shaders and notices) and the package notices/inventory, the payload is carried over
from the official upstream 2.2.7 NVIDIA ZIP
(SHA-256 `88e885d700775a23e3b74984df49e75db18b2a964aea2383e43f7fdef76a5246`).
Upstream and third-party runtimes (NVIDIA, Microsoft DirectML/ONNX, Qt, FFmpeg, libdovi,
Moonlight and others) are redistributed unchanged under their own licences, which remain
in `app/licenses/`. This fork has **not independently audited** those redistribution rights;
they follow the upstream package. If you are a rights holder with a concern, open an issue
and the affected files will be removed.

## Fork changes
- Based on the full upstream Veyra 2.2.7 since 2.2.7-mf.1 (GPL-3.0). It replaces the selected 2.2.6 backports of the 2.2.6-mf series and adds the rest of 2.2.6 and 2.2.7, among them: Bilibili/YouTube/Twitch links
  with chat overlay (the resolver tools are downloaded only when you ask for them), IPTV, recording that goes on when leaving fullscreen, no more black-screen loop with G-SYNC/VRR, HDR overlay brightness, capture devices listed in a
  separate process (the Media Foundation format list as well), audio correction for slow USB capture clocks, HUD lock and minimap handling for VFG, Polish. Startup music was removed upstream.
- Media Foundation capture backend (NV12, YUY2, RGB24, MJPEG; MJPEG/H.264/HEVC compressed
  paths), SDR transfer choices, MJPEG/VFG scheduling fix.
- PS5/PS4 Remote Play, Xbox and Moonlight/Sunshine PC streaming are not built in this fork.
- The update check (2.2.6-mf.5) asks this repository's latest Release and only announces it; since 2.2.7-mf.2 in a pop-up whose button opens
  the Release page. In-app installing and launcher cleanup stay disabled.
- 2.2.7-mf.2: the C, S and V keys also work with a Thai (or other non-Latin) keyboard layout; "Report a problem" opens this repository.
- 2.2.7-mf.3: Live translation reads Japanese text on the picture (Windows OCR; Veyra can install the Windows Japanese OCR pack after you
  confirm it). The source languages for text on the picture are Detect (reads English), English and Japanese.
- Fix: non-ASCII media paths opened from the command line.
- Preview scaling: 16 filters with independent strength, including Anime4K CNN and retro filters.
  See `app/docs/PRESENTATION_SCALING_FILTERS.md` and `app/THIRD_PARTY_NOTICES.md`.
- Live translation, "Overlay on source": the translation is drawn over the text it was read from (Blur or Smudge background),
  follows moving text, can hide with the S key, offers a local translation model choice, OCR detail, text outline and
  black/white letters by the source's brightness; a wave of dots shows text waiting for its translation.
- C key: translates everything on the picture once, over its source, with its own display time (also while the live
  translation is on, outside its area to read). Hold it to keep the translation until the key is let go.
- Live translation settings: the area that is read is outlined on the video while the dialog is open (Custom Area), and the
  dialog can be dragged by its title bar.
- Performance and stability parts taken from upstream Veyra 2.2.6 (GPL-3.0): VFG DirectML graph replay (lower CPU, no queue-reference growth; output identical in the offline A/B), a steadier 2x capture phase budget,
  capture preview clock corrections that keep NR/FG history, loops that wake at once on pause/seek/settings/stop, a per-app NVIDIA "Prefer maximum performance" driver profile for this exe only
  (opt out with VEYRA_NO_NVIDIA_POWER_PROFILE=1; VEYRA_VFG_DML_NO_GRAPH_REPLAY=1 restores the previous VFG path), and a cheaper QML cache check at startup.
- More backports from upstream Veyra 2.2.6 (2.2.6-mf series): the NR anti-flicker tier follows the pass that actually runs (with LowFrequency history/texture fixes); centred chroma siting for YUY2/UYVY/YVYU,
  also read from Media Foundation (MF_MT_VIDEO_CHROMA_SITING); a stale move marker no longer pins a fullscreen buffer to the small window size; interlaced MPEG-2 field handling and AC-3 recovery after an MPEG-PS seek
  (local files); presets, VFG resolutions/performance mode, enhancement, audio and export choices are saved and restored per scope across presets and restarts.
  The C-key screen translation sizes its letters like "Match source text" (2.2.6-mf.2).
- Screen translation reworked (2.2.6-mf.3), one core for the live translation (every area to read, as a caption or over the source) and the C key: several looks at the picture are put together word by word;
  the lines of a sentence are translated as one text, list entries and two-line titles are kept apart; white subtitles over a moving picture are read. The next line of a dialogue never gets the old translation,
  and lines that change faster than they are translated are queued and shown in order. A chat model's reply is not taken for a translation. The C key reads faster and its translation no longer flickers.
- Overlay on source starts with new defaults (2.2.6-mf.4): text size matching the source, no limit on the blocks, 0.0 s hold, black or white text by the source's brightness, smudge background, no shadow, a 1 px outline of colour Auto.
  Choices you made earlier are kept.
- Overlay on source holds still (2.2.6-mf.4): labels over a moving picture no longer jump, change size, pile up or change their wording from read to read; the description of the next item in a list replaces the
  last one's translation even when the two are worded much alike; coloured words inside a white sentence are read in their place. English text is checked against the Windows spelling dictionary when it is installed.

## Known limits
- Maintainer tested on one LCC5046B card at 1080p60 (the four formats) with an earlier
  build; this exact package was not run on capture hardware. No latency/CPU improvement
  is claimed. HDR, interlaced, other cards/GPUs untested.
- Built against FFmpeg 9.0.1 headers; runs with upstream's 9.0.2 runtime (basic playback verified).

Provenance of the MF code: `docs/MF_PROTOTYPE_PROVENANCE.md` in the source.
Corresponding source: this repository at the tag recorded in `OVERLAY-MANIFEST.json` (and its descendants).
Upstream corresponding source: https://github.com/Likely7/Veyra-NRVideo/releases/tag/v2.2.7
