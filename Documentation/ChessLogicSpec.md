# Đặc tả Bộ kiểm tra Luật Cờ Vua

## 1. Biểu diễn Bàn cờ

Bàn cờ được lưu bằng mảng 1 chiều 64 phần tử kiểu `int8_t squares[64]`:
```text
  8 | 56 57 58 59 60 61 62 63   (Phía quân Đen)
  7 | 48 49 50 51 52 53 54 55
  6 | 40 41 42 43 44 45 46 47
  5 | 32 33 34 35 36 37 38 39
  4 | 24 25 26 27 28 29 30 31
  3 | 16 17 18 19 20 21 22 23
  2 |  8  9 10 11 12 13 14 15
  1 |  0  1  2  3  4  5  6  7   (Phía quân Trắng)
    +------------------------
       a  b  c  d  e  f  g  h
```

### 1.1. Mã hóa Quân cờ
- Ô trống: `0`
- Quân Trắng (số dương): Tốt = `+1`, Mã = `+2`, Tượng = `+3`, Xe = `+4`, Hậu = `+5`, Vua = `+6`
- Quân Đen (số âm): Tốt = `-1`, Mã = `-2`, Tượng = `-3`, Xe = `-4`, Hậu = `-5`, Vua = `-6`

---

## 2. Quy trình Kiểm tra Nước đi (`chess_validate_and_apply`)

Khi client gửi lệnh `MOVE <from> <to> [promo]`, server C kiểm tra qua 4 bước tuần tự:

### Bước 1: Kiểm tra hợp lệ cơ bản
- `from` và `to` phải nằm trong `[0, 63]` và `from != to`.
- Ô `from` phải chứa quân thuộc màu đang đến lượt đi.
- Ô `to` không được chứa quân cùng màu.

### Bước 2: Luật di chuyển & Đường đi (`chess_is_move_pseudo_legal`)
- **Tốt (Pawn)**:
  - Tiến 1 ô thẳng: ô đích phải trống.
  - Tiến 2 ô ở lượt đầu: chỉ từ hàng 2 (Trắng) hoặc hàng 7 (Đen); cả ô trung gian và ô đích phải trống.
  - Ăn chéo 1 ô: ô đích có quân đối phương hoặc trùng ô bắt tốt qua đường (`en_passant`).
  - Phong cấp: tốt đi tới hàng cuối (hàng 8 với Trắng, hàng 1 với Đen) sẽ phong Hậu/Xe/Tượng/Mã (mặc định Hậu nếu không chỉ định).
- **Mã (Knight)**: Nhảy hình chữ L (`|Δhàng| * |Δcột| == 2`), không bị cản đường.
- **Tượng (Bishop)**: Đi chéo (`|Δhàng| == |Δcột|`), các ô trung gian phải trống.
- **Xe (Rook)**: Đi ngang/dọc (`Δhàng == 0` hoặc `Δcột == 0`), các ô trung gian phải trống.
- **Hậu (Queen)**: Kết hợp luật đi của Tượng và Xe.
- **Vua (King)**: Đi 1 ô mọi hướng. Nhập thành (Castling) hợp lệ khi:
  - Vua và Xe tương ứng chưa từng di chuyển.
  - Các ô giữa Vua và Xe đều trống.
  - Vua hiện không bị chiếu, không đi qua ô bị chiếu và không dừng ở ô bị chiếu.

### Bước 3: Kiểm tra An toàn Vua
- Sao chép bàn cờ tạm `ChessBoard temp = *board;`.
- Áp dụng thử nước đi lên `temp`.
- Tìm vị trí Vua của bên vừa đi và gọi `chess_is_square_attacked()`.
- Nếu Vua vẫn bị chiếu, nước đi bị từ chối (`Nước đi không hợp lệ: Vua đang bị chiếu`).

### Bước 4: Đánh giá Kết thúc Ván đấu (`chess_evaluate_status`)
Sau khi nước đi được áp dụng:
1. Tìm Vua đối phương và kiểm tra xem có đang bị chiếu hay không (`in_check`).
2. Kiểm tra đối phương còn nước đi hợp lệ nào không (`chess_has_legal_moves()`).
3. Nếu đối phương **không còn nước hợp lệ**:
   - `in_check == true`: **Chiếu bí (Checkmate)** -> bên vừa đi thắng (`+3` điểm), đối phương thua (`-3` điểm).
   - `in_check == false`: **Hết nước đi (Stalemate)** -> **Hòa** (`0` điểm).
4. Kiểm tra **Không đủ quân chiếu bí** -> **Hòa** (`0` điểm) trong các thế cờ chết:
   - Vua đấu Vua (`K vs K`)
   - Vua + 1 quân nhẹ (Tượng/Mã) đấu Vua trần
   - Vua + Tượng đấu Vua + Tượng cùng màu ô
