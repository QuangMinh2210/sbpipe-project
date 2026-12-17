#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

struct writer_ctx {
    atomic_int started;
    atomic_int done;
    ssize_t result;
    int error;
};

static void require(int ok, const char *name)
{
    if (!ok) {
        fprintf(stderr, "FAIL: %s (errno=%d: %s)\n",
                name, errno, strerror(errno));
        exit(EXIT_FAILURE);
    }

    printf("PASS: %s\n", name);
}

static void pause_ms(long ms)
{
    struct timespec remaining = {
        .tv_sec = ms / 1000,
        .tv_nsec = (ms % 1000) * 1000000L
    };

    while (nanosleep(&remaining, &remaining) < 0) {
        if (errno != EINTR) {
            perror("nanosleep");
            exit(EXIT_FAILURE);
        }
    }
}

static void *write_payload(void *arg)
{
    struct writer_ctx *ctx = arg;
    char data[32];
    int fd;

    memset(data, 'B', sizeof(data));

    fd = open("/dev/sbpipe0", O_WRONLY);
    if (fd < 0) {
        ctx->result = -1;
        ctx->error = errno;
        atomic_store(&ctx->started, 1);
        atomic_store(&ctx->done, 1);
        return NULL;
    }

    atomic_store(&ctx->started, 1);

    errno = 0;
    ctx->result = write(fd, data, sizeof(data));
    ctx->error = errno;

    if (close(fd) < 0 && ctx->result >= 0) {
        ctx->result = -1;
        ctx->error = errno;
    }

    atomic_store(&ctx->done, 1);
    return NULL;
}

static void expect_waiting(struct writer_ctx *ctx, const char *name)
{
    pause_ms(200);

    if (atomic_load(&ctx->done)) {
        fprintf(stderr, "FAIL: %s; writer returned %zd, errno=%d\n",
                name, ctx->result, ctx->error);
        exit(EXIT_FAILURE);
    }

    printf("PASS: %s\n", name);
}

int main(void)
{
    struct writer_ctx ctx;
    struct stat st;
    pthread_t writer;
    char initial[48];
    char actual[64];
    char expected[64];
    ssize_t n;
    int fd, rc;
    int attempts;

    setvbuf(stdout, NULL, _IONBF, 0);

    atomic_init(&ctx.started, 0);
    atomic_init(&ctx.done, 0);
    ctx.result = -1;
    ctx.error = 0;

    memset(initial, 'A', sizeof(initial));

    fd = open("/dev/sbpipe0", O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        perror("open /dev/sbpipe0");
        return EXIT_FAILURE;
    }

    require(fstat(fd, &st) == 0 && S_ISCHR(st.st_mode),
            "PRECONDITION: character device (requires capacity=64)");

    errno = 0;
    n = read(fd, actual, 1);
    require(n == -1 && errno == EAGAIN,
            "PRECONDITION: buffer starts empty");

    n = write(fd, initial, sizeof(initial));
    require(n == (ssize_t)sizeof(initial),
            "SETUP: write 48 A bytes, leaving 16 free");

    rc = pthread_create(&writer, NULL, write_payload, &ctx);
    if (rc) {
        fprintf(stderr, "pthread_create: %s\n", strerror(rc));
        return EXIT_FAILURE;
    }

    for (attempts = 0; attempts < 200; attempts++) {
        if (atomic_load(&ctx.started))
            break;

        pause_ms(10);
    }

    require(atomic_load(&ctx.started), "writer thread started");

    expect_waiting(&ctx,
            "AB01: 32-byte write waits with only 16 free");

    n = read(fd, actual, 8);
    require(n == 8 && memcmp(actual, initial, 8) == 0,
            "read 8 A bytes, leaving 24 free");

    expect_waiting(&ctx,
            "AB02: writer still waits with only 24 free");

    n = read(fd, actual, 8);
    require(n == 8 && memcmp(actual, initial, 8) == 0,
            "read 8 more A bytes, leaving 32 free");

    rc = pthread_join(writer, NULL);
    if (rc) {
        fprintf(stderr, "pthread_join: %s\n", strerror(rc));
        return EXIT_FAILURE;
    }

    printf("Observed writer result=%zd, errno=%d\n",
           ctx.result, ctx.error);

    require(ctx.result == 32,
            "AB03: writer wakes and writes all 32 bytes");

    memset(expected, 'A', 32);
    memset(expected + 32, 'B', 32);

    n = read(fd, actual, sizeof(actual));
    require(n == (ssize_t)sizeof(actual) &&
            memcmp(actual, expected, sizeof(actual)) == 0,
            "AB04: stream is exactly 32 A bytes followed by 32 B bytes");

    errno = 0;
    n = read(fd, actual, 1);
    require(n == -1 && errno == EAGAIN,
            "AB05: no extra bytes remain");

    require(close(fd) == 0, "close device");

    puts("ALL ATOMIC BLOCKING TESTS PASSED");
    return EXIT_SUCCESS;
}
