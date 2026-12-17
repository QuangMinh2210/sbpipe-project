# sbpipe — Bài tập lớn Lập trình điều khiển thiết bị

`sbpipe.ko` là character driver phát triển từ mã `simplebuf.c` trên lớp. Module tạo hai thiết bị `/dev/sbpipe0` và `/dev/sbpipe1`, mỗi thiết bị có vòng đệm, mutex, wait queue và trạng thái riêng.

## 1. Chức năng

- Đọc FIFO và tiêu thụ dữ liệu đã đọc; ghi sử dụng phần dung lượng còn trống.
- Đọc chờ khi rỗng và còn writer; trả EOF khi rỗng và không còn writer.
- Ghi chờ khi chưa đủ chỗ; yêu cầu tối đa 64 byte được ghi toàn bộ một lần.
- Hỗ trợ `O_NONBLOCK`, tín hiệu trong lúc chờ, kiểm tra lỗi con trỏ user và `poll()`.
- Thiết bị dạng stream, `lseek()` trả `ESPIPE`.
- Bảo vệ module đang có file mở; dọn tài nguyên khi gỡ.
- Bộ test C/pthreads và shell có trình chạy chung, stress 4 writer + 4 reader trong ít nhất 60 giây, kiểm chứng khả năng phát hiện lỗi đồng thời và theo dõi kernel log.

## 2. Môi trường đã kiểm chứng

| Thành phần | Giá trị |
|---|---|
| Nền tảng | Ubuntu trong Oracle VirtualBox, x86-64 |
| Hệ điều hành | Ubuntu 26.04.1 LTS |
| Kernel chạy | `7.0.0-48-generic` |
| Số CPU của máy ảo | 4 |
| GCC | Ubuntu GCC 15.2.0 |
| GNU Make | 4.4.1 |
| Git | 2.53.0 |
| Kernel headers | Khớp kernel đang chạy, tại `/lib/modules/7.0.0-48-generic/build` |

Bộ test yêu cầu ít nhất hai CPU. Cấu hình/mã nguồn của từng lần chạy được ghi vào `environment.log` và `source-sha256.log`.

## 3. Cấu trúc repository

```text
driver/
    sbpipe.c                 Driver chính
    Makefile
reference/
    simplebuf.c              Mã gốc trên lớp
tests/
    run_all.sh               Một lệnh chạy toàn bộ bộ kiểm thử
    test_lifecycle.sh        Kiểm tra vòng đời và tài nguyên đăng ký
    test_*.c                 Các nhóm kiểm thử C/pthreads
experiments/hold_lock/
    sbpipe.c                 Mã tái hiện lỗi giữ mutex trong khi chờ
    Makefile
docs/
    test-plan.md             Test case và bảng đối chiếu đặc tả
    concurrency-bug.md       Hiện tượng, cách dò dòng mã và cách sửa lỗi
logs/
    run-.../                 Log của từng lần chạy tổng hợp
    last-run-path.txt        Đường dẫn lần chạy tổng hợp gần nhất
```

Các file thực thi test và sản phẩm build module được bỏ qua bằng `.gitignore`.

## 4. Chuẩn bị công cụ và đường dẫn

Trên Ubuntu, cài các công cụ cần thiết:

```bash
sudo apt update
sudo apt install build-essential "linux-headers-$(uname -r)" git kmod pahole binutils udev util-linux coreutils
```

Lấy repository bằng Git để giữ lịch sử và metadata mà trình chạy ghi nhận. Môi trường thực nghiệm đặt repository tại:

```text
/home/vboxuser/sbpipe-project
```

Hai Makefile sử dụng đường dẫn cố định theo môi trường này:

| File | KDIR | PWD |
|---|---|---|
| `driver/Makefile` | `/lib/modules/7.0.0-48-generic/build` | `/home/vboxuser/sbpipe-project/driver` |
| `experiments/hold_lock/Makefile` | `/lib/modules/7.0.0-48-generic/build` | `/home/vboxuser/sbpipe-project/experiments/hold_lock` |

Nếu checkout ở thư mục khác, sửa `PWD` trong cả hai Makefile cho đúng. Nếu dùng kernel khác, cần headers khớp kernel và cập nhật `KDIR`. Các Makefile chọn `CC := x86_64-linux-gnu-gcc` theo tên compiler dùng để build kernel thực nghiệm. Phải biên dịch lại module khi đổi kernel.

## 5. Biên dịch và nạp module thủ công

Chạy từ thư mục gốc repository:

```bash
cd ~/sbpipe-project
make -C driver clean
make -C driver
sudo insmod ./driver/sbpipe.ko capacity=4096 trace=0
sudo udevadm settle
ls -l /dev/sbpipe0 /dev/sbpipe1
```

