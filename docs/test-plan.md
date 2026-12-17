# Thiết kế và đối chiếu bộ kiểm thử sbpipe

## 1. Phạm vi và quy ước

Tài liệu mô tả các test được thực thi bởi `tests/run_all.sh`. Các bước có chung chương trình C chạy theo thứ tự trong chương trình đó; trạng thái cuối của bước trước có thể là tiền điều kiện của bước sau. Trình chạy nạp mới module giữa các nhóm để không dùng lại dữ liệu hoặc vị trí vòng đệm của nhóm trước.

Điều kiện chung: máy ảo Ubuntu x86-64, Linux 7.0, ít nhất hai CPU; có compiler, kernel headers và quyền quản trị để nạp/gỡ module, đọc dmesg. Môi trường thực nghiệm đã dùng: Ubuntu 26.04.1 LTS, `7.0.0-48-generic`, 4 CPU. Phiên bản thực tế của lần chạy được lưu trong `environment.log`.

Trừ khi nêu khác, module được nạp với `capacity=64 trace=0`, hai bộ đệm ban đầu rỗng, hai node là character device. Các chương trình mở thiết bị không dùng `O_CREAT`. Descriptor `O_RDWR` được tính là một writer đang mở, vì vậy đọc rỗng qua descriptor này phải chờ hoặc trả `EAGAIN`, không phải EOF.

Quy ước kết quả: chương trình C trả 0 khi mọi kiểm tra trong nhóm đạt; khác 0 khi có lỗi. Mọi bước chuẩn bị và đóng tài nguyên cũng được kiểm tra. Timeout ngoài dự kiến làm nhóm thất bại. Riêng nhóm `mutation_read_wait` có kết quả mong đợi là timeout 124, kèm bằng chứng đã tới RW01a, để kiểm chứng khả năng phát hiện lỗi thật.

`trace=0` là lựa chọn giảm log thao tác khi stress, không phải yêu cầu của đề. Log Oops/BUG/WARNING của kernel vẫn được theo dõi. `POLLHUP` và I/O 0 byte là các kiểm tra bổ sung cho hành vi của hiện thực.

## 2. Mã hóa các yêu cầu trong đặc tả

Các mã dưới đây được đặt để đối chiếu; nội dung tham chiếu tương ứng mục 2–3 của đề bài, không phải đánh số có sẵn trong đề.

| Mã | Vị trí/nội dung trong đề |
|---|---|
| S01 | Cấu trúc 1: module sbpipe phát triển từ simplebuf của sinh viên. |
| S02 | Cấu trúc 2: hai node tự động, major động, cdev/class/device. |
| S03 | Cấu trúc 3: buffer, lock, wait queue và trạng thái riêng từng thiết bị. |
| S04 | Cấu trúc 3: tham số capacity, mặc định 4096 byte. |
| S05 | Cấu trúc 4: stream_open, lseek trả ESPIPE. |
| R01 | Hành vi dòng 1: read có dữ liệu, tối đa count, FIFO, tiêu thụ byte. |
| R02 | Hành vi dòng 2: read rỗng khi còn writer phải chờ dữ liệu. |
| R03 | Hành vi dòng 3: read rỗng khi hết writer trả EOF. |
| R04 | Hành vi dòng 4: write lưu nhiều byte nhất có thể khi còn chỗ. |
| R05 | Hành vi dòng 5: write đầy phải chờ, đọc giải phóng chỗ cho writer. |
| R06 | Hành vi dòng 6: write tối đa 64 byte toàn bộ một lần, không xen dữ liệu. |
| R07 | Hành vi dòng 7: O_NONBLOCK trả EAGAIN khi lẽ ra phải chờ. |
| R08 | Hành vi dòng 8: chờ có tín hiệu trả ERESTARTSYS trong driver. |
| R09 | Hành vi dòng 9: con trỏ không hợp lệ trả EFAULT, buffer không đổi. |
| R10 | Hành vi dòng 10: poll báo đọc được khi có dữ liệu, ghi được khi còn chỗ. |
| R11 | Hành vi dòng 11: rmmod bị từ chối khi còn file mở, gỡ xong dọn tài nguyên. |
| C01 | Tính đúng đắn ý 1: nhiều reader/writer, mỗi byte được đọc đúng một lần. |
| C02 | Tính đúng đắn ý 2: không ngủ giữ spinlock hoặc lock mà phía đánh thức cần. |
| C03 | Tính đúng đắn ý 3: không có Oops, BUG, WARNING trong khoảng kiểm thử. |
| T01 | Kiểm thử: ít nhất 4 writer, 4 reader, ít nhất 60 giây, dữ liệu tự kiểm chứng. |
| T02 | Kiểm thử: bộ test phát hiện được ít nhất một lỗi bỏ lock/ngủ giữ lock. |
| T03 | Thực hiện: một script chạy toàn bộ, trả 0 khi mọi tiêu chí đạt. |

