#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define WORKERS 4
#define RECORD_SIZE 64

struct writer_context {
    int id, fd;
    uint64_t written;
    atomic_uint_fast64_t offered;
};

struct reader_context {
    int fd;
    uint64_t received;
};

static struct writer_context writers[WORKERS];
static struct reader_context readers[WORKERS];
static unsigned char *seen[WORKERS];
static size_t seen_size[WORKERS];
static uint64_t verified[WORKERS];

static pthread_mutex_t verify_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_barrier_t start_barrier;
static atomic_int stop_writers;
static atomic_int eof_allowed;

static void require(int condition, const char *message)
{
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", message);
        exit(EXIT_FAILURE);
    }
}

static int open_device(int flags)
{
    struct stat status;
    int fd = open("/dev/sbpipe0", flags);

    require(fd >= 0, "open device without O_CREAT");
    require(fstat(fd, &status) == 0 && S_ISCHR(status.st_mode),
            "node must be a character device");

    return fd;
}

static void pause_one_second(void)
{
    struct timespec remaining = {.tv_sec = 1, .tv_nsec = 0};

    while (nanosleep(&remaining, &remaining) < 0)
        require(errno == EINTR, "nanosleep");
}

static double now_seconds(void)
{
    struct timespec value;

    require(clock_gettime(CLOCK_MONOTONIC, &value) == 0,
            "read clock");

    return (double)value.tv_sec +
           (double)value.tv_nsec / 1000000000.0;
}

static void start_together(void)
{
    int result = pthread_barrier_wait(&start_barrier);

    require(result == 0 ||
            result == PTHREAD_BARRIER_SERIAL_THREAD,
            "start barrier");
}

static void make_record(unsigned char *data,
                        unsigned int id, uint64_t sequence)
{
    memcpy(data, "SBP1", 4);

    data[4] = (unsigned char)id;
    data[5] = data[6] = data[7] = 0;

    for (unsigned int i = 0; i < 8; i++)
        data[8 + i] = (unsigned char)(sequence >> (i * 8));

    for (unsigned int i = 16; i < RECORD_SIZE; i++)
        data[i] = (unsigned char)(
            (sequence >> ((i % 8) * 8)) ^
            (id * 53U + i * 29U));
}

static void verify_record(const unsigned char *data)
{
    unsigned int id = data[4];
    uint64_t sequence = 0;
    unsigned char expected[RECORD_SIZE];

    require(id < WORKERS,
            "record contains a valid writer ID");

    for (unsigned int i = 0; i < 8; i++)
        sequence |= (uint64_t)data[8 + i] << (i * 8);

    require(sequence < atomic_load(&writers[id].offered),
            "record sequence was actually offered by its writer");

    make_record(expected, id, sequence);

    require(memcmp(data, expected, RECORD_SIZE) == 0,
            "record header and payload are intact; no interleaving");

    require(pthread_mutex_lock(&verify_lock) == 0,
            "lock verifier");

    size_t index = (size_t)(sequence / 8);

    if (index >= seen_size[id]) {
        size_t new_size = seen_size[id] ? seen_size[id] : 1024;

        while (new_size <= index) {
            require(new_size <= SIZE_MAX / 2,
                    "bitmap size does not overflow");
            new_size *= 2;
        }

        unsigned char *grown = realloc(seen[id], new_size);

        require(grown != NULL,
                "allocate verification bitmap");

        memset(grown + seen_size[id], 0,
               new_size - seen_size[id]);

        seen[id] = grown;
        seen_size[id] = new_size;
    }

    unsigned char bit =
        (unsigned char)(1U << (sequence % 8));

    require((seen[id][index] & bit) == 0,
            "record must not be duplicated");

    seen[id][index] |= bit;
    verified[id]++;

    require(pthread_mutex_unlock(&verify_lock) == 0,
            "unlock verifier");
}

static void *writer_thread(void *argument)
{
    struct writer_context *ctx = argument;
    unsigned char data[RECORD_SIZE];

    start_together();

    while (!atomic_load(&stop_writers)) {
        make_record(data, (unsigned int)ctx->id,
                    ctx->written);

        atomic_store(&ctx->offered, ctx->written + 1);

        ssize_t result;

        do {
            result = write(ctx->fd, data, sizeof(data));
        } while (result < 0 && errno == EINTR);

        require(result == RECORD_SIZE,
                "64-byte atomic write completes in full");

        ctx->written++;
    }

    require(close(ctx->fd) == 0, "close writer");
    return NULL;
}

