# แผน: Live Translation — Translation position แบบ "Overlay ทับตำแหน่ง Source"

วันที่: 2026-12-19 · ฐานโค้ด: `main` @ `44bf1386` · สถานะ: **ระยะ 1 และระยะ 2 (Blur + Smudge) ทำแล้วบน branch `feature/live-translation-overlay` (commit แล้ว ยังไม่ push) — ขั้น 6 (ตรวจสอบเป็นระบบ/วัดผลกระทบ) ยังไม่ทำ — ดูหัวข้อ 8–9**

## 1. เป้าหมาย

เพิ่มตัวเลือกที่ 3 ใน **Translation position** (ตอนนี้มี `Auto`, `Custom position`) คือ **Overlay on source**
- วางซับแปลทับตำแหน่งที่ข้อความ Source แสดงบนจอ
- ใช้ได้เมื่อผู้ใช้เลือก **Area to read = Whole picture** เท่านั้น เพราะต้องตรวจ Text ทั้งภาพ
- เมื่อเปิด Fullscreen (หรือ resize / zoom / pan / หมุนภาพ) ตำแหน่งต้องไม่เพี้ยน
- มีตัวเลือกพื้นหลังซับ: **Text only**, **Blur**, **Black box**

## 2. สิ่งที่สำรวจพบในโค้ดปัจจุบัน

| ส่วน | ไฟล์ | ข้อเท็จจริง |
|---|---|---|
| UI | `qml/Veyra/LiveTranslationDialog.qml` (~L57, L563–600) | Position เก็บใน pref `liveSubtitlePosition` (0=Auto, 1=Custom), `liveSubtitleX/Y` (0–100). Area to read เป็น enum `ScreenRegion` ใน `LiveTranslation.h:60` (`WholePicture` = 3) |
| Pref | `src/ui/bridge/Preferences.cpp:397-403` | ช่วงค่าที่ยอมรับ `liveSubtitlePosition {0,1}` ต้องขยายเป็น `{0,2}` |
| OCR | `src/engine/ScreenTextCapture.cpp` | อ่านจาก **graph output (ก่อนวาด overlay)** จึงไม่มีปัญหา OCR อ่านซับแปลของตัวเองกลับ. Whole picture = `centeredOnly=false`, interval 600 ms (`LiveTranslation.cpp:331`), ย่อภาพให้กว้างไม่เกิน 1920 px (`kMaxOcrWidth`) |
| **ข้อจำกัดหลัก** | `ScreenText.h`, `ScreenTextCapture.h` | OCR ได้ `Word` + `Rect` + `line` แต่ **ทิ้งตำแหน่งทั้งหมด** `clean()` รวมทุกคำเป็น **สตริงเดียว** (`ScreenTextStatus.text`) → ไม่มีตำแหน่งให้ overlay และเมื่อใช้ Whole picture ข้อความ HUD/เมนู/ฉากจะปนเป็นประโยคเดียว |
| Pipeline แปล | `src/ui/LiveTranslation.cpp:640-700`, `CaptionPresenter.h` | รองรับ "ประโยคเดียวต่อครั้ง" (`screenCurrent_`, `screenPresenter_` ตัวเดียว, ส่ง request ทีละอัน). Presenter ยอมให้คำแปลที่มาช้า **แสดงต่อได้สูงสุด 3 วินาทีหลัง Source หาย** (ถูกสำหรับซับล่างจอ แต่ผิดสำหรับ Overlay) |
| วาดซับ | `src/ui/bridge/Subtitles.cpp:~445`, `apps/veyra/ui/SubtitleOverlay.cpp` | Rasterize ด้วย GDI+ เป็นภาพ BGRA เดียว (tight-crop) แล้วส่ง `displayOverlays().subtitles` ให้ `GpuOverlayCompositor` วาดบน swapchain. `SubtitleView.liveX/liveY` ใช้ตำแหน่งแบบ % ภายใน "film area" ของวิดีโอ. มี `view.background` (กล่องพื้นหลังทึบ) อยู่แล้ว |
| **ตัวช่วยสำคัญ** | `include/veyra/engine/PreviewView.h` | `displayPoint(u,v,cw,ch,iw,ih)` แปลงพิกัดนอร์มัลไลซ์ของภาพต้นทาง → พิกเซลบนจอ **รวม** letterbox, zoom, pan, fit/fill/native, adaptive-wide, การหมุน, integer scale. นี่คือกุญแจที่ทำให้ Fullscreen ไม่เพี้ยน |
| GPU | `src/engine/GpuOverlayPass.cpp` | Compositor วาดภาพ overlay แบบ alpha blend ธรรมดา **ไม่เห็นภาพวิดีโอข้างหลัง** → GDI+ ทำ Blur พื้นหลังเองไม่ได้ ต้องเพิ่ม GPU pass |
| ช่องโหว่ cache | `SubtitleOverlay.cpp:61` | signature ของ rasterizer รวมเฉพาะ `zoom/centerX/centerY/videoW/H` **ไม่รวม** `mode`, `displayAspect`, `quarterTurns`, `adaptive*` → ถ้าใช้ตำแหน่งตาม preview ต้องเพิ่มค่าเหล่านี้ ไม่งั้นซับค้างตำแหน่งเก่าเมื่อเปลี่ยนโหมดภาพ |
| Capture/Virtual camera | `Subtitles.cpp:~490` | มี overlay แยกสำหรับ Recording/Replay/VirtualCamera (ใช้ `PreviewView{}` ปกติ) |