## 3. Mô tả từng test case

Trong mỗi bảng, cột cuối là kết quả mong đợi đồng thời là tiêu chí đạt có thể kiểm tra bằng giá trị trả về, errno, dữ liệu hoặc sự tồn tại của tài nguyên. Bất kỳ điều kiện nào không thỏa làm test thất bại.

### 3.1. Luồng dữ liệu và độc lập thiết bị — test_basic.c

Tiền điều kiện nhóm: hai descriptor `O_RDWR|O_NONBLOCK` trên hai thiết bị khác số thiết bị; cả hai rỗng.

| Mã | Yêu cầu | Tiền điều kiện cụ thể | Bước thực hiện | Kết quả mong đợi / đạt |
|---|---|---|---|---|
| BC01 | R01, R04; biên bổ sung | Hai buffer rỗng, còn writer. | read và write 0 byte trên mỗi thiết bị; sau đó read 1 byte. | I/O 0 byte trả 0; đọc tiếp trả EAGAIN, không phát sinh byte. |
| BC02 | S05 | Ghi ABCDEF vào dev0, uvwxyz vào dev1. | Trên mỗi descriptor, gọi lseek(0) với SEEK_SET, SEEK_CUR và SEEK_END. | Cả sáu lời gọi trả -1, errno=ESPIPE; BC03 kiểm tra dữ liệu vẫn đúng. |
| BC03 | R01, S03 | Dữ liệu như BC02. | read 0 byte dev0; đọc 4 byte dev0; ghi WXYZ dev0; đọc tối đa 64 byte mỗi thiết bị. | Dev0 lần lượt trả ABCD rồi EFWXYZ; dev1 trả uvwxyz; sau tiêu thụ đều EAGAIN. |
| BC04 | S03, R04, R07 | Hai buffer rỗng. | Ghi đầy dev0 bằng 64 A; write 0 byte rồi 1 byte vào dev0; ghi/đọc 123 ở dev1; đọc dev0. | Write 0 trả 0; write 1 dev0 trả EAGAIN; dev1 hoạt động độc lập; dev0 vẫn đủ 64 A. |

### 3.2. Không chặn và EOF — test_nonblock.c

Tiền điều kiện nhóm: dev0 rỗng, capacity=64, descriptor ban đầu `O_RDWR|O_NONBLOCK`.

| Mã | Yêu cầu | Tiền điều kiện cụ thể | Bước thực hiện | Kết quả mong đợi / đạt |
|---|---|---|---|---|
| NB01 | R07 | Rỗng, có writer. | read 1 byte. | -1 và EAGAIN. |
| NB02 | R07 | Đã ghi đầy 64 A. | Ghi thêm Z. | -1 và EAGAIN. |
| NB03 | R01, R07 | Sau ghi thất bại NB02. | Đọc tối đa 64 byte. | Đúng 64 A, không bị thay thế hoặc thêm Z. |
| NB04 | R07 | Đã đọc hết, descriptor RDWR vẫn mở. | read 1 byte. | -1 và EAGAIN. |
| EOF01 | R03 | Đóng RDWR, mở lại O_RDONLY\|O_NONBLOCK; rỗng, không writer. | read 1 byte. | Trả 0. |

### 3.3. Tín hiệu — test_signal.c

Tiền điều kiện nhóm: keeper RDWR giữ writer tồn tại, handler SIGUSR1 không đặt SA_RESTART. Một luồng gửi SIGUSR1 tới đúng luồng thực hiện I/O, lặp mỗi khoảng 20 ms đến khi I/O kết thúc.

