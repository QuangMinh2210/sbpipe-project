#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void require(int condition, const char *message)
{
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", message);
        exit(EXIT_FAILURE);
    }
}

static void expect_empty(int fd)
{
    unsigned char byte;

    errno = 0;
    ssize_t result = read(fd, &byte, 1);
    int error = errno;

    require(result == -1 && error == EAGAIN,
            "drained buffer with an open writer returns EAGAIN");
}

int main(int argc, char **argv)
{
    const char *paths[] = {"/dev/sbpipe0", "/dev/sbpipe1"};
    int fd[2];
    unsigned int capacity;
    char *end;

    setvbuf(stdout, NULL, _IONBF, 0);

    require(argc == 2, "usage: test_capacity expected_capacity");

    errno = 0;
    unsigned long expected_capacity = strtoul(argv[1], &end, 10);

    require(errno == 0 && end != argv[1] && *end == '\0' &&
            expected_capacity >= 64 &&
            expected_capacity <= 1024UL * 1024UL,
            "test accepts capacities from 64 to 1048576 bytes");

    FILE *parameter = fopen("/sys/module/sbpipe/parameters/capacity", "r");

    require(parameter != NULL, "open capacity parameter");
    require(fscanf(parameter, "%u", &capacity) == 1,
            "read capacity parameter");
    require(fclose(parameter) == 0, "close capacity parameter");

    require(capacity == expected_capacity,
            "module capacity matches expected value");

    printf("PASS: CA01: module capacity=%u matches expected value\n",
           capacity);

    unsigned char *input = malloc(capacity);
    unsigned char *actual = malloc(capacity);

    require(input != NULL && actual != NULL,
            "allocate test buffers");

    for (int i = 0; i < 2; i++) {
        struct stat status;

        fd[i] = open(paths[i], O_RDWR | O_NONBLOCK);
        require(fd[i] >= 0, "open device without O_CREAT");

        require(fstat(fd[i], &status) == 0 &&
                S_ISCHR(status.st_mode),
                "node is a character device");

        expect_empty(fd[i]);
    }

    for (int device = 0; device < 2; device++) {
        for (unsigned int round = 0; round < 8; round++) {
            for (size_t i = 0; i < capacity; i++)
                input[i] = (unsigned char)(
                    i * 73U + round * 31U + device * 97U);

            require(write(fd[device], input, capacity) ==
                    (ssize_t)capacity,
                    "empty device accepts exactly capacity bytes");

            errno = 0;
            ssize_t result = write(fd[device], input, 1);
            int error = errno;

            require(result == -1 && error == EAGAIN,
                    "one more byte cannot fit in a full buffer");

            require(read(fd[device], actual, capacity) ==
                    (ssize_t)capacity,
                    "full buffer returns exactly capacity bytes");

            require(memcmp(actual, input, capacity) == 0,
                    "all binary bytes survive a full-buffer transfer");

            expect_empty(fd[device]);

            size_t prefix = capacity - 7;
            size_t consumed = capacity - 11;
            unsigned char tail[19], expected[23];

            for (size_t i = 0; i < sizeof(tail); i++)
                tail[i] = (unsigned char)(0xF0U - i + round);

            require(write(fd[device], input, prefix) ==
                    (ssize_t)prefix,
                    "write prefix before wraparound");

            require(read(fd[device], actual, consumed) ==
                    (ssize_t)consumed,
                    "consume prefix while leaving four bytes");

            require(memcmp(actual, input, consumed) == 0,
                    "consumed prefix has the expected bytes");

            require(write(fd[device], tail, sizeof(tail)) ==
                    (ssize_t)sizeof(tail),
                    "append after partially draining buffer");

            memcpy(expected, input + consumed, 4);
            memcpy(expected + 4, tail, sizeof(tail));

            require(read(fd[device], actual, capacity) ==
                    (ssize_t)sizeof(expected),
                    "short read returns the remaining four bytes plus the tail");

            require(memcmp(actual, expected, sizeof(expected)) == 0,
                    "FIFO bytes remain correct across ring wraparound");

            expect_empty(fd[device]);
        }

        printf("Observed %s: eight full-buffer and wraparound rounds passed\n",
               paths[device]);

        require(close(fd[device]) == 0, "close device");
    }

    free(actual);
    free(input);

    puts("PASS: CA02: both devices hold exactly capacity bytes");
    puts("PASS: CA03: binary data and FIFO order survive repeated wraparound");
    puts("PASS: CA04: every drained buffer is empty with no extra bytes");
    puts("ALL CAPACITY TESTS PASSED");

    return EXIT_SUCCESS;
}
