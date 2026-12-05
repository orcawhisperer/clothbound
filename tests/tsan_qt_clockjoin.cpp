#if defined(__linux__)
#include <features.h>
#endif

#if defined(__linux__) && defined(__GLIBC__)
#if defined(CLOTHBOUND_TSAN_ACTIVE) || defined(__SANITIZE_THREAD__)
#define CLOTHBOUND_CLOCKJOIN_SHIM 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define CLOTHBOUND_CLOCKJOIN_SHIM 1
#endif
#endif
#endif

#ifdef CLOTHBOUND_CLOCKJOIN_SHIM
#include <errno.h>
#include <pthread.h>
#include <time.h>

// Qt 6.12's QThread::wait() joins threads via glibc's pthread_clockjoin_np(),
// which GCC and Clang's libtsan do not yet intercept (only pthread_join,
// pthread_timedjoin_np, pthread_tryjoin_np, and pthread_detach are intercepted).
// Bridging pthread_clockjoin_np() into the intercepted join primitives lets
// TSan track thread teardown and QThread::wait() happens-before edges across
// all test binaries with zero TSan suppressions.
extern "C" __attribute__((visibility("default"), used)) int pthread_clockjoin_np(pthread_t thread, void **retval,
                                                                                 clockid_t clockid,
                                                                                 const struct timespec *abstime) {
    if (!abstime)
        return pthread_join(thread, retval);
    if (abstime->tv_nsec < 0 || abstime->tv_nsec >= 1000000000L)
        return EINVAL;
    if (clockid == CLOCK_REALTIME)
        return pthread_timedjoin_np(thread, retval, abstime);

    struct timespec nowClk {};
    if (clock_gettime(clockid, &nowClk) != 0)
        return EINVAL;

    long long diffSec = static_cast<long long>(abstime->tv_sec) - static_cast<long long>(nowClk.tv_sec);
    long long diffNsec = static_cast<long long>(abstime->tv_nsec) - static_cast<long long>(nowClk.tv_nsec);
    if (diffNsec < 0) {
        --diffSec;
        diffNsec += 1000000000LL;
    }
    if (diffSec < 0 || (diffSec == 0 && diffNsec == 0)) {
        const int rc = pthread_tryjoin_np(thread, retval);
        return rc == EBUSY ? ETIMEDOUT : rc;
    }
    if (diffSec > 3600)
        return pthread_join(thread, retval);

    struct timespec nowRt {};
    if (clock_gettime(CLOCK_REALTIME, &nowRt) != 0)
        return pthread_join(thread, retval);

    struct timespec rtDeadline {};
    rtDeadline.tv_sec = static_cast<time_t>(static_cast<long long>(nowRt.tv_sec) + diffSec);
    long long totalNsec = static_cast<long long>(nowRt.tv_nsec) + diffNsec;
    if (totalNsec >= 1000000000LL) {
        ++rtDeadline.tv_sec;
        totalNsec -= 1000000000LL;
    }
    rtDeadline.tv_nsec = static_cast<long>(totalNsec);
    return pthread_timedjoin_np(thread, retval, &rtDeadline);
}
#endif