| Mã | Yêu cầu | Tiền điều kiện cụ thể | Bước thực hiện | Kết quả mong đợi / đạt |
|---|---|---|---|---|
| SIG01 | R02, R08 | Buffer rỗng; descriptor đọc blocking. | Đọc 1 byte trong khi luồng gửi tín hiệu hoạt động. | read=-1, errno=EINTR, handler đã nhận tín hiệu. |
| SIG02 | R05, R08 | Buffer đầy 64 A; descriptor ghi blocking. | Ghi Z trong khi luồng gửi tín hiệu hoạt động. | write=-1, errno=EINTR, handler đã nhận tín hiệu. |
| SIG03 | R01, R08 | Sau SIG02. | Đọc lại tối đa 64 byte. | Đủ 64 A, dữ liệu không bị ghi dở. |

ERESTARTSYS là mã trả nội bộ của driver. Với handler không SA_RESTART, kết quả kiểm tra ở user space là -1/EINTR; không so sánh errno với ERESTARTSYS.

### 3.4. Ghi nhỏ nguyên tử ở chế độ nonblocking — test_atomic_nonblock.c

Tiền điều kiện nhóm: dev0 rỗng, RDWR|NONBLOCK, capacity=64. AT01–AT03 lặp với mọi độ dài L từ 1 đến 64.

| Mã | Yêu cầu | Tiền điều kiện cụ thể | Bước thực hiện | Kết quả mong đợi / đạt |
|---|---|---|---|---|
| AT01 | R06, R07 | Ghi 65-L byte A, còn L-1 byte trống. | Ghi L byte B. | -1/EAGAIN với mọi L; không chấp nhận ghi một phần. |
| AT02 | R06, R07 | Sau AT01. | Đọc hết rồi đọc thêm 1 byte. | Chỉ có đúng 65-L byte A; lần đọc thêm EAGAIN. |
| AT03 | R04, R06 | Rỗng sau AT02. | Ghi L byte B rồi đọc tối đa 64 byte. | Ghi trả L; đọc đúng L byte B. |
| AT04 | R04, R01 | Ghi 60 A, còn 4 byte trống. | Ghi yêu cầu 65 C, rồi đọc buffer. | Write trả 4; stream là 60 A theo sau bởi 4 C. |

### 3.5. Ghi nguyên tử có chờ — test_atomic_blocking.c

Tiền điều kiện nhóm: keeper RDWR|NONBLOCK, capacity=64. Ghi sẵn 48 A. Luồng writer riêng ghi 32 B bằng descriptor blocking. Cờ C11 atomic trao đổi trạng thái luồng; thời gian quan sát chưa hoàn tất là 200 ms mỗi bước.

| Mã | Yêu cầu | Tiền điều kiện cụ thể | Bước thực hiện | Kết quả mong đợi / đạt |
|---|---|---|---|---|
| AB01 | R05, R06, C02 | Còn 16 byte trống, writer đã khởi động. | Quan sát sau 200 ms. | Writer chưa trả về. |
| AB02 | R05, R06, C02 | Reader đọc 8 A, còn 24 byte trống. | Quan sát thêm 200 ms. | Writer vẫn chưa trả về; không ghi dở 32 B. |
| AB03 | R05, R06, C02 | Reader đọc thêm 8 A, có đủ 32 byte trống. | Join writer. | Writer thức dậy, write trả đúng 32. |
| AB04 | R01, R06 | Sau AB03. | Đọc tối đa 64 byte. | Đúng 32 A còn lại rồi 32 B. |
| AB05 | R07 | Đã đọc hết dữ liệu AB04, keeper vẫn mở. | Đọc thêm 1 byte nonblocking. | -1/EAGAIN, không có dữ liệu thừa. |

SIG02 kiểm tra writer thực sự chờ khi đầy; AB01–AB03 kiểm tra chờ đủ chỗ cho ghi nguyên tử và việc đọc giải phóng chỗ cho writer. Chúng bổ sung nhau khi đối chiếu R05.

### 3.6. Trạng thái poll — test_poll.c

