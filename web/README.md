# Smart Bike – Web Dashboard

หน้าเว็บแสดงข้อมูลจากบอร์ดแบบเรียลไทม์: ความเร็ว ระยะทาง รอบล้อ (KY-021) ชีพจร (KY-039) และสถานะไฟ KY-011
เป็นไฟล์เดียว `index.html` ไม่ต้อง build ถ้ายังไม่ได้ใส่ `DB_URL` หน้าเว็บจะเข้า **โหมดสาธิต** (ข้อมูลจำลอง) เอง

```
STM32 ──USART1 (PA9), JSON ทุก 500 ms──▶ ESP32-S3 ──WiFi, HTTPS PUT ทุก 1 วิ──▶ Firebase /bike ──สตรีม──▶ หน้าเว็บ
```

| ส่วน | ไฟล์ |
|------|------|
| STM32 ส่ง JSON | `Core/Src/main.c` (`link_send_telemetry()`) |
| ESP32 ส่งต่อขึ้น Firebase / รับคำสั่งจาก `/cmd` | `esp32/BikeBridge/BikeBridge.ino` |
| หน้าเว็บ | `web/index.html` |

## ค่าใช้จ่าย: ฟรี
ใช้แพ็กเกจ **Spark** (ฟรี ไม่ต้องใส่บัตรเครดิต): เก็บข้อมูลได้ 1 GB, ดาวน์โหลดได้ 10 GB/เดือน (360 MB/วัน), เชื่อมต่อพร้อมกันได้ 100 เครื่อง
โปรเจกต์นี้ใช้ประมาณ 1–2 MB ต่อชั่วโมงต่อหน้าเว็บที่เปิดอยู่ จึงเหลือเฟือ ถ้าใช้เกินโควตา Firebase จะหยุดให้บริการจนถึงเดือนถัดไป แต่ไม่เรียกเก็บเงิน
**ห้ามกด Upgrade เป็นแพ็กเกจ Blaze** เพราะต้องผูกบัตรและคิดเงินตามการใช้งาน

## ขั้นตอนทำให้ใช้งานได้จริง

