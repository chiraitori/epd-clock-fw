# Đồng hồ E-Paper DA14585

---

![Thiết bị](./images/device.png)

## Giới thiệu

Dự án biến chiếc **bảng giá điện tử (ESL) đã qua sử dụng** thành một chiếc đồng hồ
màn hình E-Paper tiện dụng. Giao diện hoàn toàn bằng **tiếng Việt**.

Tính năng:

* ✅ 4 mặt hiển thị (đổi qua BLE)
* ✅ Giờ lớn, ngày tháng, thứ trong tuần
* ✅ Âm lịch (ngày/tháng)
* ✅ Lịch tháng thu nhỏ
* ✅ Ảnh đen/trắng hoặc đen/trắng/đỏ tải qua BLE
* ✅ Đếm ngược sự kiện + ghi chú tự do
* ✅ Hiển thị phần trăm pin và trạng thái BLE
* ✅ Lịch ngủ (tạm dừng cập nhật màn hình theo giờ)
* ✅ Đồng bộ giờ, hiệu chỉnh sai số qua BLE
* ✅ Cập nhật firmware OTA qua BLE

---

## Các mặt hiển thị

| Mặt | Nội dung |
| --- | --- |
| **0** | Giờ lớn, thứ + ngày/tháng/năm, âm lịch, phần trăm pin, trạng thái BLE |
| **1** | Lịch tháng (thứ 2 → chủ nhật) kèm giờ ở góc trên |
| **2** | Ảnh tuỳ chỉnh 250×128 (đen/trắng, hoặc đen/trắng/đỏ với panel 3 màu) |
| **3** | Đếm ngược tới sự kiện + ghi chú |

Màn hình sáng/tối, bố cục được tính theo độ phân giải thực tế của panel nên vẫn
hiển thị đúng trên các panel 212×104, 250×122 và 296×128.

---

## Biên dịch và nạp firmware