Kết quả build là `driver/sbpipe.ko`. Hai node phải có loại character device, thể hiện bằng chữ `c` ở đầu kết quả `ls -l`. Major được cấp động nên giá trị thực tế có thể khác giữa các lần chạy.

Sau khi đóng mọi descriptor thiết bị, gỡ module:

```bash
sudo rmmod sbpipe
```

Nếu còn file mở, `rmmod` bị từ chối đúng theo đặc tả. Đóng ứng dụng đang sử dụng thiết bị rồi thử lại.

Thông báo `Skipping BTF generation ... due to unavailability of vmlinux` có thể xuất hiện khi build module ngoài cây kernel mà không có `vmlinux`; đánh giá cùng mã thoát build và các thông báo compiler. Trình chạy tổng hợp từ chối build có cảnh báo dạng `warning:`.

## 6. Tham số và lựa chọn thiết kế

| Tham số | Mặc định | Ý nghĩa |
|---|---|---|
| `capacity` | 4096 | Số byte của buffer mỗi thiết bị; hiện thực chấp nhận từ 64 byte. |
| `trace` | 0 | 0 giảm log theo dõi từng thao tác; 1 bật log callback đọc/ghi và mở/đóng. |

Giới hạn tối thiểu 64 của capacity là lựa chọn thiết kế để mọi yêu cầu ghi nguyên tử đến 64 byte đều có thể vừa buffer. Đề không chỉ định cách xử lý capacity nhỏ hơn 64; hiện thực từ chối cấu hình đó với `EINVAL`. Khả năng cấp phát còn phụ thuộc tài nguyên kernel.

`trace` là tham số hỗ trợ theo dõi, không phải yêu cầu bắt buộc trong đặc tả. Bộ test tổng hợp dùng `trace=0` để giảm lượng log khi stress. Lựa chọn này không tắt cảnh báo/Oops của kernel.

`poll()` báo ghi được khi có ít nhất một byte trống. Một yêu cầu ghi nguyên tử dài hơn số byte trống vẫn có thể phải chờ hoặc trả `EAGAIN`. Hiện thực còn báo `POLLHUP` khi không còn writer; dữ liệu đệm vẫn được đọc trước EOF.

## 7. Chạy toàn bộ kiểm thử bằng một lệnh

Điều kiện ban đầu: module `sbpipe` đã được gỡ, không còn ứng dụng mở thiết bị. Chạy trên một máy ảo dùng riêng cho kiểm thử module này:

```bash
cd ~/sbpipe-project
sudo bash tests/run_all.sh
runner_rc=$?
printf 'Runner exit code: %s\n' "$runner_rc"
```

Trình chạy tự thực hiện:

1. Ghi môi trường và hash mã nguồn; bắt đầu thu dmesg.
2. Clean/build hai module, kiểm tra cú pháp shell, biên dịch các test C với `-Wall -Wextra -Werror`.
3. Chạy kiểm tra vòng đời; nạp mới module giữa các nhóm kiểm thử.
4. Kiểm tra I/O cơ bản, nonblocking, tín hiệu, ghi nguyên tử, poll, EFAULT, đọc chờ và EOF.
5. Kiểm tra capacity=64, capacity=97 và mặc định 4096.
6. Chạy stress 4 writer + 4 reader với bản ghi 64 byte trong ít nhất 60 giây.
7. Chạy cùng test đọc chờ trên mã tái hiện lỗi và trên driver chính.
8. Gỡ module, kiểm tra kernel log và tổng hợp kết quả.

Các chương trình dùng root để mở node thiết bị mặc định thuộc root. Script cũng cần quyền nạp/gỡ module, đọc dmesg và ghi hai mốc thông tin BEGIN/END vào `/dev/kmsg`.

Lần chạy đầy đủ cần ít nhất khoảng 70 giây cộng thời gian build và các nhóm còn lại. Script in tiến độ stress khoảng mỗi 10 giây.

Kết quả thành công của phiên bản hiện tại:

```text
PASS: no Oops, BUG or WARNING in the test window
ALL CHECKS PASSED: 31 command checks plus kernel log check
Logs: .../logs/run-...
Runner exit code: 0
```

31 là số kiểm tra lệnh, bao gồm clean/build; các test case hành vi chi tiết có mã riêng trong [thiết kế kiểm thử](docs/test-plan.md).