Tiền điều kiện nhóm: capacity=64, dev0 rỗng, RDWR|NONBLOCK. Kết quả so sánh các bit POLLIN, POLLOUT, POLLHUP, POLLERR, POLLNVAL. Các bước không nêu timeout dùng poll timeout 0.

| Mã | Yêu cầu | Tiền điều kiện cụ thể | Bước thực hiện | Kết quả mong đợi / đạt |
|---|---|---|---|---|
| PL01 | R10 | Rỗng, có writer. | Poll IN\|OUT. | Chỉ OUT. |
| PL02 | R10 | Như PL01. | Poll IN, timeout 30 ms. | Trả 0, không có IN. |
| PL03 | R10 | Đã ghi 16 A. | Poll IN\|OUT. | Cả IN và OUT. |
| PL04 | R10 | Ghi thêm 48 A, buffer đầy. | Poll IN\|OUT. | Chỉ IN. |
| PL05 | R10 | Buffer đầy. | Poll OUT, timeout 30 ms. | Trả 0, không có OUT. |
| PL06 | R10 | Đọc 1 A, còn đúng 1 byte trống. | Poll IN\|OUT. | Cả IN và OUT. |
| PL07 | R06, R07, R10 | Như PL06. | Write 2 byte ZZ nonblocking. | -1/EAGAIN; OUT chỉ bảo đảm có chỗ, không bảo đảm đủ một yêu cầu nguyên tử bất kỳ. |
| PL08 | R10 | Đọc hết 63 A còn lại. | Poll IN\|OUT. | Chỉ OUT. |
| PL09 | R03; HUP bổ sung | Ghi Q, đóng writer cuối, mở reader-only. | Poll IN. | IN\|HUP; sau đó đọc đúng Q. |
| PL10 | R03; HUP bổ sung | Q đã được đọc hết, không writer. | Poll IN rồi read 1 byte. | Chỉ HUP; read trả 0. |

### 3.7. Đánh thức poll — test_poll_wakeup.c

Tiền điều kiện nhóm: capacity=64; mỗi ca dùng luồng thực hiện sự kiện sau khoảng 150 ms. Poll timeout 2000 ms. Tiêu chí thời gian thực tế: từ 80 ms đến dưới 1500 ms; phải đúng sự kiện, không ERR/NVAL và thao tác nền phải thành công.

| Mã | Yêu cầu | Tiền điều kiện cụ thể | Bước thực hiện | Kết quả mong đợi / đạt |
|---|---|---|---|---|
| PW01 | R10 | Rỗng, keeper RDWR mở. | Poll IN; luồng nền ghi Q. | Poll thức đúng IN trong khoảng thời gian quy định; đọc lại đúng Q. |
| PW02 | R10 | Buffer đầy 64 A. | Poll OUT; luồng nền đọc 1 byte. | Poll thức đúng OUT trong khoảng thời gian quy định; luồng nền nhận A; còn đúng 63 A. |
| PW03 | R03; HUP bổ sung | Rỗng; reader-only và keeper là writer cuối. | Poll IN trên reader; luồng nền đóng keeper. | Poll thức với HUP trong khoảng thời gian quy định; read trả EOF. |

### 3.8. Con trỏ user không hợp lệ — test_efault.c

Tiền điều kiện nhóm: module vừa nạp, capacity=64, vị trí vòng đệm ban đầu bằng 0. Mmap hai trang liên tiếp; trang thứ hai PROT_NONE. Trước mỗi ca, đặt vị trí về 56 bằng ghi/đọc byte đệm rồi ghi 16 byte `abcdefghijklmnop`, trải qua hai phần của vòng đệm.

| Mã | Yêu cầu | Tiền điều kiện cụ thể | Bước thực hiện | Kết quả mong đợi / đạt |
|---|---|---|---|---|
| EF01 | R09 | Nguồn trỏ vào trang PROT_NONE. | Write 16 byte từ nguồn đó. | -1/EFAULT; kiểm tra bảo toàn stream bên dưới đạt. |
| EF02 | R09 | Nguồn có 8 byte hợp lệ rồi 8 byte PROT_NONE. | Write 16 byte qua ranh giới trang. | -1/EFAULT; không ghi dở vào stream. |
| EF03 | R09 | Đích trỏ vào trang PROT_NONE. | Read 16 byte vào đích đó. | -1/EFAULT; dữ liệu chưa bị tiêu thụ. |
| EF04 | R09 | Đích có 8 byte hợp lệ rồi 8 byte PROT_NONE. | Read 16 byte qua ranh giới trang. | -1/EFAULT; dữ liệu vẫn chưa bị tiêu thụ dù copy có thể đã tác động một phần vùng user. |