## 3. การออกแบบ

### 3.1 เก็บตำแหน่งเป็นพิกัด **นอร์มัลไลซ์ของภาพต้นทาง** (หลักที่ทำให้ Fullscreen ไม่เพี้ยน)
- Engine เก็บกล่องของแต่ละบล็อกเป็น `(u0,v0,u1,v1)` ∈ [0,1] ของ frame ที่ OCR อ่าน
  `u = (x0_crop + word.x * factor) / frame.width` (ต้องเพิ่มการเก็บ `y0` ใน slot ด้วย ตอนนี้เก็บแค่ `left=x0`)
- **ห้ามเก็บเป็นพิกเซลจอ** ตำแหน่งบนจอคำนวณใหม่ทุกครั้งที่วาดผ่าน `PreviewView::displayPoint` ด้วยขนาด canvas ปัจจุบัน (`dispW×dispH` จาก `displayOverlays().subtitles.extent`)
- เมื่อหมุนภาพ 90° แปลงสองมุมแล้ว min/max เป็นกล่องใหม่
- ผล: สลับ Fullscreen / Windowed, เปลี่ยน monitor/DPI, ultrawide letterbox, zoom, pan ได้ตำแหน่งถูกโดยไม่ต้อง OCR ใหม่
- Recording/VirtualCamera ใช้ชุดกล่องเดียวกันกับ `PreviewView{}` (identity)

### 3.2 Engine: ส่ง "บล็อกข้อความ" แทนสตริงเดียว
- `ScreenText.h`: เพิ่ม `groupBlocks(words)` — รวมคำเป็นบรรทัด (ใช้ `Word.line` + ระยะ y) แล้วรวมบรรทัดที่ชิดกัน (ช่องว่างแนวตั้ง < ~1.2× ความสูงบรรทัด และซ้อนทับแนวนอน) เป็นบล็อก. เป็น C++ พกพาได้ ไม่มี Windows → ทดสอบใน `ScreenTextTests.cpp`
- `ScreenTextStatus` เพิ่ม `std::vector<ScreenTextBlock> blocks` (`text`, `u0,v0,u1,v1`, `confidence`, `id`)
- `LineTracker` ปัจจุบันติดตามประโยคเดียว → ทำ tracker ต่อบล็อก จับคู่บล็อกรอบใหม่กับบล็อกเดิมด้วย (ข้อความคล้าย `similar()` + กล่องซ้อนทับ IoU) เพื่อให้บล็อกที่ขยับเล็กน้อยไม่ถูกแปลใหม่
- กรองบล็อกที่ไม่ใช่ข้อความ: ตัวเลข/สกอร์/HUD สั้นเกิน, `looksLikeWords`, จำกัดจำนวนบล็อกที่แปลต่อรอบ (ค่าเริ่ม 6)
- โหมดเดิมของ Whole picture (ซับรวมเป็นบรรทัดเดียว) ต้องคงพฤติกรรมเดิมเมื่อไม่ได้เลือก Overlay

