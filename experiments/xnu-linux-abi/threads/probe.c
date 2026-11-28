#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static _Thread_local int tls_value = 41;
static atomic_int ready;
static atomic_int release_workers;
static pid_t leader;

struct worker {
    pid_t tid;
    int tls_value;
};

static void *check_worker(void *arg)
{
    struct worker *worker = arg;
    if (tls_value != 41 || getpid() != leader) return NULL;
    tls_value = worker->tls_value;
    worker->tid = (pid_t)syscall(SYS_gettid);
    atomic_fetch_add_explicit(&ready, 1, memory_order_release);
    while (!atomic_load_explicit(&release_workers, memory_order_acquire)) {
        usleep(1000);
    }
    return tls_value == worker->tls_value ? worker : NULL;
}

static void *exit_last(void *unused)
{
    (void)unused;
    usleep(50000);
    syscall(SYS_exit, 37);
    return NULL;
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    leader = getpid();
    if (leader != syscall(SYS_gettid)) return 40;
    tls_value = 13;
    struct worker workers[2] = {{.tls_value = 222}, {.tls_value = 333}};
    pthread_t threads[2];
    for (unsigned i = 0; i < 2; i++) {
        int error = pthread_create(&threads[i], NULL, check_worker, &workers[i]);
        if (error) {
            fprintf(stderr, "PTHREAD_CREATE %u rc=%d (%s)\n", i, error, strerror(error));
            return 41;
        }
    }
    for (int attempt = 0; attempt < 2000 &&
        atomic_load_explicit(&ready, memory_order_acquire) != 2; attempt++) {
        usleep(1000);
    }
    if (atomic_load_explicit(&ready, memory_order_acquire) != 2 ||
        workers[0].tid <= 0 || workers[1].tid <= 0 ||
        workers[0].tid == leader || workers[1].tid == leader ||
        workers[0].tid == workers[1].tid || tls_value != 13) {
        fprintf(stderr, "PTHREAD_WORKERS ready=%d leader=%d tid=%d,%d parent_tls=%d\n",
            atomic_load(&ready), leader, workers[0].tid, workers[1].tid, tls_value);
        return 42;
    }
    struct timespec deadline;
    if (clock_gettime(CLOCK_REALTIME, &deadline)) return 48;
    deadline.tv_nsec += 20000000;
    if (deadline.tv_nsec >= 1000000000) {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000;
    }
    int timed = pthread_timedjoin_np(threads[0], NULL, &deadline);
    if (timed != ETIMEDOUT) {
        fprintf(stderr, "PTHREAD_TIMED_JOIN rc=%d (%s)\n", timed, strerror(timed));
        return 49;
    }
    atomic_store_explicit(&release_workers, 1, memory_order_release);
    for (unsigned i = 0; i < 2; i++) {
        void *output;
        int error = pthread_join(threads[i], &output);
        if (error || output != &workers[i]) {
            fprintf(stderr, "PTHREAD_JOIN %u rc=%d (%s)\n", i, error, strerror(error));
            return 43;
        }
    }

    pid_t child = fork();
    if (child < 0) return 44;
    if (!child) {
        pthread_t last;
        if (pthread_create(&last, NULL, exit_last, NULL)) _exit(45);
        syscall(SYS_exit, 11);
        _exit(46);
    }
    int status = 0;
    if (waitpid(child, &status, 0) != child ||
        !WIFEXITED(status) || WEXITSTATUS(status) != 37) {
        fprintf(stderr, "PTHREAD_LAST_EXIT status=%d\n", status);
        return 47;
    }
    puts("LINUX_PTHREAD_TLS_JOIN_AND_EXIT_PASS");
    return 0;
}
