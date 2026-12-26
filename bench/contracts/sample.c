/* Optional Linux x86-64 benchmark helper, loaded only in a single-use
 * profiling process. Keep SIGPROF and PC storage out of the VM. */
#define _GNU_SOURCE
#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <sys/time.h>
#include <ucontext.h>

#define MAX_SAMPLES 65536
static volatile sig_atomic_t active, count;
static uintptr_t pcs[MAX_SAMPLES];
static struct sigaction original;

static void observe(int sig, siginfo_t *data, void *ctx)
{
    uintptr_t pc;
    (void)sig;
    (void)data;
    if (active && count < MAX_SAMPLES) {
        pc = (uintptr_t)((ucontext_t *)ctx)->uc_mcontext.gregs[REG_RIP];
        __atomic_store_n(&pcs[count],pc,__ATOMIC_RELAXED);
        ++count;
    }
}

int begin_profile(int interval)
{
    struct sigaction action;
    struct itimerval before, timer;
    memset(&action,0,sizeof action);
    memset(&timer,0,sizeof timer);
    action.sa_sigaction = observe;
    action.sa_flags = SA_SIGINFO | SA_RESTART;
    sigemptyset(&action.sa_mask);
    if (!__atomic_always_lock_free(sizeof pcs[0],0) ||
        getitimer(ITIMER_PROF,&before) || before.it_value.tv_usec || before.it_value.tv_sec ||
        sigaction(SIGPROF,NULL,&original) || original.sa_handler != SIG_DFL)
        return -1;
    if (sigaction(SIGPROF,&action,NULL)) return -1;
    count = 0;
    timer.it_interval.tv_usec = timer.it_value.tv_usec = interval;
    if (!setitimer(ITIMER_PROF,&timer,NULL)) return 0;
    sigaction(SIGPROF,&original,NULL);
    return -1;
}

int finish_profile(uintptr_t *out)
{
    struct itimerval timer;
    int i;
    memset(&timer,0,sizeof timer);
    active = 0;
    if (setitimer(ITIMER_PROF,&timer,NULL) ||
        sigaction(SIGPROF,&original,NULL) || count == MAX_SAMPLES) return -1;
    for (i = 0; i < count; ++i) out[i] = __atomic_load_n(&pcs[i],__ATOMIC_RELAXED);
    return count;
}

void recording(int yes)
{
    active = yes;
}