### 3.3 LiveTranslation: แปลหลายบล็อก + นโยบายแสดงผลเฉพาะ Overlay
- คิวแปลต่อบล็อก (ยังจำกัด 1 request พร้อมกันสำหรับ local model; ลำดับความสำคัญ = บล็อกใหญ่/ใกล้กลางจอก่อน) ใช้ `cache_` เดิมตามข้อความ
- นโยบาย Presenter สำหรับ Overlay: ผู้ใช้ตั้ง **เวลาค้างหลัง Source หาย** ได้ (pref `liveOverlayHoldSeconds`, 0–5 วินาที, ก้าว 0.1, ค่าเริ่ม 0.8 s ≈ 1 รอบ OCR). แสดงคำแปลตลอดที่ Source ยังอยู่บนจอ และค้างต่ออีกตามค่าที่ตั้งหลัง Source หาย แล้วซ่อน. คำแปลที่มาถึงหลังพ้นเวลานี้ **ทิ้ง** (ไม่ใช้กฎ 3 วินาทีของซับล่างจอ). ค่า 0 = ซ่อนทันทีที่ OCR ไม่พบ Source (ระวังกะพริบเมื่อ OCR พลาดรอบเดียว จึงมี debounce ขั้นต่ำ 1 รอบอ่านเสมอ)
- ถ้า Source ขยับ → ใช้คำแปลเดิมที่ตำแหน่งใหม่ ไม่แปลซ้ำ
- `DisplayCaption` เพิ่มรายการ `overlayBoxes` (ข้อความแปล + กล่อง u/v) ใช้เฉพาะโหมดนี้

### 3.4 Rasterizer / การวางตำแหน่ง
- `SubtitleView` เพิ่ม `std::vector<OverlayBox>` และ `overlayMode`. ใน `SubtitleOverlay.cpp` แปลงกล่องด้วย `displayPoint` (ต้องมี `PreviewView` + `videoWidth/Height` + `dispW/dispH` ที่มีอยู่แล้ว) แล้ว clamp ในพื้นที่วิดีโอ (ไม่วางบนแถบดำ)
- ขนาดฟอนต์ มี 2 โหมด (pref `liveOverlayFontMode`): **0 = ใช้ Font size เดิม (ค่าเริ่ม)** ตามสไลเดอร์ Font size ของซับ Live translation; **1 = ตามความสูง Source** (× ~0.85 ปรับให้ข้อความแปลพอดีกล่อง). ทั้งสองโหมดยังตัดบรรทัด/ขยายกล่องตามด้านล่างนี้ (ขยายกว้างได้ ~1.3× กึ่งกลางเดิม, ตัดบรรทัดตาม "Maximum translated lines"), ขั้นต่ำ ~14 px บนจอ. ใช้หน่วยพิกเซลจากความสูงกล่อง ไม่พึ่ง DPI เพื่อไม่เพี้ยนเมื่อเปลี่ยนจอ
- ป้องกันกล่องชนกัน: ถ้าซ้อนกันให้เลื่อนกล่องล่างลง
- ขยาย `signatureOf` ให้รวม `mode`, `displayAspect`, `quarterTurns()`, `adaptive*`, และชุดกล่อง ไม่งั้น cache ค้าง
- เมื่อ canvas เปลี่ยน (เข้า/ออก Fullscreen) ต้อง rasterize ใหม่ด้วย extent ใหม่ในรอบเดียวกัน และไม่วางภาพ overlay เก่าที่ canvas ไม่ตรง

### 3.5 พื้นหลังซับ (pref ใหม่)
| ตัวเลือก | Pref | ระยะ | วิธีทำ |
|---|---|---|---|
| Text only | `liveOverlayBackground=0` | 1 | เหมือนซับปัจจุบัน (outline + shadow) |
| Black box | `=2` + `liveOverlayBackgroundOpacity` (ค่าเริ่ม 85%) | 1 | GDI+ `FillRectangle` ใช้โค้ด `view.background` เดิม (inflate เล็กน้อยให้คลุม Source) |
| Blur | `=1` + `liveOverlayBlurStrength` | 2 | GPU pass |

