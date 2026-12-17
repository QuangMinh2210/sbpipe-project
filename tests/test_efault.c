#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define CAPACITY 64U
#define START_POS 56U
#define PAYLOAD_LEN 16U

static void require(int ok, const char *name)
{
    if (!ok) {
        fprintf(stderr, "FAIL: %s (errno=%d: %s)\n",
                name, errno, strerror(errno));
        exit(EXIT_FAILURE);
    }
}

static void prepare_payload(int fd, size_t *position)
{
    const char payload[] = "abcdefghijklmnop";
    char padding[CAPACITY];
    char output[CAPACITY];
    size_t advance = (START_POS + CAPACITY - *position) % CAPACITY;
    ssize_t n;

    memset(padding, 'P', sizeof(padding));

    if (advance > 0) {
        n = write(fd, padding, advance);
        require(n == (ssize_t)advance,
                "write positioning bytes");

        n = read(fd, output, advance);
        require(n == (ssize_t)advance &&
                memcmp(output, padding, advance) == 0,
                "read positioning bytes");
    }

    *position = START_POS;

    n = write(fd, payload, PAYLOAD_LEN);
    require(n == (ssize_t)PAYLOAD_LEN,
            "prepare payload across ring boundary");
}

static void verify_unchanged(int fd, size_t *position)
{
    const char payload[] = "abcdefghijklmnop";
    char output[CAPACITY];
    char probe = '#';
    ssize_t n;

    n = read(fd, output, sizeof(output));
    require(n == (ssize_t)PAYLOAD_LEN &&
            memcmp(output, payload, PAYLOAD_LEN) == 0,
            "EFAULT preserves all original bytes and their order");

    *position = (START_POS + PAYLOAD_LEN) % CAPACITY;

    errno = 0;
    n = read(fd, output, 1);
    require(n == -1 && errno == EAGAIN,
            "EFAULT appends no data and leaves no extra bytes");

    n = write(fd, &probe, 1);
    require(n == 1, "write a probe after EFAULT");

    n = read(fd, output, 1);
    require(n == 1 && output[0] == probe,
            "read and write positions remain consistent");

    *position = (*position + 1) % CAPACITY;

    errno = 0;
    n = read(fd, output, 1);
    require(n == -1 && errno == EAGAIN,
            "probe leaves buffer empty");
}

int main(void)
{
    const char *names[] = {
        "EF01: inaccessible source returns EFAULT and preserves stream",
        "EF02: partly accessible source returns EFAULT and preserves stream",
        "EF03: inaccessible destination returns EFAULT and preserves stream",
        "EF04: partly accessible destination returns EFAULT and preserves stream"
    };

    struct stat st;
    char *mapping;
    char *protected_page;
    char *crossing_pointer;
    char byte;
    long page_size;
    size_t position = 0;
    unsigned int configured_capacity = 0;
    FILE *parameter;
    ssize_t n;
    int fd, i, saved_errno;

    setvbuf(stdout, NULL, _IONBF, 0);

    parameter = fopen("/sys/module/sbpipe/parameters/capacity", "r");
    require(parameter != NULL, "read capacity parameter");

    require(fscanf(parameter, "%u", &configured_capacity) == 1 &&
            configured_capacity == CAPACITY,
            "test requires capacity=64");

    require(fclose(parameter) == 0, "close parameter file");

    fd = open("/dev/sbpipe0", O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        perror("open /dev/sbpipe0");
        return EXIT_FAILURE;
    }

    require(fstat(fd, &st) == 0 && S_ISCHR(st.st_mode),
            "node must be a character device");

    errno = 0;
    n = read(fd, &byte, 1);
    require(n == -1 && errno == EAGAIN,
            "buffer must start empty");

    page_size = sysconf(_SC_PAGESIZE);
    require(page_size >= 64, "valid page size");

    mapping = mmap(NULL, (size_t)page_size * 2,
                   PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

    require(mapping != MAP_FAILED, "allocate two user pages");

    protected_page = mapping + page_size;
    crossing_pointer = protected_page - 8;

    memset(crossing_pointer, 'Z', 8);

    require(mprotect(protected_page, (size_t)page_size,
                     PROT_NONE) == 0,
            "protect the second user page");

    puts("PRECONDITION: freshly loaded module, capacity=64");

    for (i = 0; i < 4; i++) {
        prepare_payload(fd, &position);
        errno = 0;

        switch (i) {
        case 0:
            n = write(fd, protected_page, PAYLOAD_LEN);
            break;

        case 1:
            n = write(fd, crossing_pointer, PAYLOAD_LEN);
            break;

        case 2:
            n = read(fd, protected_page, PAYLOAD_LEN);
            break;

        default:
            n = read(fd, crossing_pointer, PAYLOAD_LEN);
            break;
        }

        saved_errno = errno;

        printf("Observed EF%02d: result=%zd, errno=%d\n",
               i + 1, n, saved_errno);

        errno = saved_errno;
        require(n == -1 && saved_errno == EFAULT,
                "system call must return EFAULT");

        verify_unchanged(fd, &position);
        printf("PASS: %s\n", names[i]);
    }

    require(munmap(mapping, (size_t)page_size * 2) == 0,
            "unmap user pages");

    require(close(fd) == 0, "close device");

    puts("ALL EFAULT TESTS PASSED");
    return EXIT_SUCCESS;
}
