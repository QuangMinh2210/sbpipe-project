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

struct read_context {
    int fd;
    size_t count;
    atomic_int started;
    atomic_int done;
    ssize_t result;
    int error;
    char data[64];
};

static void require(int condition, const char *message)
{
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", message);
        exit(EXIT_FAILURE);
    }
}

static void pause_ms(long ms)
{
    struct timespec remaining = {
        .tv_sec = ms / 1000,
        .tv_nsec = (ms % 1000) * 1000000L
    };

    while (nanosleep(&remaining, &remaining) < 0)
        require(errno == EINTR, "nanosleep");
}

static int open_device(const char *path, int flags)
{
    struct stat status;
    int fd = open(path, flags);

    require(fd >= 0, "open device without O_CREAT");
    require(fstat(fd, &status) == 0 && S_ISCHR(status.st_mode),
            "opened node is a character device");
    return fd;
}

static void *read_worker(void *argument)
{
    struct read_context *ctx = argument;

    atomic_store(&ctx->started, 1);

    errno = 0;
    ctx->result = read(ctx->fd, ctx->data, ctx->count);
    ctx->error = errno;

    atomic_store(&ctx->done, 1);
    return NULL;
}

static void start_reader(pthread_t *thread, struct read_context *ctx,
                         int fd, size_t count)
{
    ctx->fd = fd;
    ctx->count = count;
    ctx->result = -2;
    ctx->error = 0;
    memset(ctx->data, 0, sizeof(ctx->data));
    atomic_store(&ctx->started, 0);
    atomic_store(&ctx->done, 0);

    require(pthread_create(thread, NULL, read_worker, ctx) == 0,
            "create reader thread");

    for (int i = 0; i < 300 && !atomic_load(&ctx->started); i++)
        pause_ms(10);

    require(atomic_load(&ctx->started),
            "reader thread starts within 3 seconds");
}

static void expect_waiting(struct read_context *ctx, const char *message)
{
    pause_ms(200);

    if (atomic_load(&ctx->done)) {
        fprintf(stderr, "Observed premature read: result=%zd, errno=%d\n",
                ctx->result, ctx->error);
        require(0, message);
    }

    printf("PASS: %s\n", message);
}

static void finish_reader(pthread_t thread, struct read_context *ctx)
{
    for (int i = 0; i < 300 && !atomic_load(&ctx->done); i++)
        pause_ms(10);

    require(atomic_load(&ctx->done), "reader wakes within 3 seconds");
    require(pthread_join(thread, NULL) == 0, "join reader thread");

    printf("Observed read: result=%zd, errno=%d\n",
           ctx->result, ctx->error);
}

int main(void)
{
    struct read_context ctx;
    pthread_t thread;
    char actual[64];

    setvbuf(stdout, NULL, _IONBF, 0);
    atomic_init(&ctx.started, 0);
    atomic_init(&ctx.done, 0);

    int reader = open_device("/dev/sbpipe0", O_RDONLY | O_NONBLOCK);

    require(read(reader, actual, 1) == 0,
            "PRECONDITION: device 0 is empty and has no writers");

    int flags = fcntl(reader, F_GETFL);
    require(flags >= 0, "read descriptor flags");
    require(fcntl(reader, F_SETFL, flags & ~O_NONBLOCK) == 0,
            "switch reader to blocking mode");

    puts("PASS: PRECONDITION: blocking reader on an empty character device");

    int writer_a = open_device("/dev/sbpipe0", O_WRONLY | O_NONBLOCK);
    int writer_b = open_device("/dev/sbpipe0", O_WRONLY | O_NONBLOCK);

    start_reader(&thread, &ctx, reader, 5);
    expect_waiting(&ctx,
                   "RW01a: empty read waits while writers are open");

    require(write(writer_a, "HELLO", 5) == 5, "write HELLO");
    finish_reader(thread, &ctx);

    require(ctx.result == 5 && memcmp(ctx.data, "HELLO", 5) == 0,
            "reader receives exactly HELLO");
    puts("PASS: RW01b: writing data wakes the reader with the correct bytes");

    start_reader(&thread, &ctx, reader, 1);
    expect_waiting(&ctx,
                   "RW02a: drained buffer waits with two writers");

    require(close(writer_a) == 0, "close first writer");
    expect_waiting(&ctx,
                   "RW02b: closing one writer does not cause EOF");

    require(close(writer_b) == 0, "close last writer");
    finish_reader(thread, &ctx);

    require(ctx.result == 0,
            "empty read returns EOF after last writer closes");
    puts("PASS: RW02c: closing the last writer wakes the reader with EOF");

    writer_a = open_device("/dev/sbpipe0", O_WRONLY | O_NONBLOCK);

    require(write(writer_a, "BYE", 3) == 3,
            "buffer BYE before writer closes");
    require(close(writer_a) == 0,
            "close writer with data still buffered");

    ssize_t result = read(reader, actual, sizeof(actual));

    require(result == 3 && memcmp(actual, "BYE", 3) == 0,
            "buffered data is returned before EOF");
    require(read(reader, actual, 1) == 0,
            "EOF follows buffered data");
    puts("PASS: RW03: buffered bytes remain readable after the last writer closes");

    int other_writer = open_device("/dev/sbpipe1",
                                   O_WRONLY | O_NONBLOCK);

    require(read(reader, actual, 1) == 0,
            "a writer on device 1 must not prevent EOF on device 0");
    require(close(other_writer) == 0, "close device 1 writer");
    puts("PASS: RW04: writer counts are independent between devices");

    require(close(reader) == 0, "close reader");

    puts("ALL READ WAIT AND EOF TESTS PASSED");
    return EXIT_SUCCESS;
}
