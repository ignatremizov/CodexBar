#include <assert.h>
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/syscall.h>

static atomic_int calls;
static int denial = EACCES;
static int current_priority;
static int read_error;
static const char *caller_library = "/fixture/libdispatch.so";
static int resolve_caller = 1;
static int last_which;
static id_t last_who;
static int last_priority;

long __wrap_syscall(long number, ...) {
    assert(number == SYS_setpriority);
    va_list arguments;
    va_start(arguments, number);
    last_which = va_arg(arguments, int);
    last_who = va_arg(arguments, id_t);
    last_priority = va_arg(arguments, int);
    va_end(arguments);
    atomic_fetch_add(&calls, 1);
    if (denial) {
        errno = denial;
        return -1;
    }
    return 0;
}

#if defined(__GLIBC__)
typedef __priority_which_t priority_which_t;
#else
typedef int priority_which_t;
#endif

int __wrap_getpriority(priority_which_t which, id_t who) {
    assert(which == PRIO_PROCESS && who == 0);
    if (read_error) errno = read_error;
    return current_priority;
}

int __wrap_dladdr(const void *address, Dl_info *info) {
    (void)address;
    info->dli_fname = caller_library;
    errno = EILSEQ; // Internal lookup must not leak errno into successful fallback.
    return resolve_caller;
}

static void *request_boost(void *unused) {
    (void)unused;
    for (int index = 0; index < 50; index++) assert(setpriority(PRIO_PROCESS, 0, -4) == 0);
    return NULL;
}

int main(int argc, char **argv) {
    assert(argc == 2);
    const char *mode = argv[1];
    if (strcmp(mode, "denied") == 0 || strcmp(mode, "eperm") == 0) {
        if (strcmp(mode, "eperm") == 0) denial = EPERM;
        errno = EDOM;
        assert(setpriority(PRIO_PROCESS, 0, -4) == 0);
        assert(errno == EDOM);
        assert(last_which == PRIO_PROCESS && last_who == 0 && last_priority == -4);
        errno = ERANGE;
        assert(setpriority(PRIO_PROCESS, 0, -2) == 0);
        assert(errno == ERANGE);
        assert(calls == 1);
        // Ordinary/non-boost requests still reach the kernel after a refusal.
        denial = 0;
        assert(setpriority(PRIO_PROCESS, 0, 2) == 0);
        assert(setpriority(PRIO_PROCESS, 0, 0) == 0);
        assert(calls == 3);
        // A worker inheriting a positive nice value must not retry a boost to 0.
        current_priority = 2;
        assert(setpriority(PRIO_PROCESS, 0, 0) == 0);
        assert(calls == 3);
        // The cached fallback must never mask another library's refusal.
        caller_library = "/fixture/other.so";
        denial = EACCES;
        assert(setpriority(PRIO_PROCESS, 0, -4) == -1 && errno == EACCES);
        assert(calls == 4);
    } else if (strcmp(mode, "allowed") == 0) {
        denial = 0;
        assert(setpriority(PRIO_PROCESS, 0, -4) == 0);
        assert(setpriority(PRIO_PROCESS, 0, -2) == 0);
        assert(calls == 2);
        denial = EACCES;
        assert(setpriority(PRIO_PROCESS, 0, -4) == 0);
        assert(setpriority(PRIO_PROCESS, 0, -2) == 0);
        assert(calls == 3);
    } else if (strcmp(mode, "other-error") == 0) {
        denial = EIO;
        assert(setpriority(PRIO_PROCESS, 0, -4) == -1 && errno == EIO);
        assert(setpriority(PRIO_PROCESS, 0, -2) == -1 && errno == EIO);
        assert(calls == 2);
    } else if (strcmp(mode, "unrelated") == 0) {
        assert(setpriority(PRIO_PGRP, 0, -4) == -1 && errno == EACCES);
        assert(setpriority(PRIO_USER, 0, -4) == -1 && errno == EACCES);
        assert(setpriority(PRIO_PROCESS, 12345, -4) == -1 && errno == EACCES);
        assert(last_which == PRIO_PROCESS && last_who == 12345 && last_priority == -4);
        caller_library = "/fixture/CodexBarCLI";
        assert(setpriority(PRIO_PROCESS, 0, -4) == -1 && errno == EACCES);
        caller_library = "/fixture/libdispatch.so";
        assert(setpriority(PRIO_PROCESS, 0, -4) == 0);
        assert(calls == 5);
    } else if (strcmp(mode, "unknown-caller") == 0) {
        resolve_caller = 0;
        assert(setpriority(PRIO_PROCESS, 0, -4) == -1 && errno == EACCES);
        resolve_caller = 1;
        caller_library = NULL;
        assert(setpriority(PRIO_PROCESS, 0, -4) == -1 && errno == EACCES);
        caller_library = "/fixture/libdispatch.so.unrelated";
        assert(setpriority(PRIO_PROCESS, 0, -4) == -1 && errno == EACCES);
        caller_library = "libdispatch.so";
        assert(setpriority(PRIO_PROCESS, 0, -4) == 0);
        assert(calls == 4);
    } else if (strcmp(mode, "read-error") == 0) {
        read_error = ESRCH;
        assert(setpriority(PRIO_PROCESS, 0, -4) == -1 && errno == EACCES);
        read_error = 0;
        assert(setpriority(PRIO_PROCESS, 0, -4) == 0);
        assert(calls == 2);
    } else if (strcmp(mode, "negative-nice") == 0) {
        // -1 is a valid nice value when errno remains zero.
        current_priority = -1;
        assert(setpriority(PRIO_PROCESS, 0, -4) == 0);
        assert(setpriority(PRIO_PROCESS, 0, -2) == 0);
        assert(calls == 1);
    } else if (strcmp(mode, "concurrent") == 0) {
        pthread_t threads[16];
        for (int index = 0; index < 16; index++)
            assert(pthread_create(&threads[index], NULL, request_boost, NULL) == 0);
        for (int index = 0; index < 16; index++) assert(pthread_join(threads[index], NULL) == 0);
        assert(calls == 1);
    } else {
        assert(!"unknown case");
    }
    puts("priority fallback OK");
}