Kiểm tra bảo toàn sau mỗi ca: đọc lại đúng 16 byte ban đầu theo thứ tự; đọc thêm trả EAGAIN; ghi/đọc byte thử `#` thành công rồi buffer lại rỗng. Test xác nhận dữ liệu và trạng thái stream quan sát được, không yêu cầu vùng đích user giữ nguyên sau copy_to_user thất bại.

### 3.9. Vòng đời module — test_lifecycle.sh

Tiền điều kiện nhóm: module chưa nạp, hai node không tồn tại. Script tự nạp/gỡ module, dùng capacity=64, trace=0.

| Mã | Yêu cầu | Tiền điều kiện cụ thể | Bước thực hiện | Kết quả mong đợi / đạt |
|---|---|---|---|---|
| LC01 | S02 | Chưa nạp module. | Insmod, đợi udev; kiểm tra module, class, hai node, số thiết bị và /proc/devices. | Hai character node cùng major, minor 0 và 1; có đăng ký sbpipe. |
| LC02 | R11 | Module đang nạp. | Lần lượt mở riêng từng thiết bị chỉ đọc và thử rmmod khi descriptor còn mở. | Cả hai lần gỡ thất bại; module và thiết bị vẫn tồn tại. |
| LC03 | R11 | Đã đóng descriptor của bước trước. | Tương tự LC02 nhưng mở chỉ ghi. | Cả hai lần gỡ thất bại; module và thiết bị vẫn tồn tại. |
| LC04 | R11 | Mọi descriptor đã đóng. | Rmmod, đợi udev; kiểm tra tài nguyên đăng ký. | Gỡ thành công; mất module, class, node, liên kết /sys/dev/char và đăng ký /proc/devices. |
| LC05 | S02, R11 | Sau LC04. | Nạp lại rồi gỡ lại và kiểm tra như trên. | Nạp/gỡ thành công, không còn đăng ký cũ cản trở. |

Các phép kiểm tra này xác nhận tài nguyên đăng ký quan sát được. Việc giải phóng buffer còn được đối chiếu với các nhánh kfree trong mã nguồn; không suy ra bằng chứng phát hiện mọi rò rỉ heap chỉ từ sự biến mất của node.

### 3.10. Đọc chờ và EOF — test_read_wait.c

Tiền điều kiện nhóm: dev0 rỗng, không writer. Mở reader rồi bỏ O_NONBLOCK bằng fcntl. Mở hai writer độc lập trên dev0. Cờ C11 atomic báo trạng thái reader; quan sát chưa hoàn tất trong 200 ms, chờ hoàn tất tối đa khoảng 3 giây sau sự kiện.

| Mã | Yêu cầu | Tiền điều kiện cụ thể | Bước thực hiện | Kết quả mong đợi / đạt |
|---|---|---|---|---|
| RW01a | R02, C02 | Rỗng, hai writer đang mở. | Luồng reader read 5 byte, quan sát 200 ms. | Reader chưa hoàn tất, không EOF hoặc lỗi ngay. |
| RW01b | R02, R01, C02 | Reader đang chờ. | Writer ghi HELLO; đợi reader. | Write=5; reader thức trong giới hạn, read=5 và đúng HELLO. |
| RW02a | R02 | Buffer đã rỗng sau RW01b, hai writer vẫn mở. | Reader read 1 byte, quan sát 200 ms. | Reader tiếp tục chờ. |
| RW02b | R02, R03 | Reader đang chờ, hai writer. | Đóng writer thứ nhất, quan sát 200 ms. | Reader vẫn chờ, chưa EOF. |
| RW02c | R03, C02 | Reader đang chờ, còn một writer. | Đóng writer cuối cùng, đợi reader. | Reader được đánh thức trong giới hạn, trả 0. |
| RW03 | R01, R03 | Không writer, reader còn mở. | Mở writer mới, ghi BYE rồi đóng; đọc tối đa 64 byte, sau đó đọc thêm. | Nhận đúng 3 byte BYE trước, lần đọc tiếp trả 0. |
| RW04 | S03, R03 | Dev0 rỗng và không writer. | Mở writer trên dev1; read dev0. | Dev0 vẫn trả 0; số writer được quản lý riêng từng thiết bị. |