**Blur (ระยะ 2)**: เพิ่ม HLSL ใหม่ (ตามแบบ `.dxil` ที่ใช้กับ shader อื่น) ใน `GpuOverlayCompositor` — คัดลอกบริเวณกล่องจาก backbuffer, blur แบบ separable 2 pass เฉพาะพื้นที่กล่อง (จำกัดจำนวนกล่อง) แล้ววาดซับทับ. ต้องส่งรายการ `blurRects` ไปกับ `GpuOverlayImage`. ต้องรองรับ SDR / scRGB / HDR10 และเลือกรัศมี ≈ ครึ่งหนึ่งของความสูงตัวอักษรเพื่อให้ Source อ่านไม่ออกจริง. ถ้า GPU pass ล้มเหลว → ตกกลับเป็น Black box (ความทึบสูง) เพื่อไม่ให้ซ้อนกับ Source
(ทางเลือกถูกกว่า: กล่องสีทึบที่สุ่มสีรอบกล่องจาก crop ของ OCR — ไม่ใช่ blur จึงไม่แนะนำเป็นค่าหลัก)

### 3.6 UI (`LiveTranslationDialog.qml`)
- `positionOptions` เพิ่ม `Overlay on source` (id 2) เพิ่ม "Overlay font size" (Same as Font size / Match source text) และ "Keep translation after source disappears" (0–5 s) ในกลุ่มตั้งค่าของ Overlay. ข้อความ UI ตามธรรมเนียมโปรเจค (คีย์ภาษาจีนใน `qsTr` + เพิ่มแปลใน `i18n/catalog.json` เช่นเดิม, อังกฤษ: "Overlay on source")
- ตัวเลือกนี้ **ใช้ได้เฉพาะ** Source = Screen text และ Area to read = Whole picture: ถ้าไม่ตรง แสดงเป็นเทา + คำอธิบาย "ต้องเลือก Area to read เป็น Whole picture". ไม่เขียนทับ pref ของผู้ใช้ — ตอนวาดถ้าเงื่อนไขไม่ครบให้ fallback เป็น Auto และแสดงข้อความสถานะ
- เมื่อเลือก Overlay: ซ่อนสไลเดอร์ Horizontal/Vertical, แสดง "Subtitle background" (Text only / Blur / Black box) + Opacity (+ Blur strength เมื่อเลือก Blur), ซ่อน/ไม่ใช้ "Show original text" (Source อยู่บนจอแล้ว), "Maximum translated lines" ใช้ต่อกล่อง
- ปุ่ม Reset ให้รีเซ็ตค่าใหม่ด้วย
- เมื่อเลือก Overlay ระบบตั้ง `screenTextIntervalMs` ให้เหมาะ (Whole picture 600 ms ตอนนี้; ประเมินลดเหลือ ~400 ms ถ้าต้นทุน OCR ยอมรับได้ — ต้องวัด)

## 4. ขั้นตอนทำงาน (เรียงลำดับ)

1. **Engine/ตรรกะพกพา**: `groupBlocks`, tracker ต่อบล็อก, เก็บ `y0`, คำนวณ u/v, `ScreenTextStatus.blocks` + unit tests
2. **LiveTranslation**: คิวแปลหลายบล็อก, นโยบาย Presenter แบบ Overlay, `overlayBoxes`, pref ใหม่ + ช่วงค่าใน `Preferences.cpp` + integration tests
3. **Rasterizer**: แปลงกล่องด้วย `displayPoint`, fitting ฟอนต์, กันชน, signature, Text only + Black box + tests
4. **UI/i18n**: dropdown, เงื่อนไข Whole picture, ตั้งค่าพื้นหลัง, catalog, QML tests
5. **Blur GPU pass** (ระยะ 2) + fallback
6. **ตรวจสอบจริง** ด้วยอุปกรณ์ capture card (ดูหัวข้อ 6) และรายงานผลวัด

ระยะ 1 = ขั้น 1–4 (ใช้งานได้ครบ ยกเว้น Blur) · ระยะ 2 = ขั้น 5

