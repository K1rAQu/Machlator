// Which thread takes a signal. The process's first thread is not one of the program's on Android (nor in the bench): what is sent
// to the whole process belongs to the program's main thread, as on a Mac.
#include "bench.h"

typedef void* pthread_t;
int pthread_create(pthread_t*, const void*, void* (*)(void*), void*);
int pthread_join(pthread_t, void**);
int pthread_kill(pthread_t, int);
int pthread_main_np(void);
pthread_t pthread_self(void);
int getpid(void);
int kill(int, int);
unsigned alarm(unsigned);
int usleep(unsigned);
typedef void (*Handler)(int);
Handler signal(int, Handler);

typedef struct { int number, error, code, pid; unsigned uid; int status; void* address; } Info;  // the head of siginfo_t
struct sigaction { void (*handler)(int, Info*, void*); unsigned mask; int flags; };
int sigaction(int, const struct sigaction*, struct sigaction*);

enum { kAlarm = 14, kUser = 30, kUser2 = 31, kWithInfo = 0x40 };

static volatile int g_on_main, g_elsewhere, g_number;
static void on_signal(int number)
{
    g_number = number;
    if (pthread_main_np()) g_on_main++;
    else g_elsewhere++;
}

static volatile int g_told, g_right;
static void on_info(int number, Info* info, void* context)
{
    g_right = pthread_main_np() && context && number == kUser2 && info->number == kUser2 && !info->error && !info->code &&
              info->pid == getpid();
    g_told++;
}

static volatile int g_ready, g_stop;
static void* other(void* taken)
{
    g_ready = 1;
    while (!g_stop) usleep(500);
    *(int*)taken = g_elsewhere;
    return 0;
}

static void wait_for(volatile int* what, int value)
{
    for (int i = 0; i < 4000 && *what != value; i++) usleep(500);
}

int main(void)
{
    signal(kUser, on_signal);
    signal(kAlarm, on_signal);
    for (int i = 1; i <= 20; i++) {
        check(kill(getpid(), kUser) == 0, "kill");
        wait_for(&g_on_main, i);
    }
    check(g_on_main == 20 && !g_elsewhere && g_number == kUser, "a signal for the process comes to the main thread");
    alarm(1);
    wait_for(&g_on_main, 21);
    check(g_on_main == 21 && !g_elsewhere && g_number == kAlarm, "and so does an alarm");

    struct sigaction act = {on_info, 0, kWithInfo};
    check(sigaction(kUser2, &act, 0) == 0 && kill(getpid(), kUser2) == 0, "sigaction");
    wait_for(&g_told, 1);
    check(g_told == 1 && g_right, "the handler is told who sent it, and nothing of the way it took");

    pthread_t t;
    int taken = 0;
    pthread_create(&t, 0, other, &taken);
    wait_for(&g_ready, 1);
    check(pthread_kill(t, kUser) == 0, "pthread_kill");
    wait_for(&g_elsewhere, 1);
    g_stop = 1;
    pthread_join(t, 0);
    check(taken == 1 && g_on_main == 21, "one for a thread stays with that thread");
    check(pthread_kill(pthread_self(), kUser) == 0 && g_on_main == 22, "also for the main thread itself, at once");
    return finish();
}
