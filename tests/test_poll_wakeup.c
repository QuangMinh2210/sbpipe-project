#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

enum action_kind {
    WRITE_BYTE,
    READ_BYTE,
    CLOSE_WRITER
};

struct action_ctx {
    atomic_int go;
    enum action_kind kind;
    int fd;
    char byte;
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

static void *perform_action(void *arg)
{
    struct action_ctx *ctx = arg;

    while (!atomic_load(&ctx->go))
        pause_ms(1);

    pause_ms(150);
    errno = 0;

    switch (ctx->kind) {
    case WRITE_BYTE:
        ctx->result = write(ctx->fd, &ctx->byte, 1);
        break;

    case READ_BYTE:
        ctx->result = read(ctx->fd, &ctx->byte, 1);
        break;

    case CLOSE_WRITER:
        ctx->result = close(ctx->fd);
        break;
    }

    ctx->error = errno;
    return NULL;
}

static char test_wakeup(int poll_fd, short requested, short expected,
                        int action_fd, enum action_kind kind,
                        const char *name)
{
    struct action_ctx ctx;
    struct pollfd pfd = {
        .fd = poll_fd,
        .events = requested,
        .revents = 0
    };

    struct timespec start, end;
    pthread_t actor;
    double elapsed_ms;
    int rc, thread_error, poll_error;

    const short checked =
        POLLIN | POLLOUT | POLLHUP | POLLERR | POLLNVAL;

    atomic_init(&ctx.go, 0);
    ctx.kind = kind;
    ctx.fd = action_fd;
    ctx.byte = 'Q';
    ctx.result = -1;
    ctx.error = 0;

    thread_error = pthread_create(&actor, NULL, perform_action, &ctx);
    if (thread_error) {
        fprintf(stderr, "pthread_create: %s\n",
                strerror(thread_error));
        exit(EXIT_FAILURE);
    }

    require(clock_gettime(CLOCK_MONOTONIC, &start) == 0,
            "start clock");

    atomic_store(&ctx.go, 1);

    errno = 0;
    rc = poll(&pfd, 1, 2000);
    poll_error = errno;

    require(clock_gettime(CLOCK_MONOTONIC, &end) == 0,
            "end clock");

    elapsed_ms = (end.tv_sec - start.tv_sec) * 1000.0 +
                 (end.tv_nsec - start.tv_nsec) / 1000000.0;

    thread_error = pthread_join(actor, NULL);
    if (thread_error) {
        fprintf(stderr, "pthread_join: %s\n",
                strerror(thread_error));
        exit(EXIT_FAILURE);
    }

    printf("Observed: poll=%d, revents=0x%x, elapsed=%.1f ms, errno=%d\n",
           rc, (unsigned int)(unsigned short)pfd.revents,
           elapsed_ms, poll_error);

    printf("Action: result=%zd, errno=%d\n",
           ctx.result, ctx.error);

    require(ctx.result == (kind == CLOSE_WRITER ? 0 : 1),
            "background action completed");

    require(rc == 1 && (pfd.revents & checked) == expected,
            "poll returned the expected event");

    require(elapsed_ms >= 80.0 && elapsed_ms < 1500.0, name);

    return ctx.byte;
}

int main(void)
{
    struct stat st;
    char input[64];
    char output[64];
    char observed;
    ssize_t n;
    int keeper, reader;

    setvbuf(stdout, NULL, _IONBF, 0);
    memset(input, 'A', sizeof(input));

    keeper = open("/dev/sbpipe0", O_RDWR | O_NONBLOCK);
    if (keeper < 0) {
        perror("open keeper");
        return EXIT_FAILURE;
    }

    require(fstat(keeper, &st) == 0 && S_ISCHR(st.st_mode),
            "PRECONDITION: character device (requires capacity=64)");

    errno = 0;
    n = read(keeper, output, 1);
    require(n == -1 && errno == EAGAIN,
            "PRECONDITION: empty buffer");

    test_wakeup(keeper, POLLIN, POLLIN, keeper, WRITE_BYTE,
                "PW01: POLLIN wakes promptly after data is written");

    n = read(keeper, output, 1);
    require(n == 1 && output[0] == 'Q', "read the Q byte");

    n = write(keeper, input, sizeof(input));
    require(n == (ssize_t)sizeof(input), "SETUP: fill 64 bytes");

    observed = test_wakeup(
        keeper, POLLOUT, POLLOUT, keeper, READ_BYTE,
        "PW02: POLLOUT wakes promptly after space is freed"
    );

    require(observed == 'A', "background reader received A");

    n = read(keeper, output, sizeof(output));
    require(n == 63 && memcmp(output, input, 63) == 0,
            "drain the remaining 63 A bytes");

    reader = open("/dev/sbpipe0", O_RDONLY | O_NONBLOCK);
    if (reader < 0) {
        perror("open reader");
        return EXIT_FAILURE;
    }

    test_wakeup(
        reader, POLLIN, POLLHUP, keeper, CLOSE_WRITER,
        "PW03: POLLHUP wakes promptly when the last writer closes"
    );

    /* The background action has closed keeper. */
    n = read(reader, output, 1);
    require(n == 0, "read returns EOF");

    require(close(reader) == 0, "close reader");

    puts("ALL POLL WAKEUP TESTS PASSED");
    return EXIT_SUCCESS;
}