## 5. ความเสี่ยง / ข้อจำกัดที่ต้องรู้
- **ความหน่วง**: OCR 600 ms + แปลเฉลี่ย ~200 ms → ซับแปลโผล่ช้ากว่า Source ~1 วินาที. ข้อความที่เลื่อน/กล้องขยับจะตามไม่ทัน (ตำแหน่งอัปเดตตามรอบ OCR)
- ภาพ 4K ถูกย่อเหลือ 1920 px ก่อน OCR → ตัวหนังสือเล็ก (HUD) อาจอ่านไม่ออก; ค่า 600 ms ใช้กับ Whole picture ที่อาจหนักกว่าเดิมเมื่ออ่านถี่ขึ้น — ต้องวัดเวลา OCR
- Whole picture จะเจอข้อความที่ไม่ใช่ซับ (เมนู, HUD, ป้ายฉาก) → ต้องมีตัวกรอง/จำกัดจำนวน มิฉะนั้นจอรก และ local model ช้าเกินไป
- Local model Qwen2.5 1.5B ใช้ 1 request ต่อครั้ง; หลายบล็อกต่อรอบอาจสะสม → คิวต้องทิ้งงานที่เก่า
- ตัวอักษรแปลยาวกว่า Source (เช่น อังกฤษ→ไทย) อาจล้นกล่องและทับข้อความอื่น → fitting + กันชน
- Blur ต้องทดสอบ HDR (scRGB/HDR10) และ VFG/SR เปิดอยู่
- เงื่อนไข `!gameSubEnabled()` เดิมยังอยู่: ถ้า GameSub เปิด ซับ Live Translation แบบนี้ไม่ทำงาน (สอดคล้องพฤติกรรมเดิม)
- ผู้ใช้ไม่มี PS5; ทดสอบจริงได้จาก Switch 2 / capture card ที่มี และไฟล์วิดีโอทดสอบ

## 6. แผนทดสอบ / เกณฑ์ยอมรับ

Unit/Integration (`tests/unit/ScreenTextTests.cpp`, `tests/integration/LiveTranslationTests.cpp`, `SubtitleOverlayTests.cpp`, `tests/qml`):
- จัดกลุ่มบล็อก: 1 บล็อก 2 บรรทัด, 2 บล็อกห่างกัน, HUD มุมจอถูกกรอง
- แปลง u/v → จอ: 16:9→16:9 fullscreen, 16:9→21:9 (pillarbox), 4:3 letterbox, zoom/pan, หมุน 90/180/270, adaptive-wide, native/integer scale — เทียบผลกับ `PreviewView::displayPoint`
- สลับ canvas (Windowed → Fullscreen) แล้วกล่องตรงตำแหน่งเดิมตามสัดส่วนภาพ; signature เปลี่ยนเมื่อ `mode`/`displayAspect`/`quarterTurns` เปลี่ยน
- Presenter Overlay: Source หายแล้วไม่ค้างเกิน grace; คำแปลมาช้าถูกทิ้ง; Source ขยับไม่แปลซ้ำ
- UI: Overlay ถูกปิดใช้เมื่อ Area ไม่ใช่ Whole picture; pref เก่า (0/1) ยังทำงานเหมือนเดิม; reset

ตรวจด้วยมือ (ถ่ายภาพหน้าจอเปรียบเทียบ):
- ภาพซับ Switch 2/วิดีโอทดสอบ: Windowed → Fullscreen → กลับ, ตำแหน่งกล่องทับ Source ภายในความคลาดเคลื่อนที่ตั้งไว้ (เสนอ ≤ ความสูงบรรทัด 1 บรรทัด)
- จอ 1080p/1440p/4K และ ultrawide, VFG/SR เปิด, 3 ตัวเลือกพื้นหลัง
- วัดเวลา OCR/แปลต่อรอบ และผลกระทบต่อ frame pacing ก่อนเทียบกับ baseline (ตามเกณฑ์ latency ที่ใช้อยู่ในโปรเจค)

## 7. การตัดสินใจของผู้ใช้ (2026-12-19)
1. ระยะ: เป้าหมายคือแสดงผลได้เร็ว → **ทำ 2 ระยะตามหัวข้อ 4** (ระยะ 1 ส่งก่อน ไม่มี Blur, ระยะ 2 เพิ่ม Blur)
2. จำนวนบล็อกสูงสุดต่อรอบ **6**, Black box opacity ค่าเริ่ม **85%** (ตามที่เสนอ)
3. ขนาดตัวอักษร: **เลือกได้ทั้งสองโหมด, ค่าเริ่ม = ใช้ Font size เดิม**
4. การซ่อนคำแปลเมื่อ Source หาย: **ผู้ใช้ตั้งเวลาเป็นวินาทีได้** (เสนอค่าเริ่ม 0.8 s, ช่วง 0–5 s)
5. โฟลเดอร์แผน: **`plan/`** ที่ root (ใช้ตามนี้ ไม่ย้าย)

