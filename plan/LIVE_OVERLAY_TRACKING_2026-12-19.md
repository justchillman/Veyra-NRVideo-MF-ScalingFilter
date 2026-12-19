# แผน/สถานะ: Live Translation "Overlay on source" — ให้กล่องซับตามข้อความที่เคลื่อนที่ (Follow moving text)

วันที่: 2026-12-19 · Branch: `feature/live-overlay-tracking` (แตกจาก `main` @ `0de6192b`) · สถานะ: **ทำและทดสอบอัตโนมัติแล้ว ยังไม่ได้ทดสอบกับอุปกรณ์จริง/เกมจริง ยังไม่ push**

## 1. ปัญหา (จากคลิป `2026-12-19 18-40-33.mp4`, 2560×1440 60 fps)

NPC สองตัววิ่ง กล่องคำพูดเหนือหัววิ่งตาม ตัวอักษร Source เลื่อนไปราว 170–450 px/s (วัดจากคลิป) แต่กล่องแปลถูกวางตามผล OCR ซึ่ง
- อ่านทุก ~600 ms (Whole picture) + OCR ตอบช้าอีก 100–300 ms
- ตำแหน่งในกล่องจึงเป็นตำแหน่ง "เมื่อ ~1 วินาทีก่อน" → ตามไม่ทัน (ในเฟรมคลิปเห็นกล่องไทยอยู่ทางขวาของ bubble ที่วิ่งไปทางซ้ายแล้ว ~100 px)
- `BlockTracker` ยังไม่เคยเก็บการเคลื่อนที่: ตำแหน่งอัปเดตตอน OCR อ่านรอบใหม่เท่านั้น

## 2. ทางเลือกที่พิจารณา

| ทาง | ผล |
|---|---|
| ตรวจ "สี/พิกเซลของ bubble" (กล่องมืดโปร่งแสง ตัวอักษรขาว) | พื้นหลังทะลุ bubble ได้ สีเดี่ยวไม่เพียงพอ |
| ตามด้วยตัวอักษร/ประโยค | OCR ช้าเกินไปต่อเฟรม — ใช้เป็นตัว "ยืนยัน/แก้ตำแหน่ง" ทุกรอบอ่านเท่านั้น (ทำอยู่แล้วโดย BlockTracker) |
| **Template matching (normalised cross-correlation) ของความสว่าง** ตัดจากภาพที่ OCR อ่าน แล้วหาซ้ำในทุกเฟรมใหม่ในหน้าต่างเล็กรอบตำแหน่งเดิม | **เลือก**: ใช้พิกเซลตัวอักษรขาว+ขอบ bubble เป็นลายนิ้วมือ, ทนพื้นหลังที่เปลี่ยนทะลุ bubble, ราคาถูก (~0.1–1 ms/เฟรม) |
| Optical flow / feature tracking ทั้งภาพ | แพง ต้องอ่านทั้งเฟรมกลับ CPU — ผิดหลักความหน่วงของโปรเจค |

ทดลองก่อนเขียนจริงด้วย numpy บนคลิปนี้: template จากเฟรมเดียวตาม bubble ได้ต่อเนื่อง ≥ 1.5 วินาที (ตำแหน่ง 466→179 px ที่สเกล 960) เมื่อไม่มี overlay ของเราบังอยู่ในภาพ (หมายเหตุ: **คลิปนี้บันทึกภาพที่มีกล่องแปลวาดทับอยู่แล้ว** จึงต้องใช้ template แค่ส่วนที่ไม่ถูกบัง; ในแอปจริง tracker อ่านจาก graph output **ก่อนวาด overlay** จึงไม่เห็นกล่องของเราเอง)

## 3. การออกแบบ

