# Đặc tả Giao thức Ứng dụng NetChess

## 1. Tầng giao vận & Đóng khung (Framing)
- Sử dụng **TCP** (mặc định cổng `8888`).
- **Bản tin điều khiển (Text-oriented, Lec04)**: Mỗi bản tin là một dòng văn bản kết thúc bằng ký tự `\n`.
- **Truyền file log (Length-prefixing, Lec04)**: Bắt đầu bằng dòng header `LOG_BEGIN <filename> <num_bytes>\n`, theo sau bởi đúng `<num_bytes>` byte nội dung file log.

---

## 2. Bản tin Client -> Server

| Lệnh | Mô tả |
| :--- | :--- |
| `REGISTER <user> <pass>` | Đăng ký tài khoản mới |
| `LOGIN <user> <pass>` | Đăng nhập vào hệ thống |
| `LOGOUT` | Đăng xuất (nếu đang đấu sẽ xử thua) |
| `LIST` | Yêu cầu danh sách người chơi đang online & rỗi |
| `CHALLENGE <target>` | Gửi lời thách đấu tới `<target>` (`\|rankA - rankB\| <= 10`) |
| `ACCEPT <challenger>` | Chấp nhận lời thách đấu từ `<challenger>` |
| `DECLINE <challenger>` | Từ chối lời thách đấu từ `<challenger>` |
| `VALID <square>` | Hỏi các nước đi hợp lệ từ ô `<square>` (ví dụ `VALID e2`) |
| `MOVE <from> <to> [q\|r\|b\|n]` | Đi một nước cờ (ví dụ `MOVE e2 e4` hoặc `MOVE e7 e8 q`) |
| `RESIGN` | Xin ngừng ván hiện tại (bị xử thua `-3` điểm) |

---

## 3. Bản tin Server -> Client

| Bản tin | Mô tả |
| :--- | :--- |
| `OK <message>` | Thực thi lệnh thành công |
| `ERR <message>` | Thông báo lỗi hoặc thao tác không hợp lệ |
| `LOGIN_OK <user> <score> <rank>` | Đăng nhập thành công kèm điểm và thứ hạng hiện tại |
| `IDLE_BEGIN <count>` | Bắt đầu danh sách người chơi online ở trạng thái rỗi |
| `IDLE_ITEM <user> <score> <rank> <can_challenge>` | Một dòng thông tin người chơi rỗi (`1`: trong ±10 bậc, `0`: ngoài ±10 bậc) |
| `IDLE_END` | Kết thúc danh sách người chơi rỗi |
| `CHALLENGE_FROM <user> <score> <rank>` | Thông báo có lời thách đấu từ `<user>` |
| `GAME_START <room_id> <white\|black> <opp> <opp_score> <opp_rank>` | Bắt đầu ván đấu, phân màu quân ngẫu nhiên |
| `VALID_MOVES <from> [to1 to2 ...]` | Danh sách ô đích hợp lệ từ `<from>` (hiển thị gợi ý nước đi) |
| `BOARD <64_chars> <white\|black> <check:0\|1> <last_move>` | Trạng thái bàn cờ 64 ô (`a1..h8`: `PNBRQK` Trắng, `pnbrqk` Đen, `.` trống), lượt đi, trạng thái chiếu và nước vừa đi |
| `GAME_OVER <winner> <score_delta> <new_score> <new_rank> <reason>` | Kết thúc ván đấu kèm điểm thưởng/phạt (`+3`/`0`/`-3`), điểm mới và hạng mới |
| `LOG_BEGIN <filename> <num_bytes>` | Theo sau là đúng `<num_bytes>` byte nội dung file log trận đấu |
