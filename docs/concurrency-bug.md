# Phân tích lỗi đọc chờ gây kẹt reader và writer

## Test phát hiện

- Chương trình: tests/test_read_wait.c.
- Cấu hình module: capacity=64, trace=0.
- Chức năng kiểm tra: reader chờ khi bộ đệm rỗng và được
  đánh thức khi writer ghi dữ liệu.

## Hiện tượng

Khi kiểm thử chức năng đọc chờ, chương trình dừng sau thông báo:

PASS: RW01a: empty read waits while writers are open

Thao tác ghi HELLO không hoàn tất, reader không nhận được dữ liệu.
Sau 10 giây, timeout kết thúc chương trình với mã thoát 124.

Dmesg không xuất hiện Oops hoặc WARNING tương ứng với hiện tượng này.

## Quá trình dò lỗi

1. Chạy lại test với giới hạn thời gian dài hơn để quan sát
   các luồng trong lúc chương trình bị kẹt.
2. Dùng pgrep tìm PID của chương trình.
3. Dùng ps -L kiểm tra trạng thái và vị trí chờ của từng luồng.
4. Đọc /proc/PID/task/TID/stack để thu kernel stack.
5. Dùng addr2line với file .ko tương ứng để ánh xạ offset
   trong stack thành số dòng mã nguồn.
6. Đối chiếu kết quả với mã nguồn có đánh số dòng.

Kết quả ghi nhận:

- TID 15070 dừng tại sbpipe_write+0x54/0x2d0,
  ánh xạ tới dòng 188.
- TID 15071 dừng tại sbpipe_read+0x118/0x2d0,
  ánh xạ tới dòng 125.

## Nguyên nhân

Trong hàm đọc, wait_event_interruptible() tại dòng 125 được
gọi khi reader vẫn giữ mutex. Lệnh mutex_unlock() nằm ở
dòng 130, sau lời gọi chờ.

Trong khi đó, writer cần lấy cùng mutex tại dòng 188
trước khi ghi dữ liệu vào bộ đệm.

Reader giữ mutex và chờ dữ liệu. Writer chờ mutex nên không
thể ghi dữ liệu để đánh thức reader. Hai luồng không tiến triển.

Vấn đề nằm ở việc chờ một sự kiện mà luồng tạo ra sự kiện
cần chính mutex đang bị giữ.

## Cách sửa

Đặt mutex_unlock() trước wait_event_interruptible().

Sau khi được đánh thức, reader quay lại vòng lặp, lấy mutex
và kiểm tra lại điều kiện trước khi truy cập bộ đệm.

Ở đoạn mã có thứ tự xử lý đúng:
- Dòng 124: nhả mutex.
- Dòng 126: chờ dữ liệu hoặc chờ writer cuối cùng đóng.

## Kiểm chứng

Chạy lại cùng test_read_wait với cùng cấu hình:

- RW01–RW04 đều PASS.
- Reader nhận đúng 5 byte HELLO.
- Reader tiếp tục chờ khi vẫn còn writer.
- Reader nhận EOF khi bộ đệm rỗng và writer cuối cùng đóng.
- Dữ liệu còn trong bộ đệm được đọc hết trước EOF.
- Mã thoát của chương trình là 0.
- Hai bản chụp dmesg trước và sau lần kiểm thử giống nhau.

Kết quả đối chiếu:
- Khi mutex được nhả sau lời gọi chờ: timeout, mã thoát 124.
- Khi mutex được nhả trước lời gọi chờ: toàn bộ test đạt,
  mã thoát 0.

Số dòng và offset trên thuộc phiên bản đã thu bằng chứng;
chúng có thể thay đổi khi chỉnh sửa hoặc biên dịch lại.

## Bằng chứng

- logs/30-hold-lock-test.log
- logs/31-hold-lock-threads.log
- logs/31-hold-lock-stacks.log
- logs/31-hold-lock-source-lines.log
- logs/31-hold-lock-read-source.log
- logs/31-hold-lock-write-source.log
- logs/32-fixed-read-source.log
- logs/32-fixed-read-wait-test.log
- logs/32-fixed-dmesg-before.log
- logs/32-fixed-dmesg-after.log
- logs/32-fixed-dmesg-diff.log
