# EmBedded-Project — Bike Computer + Heart Rate (STM32F411RE)

Final Project วิชา Embedded System Lab (Fall 2026)

ไมล์จักรยานที่วัดความเร็ว ระยะทาง และชีพจรของผู้ขี่ บน **NUCLEO-F411RE**
โดยใช้ **ESP32-S3** เป็น WiFi bridge ส่งข้อมูลขึ้น Firebase และรับคำสั่งกลับมาที่บอร์ด

---

## สถานะปัจจุบัน

| ส่วน | สถานะ |
|---|---|
| KY-021 วัดความเร็ว / ระยะทาง / จำนวนรอบล้อ | ✅ เสร็จ |
| KY-039 วัดชีพจร (BPM) + ตรวจว่ามีนิ้ววางหรือไม่ | ✅ เสร็จ |
| KY-011 ไฟเตือนความเร็ว (เขียว / แดง) | ✅ เสร็จ |
| ปุ่ม B1 เปลี่ยนขนาดล้อ, LD2 กะพริบตามรอบล้อ | ✅ เสร็จ |
| แสดงผลผ่าน Serial (USART2 → PC) | ✅ เสร็จ |
| STM32 ↔ ESP32-S3 (USART1) — ฝั่ง STM32 | ✅ ส่ง telemetry JSON ทุก 0.5 วินาที + รับคำสั่ง ([UART Protocol](#uart-protocol-stm32--esp32-s3)) |
| ESP32-S3 ↔ Firebase (`esp32/BikeBridge`) | ✅ ทดสอบกับบอร์ดจริงแล้ว อัปโหลด telemetry ไป `/bike` + อ่านคำสั่งจาก `/cmd` ตรวจแล้วส่งให้ STM32 คำตอบไป `/ack` ([รายละเอียด](web/README.md#ส่งคำสั่งไปบอร์ด-cmd--esp32--stm32)) |
| Dashboard (`web/index.html`) | ✅ ดู [web/README.md](web/README.md) |

---

## Hardware

| อุปกรณ์ | ประเภท | หน้าที่ |
|---|---|---|
| NUCLEO-F411RE (STM32F411RET6) | MCU | อ่านเซนเซอร์ ประมวลผล ควบคุม LED |
| KY-021 Mini reed switch + แม่เหล็กติดซี่ล้อ | Sensor (digital) | นับรอบล้อ → ความเร็ว, ระยะทาง |
| KY-039 Heartbeat sensor | Sensor (analog) | วัดชีพจรจากปลายนิ้ว |
| KY-011 2-color LED (แดง / เขียว) | Actuator | เตือนเมื่อขี่เร็วเกินกำหนด |
| ESP32-S3 (NodeMCU) | WiFi bridge | ส่งข้อมูลขึ้น Firebase (`esp32/BikeBridge`) |

---

## Wiring Diagram

![Hardware wiring diagram](docs/hardware-wiring.svg)

<details>
<summary>แผนผังแบบ schematic</summary>

![Wiring schematic](docs/wiring.svg)

</details>

<details>
<summary>แบบ text (สำหรับเปิดดูใน editor)</summary>

```text
                    ┌──────────────── NUCLEO-F411RE ─────────────────┐
                    │  A0   D7   3V3  GND   D5   D4        D8    D2  │
                    │ PA0  PA8              PB4  PB5      PA9  PA10  │
                    └──┬────┬────┬────┬─────┬────┬─────────┬─────┬───┘
                       │    │    │    │     │    │         │     │
  3V3 bus ─────────────┼────┼────●────┼─────┼────┼─────────┼─────┼
  GND bus ─────────────┼────┼─────────●─────┼────┼─────────┼─────┼────────┐
                       │    │               │    │         │     │        │
   KY-039   S ─────────┘    │               │    │         │     │        │
            + ── 3V3        │               │    │         │     │        │
            − ── GND        │               │    │         │     │        │
                            │               │    │         │     │        │
   KY-021   S ──────────────┘               │    │         │     │        │
            + ── 3V3                        │    │         │     │        │
            − ── GND                        │    │         │     │        │
                                            │    │         │     │        │
   KY-011   R ──────────────[220 Ω]─────────┘    │         │     │        │
            G ──────────────[220 Ω]──────────────┘         │     │        │
            − ── GND                                       │     │        │
                                                           │     │        │
   ESP32-S3 GPIO18 (RX) ───────────────────────────────────┘     │        │
            GPIO17 (TX) ─────────────────────────────────────────┘        │
            GND ──────────────────────────────────────────────────────────┘

  * KY-011 ของเรา: ฉลาก R กับ − บนโมดูลสลับกัน (ดูหมายเหตุด้านล่าง)
```

</details>

> ⚠️ **ใช้ไฟ 3V3 กับทุกโมดูล** — ขา PA0 ในโหมด analog ไม่ทนไฟ 5 V ถ้าจ่ายไฟ KY-039 ที่ 5 V สัญญาณ S อาจเกิน 3.3 V
>
> ⚠️ **ลำดับขาของโมดูลแต่ละยี่ห้ออาจไม่เหมือนกัน** — ดูตัวอักษรบนบอร์ด (S / + / −, R / G / −) ก่อนต่อทุกครั้ง
>
> ⚠️ **KY-011 ต้องต่อตัวต้านทาน ~220 Ω อนุกรมที่ขา R และ G** — โมดูลส่วนใหญ่ไม่มีตัวต้านทานในตัว ถ้าต่อตรงเข้า GPIO กระแสจะเกินจนหลอดขาด (หลอดเขียวของเราขาดไปหนึ่งตัวแบบนี้) และอาจทำให้ขา STM32 เสียได้
>
> ⚠️ **KY-011 ตัวที่เราใช้ (ของ clone) พิมพ์ฉลากขา `R` กับ `−` สลับกัน** — ต้องต่อขาที่พิมพ์ว่า `−` ไปที่ D5 (ผ่าน 220 Ω) และขาที่พิมพ์ว่า `R` ไปที่ GND ไฟถึงจะติด
> ถ้าไฟไม่ติด ให้ทดสอบโมดูลแยก: ต่อขาหนึ่งลง GND แล้วจิ้มอีกขาผ่าน 220 Ω ไปที่ 3V3 ทีละขา ขาที่ทำให้ไฟติดคือขาสีนั้น (LED มีขั้ว ถ้าไม่ติดเลยให้สลับขาที่ต่อ GND)

---

## Pin Map

### ขาที่ต่อกับอุปกรณ์ภายนอก

| MCU Pin | Arduino Header | Morpho | Peripheral / Mode | ต่อกับ | หมายเหตุ |
|---|---|---|---|---|---|
| **PA0** | A0 (CN8-1) | CN7-28 | ADC1_IN0, 12-bit | KY-039 `S` | สุ่มอ่าน 100 Hz, trigger จาก TIM2 TRGO |
| **PA8** | D7 (CN9-8) | CN10-23 | GPIO_EXTI8, falling edge, pull-up | KY-021 `S` | แม่เหล็กผ่าน → สวิตช์ต่อลง GND, debounce 50 ms |
| **PB4** | D5 (CN9-6) | CN10-27 | TIM3_CH1, PWM 1 kHz | KY-011 `R` (แดง) ผ่าน 220 Ω | duty 0–999 (โมดูลของเรา: ขาที่พิมพ์ว่า `−`) |
| **PB5** | D4 (CN9-5) | CN10-29 | TIM3_CH2, PWM 1 kHz | KY-011 `G` (เขียว) ผ่าน 220 Ω | duty 0–999 |
| **PA9** | D8 (CN5-1) | CN10-21 | USART1_TX, 115200 8N1 | ESP32-S3 `RX` (GPIO18) | telemetry ไป ESP32 |
| **PA10** | D2 (CN9-3) | CN10-33 | USART1_RX, 115200 8N1 (IRQ on) | ESP32-S3 `TX` (GPIO17) | รับคำสั่งจาก ESP32 |
| 3V3 | CN6-4 | CN7-16 | Power | `+` ของ KY-039, KY-021 | |
| GND | CN6-6 | CN7-8 | Ground | `−` ของทุกโมดูล (+ ESP32-S3) | GND ร่วมกันทั้งระบบ (KY-011 ของเรา: ขาที่พิมพ์ว่า `R`) |

### ขาบนบอร์ด Nucleo (ไม่ต้องต่อสายเพิ่ม)

| MCU Pin | ชื่อ | Mode | หน้าที่ |
|---|---|---|---|
| PC13 | B1 (ปุ่มสีน้ำเงิน) | GPIO_EXTI13, falling edge | กดเปลี่ยนขนาดล้อ (debounce 250 ms) |
| PA5 | LD2 (LED เขียว) | GPIO output | กะพริบ 50 ms ทุกครั้งที่ล้อหมุนครบรอบ |
| PA2 | USART2_TX | Async 115200 8N1 | `printf` → ST-LINK Virtual COM Port → PC |
| PA3 | USART2_RX | Async 115200 8N1 | |
| PA13 | SWDIO | Serial Wire | Debug / Flash |
| PA14 | SWCLK | Serial Wire | Debug / Flash |
| PB3 | SWO | Trace | (D3 — ห้ามใช้เป็นขาอื่น) |
| PH0 / PH1 | OSC_IN / OSC_OUT | HSE (จาก ST-LINK MCO) | ตั้งไว้ใน `.ioc` แต่โค้ดตอนนี้ใช้ HSI |
| PC14 / PC15 | OSC32_IN / OSC32_OUT | LSE | ไม่ได้ใช้ในโค้ด |

---

## Peripheral Configuration

| Peripheral | การตั้งค่า | ใช้ทำอะไร |
|---|---|---|
| System clock | HSI 16 MHz → PLL → **84 MHz** (APB1 42 MHz, APB2 84 MHz) | |
| TIM2 | PSC 8399, ARR 99 → **100 Hz**, TRGO = Update | ตัว trigger ADC สำหรับ KY-039 |
| TIM3 | PSC 83, ARR 999 → **PWM 1 kHz** (CH1, CH2) | ความสว่าง KY-011 |
| TIM5 | PSC 83, ARR 0xFFFFFFFF → **1 MHz** free-running 32-bit | timestamp ระดับ µs สำหรับวัดคาบรอบล้อ |
| ADC1 | 12-bit, CH0, 84 cycles, external trigger TIM2, interrupt | อ่าน KY-039 |
| USART1 | 115200 8N1, RX/TX แบบ interrupt | สื่อสารกับ ESP32-S3 |
| USART2 | 115200 8N1 | Serial monitor / debug |
| EXTI | line 8 (PA8), line 13 (PC13) | KY-021, ปุ่ม B1 |

---

## การทำงาน

**ความเร็ว / ระยะทาง (KY-021)**
- ทุกครั้งที่แม่เหล็กผ่าน จะเกิด interrupt และเก็บเวลาจาก TIM5 (µs)
- ความเร็ว (km/h) = เส้นรอบวงล้อ (mm) × 3.6 / คาบหนึ่งรอบ (ms)
- ระยะทางเพิ่มขึ้นทีละหนึ่งเส้นรอบวงล้อต่อรอบ
- ถ้าไม่มีพัลส์เกิน 3 วินาที ความเร็วจะเป็น 0

**ขนาดล้อ (กด B1 เพื่อเปลี่ยน)**

| # | ขนาดยาง | เส้นรอบวง |
|---|---|---|
| 1 | 700x25c (road) | 2105 mm |
| 2 | 700x28c (road) | 2136 mm |
| 3 | 26x2.1 (MTB) | 2068 mm |
| 4 | 27.5x2.1 (MTB) | 2148 mm |
| 5 | 29x2.1 (MTB) | 2288 mm |

**ไฟเตือน (KY-011)** — โหมด `AUTO` (ค่าเริ่มต้น): เร็วกว่า speed limit (เริ่มต้น 25 km/h) เป็นสีแดง ไม่เกินเป็นสีเขียว
ESP32 สั่งเปลี่ยน limit หรือบังคับสีได้ผ่านคำสั่ง `LIMIT` / `LED`

**ชีพจร (KY-039)** — สุ่มอ่าน 100 ครั้ง/วินาที แล้วประมวลผลตามลำดับนี้
1. low-pass filter ตัด noise
2. ลบ baseline ที่เปลี่ยนช้า ๆ ออก
3. ใช้ threshold แบบปรับเอง (ครึ่งหนึ่งของความสูงพัลส์ล่าสุด)
4. นับ beat เมื่อสัญญาณตัด threshold ขึ้น แล้วเฉลี่ย BPM จาก 4 beat ล่าสุด

ถ้าค่า ADC ≥ 4080 นานเกิน 1 วินาที จะถือว่า "ไม่มีนิ้ว" และค่า BPM ที่รับได้อยู่ในช่วง 40–200

### ค่าที่ปรับได้ (`Core/Src/main.c`)

| `#define` | ค่าเริ่มต้น | ความหมาย |
|---|---|---|
| `SPEED_LIMIT_KMH` | 25 | speed limit เริ่มต้น (เกินค่านี้ KY-011 เป็นสีแดง) |
| `LINK_TX_PERIOD_MS` | 500 | คาบการส่ง telemetry ไป ESP32 |
| `KY021_DEBOUNCE_US` | 50000 | พัลส์ล้อที่ห่างกันน้อยกว่านี้ถูกตัดทิ้ง |
| `SPEED_TIMEOUT_US` | 3000000 | ไม่มีพัลส์นานเท่านี้ → ความเร็ว = 0 |
| `PRINT_PERIOD_MS` | 500 | คาบการพิมพ์สถานะ |
| `HR_PLOT_MODE` | 0 | ตั้งเป็น 1 เพื่อพิมพ์ `signal,threshold` สำหรับ Serial Plotter |
| `HR_MIN_AMP` | 3.0 | ความสูงพัลส์ขั้นต่ำที่นับเป็น beat (ต้องจูนตามเซนเซอร์) |
| `HR_SAT_LEVEL` | 4080 | ค่า ADC ที่ถือว่าอิ่มตัว (ไม่มีนิ้ว) |

---

## UART Protocol (STM32 ↔ ESP32-S3)

- **USART1**, 115200 8N1, ไม่มี flow control
- STM32 **PA9 (TX) → ESP32 RX**, STM32 **PA10 (RX) ← ESP32 TX**, GND ร่วมกัน
- ส่งเป็นข้อความทีละบรรทัด จบด้วย `\n` (ฝั่ง STM32 รับ `\r\n` ได้ด้วย)

### STM32 → ESP32: Telemetry (ทุก 0.5 วินาที)

ESP32 (`esp32/BikeBridge`) ส่งต่อบรรทัดนี้ขึ้น Firebase `/bike` ให้ dashboard อ่าน ชื่อ field จึงต้องตรงกับที่ `web/index.html` ใช้

```json
{"speed":18.4,"dist":0.42,"rev":201,"wheel":2105,"bpm":96,"finger":1,"led":"GREEN","limit":25,"mode":"AUTO"}
```

| Field | ชนิด | ความหมาย |
|---|---|---|
| `speed` | number | ความเร็ว km/h (ทศนิยม 1 ตำแหน่ง) |
| `dist` | number | ระยะทางสะสม km (ทศนิยม 2 ตำแหน่ง) |
| `rev` | int | จำนวนรอบล้อสะสม |
| `bpm` | int | ชีพจร, `0` = ยังวัดไม่ได้ |
| `finger` | 0 / 1 | `1` = มีนิ้ววางบน KY-039 |
| `wheel` | int | เส้นรอบวงล้อที่เลือกอยู่ (mm) |
| `limit` | int | speed limit ปัจจุบัน (km/h) |
| `led` | string | สีที่ KY-011 แสดงอยู่: `RED` / `GREEN` / `OFF` |
| `mode` | string | โหมด LED: `AUTO` / `RED` / `GREEN` / `OFF` |

### ESP32 → STM32: Commands

ตัวพิมพ์เล็ก/ใหญ่ได้ทั้งคู่ ทุกคำสั่งจะได้ JSON ตอบกลับ 1 บรรทัด

| คำสั่ง | ผล | ตอบกลับ |
|---|---|---|
| `PING` | ทดสอบการเชื่อมต่อ | `{"ack":"PONG"}` |
| `RESET` | รีเซ็ตระยะทางและจำนวนรอบเป็น 0 | `{"ack":"RESET"}` |
| `LIMIT <5-99>` | ตั้ง speed limit (km/h) | `{"ack":"LIMIT","limit":30}` |
| `WHEEL <1-5>` | เลือกขนาดล้อ (ตามตารางขนาดล้อ) | `{"ack":"WHEEL","wheel":2068}` |
| `LED <AUTO\|RED\|GREEN\|OFF>` | โหมด KY-011 | `{"ack":"LED","mode":"RED","led":"RED"}` |

ข้อผิดพลาดจะตอบกลับเป็น `{"err":"..."}` เช่น

| กรณี | ตอบกลับ |
|---|---|
| ไม่รู้จักคำสั่ง | `{"err":"unknown command"}` |
| ค่า limit ผิด | `{"err":"LIMIT needs 5-99"}` |
| ค่า wheel ผิด | `{"err":"WHEEL needs 1-5"}` |
| โหมด LED ผิด | `{"err":"LED needs AUTO/RED/GREEN/OFF"}` |
| บรรทัดยาวเกิน 63 ตัวอักษร | `{"err":"line too long"}` |
| ส่งคำสั่งถี่เกิน คำสั่งก่อนหน้ายังไม่ถูกประมวลผล | `{"err":"busy, command dropped"}` |

> คำตอบ `{"ack":...}` / `{"err":...}` มาทาง UART เดียวกับ telemetry `BikeBridge.ino` จึงแยกบรรทัดที่มี `"speed"` ไป `/bike` ส่วนบรรทัดอื่นไป `/ack`

### ทดสอบโดยไม่มี ESP32

ใช้ USB-to-UART adapter แบบ **3.3V** แทน ESP32

1. ต่อ adapter **RX → PA9 (D8)**, **TX → PA10 (D2)**, **GND → GND**
2. เปิด serial monitor ที่ COM port ของ adapter: 115200 8N1, line ending = `LF` หรือ `CR+LF`
3. ควรเห็น telemetry JSON ขึ้นทุก 0.5 วินาที ลองพิมพ์ `PING`, `LIMIT 10`, `LED RED` ได้เลย
4. COM port ของ ST-LINK (USART2) จะแสดง log `[LINK] <- …` / `[LINK] -> …` ของทุกคำสั่ง

---

## Build & Run

1. เปิดโปรเจกต์ด้วย **STM32CubeIDE** (สร้างจาก STM32CubeMX 6.15)
   *File → Open Projects from File System…* → เลือกโฟลเดอร์นี้
2. Build (`Ctrl+B`) แล้ว Run / Debug ผ่าน ST-LINK บนบอร์ด (ใช้ `FinalProject Debug.launch`)
3. เปิด Serial monitor ที่ COM port ของ ST-LINK ด้วย **115200 8N1**

ตัวอย่าง output:

```text
Bike computer boot OK
Press blue button B1 to change wheel size
Speed limit: 25 km/h (KY011 red above, green otherwise)
ESP32 link: USART1 115200 8N1 (PA9 TX, PA10 RX), telemetry every 500 ms
Wheel 1/5: 700x25c (road), circumference = 2105 mm
Wheel 2105 mm | Speed 18.4 km/h | Dist 0.42 km | Rev 201 | LED GREEN (AUTO, limit 25) | HR 96 bpm (sig 12, raw 2310)
[LINK] <- LIMIT 15
[LINK] -> {"ack":"LIMIT","limit":15}
```

> ถ้าแก้ไฟล์ `FinalProject.ioc` แล้ว generate code ใหม่ ให้เขียนโค้ดเองเฉพาะในบล็อก `/* USER CODE BEGIN */ … /* USER CODE END */` เท่านั้น ไม่อย่างนั้นโค้ดจะถูกเขียนทับ

---

## โครงสร้างโปรเจกต์

```text
├── Core/
│   ├── Inc/            main.h (ชื่อขา), HAL config
│   └── Src/
│       ├── main.c      โค้ดหลักทั้งหมด (sensor, signal processing, LED, UART link)
│       └── stm32f4xx_it.c / _hal_msp.c   interrupt handlers, MSP init
├── Drivers/            STM32 HAL + CMSIS
├── docs/
│   ├── hardware-wiring.svg / .png   ผังต่อสายแบบภาพบอร์ดจริง (ใช้ในรายงาน)
│   └── wiring.svg      แผนผังการต่อวงจรแบบ schematic
├── esp32/BikeBridge/   โค้ด ESP32-S3: รับ JSON จาก STM32 → Firebase
├── web/                Dashboard (index.html) + วิธีตั้งค่า Firebase
├── FinalProject.ioc    ไฟล์ตั้งค่า STM32CubeMX
└── STM32F411RETX_*.ld  linker scripts
```
