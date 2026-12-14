# EPD Clock Firmware (DA14585 / HMCLOCK)

Firmware tiếng Việt cho đồng hồ màn hình mực điện tử **E-Ink DA14585 (`DLG-CLOCK`)**, hỗ trợ tự động nhận kích thước tấm nền **2.13" BW (`212×104`)**, **2.13" BWR (`250×128`)** và **2.9" BWR (`296×128`)**.

- **Ứng dụng Android đi kèm**: [chiraitori/epd-clock-app](https://github.com/chiraitori/epd-clock-app) (tự động kiểm tra và tải `hmclock.img` từ GitHub Releases của repo này).

## Tính năng nổi bật
- **15 mặt đồng hồ tiếng Việt**: Đồng hồ số, Lịch tháng âm dương, Ảnh nền (lưu SPI flash), Sự kiện đếm ngược, Tổng quan, Tối giản, Ghi chú, Pomodoro, Tiến độ ngày/tháng/năm, Giờ thế giới, Đồng hồ kim, Lịch Ngựa, Lịch giờ dọc, Thú cưng, và Can Chi / Hướng dẫn Setup.
- **Font chữ tiếng Việt sắc nét**: Tạo bằng `Segoe UI Semibold` qua `fontool/mkvnfont.py` (đầy đủ dấu tiếng Việt và ký tự `·`).
- **OTA qua BLE (`0xFF00`)** kèm thanh tiến trình động trực tiếp trên màn hình E-Ink (`0% -> 20% -> 40% -> 60% -> 80% -> 100%`).
- **Stream Animation / Bad Apple!! (`0x9E`/`0x9F`)** nén PackBits RLE + XOR delta, LUT cân bằng giảm lưu ảnh.
- Biểu tượng Bluetooth (`ᛒ` / `ᛒ×`), hiển thị điện áp pin `V`, giờ ngủ ban đêm, và hiệu chuẩn sai số thạch anh.

## Hướng dẫn build cục bộ
Yêu cầu: **Arm GNU Toolchain (`arm-none-eabi-gcc`)** và **Renesas DA145xx SDK `6.0.22.1401`** (tải từ trang Renesas, không đi kèm trong repo).

```bash
export DA145XX_SDK="/path/to/DA145xx_SDK/6.0.22.1401"
python build_gcc.py
```

Hoặc đóng gói bộ file phát hành (`dist/hmclock.img`, `dist/hmclock.bin`, `dist/firmware-manifest.json`, `dist/SHA256SUMS.txt`):

```bash
python scripts/package_release.py v1.0.0
```

## Kích hoạt build tự động trên GitHub Actions
Trong **Settings → Secrets and variables → Actions** của repo này, thêm secret `DA145XX_SDK_URL` trỏ tới link tải trực tiếp file `SDK_6.0.22.1401.zip` của bạn. Khi push tag `v*` (ví dụ `v1.0.1`), GitHub Actions sẽ tự compile, kiểm tra giới hạn OTA `<= 65,535 bytes` và tạo GitHub Release mới chứa `hmclock.img`.