### 3.11. Dung lượng cấu hình và mặc định — test_capacity.c

Trình chạy nạp mới module cho ba cấu hình: capacity=64, capacity=97 và không truyền capacity (mong đợi 4096). Với mỗi cấu hình mở hai thiết bị RDWR|NONBLOCK; chạy tám vòng trên mỗi thiết bị. Mẫu dữ liệu bao gồm byte nhị phân, không chỉ chuỗi kết thúc NUL.

| Mã | Yêu cầu | Tiền điều kiện cụ thể | Bước thực hiện | Kết quả mong đợi / đạt |
|---|---|---|---|---|
| CA01 | S04 | Cấu hình vừa nạp, giá trị mong đợi truyền cho test. | Đọc tham số capacity từ sysfs. | Khớp 64, 97 hoặc 4096 tương ứng; lần mặc định thực sự không truyền capacity khi insmod. |
| CA02 | S04, R04, R07 | Buffer rỗng mỗi vòng. | Ghi capacity byte; thử ghi thêm 1 byte; đọc capacity byte. | Ghi đầy trả capacity; ghi thêm EAGAIN; đọc đủ và memcmp toàn bộ mẫu đúng. |
| CA03 | R01, S04 | Sau truyền đầy/đọc hết. | Ghi C-7 byte, đọc C-11 byte để còn 4; nối 19 byte, rồi đọc tối đa C byte. | Đúng 23 byte gồm 4 byte cũ và 19 byte nối; FIFO và dữ liệu đúng qua vòng đệm. |
| CA04 | R01, R07 | Sau mỗi lần đọc hết trong CA02/CA03. | Read thêm 1 byte. | -1/EAGAIN; không lặp hoặc để dư byte. |

Hiện thực chọn capacity tối thiểu 64 để mọi yêu cầu ghi nguyên tử đến 64 byte đều có thể vừa buffer. Đây là lựa chọn thiết kế cho trường hợp đề chưa quy định capacity nhỏ hơn 64. Giới hạn 1 MiB trong chương trình test_capacity chỉ là giới hạn đầu vào của công cụ test, không phải giới hạn tối đa của module.

### 3.12. Stress tự kiểm chứng — test_stress.c

Tiền điều kiện nhóm: module vừa nạp với capacity mặc định 4096, buffer rỗng, 4 writer và 4 reader blocking. Barrier đồng bộ điểm bắt đầu. Mỗi write/read yêu cầu 64 byte; bản ghi gồm magic, writer ID, sequence 64 bit và payload xác định từ ID/sequence. Một keeper giữ writer tồn tại đến khi mọi writer làm việc kết thúc.

| Mã | Yêu cầu | Tiền điều kiện cụ thể | Bước thực hiện | Kết quả mong đợi / đạt |
|---|---|---|---|---|
| ST01 | T01 | Tạo đủ 8 luồng và barrier. | Chạy đồng thời, cuối lần chạy kiểm tra số bản ghi từng luồng. | Cả bốn writer và cả bốn reader đều xử lý ít nhất một bản ghi. |
| ST02 | R06, C01 | Luồng chỉ ghi/đọc bản ghi 64 byte từ buffer rỗng. | Với mỗi read, kiểm tra độ dài, ID, sequence đã được writer công bố, tái tạo và so sánh toàn bộ 64 byte. | Không read/write ngắn bất thường; mọi header/payload nguyên vẹn, không bị xen dữ liệu. |
| ST03 | C01, T01 | Mỗi writer đánh số sequence từ 0; verifier có mutex riêng. | Đánh dấu bitmap theo (writer ID, sequence), từ chối bit đã có; sau join so số lượng và duyệt đủ sequence. | Không trùng, không thiếu; verified của từng writer bằng written; tổng received bằng tổng written. |
| ST04 | R03, C01, C02 | Đủ thời gian chạy, yêu cầu writer dừng giữa các lần ghi. | Join mọi writer rồi cho phép EOF và đóng keeper; reader đọc cạn rồi join. | Không EOF sớm; mọi reader kết thúc sau khi tiêu thụ stream, không bị kẹt. |
| ST05 | T01 | Đồng hồ CLOCK_MONOTONIC; đối số thời gian 60. | Đo thời gian từ sau barrier đến trước yêu cầu dừng writer. | Thời gian hoạt động ít nhất 60 giây; có tiến độ và tổng số bản ghi/byte trong log. |

