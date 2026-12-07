# Ánh xạ Kỹ thuật Lập trình Mạng (IT4062)

Tài liệu này tóm tắt cách hệ thống NetChess áp dụng trực tiếp nội dung các bài giảng **IT4062**:

1. **Berkeley / Winsock TCP API (Lec03)**:
   - Server dùng `socket(AF_INET, SOCK_STREAM, 0)`, `setsockopt(SO_REUSEADDR)`, `bind()`, `listen()`, `accept()`, `inet_ntop()`.
   - Client dùng `socket()`, `inet_pton()`, `connect()`, `send()`, `recv()`, `close()` / `closesocket()`.
2. **Thiết kế Giao thức & Chống dính/cắt gói TCP (Lec04)**:
   - Giao thức văn bản phân cách bằng `\n` (Delimiter framing) cho các lệnh điều khiển.
   - Bộ đệm tích lũy `rx_buf` trên Server và Client xử lý trường hợp gói TCP bị phân mảnh hoặc dính nhiều dòng trong một lần `recv()`.
   - Máy trạng thái người dùng (`USER_STATE_DISCONNECTED`, `USER_STATE_IDLE`, `USER_STATE_CHALLENGING`, `USER_STATE_IN_GAME`) và điều phối lệnh tại `handler.c`.
   - Truyền file log bằng **Length-prefixing** (`LOG_BEGIN <filename> <num_bytes>\n` + đọc đủ `num_bytes` byte).
3. **Đa luồng phía Client (Lec05)**:
   - `client_cli.c` tạo 1 luồng nhận bất đồng bộ (`pthread_create`/`pthread_detach` trên Linux, `CreateThread` trên Windows) để nhận lời thách đấu và nước đi đối thủ ngay lập tức trong khi luồng chính chờ nhập từ bàn phím (`fgets`).
4. **I/O Multiplexing với `select()` (Lec06)**:
   - Server dùng `select()` theo dõi đồng thời socket lắng nghe (`server_fd`) và toàn bộ socket client đang kết nối trong một vòng lặp đơn luồng.
5. **Non-blocking I/O & Gửi đủ dữ liệu (Lec07)**:
   - Các socket trên Server được đặt non-blocking (`fcntl(..., O_NONBLOCK)` trên Linux, `ioctlsocket(..., FIONBIO)` trên Windows); hàm `send_all()` lặp gửi hết toàn bộ buffer và chờ `select()` ghi khi gặp `EWOULDBLOCK`.