Nhóm `mutation_read_wait` mong đợi mã 124: chương trình đọc chờ bị timeout sau khi tới RW01a trên bản giữ mutex. Runner chỉ chấp nhận đúng kết quả thất bại đã dự kiến này; nếu bản đó chạy đạt hoặc thất bại khác dự kiến thì toàn bộ lần chạy không đạt. Nhóm `read_wait_after_fix` chạy lại cùng test trên driver chính và phải trả 0. Timeout ở các nhóm kiểm thử thông thường là lỗi.

## 8. Xem và bảo quản kết quả

Mỗi lần chạy tạo thư mục riêng `logs/run-YYYYMMDD-HHMMSS-PID/`. Từ thư mục gốc repository, xem kết quả gần nhất:

```bash
run_dir=$(< logs/last-run-path.txt)
cat "$run_dir/summary.tsv"
cat "$run_dir/dmesg-test-window.log"
```

| File | Nội dung |
|---|---|
| `console.log` | Toàn bộ đầu ra trình chạy. |
| `summary.tsv` | Tên nhóm, mã thoát mong đợi/thực tế, PASS/FAIL. |
| `build_*.log` | Đầu ra từng bước build. |
| Các file `.log` theo tên nhóm | Đầu ra nguyên văn chương trình kiểm thử. |
| `stress_4w4r_60s.log` | Tiến độ, số bản ghi từng luồng, tổng byte và thời gian stress. |
| `dmesg-before.log` | Toàn bộ đầu ra dmesg trước khoảng kiểm thử. |
| `dmesg-live.log` | Luồng dmesg thu liên tục, gồm cả nội dung đã có lúc bắt đầu theo dõi. |
| `dmesg-after.log` | Toàn bộ đầu ra dmesg sau khi kết thúc và dọn module. |
| `dmesg-test-window.log` | Bản trích theo hai mốc BEGIN/END để đối chiếu khoảng kiểm thử. |
| `kernel-issues.log` | Các dòng chẩn đoán kernel tìm thấy; rỗng khi không có kết quả khớp. |
| `environment.log` | Thời gian, kernel, CPU, công cụ, commit và trạng thái Git. |
| `source-sha256.log`, `source-changes.diff` | Hash mã nguồn và thay đổi có theo dõi so với commit lúc chạy. |

Runner thu kernel log liên tục và kiểm tra các chẩn đoán Oops/BUG/WARNING cùng một số lỗi kernel khác sau từng lệnh và khi kết thúc. Mất monitor, không thu đủ mốc hoặc lỗi đọc log cũng làm lần chạy thất bại. Các thông báo khởi động có trước BEGIN vẫn được giữ trong log đầy đủ; việc đánh giá kết quả dùng khoảng kiểm thử đã xác định.

Giữ nguyên toàn bộ thư mục của lần chạy cuối để làm phụ lục báo cáo. Ảnh chụp và log trích trong phần nội dung chính đi kèm các file đầy đủ; không thay thế chúng.

Lần tổng hợp đã ghi nhận đạt trong quá trình thực hiện: `logs/run-20261217-112446-15587/`, runner exit 0. Nếu chạy lại, cập nhật tham chiếu bằng chứng theo thư mục mới; giữ lại thư mục cũ để truy vết.

## 9. Tài liệu thiết kế và phân tích lỗi

- [Test case và bảng đối chiếu từng yêu cầu](docs/test-plan.md).
- [Hiện tượng, dò kernel stack/addr2line và xử lý lỗi chờ khi giữ mutex](docs/concurrency-bug.md).
- Mã tái hiện ở `experiments/hold_lock/` được trình chạy dùng để kiểm chứng khả năng phát hiện lỗi. Driver sử dụng chính nằm trong `driver/`.

Khi đọc stack, phải dùng đúng file `.ko` đã tạo ra stack để ánh xạ offset bằng `addr2line`. Số dòng và offset có thể thay đổi khi chỉnh sửa hoặc build lại.

## 10. Nguồn tham khảo

- Đề bài tập lớn học phần Lập trình điều khiển thiết bị, học kỳ I năm học 2026–2027.
- Mã nguồn trên lớp `Lecture9/step12.c`, lưu bản gốc tại `reference/simplebuf.c`.
- [Linux Kbuild: Building External Modules](https://docs.kernel.org/kbuild/modules.html).
- [Linux kernel: Driver Basics, wait queues](https://docs.kernel.org/driver-api/basics.html).
- [Linux man-pages: read(2)](https://man7.org/linux/man-pages/man2/read.2.html), [write(2)](https://man7.org/linux/man-pages/man2/write.2.html), [poll(2)](https://man7.org/linux/man-pages/man2/poll.2.html), [signal(7)](https://man7.org/linux/man-pages/man7/signal.7.html).
- [GNU Binutils: addr2line](https://sourceware.org/binutils/docs/binutils/addr2line.html).
