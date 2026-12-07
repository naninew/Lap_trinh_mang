# NetChess - Cờ Vua Trực Tuyến (IT4062 HUST)

Chương trình chơi cờ vua trực tuyến theo mô hình **Client-Server** viết hoàn toàn bằng **ngôn ngữ C** (TCP Socket, `select()` I/O multiplexing, đa luồng nhận bất đồng bộ và giao thức ứng dụng thuần văn bản).

## Chức năng chính
- **Đăng ký & Đăng nhập**: Lưu trữ bền vững trong `server/accounts.txt` và xếp hạng theo điểm số.
- **Tính điểm & Phân hạng**: Thắng `+3`, Hòa `0`, Thua `-3`.
- **Danh sách người chơi rỗi**: Server gửi danh sách các tài khoản đang online ở trạng thái rỗi (`IDLE`) khi người chơi đăng nhập hoặc bấm **Làm mới** (`LIST`).
- **Thách đấu giới hạn ±10 bậc**: Chỉ cho phép thách đấu người chơi có chênh lệch thứ hạng `|Rank_A - Rank_B| <= 10`.
- **Chuyển nước cờ & Kiểm tra luật**: Kiểm tra hợp lệ, gợi ý nước đi hợp lệ khi chọn quân, nhập thành, bắt tốt qua đường, phong cấp, chiếu, chiếu bí, hòa cờ ngay trên C Server.
- **Truyền file log trận đấu**: Khi kết thúc ván, Server lưu `logs/match_<id>.log` (thời gian bắt đầu/kết thúc, IP hai đối thủ, danh sách nước đi) và truyền toàn bộ file log qua TCP về cho cả hai Client (`logs/match_<id>.log`).
- **Xin thua giữa ván**: Xử thua `-3` điểm cho người xin ngừng, `+3` cho đối thủ, và đưa cả hai về trạng thái rỗi để đấu ván mới.

## Ảnh minh họa chạy thực tế

| Đăng nhập / Đăng ký | Sảnh chờ & Thách đấu (±10 bậc) |
| :---: | :---: |
| ![Đăng nhập](Documentation/images/01_login.png) | ![Sảnh chờ](Documentation/images/02_lobby.png) |

| Bàn cờ & Gợi ý nước đi | Kết thúc trận & Báo cáo Log |
| :---: | :---: |
| ![Bàn cờ và gợi ý nước đi](Documentation/images/03_board_hints.png) | ![Kết thúc trận và báo cáo log](Documentation/images/04_gameover_log.png) |

## Cấu trúc thư mục
```text
Lap_trinh_mang/
├── Documentation/          # Tài liệu kiến trúc, giao thức, kỹ thuật mạng, luật cờ & ảnh minh họa
├── server/
│   ├── include/            # Header (.h) của các module server
│   ├── src/                # Mã nguồn C server
│   ├── accounts.txt        # Dữ liệu tài khoản & điểm xếp hạng
│   └── Makefile
├── client/
│   ├── client_gui/         # Client giao diện đồ họa C + GTK3 (bấm chuột)
│   └── client_cli/         # Client giao diện dòng lệnh (bàn cờ ASCII)
└── Makefile
```

## Biên dịch & Chạy (WSL / Ubuntu)

1. **Cài GTK3 (chỉ cần chạy 1 lần để dùng giao diện đồ họa `client_gui`)**:
   ```bash
   sudo apt update && sudo apt install -y libgtk-3-dev
   ```
2. **Biên dịch toàn bộ (`server`, `client_gui`, `client_cli`)**:
   ```bash
   make all
   ```
3. **Terminal 1 — Chạy Server**:
   ```bash
   cd server && ./server 8888
   ```
4. **Terminal 2 & 3 — Mở 2 cửa sổ Client GUI**:
   ```bash
   cd client/client_gui && ./client_gui 127.0.0.1 8888
   ```
   *(Hoặc chạy bản dòng lệnh: `cd client/client_cli && ./client_cli 127.0.0.1 8888`).*
   > Chơi qua mạng LAN/Wi-Fi: nhập `<IP_Server>:8888` ở màn hình đăng nhập.