```
OCR thread (เดิม)                       Follower thread (ใหม่)                     Engine thread (present)
 อ่านภาพเต็ม ~600 ms ──ผลอ่าน──▶ seed: template ความสว่างของแต่ละบล็อก   ──windows──▶ record(): copy หน้าต่างเล็ก ๆ
 BlockTracker (id,ข้อความ)         + กล่อง + เวลา capture (t0)                          รอบบล็อก ทุกเฟรม (≤ ~120/s)
                                   หาซ้ำใน window → ตำแหน่งปัจจุบัน ◀──readback────────┘
 status().blocks ◀── ใช้ box ที่ follow ได้แทนกล่องของรอบอ่าน (followed=true)
```

- `include/veyra/engine/BlockFollow.h`, `src/engine/BlockFollow.cpp` (พกพา ไม่มี Windows/D3D12 ทดสอบได้):
  - NCC เลขจำนวนเต็ม + integral image; ค้นกว้างแบบ half-resolution แล้วละเอียดที่ full-res (stride ข้ามพีคแคบของตัวอักษร); sub-cell ด้วย parabola
  - **ชดเชยความหน่วง OCR**: seed ติดเวลาที่ภาพถูก copy (t0) → รอบแรกค้นด้วยหน้าต่างกว้าง (±15% กว้าง, ±8% สูง) แล้ววัดความเร็วจากเวลาที่ผ่านไป
  - ติดตามต่อด้วยหน้าต่างแคบ ขยายตามความเร็ว/ตอนหลุด; ความเร็ววัดจากย้อนหลัง ~200 ms (เกม 30 fps ที่แสดงเฟรมซ้ำไม่ทำให้สั่น)
  - ทุกรอบ OCR: ถ้ากล่องใหม่ตรงกับที่ตามอยู่ (เทียบกับตำแหน่งที่ t0) → คงกล่องของ follower (ไม่กระตุกตาม jitter ของ OCR) แต่เปลี่ยน template ใหม่; ถ้าไม่ตรง → เริ่มรับใหม่; template ถูกรีเฟรชเองเมื่อ match ดี (≥ 0.75) ทุก 250 ms กัน bubble โปร่งแสงเปลี่ยนลายพื้นหลัง
  - กล่องเปลี่ยนเมื่อขยับ ≥ 1 px เท่านั้น (บล็อกนิ่ง → signature ไม่เปลี่ยน → overlay ไม่ถูกวาดซ้ำ); นำหน้า (lead) 60 ms ตามความเร็ว (ค่อยเพิ่มตามความเร็ว ไม่กระโดด)
- `ScreenTextCapture`: thread ที่สอง, `FollowSlot` ×3 (readback buffer เดียวหลาย piece), `record()` แยกเป็น `recordRead` + `recordFollow`; ไม่รอ GPU/lock บน engine thread (try_lock), ทิ้ง frame ที่ generated
- `BlockTracker::relocate`: จับคู่บล็อกรอบอ่านใหม่กับตำแหน่ง **ที่ตามอยู่ตอนนี้** (กัน NPC สองตัวพูดข้อความเดียวกันสลับกล่อง)
- UI: pref `liveOverlayFollow` (ค่าเริ่ม เปิด) + สวิตช์ "Follow moving text" ใน `LiveTranslationDialog.qml` + catalog 2 รายการ × 10 ภาษา + Reset

## 4. ผลทดสอบ (build dir `E:/LowLatencyCaptureCard/build-live-overlay`)

