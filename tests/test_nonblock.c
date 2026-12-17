#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void check(int ok, const char *name)
{
    if (!ok) {
        fprintf(stderr, "FAIL: %s (errno=%d: %s)\n",
                name, errno, strerror(errno));
        exit(EXIT_FAILURE);
    }

    printf("PASS: %s\n", name);
}

int main(void)
{
    const char *path = "/dev/sbpipe0";
    struct stat st;
    char input[64];
    char output[64];
    char extra = 'Z';
    ssize_t n;
    int fd;

    setvbuf(stdout, NULL, _IONBF, 0);

    fd = open(path, O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        perror("open /dev/sbpipe0");
        return EXIT_FAILURE;
    }

    check(fstat(fd, &st) == 0 && S_ISCHR(st.st_mode),
          "PRECONDITION: node is a character device");

    /* O_RDWR keeps a writer open, preventing EOF on an empty buffer. */
    errno = 0;
    n = read(fd, output, 1);
    check(n == -1 && errno == EAGAIN,
          "NB01: empty read with a writer returns EAGAIN");

    memset(input, 'A', sizeof(input));

    errno = 0;
    n = write(fd, input, sizeof(input));
    check(n == (ssize_t)sizeof(input),
          "SETUP: write 64 bytes into the empty buffer");

    errno = 0;
    n = write(fd, &extra, 1);
    check(n == -1 && errno == EAGAIN,
          "NB02: full-buffer write returns EAGAIN");

    errno = 0;
    n = read(fd, output, sizeof(output));
    check(n == (ssize_t)sizeof(output) &&
          memcmp(input, output, sizeof(input)) == 0,
          "NB03: failed write leaves the original data intact");

    errno = 0;
    n = read(fd, output, 1);
    check(n == -1 && errno == EAGAIN,
          "NB04: drained buffer returns EAGAIN while writer is open");

    if (close(fd) < 0) {
        perror("close writer");
        return EXIT_FAILURE;
    }

    fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0) {
        perror("open reader");
        return EXIT_FAILURE;
    }

    errno = 0;
    n = read(fd, output, 1);
    check(n == 0,
          "EOF01: empty read without writers returns EOF");

    if (close(fd) < 0) {
        perror("close reader");
        return EXIT_FAILURE;
    }

    puts("ALL NONBLOCK TESTS PASSED");
    return EXIT_SUCCESS;
}
