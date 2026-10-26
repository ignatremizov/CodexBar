#include "CDispatchPriority.h"

#if defined(__linux__)
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

// Swift's Linux dispatch workers treat QoS as a best-effort hint, but Swift 6.3
// logs every denied setpriority() call. There is no Linux runtime opt-out.
// Interpose only in this executable, only for libdispatch's own-thread requests.
// After a denied boost, acknowledge the advisory request without changing OS
// priority. Dispatch's logical QoS remains intact; unrelated calls/errors retain
// normal setpriority semantics. Each fresh CLI process reevaluates permissions.
static pthread_mutex_t priority_lock = PTHREAD_MUTEX_INITIALIZER;
static bool boosts_denied;

#if defined(__GLIBC__)
typedef __priority_which_t priority_which_t;
#else
typedef int priority_which_t;
#endif

static int native_setpriority(priority_which_t which, id_t who, int priority) {
    return (int)syscall(SYS_setpriority, which, who, priority);
}

static bool is_dispatch_caller(void *address) {
    Dl_info info;
    if (dladdr(address, &info) == 0 || info.dli_fname == NULL) return false;
    const char *name = strrchr(info.dli_fname, '/');
    return strcmp(name ? name + 1 : info.dli_fname, "libdispatch.so") == 0;
}

int setpriority(priority_which_t which, id_t who, int priority) {
    const int saved_errno = errno;
    if (which != PRIO_PROCESS || who != 0 ||
        !is_dispatch_caller(__builtin_extract_return_addr(__builtin_return_address(0)))) {
        errno = saved_errno;
        return native_setpriority(which, who, priority);
    }

    errno = 0;
    const int current_priority = getpriority(PRIO_PROCESS, 0);
    if (errno != 0) {
        errno = saved_errno;
        return native_setpriority(which, who, priority);
    }
    errno = saved_errno;
    if (priority >= current_priority) {
        return native_setpriority(which, who, priority);
    }

    // Serialize the first boost attempt so simultaneously created workers do
    // not each make a doomed request before the first refusal is recorded.
    const int lock_error = pthread_mutex_lock(&priority_lock);
    if (lock_error != 0) {
        return native_setpriority(which, who, priority);
    }
    int result = 0;
    if (!boosts_denied) {
        result = native_setpriority(which, who, priority);
        if (result == -1 && (errno == EACCES || errno == EPERM)) {
            boosts_denied = true;
            result = 0;
            errno = saved_errno;
        }
    }
    const int result_errno = errno;
    pthread_mutex_unlock(&priority_lock);
    errno = result_errno;
    return result;
}
#endif

void codexbar_dispatch_priority_link(void) {}