| Test | ผล |
|---|---|
| `veyra_block_follow_tests` (ใหม่: หาที่ย้าย, ค้น coarse, template แบน, วิ่ง 450 px/s, ไล่ตามหลัง OCR ช้า 600 ms/260 px, บล็อกนิ่งไม่สั่น, jitter ของ OCR ไม่ทำให้กล่องขยับ, re-seed ทุก 600 ms ขณะวิ่ง, หลุด/กลับมา, ขีดจำกัดหน้าต่าง, reset) | ผ่านทั้งหมด (ผิดพลาดสูงสุด 1.3 px ตอนตาม, 4.3 px ตอน re-seed) |
| `veyra_screen_text_tests` (+ `relocate`) | ผ่านทั้งหมด |
| **`veyra_screen_text_follow_tests` (ใหม่, end-to-end)**: ภาพ D3D12 1920×1080 60 Hz + `ScreenTextCapture` จริง + Windows OCR จริง; bubble นิ่ง 2.2 s แล้ววิ่ง 420 px/s | **อ่านอย่างเดียว: ห่างเฉลี่ย 137 px, สูงสุด 237 px → Follow: เฉลี่ย 18 px, สูงสุด 20 px** (18 px ≈ ค่า lead 60 ms × 420 px/s ตั้งใจ) |
| ทดลอง C++ บนคลิปจริง (ก้าวต่อเฟรม 960×540 gray) | ตาม bubble 100 เฟรมต่อเนื่องจาก seed เดียว, 0.11 ms/เฟรม |
| `veyra_subtitle_overlay_tests` (+ วาดซ้ำ 6 กล่องที่ขยับ ที่ 1080p) | 84 PASS; **~2.9 ms ต่อการวาดซ้ำ** (ต้องวาดซ้ำทุกเฟรมที่กล่องขยับ) |
| `veyra_live_translation_tests`, `veyra_live_overlay_pref_tests` (+ pref `liveOverlayFollow`), `veyra_ui_i18n_tests` | ผ่านทั้งหมด (96 / 19 / 0 failures) |
| `veyra_qml_quick_tests` | 391 ผ่าน, ล้ม `CinemaSeek` ×6 (ซ้ำกับ HEAD เดิมที่บันทึกไว้ก่อนหน้า ไม่เกี่ยวกับงานนี้) |
| Build `veyra_qml_ui` | สำเร็จ |

## 5. ข้อจำกัด / ยังไม่ได้ตรวจ

- ยังไม่ได้ทดสอบกับ capture card / Switch 2 / เกมจริงแบบ end-to-end (ผู้ใช้ควรลองกับฉาก NPC วิ่งในคลิป)
- ยังไม่ได้วัดผลต่อ frame pacing ของ present จริง (ไม่ได้แก้ไฟล์ที่ AGENTS.md ล็อก จึงไม่ได้รัน `frame-pacing-60hz-gate.py`). ต้นทุนบน engine thread ที่เพิ่ม: try_lock + ≤ 8 `CopyTextureRegion` + 2 barrier ต่อเฟรม เฉพาะเมื่อเปิด Overlay + Follow และมีบล็อกที่ตามอยู่
- ปริมาณ readback ต่อเฟรม: โหมดตามปกติหน้าต่างเล็ก (~100–300 KB/บล็อก ที่ 1440p); ช่วงรับ (หลัง OCR ครั้งแรกของบล็อกใหม่) กว้างได้ถึง ~1–3 MB หลายเฟรม — ยังไม่ได้วัดบน GPU จริงหลายบล็อกพร้อมกัน
- ตามการเลื่อน/ซูม/ปานกล้องที่ทำให้ลายเปลี่ยนมาก (>0.4 correlation หลุด) จะ "ค้าง" ที่ตำแหน่งล่าสุดจนรอบ OCR ถัดไปแก้ให้; ไม่รองรับการหมุน/สเกลของข้อความ (ตามด้วย template ที่รีเฟรชเอง)
- Follow ใช้ได้เฉพาะ Overlay on source; ซับล่างจอ/Custom position ไม่เกี่ยว
- กล่องที่ถูกซ้อนกับ overlay ของเราเอง: tracker อ่านก่อนวาด overlay จึงไม่เห็นกล่องแปล (ต่างจากคลิปบันทึกที่มีกล่องแปลอยู่ในภาพ)
- Recording/Virtual camera ใช้ตำแหน่ง/ข้อมูลชุดเดียวกัน (ไม่ได้ทดสอบกับไฟล์จริง)

