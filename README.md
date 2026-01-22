# LabPlus — Vaccine Cold Chain Monitoring (Capstone Lab)

Hệ thống giám sát chuỗi lạnh bảo quản vắc-xin (2°C–8°C) gồm ESP32 Node/Gateway và backend Python để lưu dữ liệu, cảnh báo và điều khiển từ xa.

## Mục tiêu
- Đọc nhiệt độ tại kho (Node), gửi về Gateway và backend.
- Lưu lịch sử nhiệt độ (time-series) để truy vết.
- Hỗ trợ hoạt động khi mất mạng (Gateway có thể lưu tạm và gửi bù).
- Điều khiển/ra lệnh qua MQTT (ví dụ reset alarm / bật thiết bị dự phòng).

## Tính năng chính
- ESP32 **Node**: đọc cảm biến nhiệt, xử lý/cảnh báo tại chỗ (buzzer/LED/relay).
- ESP32 **Gateway**: nhận dữ liệu từ Node và chuyển tiếp lên backend khi có mạng.
- **Backend (Python)**: nhận dữ liệu, lưu DB, cung cấp API/logic phục vụ demo.
- **MQTT**: kênh điều khiển thời gian thực (CMD/STAT).

## Kiến trúc tổng quan
- Node (ESP32) → (ESP-NOW/WiFi) → Gateway (ESP32) → (WiFi/Internet) → Backend (Python)
- Trung tâm điều hành / MQTT Explorer → MQTT Broker → Gateway/Node

## Cấu trúc thư mục
```text
.
├─ node.ino        # Firmware ESP32 Node
├─ gateway.ino     # Firmware ESP32 Gateway
├─ main.py         # Backend Python (API/worker)
└─ .vscode/        # Cấu hình VS Code (tuỳ chọn)