สิ่งที่ผมตั้งค่าเริ่มเอง (ขอให้ทักท้วงได้): ค่าเริ่มเวลาค้าง 0.8 s

## 8. สถานะการทำงาน — ระยะ 1 (2026-12-19)

Branch `feature/live-translation-overlay` จาก `main` @ `44bf1386` · **ยังไม่ commit / ไม่ push** · ผู้ทำ: เอเจนต์หลักทำ Architect/Engineer/Optimizer ตามลำดับ (ไม่ใช่เอเจนต์แยก) + Reviewer เป็น subagent จริง 1 ตัว (read-only)

### ทำแล้ว
| ขั้น | ผลงาน | ไฟล์หลัก |
|---|---|---|
| 1 Engine | `groupBlocks` (บรรทัด→บล็อก, กรอง HUD/ตัวเลข/คำเดี่ยวสั้น, พิกัด u/v จาก `FrameMap` ที่รวม crop x/y + factor), `BlockTracker` (id คงที่, ขยับโดยไม่แปลซ้ำ, รอ settle, ≤16 บล็อก, ไล่บล็อกที่หายนานสุดเมื่อที่เต็ม), `ScreenTextStatus.blocks`, `ScreenTextOptions.blocks`, slot เก็บ `top/frameHeight` เพิ่ม, `status()` ถือว่า reader ที่หยุดอ่านเกิน 3×interval+1.5 s = บล็อกหาย | `include/veyra/engine/ScreenText.h`, `src/engine/ScreenText.cpp`, `ScreenTextCapture.{h,cpp}` |
| 2 LiveTranslation | `OverlayPresenter` (portable): ค้างหลัง Source หาย = ค่าผู้ใช้ 0–5 s; debounce = ต้องพลาดอ่านติดกัน ≥2 รอบ **และ** ผ่านเวลาค้าง; คำแปลที่มาหลังบล็อกหายถูกทิ้ง; สูงสุด 6 บล็อก (ใหญ่/ใกล้กลางก่อน); retry ล้มเหลว ≤2 ครั้ง + ล้างทุก 5 s. `LiveTranslation::setOverlay/acceptScreenBlocks/overlayCaptions/overlayActive` (1 request ต่อครั้ง, cache เดิม, fallback เมื่อเงื่อนไขไม่ครบโดยไม่แก้ pref). Pref: `liveSubtitlePosition` 0–2, `liveOverlayBackground` 0–2, `liveOverlayBackgroundOpacity` 0–100 (ค่าเริ่ม 85), `liveOverlayFontMode` 0–1 (ค่าเริ่ม 0 = Font size เดิม), `liveOverlayHoldSeconds` 0–5 step 0.1 (ค่าเริ่ม 0.8) | `src/ui/OverlayPresenter.h`, `src/ui/LiveTranslation.{h,cpp}`, `src/ui/bridge/Preferences.cpp`, `src/ui/bridge/Subtitles.cpp` |
| 3 Rasterizer | `include/veyra/ui/LiveOverlayLayout.h` (แปลงกล่องด้วย `PreviewView::displayPoint` ทั้ง 4 มุม, กรอบภาพ, font 2 โหมด min 14 px, ความกว้างข้อความ ≈1.3×, กันกล่องชน), `SubtitleLine.anchor`, ข้อความกึ่งกลางกล่อง Source, Text only + Black box (Blur = กล่องทึบ ≥90% จนกว่าระยะ 2), `signatureOf` เพิ่ม mode/displayAspect/quarterTurns/rotation/adaptive*/upscaler/anchor/overlay settings | `apps/veyra/ui/SubtitleOverlay.{h,cpp}` |
| 4 UI/i18n | ตัวเลือก "Overlay on source" ใน `LiveTranslationDialog.qml` (disabled เมื่อ Source≠Screen text หรือ Area≠Whole picture + ข้อความอธิบาย, ซ่อน X/Y และ Show original เมื่อใช้งานจริง, Overlay font size / Keep translation / Subtitle background / Box opacity, Reset), catalog 11 รายการ × 10 ภาษา | `qml/Veyra/LiveTranslationDialog.qml`, `i18n/catalog.json` |