## 6. Review (subagent จริง, read-only) และการจัดการ

- **high (แก้แล้ว)**: `correlateImpl` ขั้น coarse เรียกตัวเองซ้ำและเขียนทับ scratch buffer `thread_local` (integral image) ของรอบนอก → คะแนนผิด ตอนค้นกว้างหลัง OCR. ย้ายขั้น coarse ไปก่อนสร้าง integral image + เพิ่มเทสต์ "ค้นกว้างได้ตำแหน่งตรงกับค้นเต็มทั้ง 12 จุด". (การรัน end-to-end ครั้งหนึ่งก่อนแก้เคยได้ worst 270 px; หลังแก้รัน 11 ครั้งติด worst 19–20 px)
- **med (แก้แล้ว)**: epoch เปลี่ยนแล้ว follower ทิ้ง seed ของ generation ใหม่ → ทิ้งเฉพาะ generation เก่า + ปลุก follower ใน `start/sessionEnded`
- **med (แก้แล้ว)**: บล็อกที่หลุด/ไม่มีภาพถึงนาน (> 15 เฟรม หรือ > 1.5 s) ไม่ถูกรายงานเป็น `followed` อีก (ใช้กล่องของรอบ OCR แทน)
- **low (แก้แล้ว)**: ล้าง `followBoxes` ตอน `start/stop/sessionEnded`; destructor คืนก่อนเมื่อ follower ค้าง (ไม่แตะ buffer ที่ยังใช้อยู่)

## 7. ซับหายทันทีเมื่อข้อความที่เคลื่อนที่หายไป (จากผลทดสอบจริงของผู้ใช้)

ปัญหา: bubble ที่กำลังเคลื่อนที่หายไป (NPC เดินห่าง/หยุด/หันกล้องหนี) แต่ซับค้างนานกว่าค่า "Keep translation" (0.2 s) เพราะเดิมการซ่อนอาศัย OCR พลาดอ่านติดกัน 2–5 รอบ (~3 s เมื่อมีบล็อกอื่นบนจอ)
- Follower รู้ทันทีเมื่อหา template ไม่เจอ: `Placed.lostForMs` (เวลานับจากเฟรมแรกที่ไม่เจอ) + `recentlyMoving` (ขยับเร็ว ≥ 40 px/s ภายใน 2.5 s)
- บล็อกที่ "เพิ่งเคลื่อนที่แล้วหาไม่เจอ" ส่ง `movingLostMs` ไปที่ `OverlayPresenter` → ซ่อนเมื่อเกินค่าใหม่ **`liveOverlayMovingHoldSeconds`** (0–2 s, ค่าเริ่ม 0.2 s; สไลเดอร์ "Keep translation after moving text disappears") โดยไม่รอ OCR
- dialog ที่ยืนนิ่ง (ไม่เคยเคลื่อนที่) ใช้กติกาเดิมทุกอย่าง: debounce ของ OCR + "Keep translation after source disappears"
- คำแปลที่มาช้าหลังบล็อกหายถูกทิ้ง; ถ้า OCR/follower เจอบล็อกอีกครั้งจะกลับมาเอง
- ทดสอบ: presenter (ซ่อน/คืน/ค้าง 0/บล็อกนิ่งไม่โดน), follower (นับเวลาที่หาย, ไม่นับเป็น moving ถ้านิ่ง), end-to-end D3D12+OCR: bubble ที่กำลังวิ่งแล้วหายจากภาพ ถูกรายงานว่าหายใน ~0.02 s
- ความเสี่ยง: ถ้า template หลุดชั่วคราวทั้งที่ bubble ยังอยู่ (motion blur/ฉากเปลี่ยนลายแรง) ซับจะหายแล้วกลับมาเมื่อ OCR อ่านรอบถัดไป (≤ ~0.6 s) — เพิ่มค่าสไลเดอร์ถ้ากะพริบ