Reader có thể hoàn tất kiểm chứng khác thứ tự nhau; bitmap chung phát hiện trùng/mất mà không suy ra thứ tự stream từ thứ tự in log. Với chỉ write/read 64 byte và ghi nhỏ nguyên tử, số byte đang đệm luôn là bội của 64 trong test này; yêu cầu read 64 byte hoặc EOF là tiền đề hợp lệ của giao thức test, không phải quy định driver giữ ranh giới thông điệp cho mọi ứng dụng.

### 3.13. Kiểm chứng phát hiện lỗi, bản sửa và kernel log

| Mã trong tài liệu / tên nhóm runner | Yêu cầu | Tiền điều kiện | Bước thực hiện | Kết quả mong đợi / đạt |
|---|---|---|---|---|
| MUT01 / mutation_read_wait | T02, C02 | Nạp experiments/hold_lock/sbpipe.ko, capacity=64; mutex được nhả sau lời gọi chờ trong read. | Chạy cùng test_read_wait, timeout TERM 10 giây, dự phòng KILL sau 5 giây. | Đã tới PASS RW01a, không báo FAIL khác hoặc hoàn tất toàn bộ; timeout trả đúng 124. Nếu trả 0 hoặc mã khác thì kiểm chứng này thất bại. |
| FIX01 / read_wait_after_fix | T02, R02, C02 | Gỡ bản lỗi; nạp driver/sbpipe.ko mới, capacity=64. | Chạy lại nguyên test_read_wait. | RW01–RW04 đạt, exit 0; chứng minh cùng test phân biệt được hai thứ tự nhả lock. |
| KLOG01 / kernel_log | C03, T03 | Có quyền đọc dmesg và ghi hai mốc thông tin BEGIN/END vào /dev/kmsg. | Thu dmesg liên tục từ trước test đến sau gỡ module cuối; quét khoảng BEGIN–END. | Không Oops/BUG/WARNING hay chẩn đoán lỗi kernel được nhận diện; monitor phải còn hoạt động, thu đủ mốc và không báo lỗi đọc. |

Kernel log được kiểm tra sau từng lệnh có ghi nhận kết quả và khi kết thúc. Bản lỗi giữ mutex được kiểm chứng bằng timeout và stack thực tế; không chèn WARN_ON hoặc Oops nhân tạo. Kết quả thất bại 124 của bài test trên bản lỗi được ghi rõ là kết quả mong đợi của MUT01, không đổi thành kết quả đạt của chương trình C.

Các lệnh build của runner gồm clean/build hai module và biên dịch 11 chương trình C. Build phải exit 0; module build không có chuỗi cảnh báo compiler; test C dùng -Wall -Wextra -Werror. Bước clean và build được ghi thành dòng riêng trong summary.tsv, nên 31 dòng kiểm tra lệnh không có nghĩa là chỉ có hoặc có đúng 31 test case hành vi.

## 4. Bảng đối chiếu độ bao phủ