### ผลทดสอบ (build dir `E:/LowLatencyCaptureCard/build-live-overlay`, Release, MSVC 2022)
| Test | ผล |
|---|---|
| `veyra_screen_text_tests` (เดิม + บล็อก/tracker/eviction) | 81 PASS / 0 FAIL |
| `veyra_overlay_presenter_tests` (ใหม่) | 29 PASS |
| `veyra_live_overlay_layout_tests` (ใหม่: 16:9 windowed↔fullscreen, pillarbox, letterbox, zoom, pan, หมุน 90/180/270, adaptive-wide, native, integer scale, กันชน, font) | 38 checks PASS |
| `veyra_subtitle_overlay_tests` (เดิม + ใหม่: windowed/fullscreen/pillarbox/zoom/pan/หมุน/ทุก display mode เทียบ `displayPoint` จาก pixel จริงของ GDI+, signature, Black box 85%, font mode, กันชน, caption ล่างไม่เปลี่ยน) | 73 PASS |
| `veyra_live_translation_tests` (เดิม + overlayChecks: แปลต่อบล็อก, ขยับไม่แปลซ้ำ, debounce/hold, cache, ทิ้งคำแปลที่มาช้า, ≤6 บล็อก, fallback) | 79 PASS |
| `veyra_live_overlay_pref_tests` (ใหม่: ช่วงค่า, pref เก่า 0/1, persist) | 16 PASS |
| `veyra_qml_quick_tests` — `tst_components` (รวม `test_liveOverlayPositionNeedsWholePicture`) | ผ่าน. ทั้งโฟลเดอร์: ล้ม `CinemaSeek` ×6 **ซ้ำกับ HEAD เดิมโดยไม่มีการแก้ของผม** และ `Telemetry` ×1 ในรอบเต็มรอบหนึ่ง (timing; ผ่านเมื่อรันเดี่ยว 2 ครั้ง, รอบเต็มอีกรอบก็ผ่าน) |
| `veyra_ui_i18n_tests`, `veyra_caption_presenter_tests`, `veyra_video_overlay_layout_tests`, `veyra_gamesub_host_tests` | ผ่านหมด |
| Build `veyra_qml_ui` | สำเร็จ |
| Probe นอก repo (`E:/LowLatencyCaptureCard/ocr-probe`): Windows OCR จริงบนภาพ 1920×1080 ที่วาดด้วย GDI+ | ได้ 3 บล็อกถูกต้อง, HUD "SCORE 1250" ถูกกรอง, พิกัด u/v ตรงตำแหน่งที่วาด, ซับ 2 บรรทัดรวมเป็นบล็อกเดียว (สตริงรวมแบบเดิมปนเป็นประโยคเดียว) |

### Review (subagent จริง) และการจัดการ
- ไม่พบ high. แก้แล้ว: (1) บล็อกเก่าค้างช่องเมื่อฉากเปลี่ยน → ไล่บล็อกที่หายนานสุด, (2) failure ถาวร → ล้างทุก 5 s, (3) overlay ค้างเมื่อ error/captions ปิด → `overlayCaptions()` ตรวจเงื่อนไข, (4) reader หยุดแต่ไม่ end session → `status()` ถือว่าบล็อกหาย
- ไม่แก้โดยตั้งใจ: font ขั้นต่ำ 14 px ไม่ผูก DPI (แผนข้อ 3.4 ระบุไม่พึ่ง DPI); บล็อกที่ย้ายไกลจน IoU<0.3 และข้อความเปลี่ยนจะได้ id ใหม่ (ยอมรับ)

