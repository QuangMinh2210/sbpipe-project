#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CAPACITY 64U

static void require(int condition, const char *message)
{
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", message);
        exit(EXIT_FAILURE);
    }
}

static void expect_empty(int fd)
{
    char byte;
    errno = 0;
    ssize_t result = read(fd, &byte, 1);
    int error = errno;

    require(result == -1 && error == EAGAIN,
            "empty buffer with an open writer must return EAGAIN");
}

static void expect_data(int fd, size_t request,
                        const void *expected, size_t length)
{
    char actual[CAPACITY];

    require(request <= sizeof(actual), "test read fits destination");

    ssize_t result = read(fd, actual, request);

    require(result == (ssize_t)length, "read returns expected byte count");
    require(memcmp(actual, expected, length) == 0,
            "read returns exact expected bytes");
}

int main(void)
{
    const char *paths[] = {"/dev/sbpipe0", "/dev/sbpipe1"};
    const int whence[] = {SEEK_SET, SEEK_CUR, SEEK_END};
    const char *seek_names[] = {"SEEK_SET", "SEEK_CUR", "SEEK_END"};
    int fd[2];
    struct stat status[2];
    char byte = 'X';
    char full[CAPACITY];
    unsigned int capacity;

    setvbuf(stdout, NULL, _IONBF, 0);

    FILE *parameter = fopen("/sys/module/sbpipe/parameters/capacity", "r");
    require(parameter != NULL, "open capacity parameter");
    require(fscanf(parameter, "%u", &capacity) == 1, "read capacity");
    require(fclose(parameter) == 0, "close capacity parameter");
    require(capacity == CAPACITY, "test requires capacity=64");

    for (int i = 0; i < 2; i++) {
        fd[i] = open(paths[i], O_RDWR | O_NONBLOCK);
        require(fd[i] >= 0, "open device without O_CREAT");
        require(fstat(fd[i], &status[i]) == 0, "inspect device");
        require(S_ISCHR(status[i].st_mode), "node is a character device");
        expect_empty(fd[i]);
    }

    require(status[0].st_rdev != status[1].st_rdev,
            "devices have distinct device numbers");
    puts("PASS: PRECONDITION: two distinct character devices, empty, capacity=64");

    for (int i = 0; i < 2; i++) {
        require(read(fd[i], &byte, 0) == 0, "zero-byte read on empty buffer");
        require(write(fd[i], &byte, 0) == 0, "zero-byte write on empty buffer");
        expect_empty(fd[i]);
    }

    puts("PASS: BC01: zero-byte I/O returns zero and leaves empty buffers unchanged");

    require(write(fd[0], "ABCDEF", 6) == 6, "write initial device 0 data");
    require(write(fd[1], "uvwxyz", 6) == 6, "write initial device 1 data");

    for (int i = 0; i < 2; i++) {
        for (int j = 0; j < 3; j++) {
            errno = 0;
            off_t result = lseek(fd[i], 0, whence[j]);
            int error = errno;

            printf("Observed dev%d %s: result=%lld, errno=%d\n",
                   i, seek_names[j], (long long)result, error);

            require(result == (off_t)-1 && error == ESPIPE,
                    "lseek must fail with ESPIPE");
        }
    }

    puts("PASS: BC02: all three seek modes return ESPIPE on both devices");

    require(read(fd[0], &byte, 0) == 0, "zero-byte read with buffered data");

    expect_data(fd[0], 4, "ABCD", 4);
    require(write(fd[0], "WXYZ", 4) == 4, "append after partial read");
    expect_data(fd[0], CAPACITY, "EFWXYZ", 6);
    expect_empty(fd[0]);

    expect_data(fd[1], CAPACITY, "uvwxyz", 6);
    expect_empty(fd[1]);

    puts("PASS: BC03: FIFO consumption, short reads and per-device data isolation");

    memset(full, 'A', sizeof(full));

    require(write(fd[0], full, sizeof(full)) == (ssize_t)sizeof(full),
            "fill device 0");
    require(write(fd[0], &byte, 0) == 0, "zero-byte write on full buffer");

    errno = 0;
    ssize_t result = write(fd[0], &byte, 1);
    int error = errno;

    require(result == -1 && error == EAGAIN, "device 0 remains full");

    require(write(fd[1], "123", 3) == 3,
            "device 1 remains writable while device 0 is full");
    expect_data(fd[1], CAPACITY, "123", 3);
    expect_empty(fd[1]);

    expect_data(fd[0], CAPACITY, full, sizeof(full));
    expect_empty(fd[0]);

    puts("PASS: BC04: full device 0 does not affect device 1; zero write preserves data");

    require(close(fd[0]) == 0, "close device 0");
    require(close(fd[1]) == 0, "close device 1");

    puts("ALL BASIC TESTS PASSED");
    return EXIT_SUCCESS;
}