| Yêu cầu | Test/bằng chứng tương ứng |
|---|---|
| S01 | reference/simplebuf.c, lịch sử Git, driver/sbpipe.c; build_driver. |
| S02 | LC01, LC05; kiểm tra character device và số thiết bị trong nhóm BC. |
| S03 | BC03, BC04, RW04; đối chiếu struct per-device và khóa/wait queue riêng trong source. |
| S04 | CA01–CA04 với 64, 97, mặc định 4096; ST dùng mặc định 4096. |
| S05 | BC02; đối chiếu open gọi stream_open trong source. |
| R01 | BC03, NB03, AT02, AT04, AB04–AB05, RW01b, RW03, CA02–CA04. |
| R02 | RW01a–RW01b, RW02a–RW02b, SIG01. |
| R03 | EOF01, RW02c, RW03, RW04, ST04; PL09–PL10 và PW03 kiểm tra HUP bổ sung. |
| R04 | AT03, AT04, CA02; BC01/BC04 kiểm tra bổ sung I/O 0 byte. |
| R05 | SIG02 kiểm tra chờ khi đầy; AB01–AB03 kiểm tra chờ đủ chỗ và reader đánh thức writer. |
| R06 | AT01–AT03, AB01–AB04, PL07, ST02–ST03. |
| R07 | NB01, NB02, NB04, AT01, PL07, CA02, CA04. |
| R08 | SIG01–SIG03; đối chiếu return -ERESTARTSYS trong source. |
| R09 | EF01–EF04, gồm copy lỗi ngay và lỗi sau phần đầu hợp lệ. |
| R10 | PL01–PL08, PW01–PW02. |
| R11 | LC02–LC05; đối chiếu nhánh giải phóng buffer/cdev/class/major trong source. |
| C01 | ST01–ST04; R01 còn được kiểm tra tuần tự bằng các nhóm BC/CA. |
| C02 | RW, AB, ST không kẹt trên bản chính; MUT01 phát hiện ngủ giữ mutex; đối chiếu source không dùng spinlock và nhả mutex trước wait. |
| C03 | KLOG01 áp dụng suốt lần chạy. |
| T01 | ST01–ST05, test_stress 60, kernel nhiều CPU ghi trong environment.log. |
| T02 | MUT01 và FIX01; stack/addr2line và phân tích trong docs/concurrency-bug.md. |
| T03 | tests/run_all.sh; exit code toàn cục, summary.tsv và console.log. |

## 5. Kết quả và bằng chứng lưu trữ

Lần tổng hợp đã quan sát đạt: `logs/run-20261217-112446-15587/`, 31 kiểm tra lệnh và kiểm tra kernel đạt, runner exit 0. Số lượng bản ghi/byte và thời gian stress của lần này phải lấy từ `stress_4w4r_60s.log` trong chính thư mục đó, không lấy số liệu của một lần chạy phát triển khác.

- `summary.tsv`: tên nhóm, mã thoát mong đợi/thực tế và kết quả.
- `console.log`: toàn bộ đầu ra trình chạy; từng nhóm còn có file .log riêng.
- `dmesg-before.log`, `dmesg-live.log`, `dmesg-after.log`: đầu ra dmesg được giữ nguyên.
- `dmesg-test-window.log`: bản trích do runner tạo theo BEGIN–END, dùng đối chiếu, không thay thế các log dmesg đầy đủ.
- `kernel-issues.log`: kết quả quét; rỗng khi không tìm thấy chẩn đoán lỗi.
- `environment.log`, `source-sha256.log`, `source-changes.diff`: môi trường và dấu vết mã nguồn dùng trong lần chạy.
- Bằng chứng dò lỗi gồm các log 30/31/32 nêu trong `docs/concurrency-bug.md`.

Phụ lục báo cáo phải giữ toàn bộ log của lần chạy cuối và kết quả dmesg nguyên văn. Ảnh và trích đoạn trong phần kết quả chính chỉ là minh họa. Nếu có lần chạy tổng hợp mới, cập nhật đường dẫn/kết quả trong tài liệu theo lần mới đó, giữ lại thư mục cũ để truy vết.

## 6. Giới hạn của kết luận

Một lần stress hữu hạn và các phép chờ có giới hạn thời gian là bằng chứng thực nghiệm, không chứng minh mọi lịch thực thi đều đúng. Kiểm thử được kết hợp với phân tích biến dùng chung, bất biến vòng đệm và thứ tự lock/wait/wake trong source. Các hành vi nội bộ như gọi stream_open, không dùng spinlock và giải phóng mọi nhánh cấp phát còn được xác nhận bằng đọc mã; test API chỉ quan sát được tác động bên ngoài.
