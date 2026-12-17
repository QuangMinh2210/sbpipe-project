#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CAPACITY 64

static void require(int ok, const char *name,
                    size_t length, ssize_t result)
{
    if (!ok) {
        fprintf(stderr,
                "FAIL: %s; length=%zu, result=%zd, errno=%d (%s)\n",
                name, length, result, errno, strerror(errno));
        exit(EXIT_FAILURE);
    }
}

int main(void)
{
    struct stat st;
    char original[CAPACITY];
    char incoming[CAPACITY];
    char actual[CAPACITY];
    char large[CAPACITY + 1];
    char expected[CAPACITY];
    size_t length;
    ssize_t n;
    int fd;

    setvbuf(stdout, NULL, _IONBF, 0);

    memset(original, 'A', sizeof(original));
    memset(incoming, 'B', sizeof(incoming));
    memset(large, 'C', sizeof(large));

    fd = open("/dev/sbpipe0", O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        perror("open /dev/sbpipe0");
        return EXIT_FAILURE;
    }

    require(fstat(fd, &st) == 0 && S_ISCHR(st.st_mode),
            "character-device precondition", 0, fd);

    errno = 0;
    n = read(fd, actual, 1);
    require(n == -1 && errno == EAGAIN,
            "initial buffer is empty", 0, n);

    puts("PASS: preconditions (requires capacity=64)");

    for (length = 1; length <= CAPACITY; length++) {
        size_t fill = CAPACITY - (length - 1);

        errno = 0;
        n = write(fd, original, fill);
        require(n == (ssize_t)fill,
                "prepare insufficient space", length, n);

        /* Available space is length - 1. */
        errno = 0;
        n = write(fd, incoming, length);
        require(n == -1 && errno == EAGAIN,
                "AT01: insufficient space must return EAGAIN",
                length, n);

        errno = 0;
        n = read(fd, actual, sizeof(actual));
        require(n == (ssize_t)fill &&
                memcmp(actual, original, fill) == 0,
                "AT02: rejected write preserves existing data",
                length, n);

        errno = 0;
        n = read(fd, actual, 1);
        require(n == -1 && errno == EAGAIN,
                "AT02: rejected write appends no bytes",
                length, n);

        errno = 0;
        n = write(fd, incoming, length);
        require(n == (ssize_t)length,
                "AT03: enough space permits the entire write",
                length, n);

        errno = 0;
        n = read(fd, actual, sizeof(actual));
        require(n == (ssize_t)length &&
                memcmp(actual, incoming, length) == 0,
                "AT03: read back the entire payload",
                length, n);
    }

    puts("PASS: AT01 lengths 1..64 return EAGAIN when one byte short");
    puts("PASS: AT02 rejected writes leave the stream unchanged");
    puts("PASS: AT03 lengths 1..64 write fully when space is sufficient");

    /* A request larger than 64 bytes may write partially. */
    errno = 0;
    n = write(fd, original, 60);
    require(n == 60, "prepare four free bytes", 65, n);

    errno = 0;
    n = write(fd, large, sizeof(large));
    require(n == 4,
            "AT04: a 65-byte request may write four bytes",
            65, n);

    memcpy(expected, original, 60);
    memcpy(expected + 60, large, 4);

    errno = 0;
    n = read(fd, actual, sizeof(actual));
    require(n == (ssize_t)sizeof(actual) &&
            memcmp(actual, expected, sizeof(actual)) == 0,
            "AT04: partial large write preserves FIFO",
            65, n);

    puts("PASS: AT04 requests larger than 64 may write partially");

    require(close(fd) == 0, "close device", 0, 0);

    puts("ALL ATOMIC NONBLOCK TESTS PASSED");
    return EXIT_SUCCESS;
}
