# พอร์ตงานปรับประสิทธิภาพจาก upstream 2.2.6 (branch `perf/upstream-2.2.6-perf`, 2026-12-20)

อ้างอิง: tag upstream `v2.2.6` (ดึงมาเป็น tag ในเครื่อง `upstream-v2.2.6`, อ่านอย่างเดียว ไม่ push ไป upstream). เลือกเฉพาะส่วนที่เป็นประสิทธิภาพ/เสถียรภาพของ VFG และการเริ่มโปรแกรม ไม่ merge ทั้ง 24 commit (HUD lock, IPTV, preset, ตัวจับเวลาอัด ฯลฯ ไม่ได้เอา). ไฟล์ของฟีเจอร์เรา (LiveTranslation, ScreenTextCapture, ปุ่ม C, SubtitleOverlay) ไม่ถูกแตะ.

## ที่พอร์ตแล้ว (3 commit)
1. **18cdea49** — VFG DirectML *graph replay* (upstream 11b2ffd4, เขียนใหม่ลงโค้ด 2.2.5 ของเรา เพราะ commit ต้นฉบับพึ่ง AMD native-DML ที่ไม่ได้เอามา): ทุก ORT session ของ VFG (Medium/High) เปิด `ep.dml.enable_graph_capture`, บันทึกกราฟครั้งเดียวตอนสร้าง (`primeOrtGraphs`) แล้ว replay; ถ้าสร้างไม่ได้ ลองใหม่ด้วย ORT ธรรมดาอัตโนมัติ; ปิดได้ด้วย `VEYRA_VFG_DML_NO_GRAPH_REPLAY=1` (ของเราเพิ่ม ไว้ A/B/ทางหนี). + ตัดการแฮชไฟล์ที่ไม่ใช่ QML ตอนเลือกโฟลเดอร์แคช QML (upstream #629) + เครื่องมือ `veyra_vfg_dml_bench` (benchmark + A/B pixel parity, จาก upstream).
2. **01911422** — `CapturePairBudgetClock` (upstream 7e5565b6): โหมดจับภาพ 2× บนเส้นทาง VFG DirectML ตัดสินภาระต่อเนื่องจากช่วงห่างของเฟรม 8 คู่ล่าสุดที่ใกล้คาบ แทนค่าเดียว → timestamp สั้นครั้งเดียวไม่ทำให้ phase allowance ตกไป 2 วินาที. ทำงานเมื่อ 2× + fixed refresh + ไม่ใช่ Smooth + `amdVfgActive()` เท่านั้น.
3. **0f25d7a6** — NVIDIA per-app Prefer-Max-Performance DRS profile (upstream 5a1f9d69) *แยก commit ไว้เพื่อถอดได้*: ตั้ง PREFERRED_PSTATE=PREFER_MAX ให้ profile ของ exe ของ Veyra เท่านั้น (ไม่แตะค่า global, ไม่ทับค่าที่ผู้ใช้ตั้งเอง, ข้ามถ้า profile ถูกใช้ร่วม); ปิดด้วย `VEYRA_NO_NVIDIA_POWER_PROFILE=1`. สาเหตุตาม upstream: ภาระ GPU กลางๆ ที่ล็อกกับจอทำให้ PowerMizer ลดคล็อกหลัง ~3–5 วินาที เวลา SR/VFG/Blit พองขึ้น 1.5–1.8 เท่า. 2.2.5 ใช้ NVAPI DRS อยู่แล้ว (NvidiaVrrProfile) จึงเป็นแนวเดียวกัน.

## ผลที่วัดเอง (RTX 4080, 4K, VFG High flow 540p 2×, `veyra_vfg_dml_bench --sustained`, 3000 คู่ ~55–60 วินาที, สลับ A/B 2 รอบ)
| | ORT ธรรมดา (พฤติกรรม 2.2.5) | graph replay |
|---|---|---|
| CPU ของโปรเซส | 6.3–7.6 วินาที | 4.6–4.9 วินาที (ราว −27…−35%) |
| แนวโน้มหน่วยความจำส่วนตัว | +8.1…+9.3 MiB/นาที | +0.02…+0.03 MiB/นาที (ไม่โต) |
| หน่วยความจำตอนเริ่ม | ~2990 MiB | ~3020 MiB (+~30 MiB) |
| เวลา GPU ต่อคู่ (p50) | ไม่ต่างอย่างมีนัยสำคัญ (วัดสลับกันแกว่ง ~12–18 ms ตามสภาพ GPU) | |
- *Pixel parity* (`--ab-parity`, plain ORT เทียบ replay): hash ตรงกันทุกเฟรม (bit-exact) ใน 5 ชุด: High 540p 2×/4×, High 384p 2×, Medium 540p 2×, Medium 360p 3× (16/16, 48/48, 16/16, 16/16, 32/32).
- *เริ่มโปรแกรม*: การเลือกโฟลเดอร์แคช QML 224 ms → 17 ms (module จริง 195 ไฟล์ 42 MB → 145 ไฟล์ 2.1 MB). **ครั้งแรกหลังอัปเดตแคช QML ถูกสร้างใหม่หนึ่งครั้ง** (digest เปลี่ยน).
- *Gate 60 Hz เสมือน* (`frame-pacing-60hz-gate.py --mode virtual-60hz`, 30 วินาที, คลิป 4K30, เครื่องที่ Veyra อีกตัวเปิดอยู่): PASS ทุกข้อ (drops 0, multi-repeat 0, low1 60 fps, display lock 1802 เฟรม) ด้วยทั้ง graph replay และ budget clock — เป็น smoke test ไม่ใช่การพิสูจน์ผลดี.
- ชุดทดสอบฟีเจอร์ของเราหลังรวม: overlay presenter 82, subtitle overlay 103, live translation 139, screen text 136, block follow 32, D3D12+OCR follow 14, gpu overlay 109, i18n, VfgAmdDml contract 50, live timing/presentation worker ผ่านหมด; build ทั้งโปรเจกต์ผ่าน.

## ยังไม่ได้วัด / ข้อจำกัด
- **budget clock (7e5565b6)**: upstream รายงาน HWS 1080p60 + RTX SR + VFG High 2×: FPS 104.6→119.3, เฟรมที่สร้างแต่หมดอายุ 902→35, แต่แลกกับ latency มาถึง→แสดงเฉลี่ย +~1.2 ms เทียบ 2.2.5. เรา**ไม่ได้ทำซ้ำ**ในสภาพจริง (ไม่มี capture card ในการทดสอบนี้); เทสต์หน่วย + gate เท่านั้น. ควรลองกับ LCC5046B จริงและดู latency.
- **power profile**: ไม่ได้ลองเปิดแอปจริง/ไม่ได้วัดคล็อก GPU; มีผลข้างเคียงเขียนค่าลง driver profile (ต่อ exe) ที่คงอยู่; อาจเพิ่มพลังงานตอนรัน.
- graph replay ใช้หน่วยความจำเริ่มต้นเพิ่ม ~30 MiB และเวลา init ของ session ต่างกัน (bench: init 590–680 ms ทั้งคู่ในรอบอุ่น).

## ที่ไม่ได้เอา (ผู้สมัคร ถ้าต้องการ)
- `CapturePreviewClock` retimed (เก็บประวัติ NR/FG เมื่อนาฬิกาพรีวิวถูกปรับ) และ `IdleWake` (ปลุกลูปตอนหยุด/นิ่ง) — อยู่ใน commit ใหญ่ 079b7f62 ผูกกับ EngineController หลายจุด.
- AMD native DirectML + FP16 (#675) — เฉพาะ AMD.
- HUD lock/มินิแมป VFG — เป็นคุณภาพภาพ ไม่ใช่ประสิทธิภาพ และแก้ shader/EngineController มาก.
