#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t signal_seen;

struct sender_ctx {
    pthread_t target;
    atomic_int done;
    int error;
};

static void on_signal(int signo)
{
    (void)signo;
    signal_seen = 1;
}

static void check(int ok, const char *name)
{
    if (!ok) {
        fprintf(stderr, "FAIL: %s (errno=%d: %s)\n",
                name, errno, strerror(errno));
        exit(EXIT_FAILURE);
    }

    printf("PASS: %s\n", name);
}

static void check_thread(int error, const char *name)
{
    if (error) {
        fprintf(stderr, "FAIL: %s: %s\n", name, strerror(error));
        exit(EXIT_FAILURE);
    }
}

static void *send_signals(void *arg)
{
    struct sender_ctx *ctx = arg;
    const struct timespec pause = {
        .tv_sec = 0,
        .tv_nsec = 20000000L
    };

    while (!atomic_load(&ctx->done)) {
        nanosleep(&pause, NULL);

        if (atomic_load(&ctx->done))
            break;

        ctx->error = pthread_kill(ctx->target, SIGUSR1);
        if (ctx->error)
            break;
    }

    return NULL;
}

static void test_interrupt(int writing)
{
    struct sender_ctx ctx;
    pthread_t sender;
    char byte = 'Z';
    ssize_t n;
    int saved_errno;
    int fd;

    fd = open("/dev/sbpipe0", writing ? O_WRONLY : O_RDONLY);
    if (fd < 0) {
        perror("open blocking descriptor");
        exit(EXIT_FAILURE);
    }

    signal_seen = 0;
    ctx.target = pthread_self();
    ctx.error = 0;
    atomic_init(&ctx.done, 0);

    check_thread(pthread_create(&sender, NULL, send_signals, &ctx),
                 "pthread_create");

    errno = 0;

    if (writing)
        n = write(fd, &byte, 1);
    else
        n = read(fd, &byte, 1);

    saved_errno = errno;

    atomic_store(&ctx.done, 1);
    check_thread(pthread_join(sender, NULL), "pthread_join");
    check_thread(ctx.error, "pthread_kill");

    printf("Observed: result=%zd, errno=%d, signal_seen=%d\n",
           n, saved_errno, (int)signal_seen);

    errno = saved_errno;
    check(n == -1 && saved_errno == EINTR && signal_seen,
          writing ? "SIG02: blocked write interrupted with EINTR"
                  : "SIG01: blocked read interrupted with EINTR");

    check(close(fd) == 0, "close blocking descriptor");
}

int main(void)
{
    struct sigaction sa = {0};
    struct stat st;
    char input[64];
    char output[64];
    ssize_t n;
    int keeper;

    setvbuf(stdout, NULL, _IONBF, 0);

    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0; /* Deliberately omit SA_RESTART. */

    check(sigaction(SIGUSR1, &sa, NULL) == 0,
          "install signal handler");

    keeper = open("/dev/sbpipe0", O_RDWR | O_NONBLOCK);
    if (keeper < 0) {
        perror("open keeper");
        return EXIT_FAILURE;
    }

    check(fstat(keeper, &st) == 0 && S_ISCHR(st.st_mode),
          "PRECONDITION: node is a character device");

    errno = 0;
    n = read(keeper, output, 1);
    check(n == -1 && errno == EAGAIN,
          "PRECONDITION: buffer is empty and writer is open");

    test_interrupt(0);

    memset(input, 'A', sizeof(input));
    n = write(keeper, input, sizeof(input));
    check(n == (ssize_t)sizeof(input),
          "SETUP: fill the 64-byte buffer");

    test_interrupt(1);

    n = read(keeper, output, sizeof(output));
    check(n == (ssize_t)sizeof(output) &&
          memcmp(input, output, sizeof(input)) == 0,
          "SIG03: interrupted write leaves original data intact");

    check(close(keeper) == 0, "close keeper");

    puts("ALL SIGNAL TESTS PASSED");
    return EXIT_SUCCESS;
}
