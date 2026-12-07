# Kiến trúc Hệ thống NetChess

## 1. Tổng quan
NetChess được xây dựng hoàn toàn bằng ngôn ngữ **C** theo mô hình **Client-Server** trên nền **TCP Socket**, áp dụng các kiến thức môn **IT4062 - Lập trình mạng (HUST)**.

## 2. Sơ đồ kiến trúc

```text
+----------------------------------+       TCP Socket (Port 8888)       +----------------------------------+
|            C CLIENT              | <================================> |            C SERVER              |
|  - client_gui.c (GTK3 bấm chuột) |   Text-line (\n) + Length-Prefix   |                                  |
|  - client_cli.c (Terminal ASCII) |         (LOG_BEGIN <n> bytes)      |  main.c         (khởi tạo)       |
|  - Main thread: UI / nhập lệnh   |                                    |  network.c      (select() loop)  |
|  - Recv thread: nhận bất đồng bộ,|                                    |  handler.c      (FSM & lệnh)     |
|    cập nhật bàn cờ & lưu .log    |                                    |  account.c      (accounts.txt)   |
+----------------------------------+                                    |  game_room.c    (quản lý phòng)  |
                                                                        |  chess_engine.c (luật cờ vua)    |
                                                                        |  file_transfer.c (tạo/ghi log)   |
                                                                        +----------------------------------+
```

## 3. Phân chia Module Server
- **`main.c`**: Khởi tạo Winsock/POSIX, nạp `accounts.txt`, tạo socket lắng nghe qua `net_create_server()`, in IP LAN và khởi chạy `net_run_loop()`.
- **`network.c`**: Vòng lặp `select()` đơn luồng phục vụ nhiều client đồng thời, xử lý non-blocking I/O (`send_all`), gom dòng theo ký tự `\n` trong `rx_buf` và chuyển sang `handler_process_line()`.
- **`handler.c`**: Máy trạng thái (FSM) và xử lý nghiệp vụ: `REGISTER`, `LOGIN`, `LOGOUT`, `LIST`, `CHALLENGE`, `ACCEPT`/`DECLINE`, `MOVE`, `RESIGN`, và hàm dùng chung `finish_game()`.
- **`account.c`**: Quản lý danh sách tài khoản, kiểm tra hợp lệ tên/mật khẩu, ghi `accounts.txt` an toàn (atomic write qua file `.tmp`), tính lại thứ hạng sau mỗi trận và kiểm tra `|rankA - rankB| <= 10`.
- **`game_room.c`**: Quản lý các phòng đấu (`GameRoom`), lưu IP 2 đối thủ, thời gian bắt đầu/kết thúc và lịch sử nước đi.
- **`chess_engine.c`**: Kiểm tra luật cờ vua (đi quân, cản đường, nhập thành, bắt tốt qua đường, phong cấp, chiếu, chiếu bí, hòa cờ).
- **`file_transfer.c`**: Tạo báo cáo trận đấu (`logs/match_<id>.log`) và lưu xuống đĩa.
