/* Test-only pthread adapter. Only the owner creates and joins helpers. */
#include <pthread.h>
#include <errno.h>
#include <stdlib.h>

static int starts, joins, fail_at;

void fail_start(int n) { starts = joins = 0; fail_at = n; }
int thread_starts(void) { return starts; }
int thread_joins(void) { return joins; }

static int start_thread(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg)
{
    if (++starts == fail_at) return EAGAIN;
    return pthread_create(t,a,fn,arg);
}

static int join_thread(pthread_t t, void **result)
{
    ++joins;
    return pthread_join(t,result);
}

#define pthread_create start_thread
#define pthread_join join_thread
#include "parallel.c"
