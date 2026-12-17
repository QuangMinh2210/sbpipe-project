#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void require(int ok, const char *name)
{
    if (!ok) {
        fprintf(stderr, "FAIL: %s (errno=%d: %s)\n",
                name, errno, strerror(errno));
        exit(EXIT_FAILURE);
    }

    printf("PASS: %s\n", name);
}

static void expect_poll(int fd, short requested, short expected,
                        int timeout_ms, const char *name)
{
    struct pollfd pfd = {
        .fd = fd,
        .events = requested,
        .revents = 0
    };

    const short checked =
        POLLIN | POLLOUT | POLLHUP | POLLERR | POLLNVAL;

    int rc = poll(&pfd, 1, timeout_ms);

    if (rc != (expected ? 1 : 0) ||
        (pfd.revents & checked) != expected) {
        fprintf(stderr,
                "FAIL: %s; poll=%d, revents=0x%x, expected=0x%x\n",
                name, rc,
                (unsigned int)(unsigned short)pfd.revents,
                (unsigned int)(unsigned short)expected);
        exit(EXIT_FAILURE);
    }

    printf("PASS: %s\n", name);
}

int main(void)
{
    struct stat st;
    char input[64];
    char output[64];
    char byte = 'Q';
    ssize_t n;
    int fd;

    setvbuf(stdout, NULL, _IONBF, 0);
    memset(input, 'A', sizeof(input));

    fd = open("/dev/sbpipe0", O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        perror("open /dev/sbpipe0");
        return EXIT_FAILURE;
    }

    require(fstat(fd, &st) == 0 && S_ISCHR(st.st_mode),
            "PRECONDITION: character device (requires capacity=64)");

    errno = 0;
    n = read(fd, output, 1);
    require(n == -1 && errno == EAGAIN,
            "PRECONDITION: buffer starts empty");

    expect_poll(fd, POLLIN | POLLOUT, POLLOUT, 0,
                "PL01: empty buffer is writable, not readable");

    expect_poll(fd, POLLIN, 0, 30,
                "PL02: empty buffer with a writer times out for POLLIN");

    n = write(fd, input, 16);
    require(n == 16, "SETUP: write 16 bytes");

    expect_poll(fd, POLLIN | POLLOUT, POLLIN | POLLOUT, 0,
                "PL03: partial buffer is readable and writable");

    n = write(fd, input, 48);
    require(n == 48, "SETUP: fill all 64 bytes");

    expect_poll(fd, POLLIN | POLLOUT, POLLIN, 0,
                "PL04: full buffer is readable, not writable");

    expect_poll(fd, POLLOUT, 0, 30,
                "PL05: full buffer times out for POLLOUT");

    n = read(fd, output, 1);
    require(n == 1 && output[0] == 'A',
            "SETUP: free one byte");

    expect_poll(fd, POLLIN | POLLOUT, POLLIN | POLLOUT, 0,
                "PL06: one free byte makes POLLOUT ready");

    errno = 0;
    n = write(fd, "ZZ", 2);
    require(n == -1 && errno == EAGAIN,
            "PL07: POLLOUT does not guarantee space for a 2-byte atomic write");

    n = read(fd, output, sizeof(output));
    require(n == 63 && memcmp(output, input, 63) == 0,
            "SETUP: drain the remaining 63 original bytes");

    expect_poll(fd, POLLIN | POLLOUT, POLLOUT, 0,
                "PL08: drained buffer is writable, not readable");

    n = write(fd, &byte, 1);
    require(n == 1,
            "SETUP: leave Q buffered before closing the last writer");

    require(close(fd) == 0, "close last writer");

    fd = open("/dev/sbpipe0", O_RDONLY | O_NONBLOCK);
    if (fd < 0) {
        perror("open reader");
        return EXIT_FAILURE;
    }

    expect_poll(fd, POLLIN, POLLIN | POLLHUP, 0,
                "PL09: buffered data and no writers give POLLIN plus POLLHUP");

    n = read(fd, output, 1);
    require(n == 1 && output[0] == 'Q', "read buffered Q");

    expect_poll(fd, POLLIN, POLLHUP, 0,
                "PL10: empty buffer without writers gives POLLHUP");

    n = read(fd, output, 1);
    require(n == 0, "read returns EOF after POLLHUP");

    require(close(fd) == 0, "close reader");

    puts("ALL POLL STATE TESTS PASSED");
    return EXIT_SUCCESS;
}