static void *reader_thread(void *argument)
{
    struct reader_context *ctx = argument;
    unsigned char data[RECORD_SIZE];

    start_together();

    for (;;) {
        ssize_t result;

        do {
            result = read(ctx->fd, data, sizeof(data));
        } while (result < 0 && errno == EINTR);

        if (result == 0) {
            require(atomic_load(&eof_allowed),
                    "no premature EOF during stress");
            break;
        }

        require(result == RECORD_SIZE,
                "aligned 64-byte writes and reads preserve record boundaries");

        verify_record(data);
        ctx->received++;
    }

    require(close(ctx->fd) == 0, "close reader");
    return NULL;
}

int main(int argc, char **argv)
{
    pthread_t writer_ids[WORKERS];
    pthread_t reader_ids[WORKERS];
    long seconds = 60;

    setvbuf(stdout, NULL, _IONBF, 0);

    require(argc <= 2, "usage: test_stress [seconds]");

    if (argc == 2) {
        char *end;

        errno = 0;
        seconds = strtol(argv[1], &end, 10);

        require(errno == 0 &&
                end != argv[1] &&
                *end == '\0' &&
                seconds >= 1 &&
                seconds <= 3600,
                "duration must be an integer from 1 to 3600 seconds");
    }

    atomic_init(&stop_writers, 0);
    atomic_init(&eof_allowed, 0);

    int keeper = open_device(O_RDWR | O_NONBLOCK);
    unsigned char byte;

    errno = 0;
    ssize_t initial = read(keeper, &byte, 1);

    require(initial == -1 && errno == EAGAIN,
            "PRECONDITION: empty buffer");

    require(pthread_barrier_init(&start_barrier, NULL,
                                 2 * WORKERS + 1) == 0,
            "initialize start barrier");

    for (int i = 0; i < WORKERS; i++) {
        writers[i].id = i;
        writers[i].fd = open_device(O_WRONLY);
        atomic_init(&writers[i].offered, 0);

        readers[i].fd = open_device(O_RDONLY);
    }

    for (int i = 0; i < WORKERS; i++) {
        require(pthread_create(&writer_ids[i], NULL,
                               writer_thread, &writers[i]) == 0,
                "create writer thread");

        require(pthread_create(&reader_ids[i], NULL,
                               reader_thread, &readers[i]) == 0,
                "create reader thread");
    }

    printf("START: %d writers + %d readers, %ld seconds, %d-byte records\n",
           WORKERS, WORKERS, seconds, RECORD_SIZE);

    start_together();
    double started = now_seconds();

    for (long elapsed = 1; elapsed <= seconds; elapsed++) {
        pause_one_second();

        if (elapsed % 10 == 0 || elapsed == seconds)
            printf("RUNNING: %.1f seconds\n",
                   now_seconds() - started);
    }

    double active_seconds = now_seconds() - started;

    require(active_seconds >= (double)seconds,
            "requested duration completed");

    atomic_store(&stop_writers, 1);

    for (int i = 0; i < WORKERS; i++)
        require(pthread_join(writer_ids[i], NULL) == 0,
                "join writer");

    atomic_store(&eof_allowed, 1);
    require(close(keeper) == 0,
            "close keeper after all writers finish");

    for (int i = 0; i < WORKERS; i++)
        require(pthread_join(reader_ids[i], NULL) == 0,
                "join reader after EOF");

    uint64_t total_written = 0;
    uint64_t total_read = 0;

    for (int i = 0; i < WORKERS; i++) {
        printf("Writer %d: written=%llu, verified=%llu\n",
               i,
               (unsigned long long)writers[i].written,
               (unsigned long long)verified[i]);

        printf("Reader %d: received=%llu\n",
               i,
               (unsigned long long)readers[i].received);

        require(writers[i].written > 0 &&
                readers[i].received > 0,
                "every writer and reader participated");

        require(verified[i] == writers[i].written,
                "no missing records");

        for (uint64_t seq = 0; seq < writers[i].written; seq++)
            require((seen[i][seq / 8] &
                     (1U << (seq % 8))) != 0,
                    "every sequence number was received");

        total_written += writers[i].written;
        total_read += readers[i].received;

        free(seen[i]);
    }

    require(total_read == total_written,
            "total read and write counts match");

    require(pthread_barrier_destroy(&start_barrier) == 0,
            "destroy barrier");

    require(pthread_mutex_destroy(&verify_lock) == 0,
            "destroy verifier mutex");

    printf("PASS: ST01: all four writers and all four readers participated\n");
    printf("PASS: ST02: no corrupted or interleaved records\n");
    printf("PASS: ST03: no duplicate or missing records\n");
    printf("PASS: ST04: all readers drained the stream and reached EOF\n");

    printf("PASS: ST05: active duration %.3f seconds (requested %ld)\n",
           active_seconds, seconds);

    printf("TOTAL: %llu records, %llu bytes\n",
           (unsigned long long)total_written,
           (unsigned long long)(total_written * RECORD_SIZE));

    puts("ALL STRESS TESTS PASSED");
    return EXIT_SUCCESS;
}