Cần SDK DA14585 phiên bản **6.0.22.1401**
([tải tại đây](https://www.renesas.com/en/document/swo/sdk60221401-da1453x-da145856)).

1. Đặt thư mục dự án vào:

   ```
   SDK_PATH/projects/target_apps/ble_examples/hmclock
   ```

2. Biên dịch bằng Keil, hoặc bằng GCC:

   ```bash
   python build_gcc.py
   ```

   Kết quả:

   ```
   BUILT hmclock.bin (...)
   BUILT hmclock.img (...), CRC=0x........
   ```

3. Nạp firmware:

   * Chạy **chế độ debug một lần**: firmware sẽ tự ghi vào Flash;
   * Hoặc dùng **SmartSnippets Toolbox** nạp vào RAM chạy một lần;
   * Hoặc dùng file `hmclock.img` để cập nhật OTA.

---

## Giao thức BLE

* Service: `0xFF00`
* Characteristic nhận lệnh: `0xFF01` (long value, tối đa **160 byte**/lần ghi)
* Characteristic điện áp pin: `0xFF02`
* Control point: `0xFF03`

Mọi lệnh gửi tới `0xFF01` đều bắt đầu bằng 1 byte mã lệnh.

### Bảng mã lệnh

| Mã | Tên | Dữ liệu | Mô tả |
| --- | --- | --- | --- |
| `0x90` | Đổi định dạng giờ | *(không)* | Chuyển 24h ↔ 12h |
| `0x91` | Đặt giờ | 12 byte | Đồng bộ ngày giờ (định dạng cũ, không đổi) |
| `0x92` | Hiệu chỉnh | `[1..2]` = số giây lệch (int16 LE) | Bù sai số sau một khoảng thời gian |
| `0x93` | Chọn mặt | `[1]` = 0..3 | Đặt mặt hiển thị |
| `0x94` | Mặt kế tiếp | *(không)* | Chuyển sang mặt kế tiếp |
| `0x95` | Làm mới nhanh | *(không)* | Vẽ lại mặt hiện tại (fast refresh) |
| `0x96` | Lịch ngủ | `[1]` = giờ bắt đầu, `[2]` = giờ kết thúc, `0xFF` = tắt | Tạm dừng cập nhật màn hình trong khoảng giờ |
| `0x97` | Đặt sự kiện | `[1..2]` = năm (LE), `[3]` = tháng, `[4]` = ngày, `[5..]` = tiêu đề UTF-8 | Đếm ngược tới sự kiện |
| `0x98` | Thêm ghi chú | `[1..]` = văn bản UTF-8 | Nối thêm vào ghi chú |
| `0x99` | Xoá ghi chú | *(không)* | Xoá nội dung ghi chú |
| `0x9A` | Gói ảnh | `[1]` = plane, `[2..3]` = offset (LE), `[4..]` = dữ liệu | Ghi trực tiếp vào framebuffer |
| `0x9B` | Kết thúc ảnh | *(không)* | Lưu ảnh vào Flash và hiển thị mặt 2 |
| `≥ 0xA0` | OTA | *(giữ nguyên)* | Các lệnh cập nhật firmware cũ |

### Định dạng lệnh `0x91` (giữ nguyên)

```
[0x91, year_lo, year_hi, month(0-11), day(1-31), hour, minute, second,
 wday(0=CN), l_year-2020, l_month-1, l_day]
```

### Lịch ngủ (`0x96`)

Ví dụ tắt màn hình từ 22h đến 6h:

```
[0x96, 22, 6]
```

Trong khoảng này đồng hồ vẫn chạy và vẫn gửi dữ liệu qua BLE, nhưng màn hình
không được vẽ lại. Hỗ trợ khoảng giờ vắt qua nửa đêm. Gửi `[0x96, 0xFF, 0xFF]`
để tắt lịch ngủ.

### Gửi ảnh (`0x9A` / `0x9B`)

Framebuffer là bộ đệm **vật lý** của panel:

* 250 dòng × 16 byte (128 pixel/dòng), bit cao (MSB) là pixel trái nhất.
* Tổng kích thước: `250 × 16 = 4000` byte cho mỗi plane.
* Plane `0` (BW): bit `1` = trắng, bit `0` = đen.
* Plane `1` (RED): bit `1` = đỏ (chỉ dùng với panel 3 màu).

Gửi lần lượt từng gói tối đa **156 byte** dữ liệu:

```
[0x9A, plane, offset_lo, offset_hi, data...]
```

Sau khi gửi hết, gửi `[0x9B]` để lưu vào Flash và hiển thị.

Nếu bạn có ảnh thường 250×128 (rộng × cao), hãy chuyển sang bộ đệm vật lý bằng
công thức sau (pixel `(x, y)` → byte `(249 - x) * 16 + (y >> 3)`, bit
`0x80 >> (y & 7)`):

```python
# img: ảnh 250x128, mode "1" (255 = trắng, 0 = đen)
fb = bytearray(4000)          # mặc định 0 = đen
for x in range(250):
    for y in range(128):
        if img.getpixel((x, y)):          # trắng
            off = (249 - x) * 16 + (y >> 3)
            fb[off] |= 0x80 >> (y & 7)
# gửi fb theo từng gói [0x9A, 0, off&0xFF, off>>8, ...]
```

Ảnh được lưu tại địa chỉ Flash `0x3B000` nên vẫn còn sau khi khởi động lại.

---

## Hiệu chỉnh thời gian

Theo quan sát, đồng hồ chạy nhanh khoảng 2 giây/ngày. Sau khi đồng bộ giờ, đợi
khoảng 2–3 tuần rồi hiệu chỉnh 2 lần là có thể chạy khá chính xác.

* Kết nối thiết bị, bấm **Hiệu chỉnh thời gian**, đợi khoảng 1 phút.
* Hiệu chỉnh xong nên đồng bộ lại giờ ngay.

![Bảng điều khiển](./images/ctrl.png)

---

## Vỏ và lắp ráp

File vỏ nằm trong thư mục `3D`, dùng kiểu nắp trượt, nên in bằng nhựa resin.

---

## Về bảng giá Hema

Các loại màn hình đã dùng:

| Kích thước | Màu | Kết nối | Model | Driver | Độ phân giải | Tháo | LED | File chân |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 2.13" | Đen/trắng | Hàn | HINK-E0213A41/A55 | IL3897 / SSD1675B | 212×104 | Khó | Có | `pinout_1/0.xlsx` |
| 2.13" | Đen/trắng | Đế cắm | OPM021B1 | IL3895 / SSD1673A | 250×122 | Khó | Có | `pinout_0.xlsx` |
| 2.13" | Đen/trắng/đỏ | Hàn | HINK-E0213A67 | IL3897 | 250×122 | Khó | 3 màu | `pinout_0.xlsx` |
| 2.9" | Đen/trắng/đỏ | Đế cắm | HINK-E029A10 | IL3897 | 296×128 | Dễ | Có | `pinout_0.xlsx` |

---

### Thông tin lưu trong Flash

#### Cấu hình chân màn hình (địa chỉ `0x39000`)

Ví dụ:

```
09 01 FF FF FF FF FF FF 21 22 10  01  20  07  11  23
                        CS ?? RST CLK SDI DC BUSY PWR
```

* Byte đầu `09`: loại màn hình.
* Byte thứ hai `01`: cờ bật cấu hình chân (`01` = hợp lệ).

#### Độ phân giải màn hình (địa chỉ `0x3A000`)

Ví dụ:

```
00 25 00 00 92 fa a8 fe 00 01 80 00 28 01 04 00
                          0080  0128          128x296  BWR
```

---

## Ghi chú

* Firmware gốc của bảng giá nằm trong vùng SUOTA của Flash.
* Hầu hết bảng giá dùng bộ nạp OTP nhưng tiếp tục nạp firmware từ Flash.
* Flash chứa cấu hình màn hình và chân, nên firmware mới không cần hard-code.
* Firmware gốc không quảng bá BLE nên khó cập nhật OTA; cần nạp một lần qua
  chân hoặc SmartSnippets.
* Pin của bảng giá thường đã yếu, nên thay pin khi tháo máy.
* Ảnh tuỳ chỉnh được lưu ở `0x3B000` (4 sector 4K kế tiếp vùng cấu hình).