### 1. สร้าง Firebase Realtime Database
1. [console.firebase.google.com](https://console.firebase.google.com) → **Add project** (ปิด Google Analytics ได้)
2. **Build → Realtime Database → Create database** → location **Singapore** → **Start in locked mode**
3. แท็บ **Rules** วางโค้ดนี้แล้วกด **Publish** (ทุกคนอ่านได้ เขียนได้เฉพาะ ESP32 ที่มี secret):
   ```json
   { "rules": { "bike": { ".read": true, ".write": false } } }
   ```
4. คัดลอก URL ฐานข้อมูลด้านบนหน้า Data เช่น `https://xxx-default-rtdb.asia-southeast1.firebasedatabase.app`
5. ไอคอนเฟือง → **Project settings → Service accounts → Database secrets → Show** → คัดลอก secret
   **ห้าม** ใส่ secret ลงไฟล์ที่ commit เพราะ repo เป็นสาธารณะ

### 2. ทดสอบเว็บกับ Firebase (ยังไม่ต้องใช้บอร์ด)
1. ใส่ URL จากข้อ 1.4 ในบรรทัด `const DB_URL = "";` ของ `web/index.html`
2. ส่งข้อมูลทดสอบจาก PowerShell (แก้ `<db>` และ `<secret>`):
   ```powershell
   $body = '{"speed":18.5,"dist":0.42,"rev":200,"wheel":2105,"bpm":96,"finger":1,"led":"GREEN","t":{".sv":"timestamp"}}'
   Invoke-RestMethod -Method Put -Uri "https://<db>/bike.json?auth=<secret>" -Body $body
   ```
3. เปิด `index.html` ควรเห็นสถานะ **ออนไลน์** และตัวเลขตามที่ส่ง ผ่านไป 10 วินาทีจะขึ้น **รอข้อมูลจากบอร์ด** เป็นเรื่องปกติ เพราะเราส่งแค่ครั้งเดียว

### 3. ต่อสาย STM32 ↔ ESP32-S3
| NUCLEO-F411RE | ESP32-S3 | หมายเหตุ |
|---|---|---|
| PA9 (D8) USART1 TX | GPIO18 (RX) | ข้อมูลไป ESP32 |
| GND | GND | **ต้องต่อกราวด์ร่วม** |
| PA10 (D2) USART1 RX | GPIO17 (TX) | คำสั่งจาก Firebase `/cmd` ไป STM32 (ดูหัวข้อ "ส่งคำสั่งไปบอร์ด") |

ทั้งสองบอร์ดใช้ลอจิก 3.3V ต่อตรงได้ ไม่ต้องใช้ level shifter

### 4. แฟลช STM32
`main.c` ส่ง JSON 1 บรรทัดทาง USART1 ทุก 500 ms แล้ว เปิดใน STM32CubeIDE แล้วกด **Run**

### 5. แฟลช ESP32-S3 (Arduino IDE)
1. Boards Manager → ติดตั้ง **esp32 by Espressif** → เลือกบอร์ด **ESP32S3 Dev Module**
2. คัดลอก `esp32/BikeBridge/secrets.example.h` เป็น `secrets.h` ในโฟลเดอร์เดียวกัน แล้วใส่ WiFi, URL และ secret
   (ESP32 ต่อได้เฉพาะ WiFi **2.4 GHz** ใช้ hotspot มือถือได้)
3. เปิด `esp32/BikeBridge/BikeBridge.ino` → **Upload**
4. เปิด Serial Monitor ที่ 115200 ควรเห็น `WiFi OK` แล้วตามด้วย `PUT 204 {...}` ทุกวินาที
   ถ้าไม่มีข้อความเลยและเสียบสายที่พอร์ต USB ตรงของชิป ให้ตั้ง Tools → **USB CDC On Boot: Enabled**

### 6. เปิดหน้าเว็บ
เปิด `web/index.html` สถานะต้องเป็น **ออนไลน์** ตัวเลขขยับตามการหมุนล้อและการวัดชีพจร
ถ้าอยากให้เปิดจากมือถือได้ ให้ host โฟลเดอร์ `web/` บน GitHub Pages หรือ Firebase Hosting

### วันพรีเซนต์
- ใช้ hotspot มือถือ 2.4 GHz ทั้ง ESP32 และโน้ตบุ๊ก
- ถ้าเน็ตล่ม เปิด `index.html?demo` เพื่อแสดงข้อมูลจำลองแทน

## ส่งคำสั่งไปบอร์ด (`/cmd` → ESP32 → STM32)

```
Firebase /cmd ──ESP32 อ่านทุก 1 วิ──▶ ESP32 ตรวจคำสั่ง ──USART1──▶ STM32 ──คำตอบ──▶ ESP32 ──▶ Firebase /ack
```

เขียนคำสั่งลง `/cmd` ในรูปแบบนี้ `id` ต้องเปลี่ยนทุกครั้งที่สั่ง (ใช้เวลาปัจจุบันได้ เช่น `Date.now()`) ESP32 จะส่งเฉพาะคำสั่งที่ `id` ใหม่
```json
{ "c": "LED RED", "id": 1765000000000 }
```

| `c` | ผล |
|---|---|
| `PING` | ทดสอบการเชื่อมต่อ |
| `RESET` | รีเซ็ตระยะทางและจำนวนรอบ |
| `LIMIT 5` … `LIMIT 99` | ตั้ง speed limit (km/h) |
| `WHEEL 1` … `WHEEL 5` | เลือกขนาดล้อ |
| `LED AUTO` / `LED RED` / `LED GREEN` / `LED OFF` | โหมดไฟ KY-011 |

ESP32 ตรวจคำสั่งก่อนส่ง ถ้าไม่ใช่คำสั่งในตาราง หรือค่าเกินช่วง จะไม่ส่งไป STM32
คำตอบจะถูกเขียนลง `/ack`:
```json
{ "cmd": "LED RED", "reply": { "ack": "LED", "mode": "RED", "led": "RED" }, "t": 1765000000000 }
```
ถ้าคำสั่งผิด `reply` จะเป็น `{"err":"..."}` (เช่น `{"err":"rejected by ESP32"}`)

**ทดสอบจาก PowerShell** (แก้ `<db>` และ `<secret>`) แล้วดู KY-011 เปลี่ยนเป็นสีแดงภายใน ~1–2 วินาที:
```powershell
$body = '{"c":"LED RED","id":' + [DateTimeOffset]::Now.ToUnixTimeMilliseconds() + '}'
Invoke-RestMethod -Method Put -Uri "https://<db>/cmd.json?auth=<secret>" -Body $body
Start-Sleep 3; Invoke-RestMethod -Uri "https://<db>/ack.json?auth=<secret>"
```

**ถ้าจะให้หน้าเว็บส่งคำสั่งเอง** (หน้าเว็บไม่มี secret) ต้องเปิดสิทธิ์เขียน `/cmd` และอ่าน `/ack` ในแท็บ Rules:
```json
{ "rules": {
  "bike": { ".read": true, ".write": false },
  "ack":  { ".read": true, ".write": false },
  "cmd":  { ".read": false, ".write": true,
            ".validate": "newData.child('c').isString() && newData.child('c').val().length <= 16 && newData.hasChild('id')" }
} }
```
ใครที่รู้ URL ฐานข้อมูลจะส่งคำสั่งได้ แต่ ESP32 รับเฉพาะคำสั่งในตารางด้านบน จึงทำได้แค่เปลี่ยนไฟ ตั้ง limit เลือกล้อ หรือรีเซ็ตระยะทาง

ไม่มีเน็ตก็ทดสอบได้: พิมพ์คำสั่งเดียวกันใน Serial Monitor ของ ESP32 (115200, **Newline**) ESP32 จะตรวจแล้วส่งต่อให้ STM32 เหมือนกัน

## รูปแบบข้อมูลที่ `/bike`

```json
{ "speed": 23.4, "dist": 1.25, "rev": 594, "wheel": 2105, "bpm": 92, "finger": 1, "led": "GREEN", "t": 1765000000000 }
```

| field    | ความหมาย                                   | มาจาก `main.c`          |
|----------|--------------------------------------------|-------------------------|
| `speed`  | ความเร็ว km/h                               | `speed_kmh_x10() / 10`  |
| `dist`   | ระยะทาง km                                 | `distance_mm / 1e6`     |
| `rev`    | จำนวนรอบล้อ                                 | `ky021_count`           |
| `wheel`  | เส้นรอบวงล้อ mm                             | `wheel_circ_mm()`       |
| `bpm`    | ชีพจร (0 = กำลังวัด)                         | `hr_bpm`                |
| `finger` | 1 = มีนิ้วบนเซนเซอร์                         | `hr_finger`             |
| `led`    | `"RED"` / `"GREEN"` / `"OFF"` สถานะ KY-011  | `apply_led()`           |
| `limit`  | speed limit km/h (ไฟแดงเมื่อเร็วเกิน)         | `speed_limit_kmh`       |
| `mode`   | โหมดไฟ `"AUTO"` / `"RED"` / `"GREEN"` / `"OFF"` | `led_mode`           |
| `t`      | เวลาเซิร์ฟเวอร์ ESP32 ส่ง `{".sv":"timestamp"}` แล้ว Firebase แปลงเป็นเวลาจริง ใช้เช็กว่าบอร์ดยังออนไลน์ (ไม่มีข้อมูลใหม่ 10 วิ = offline) | ESP32 |

## แก้ปัญหา

| อาการ | สาเหตุที่น่าจะเป็น |
|---|---|
| เว็บขึ้น "ไม่มีสิทธิ์อ่าน" | Rules ไม่ได้เปิด `.read` ของ `bike` (ข้อ 1.3) |
| เว็บขึ้น "กำลังเชื่อมต่อใหม่" วนไปเรื่อยๆ | `DB_URL` ผิด หรือเครื่องไม่มีเน็ต |
| เว็บขึ้น "รอข้อมูลจากบอร์ด" ตลอด | ESP32 ไม่ได้ส่ง ให้ดู Serial Monitor |
| Serial Monitor ไม่มี `PUT` เลย | ESP32 ไม่ได้รับข้อมูลจาก STM32 เช็กว่าต่อสาย PA9→GPIO18 และต่อ GND ร่วมกันแล้ว |
| `PUT 401` | `DB_SECRET` ผิด |
| `PUT -1` หรือเลขติดลบ | WiFi หลุด หรือ `DB_URL` ผิด |
| ไม่ขึ้น `WiFi OK` | ดูบรรทัดที่ ESP32 พิมพ์ตอนบูตและทุก 5 วินาที (ตารางด้านล่าง) |
| พิมพ์ `PING` ใน Serial Monitor แล้วไม่มี `STM32 reply` | สาย D8→GPIO18 หลุดหรือเสียบผิดขา (ขา `RX`/`TX` บนบอร์ด ESP32 คือ GPIO44/43 ไม่ใช่ขาที่ใช้) |

### ESP32 ต่อ WiFi ไม่ติด
ตอนบูต `BikeBridge` จะสแกน WiFi แล้วพิมพ์รายชื่อเครือข่าย 2.4 GHz ที่เห็น บอกว่าเจอ `WIFI_SSID` หรือไม่
และพิมพ์ความยาวของ `WIFI_PASS` (ไม่พิมพ์ตัวรหัส) ระหว่างที่ยังต่อไม่ติดจะพิมพ์ `WiFi: ..., last reason N (...)` ทุก 5 วินาที

| เห็นอะไร | สาเหตุ / วิธีแก้ |
|---|---|
| `NOT FOUND` | ชื่อไม่ตรงทุกตัวอักษร หรือเป็น 5 GHz (iPhone เปิด Maximize Compatibility, Android ตั้ง band 2.4 GHz) |
| `WIFI_PASS: .. chars` ไม่เท่ารหัสจริง หรือมีคำเตือน `SPACE` / `NON-ENGLISH` | แก้รหัสใน `secrets.h` (ตัว `"` และ `\` ต้องเขียนเป็น `\"` และ `\\`) |
| `reason 15 (4WAY_HANDSHAKE_TIMEOUT)` ทั้งที่รหัสถูกและสัญญาณแรง | router ตั้งความปลอดภัยแบบที่ ESP32 เข้าไม่ได้ ใช้ hotspot มือถือแทน (เจอกับ router True ที่บ้าน) |
| สัญญาณต่ำกว่าประมาณ -80 dBm | ย้ายบอร์ดเข้าใกล้ router / มือถือ |