### ยังไม่ได้ตรวจ / ข้อจำกัด
- **ไม่ได้ทดสอบกับ capture card / Switch 2 / วิดีโอจริงแบบ end-to-end** (เข้า-ออก Fullscreen บนจอจริง, 1080p/1440p/4K/ultrawide, VFG/SR เปิด) — ที่ยืนยันแล้วคือเรขาคณิตและ raster ด้วยข้อมูลสังเคราะห์/ภาพวาดเอง
- ยังไม่ทดสอบ `ScreenTextCapture` กับเฟรม D3D12 จริง (ไม่มีเทสต์ GPU เดิมของส่วนนี้ และ guard "reader หยุด" ใน `status()` ไม่มีเทสต์); ยังไม่ตรวจว่าเฟรมที่ OCR อ่านมี orientation เดียวกับที่ `PreviewView::displayPoint` คาดหวังเมื่อ container หมุน
- ยังไม่ได้วัดเวลา OCR/การแปลต่อรอบและผลต่อ frame pacing; interval Whole picture ยังคง 600 ms (ไม่ลดเป็น 400 ms)
- ไม่ได้ตรวจ overlay ของ Recording/Replay/Virtual camera ด้วยไฟล์จริง (ใช้ `PreviewView{}` ตามแผน)
- Blur ยังไม่มีใน UI (ระยะ 2); pref ค่า 1 ถูกวาดเป็นกล่องทึบแทน
- ไม่ได้ commit/push; `scripts/release/package-fork-overlay.py` และไฟล์ line-ending noise ไม่ถูกแตะ

## 9. สถานะ — ระยะ 2 (Blur) และ Smudge (2026-12-19)

ทำเสร็จและผู้ใช้ทดสอบกับ Nintendo Switch 2 แล้วรายงานว่าใช้ได้ (Blur และ Smudge เก็บไว้ทั้งคู่). Commit บน `feature/live-translation-overlay` (ยังไม่ push)

- **Blur (GPU)**: `GpuOverlayImage.blurRects`; compositor ก๊อปภาพใต้กล่อง → Gaussian 2 รอบ → ผสมกลับด้วย feather (smoothstep ภายนอกกล่อง ≈ 0.75× รัศมี, 3–24 px); รองรับ SDR / scRGB / HDR10 (เบลอในค่าที่เข้ารหัส); ฟิล์มดำจางซ้อนหลายชั้นแทนกล่องทึบ (ไม่เห็นขอบ); fallback เป็นกล่องดำ ≥90% เมื่อเบลอไม่ได้ (`GpuOverlayMailbox::blurUnavailable`); Recording/Replay/Virtual camera ใช้กล่องดำ. Pref `liveOverlayBlurStrength` 10–100 (ค่าเริ่ม 50)
- **Smudge** (ตัวเลือกเพิ่ม): เติมกล่องด้วยสีจากแถบนอกขอบทั้งสี่ด้าน ถ่วงน้ำหนักตามระยะ ไม่ใช้พิกเซลตัวอักษร; `liveOverlayBackground` = 0 Text only / 1 Blur / 2 Black box / 3 Smudge
- **บั๊กที่เจอระหว่างทดสอบจริงและแก้แล้ว**: การอ่าน `liveOverlayBackground` ใน `Subtitles.cpp` ตัดค่าไว้ 0–2 ทำให้ Smudge กลายเป็น Black box (ไม่มีเทสต์ครอบรอยต่อ pref → ตัววาด)
- **ทดสอบ**: `veyra_gpu_overlay_blur_tests` (compositor + shader จริง: เบลอเรียบในกรอบ, นอกกรอบ/feather ไม่เปลี่ยน, ขอบจางหาย, Smudge ลบนอยซ์ใต้กรอบ, SDR/scRGB/HDR10), SubtitleOverlay (blurRects/fallback/smudge), Preference, i18n, QML, GpuOverlay (109), live_timing — ผ่านหมด
- **ยังไม่ได้ตรวจ**: ต้นทุน GPU/frame pacing ของเบลอเมื่อมีหลายสิบกล่อง (ไม่ได้วัด; ไม่ได้รัน `frame-pacing-60hz-gate.py` เพราะไม่ได้แก้โมดูลที่ AGENTS.md ล็อก), HDR จริง, VFG/SR เปิดร่วม, ผลบนฉากลายละเอียดสูงนอกที่ผู้ใช้ลอง, เส้นทาง Recording/Virtual camera ด้วยไฟล์จริง

ขั้นตอน 6 (ตรวจสอบจริงอย่างเป็นระบบ: ภาพถ่ายเทียบ, วัดเวลา OCR/แปลต่อรอบ และผลต่อ frame pacing) ยังไม่ทำ
