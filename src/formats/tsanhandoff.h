#pragma once

#include <QMetaObject>
#include <QObject>
#include <QRunnable>
#include <QThreadPool>
#include <type_traits>
#include <utility>

#if defined(__SANITIZE_THREAD__) || defined(CLOTHBOUND_TSAN_ACTIVE)
#include <atomic>
#include <optional>
#include <sanitizer/tsan_interface.h>
#define CLOTHBOUND_TSAN_RELEASE(ptr) __tsan_release(ptr)
#define CLOTHBOUND_TSAN_ACQUIRE(ptr) __tsan_acquire(ptr)
#else
#define CLOTHBOUND_TSAN_RELEASE(ptr) ((void)(ptr))
#define CLOTHBOUND_TSAN_ACQUIRE(ptr) ((void)(ptr))
#endif

namespace Clothbound {

// Starts a callable on a QThreadPool while annotating the enqueue->dequeue
// happens-before edge for ThreadSanitizer when system libQt6Core is uninstrumented.
// Compiles to zero overhead in non-TSan builds and never suppresses real races
// inside `fn`.
template <typename Fn>
inline void startPoolTask(QThreadPool *pool, Fn &&fn, int priority = 0) {
    struct Task final : public QRunnable {
        std::decay_t<Fn> fn;
        explicit Task(Fn &&f) : fn(std::forward<Fn>(f)) { setAutoDelete(true); }
        void run() override {
            CLOTHBOUND_TSAN_ACQUIRE(static_cast<QRunnable *>(this));
            fn();
        }
    };
    auto *task = new Task(std::forward<Fn>(fn));
    CLOTHBOUND_TSAN_RELEASE(static_cast<QRunnable *>(task));
    pool->start(task, priority);
}

inline void startPoolRunnable(QThreadPool *pool, QRunnable *runnable, int priority = 0) {
    CLOTHBOUND_TSAN_RELEASE(runnable);
    pool->start(runnable, priority);
}

inline void acquirePoolRunnable(QRunnable *runnable) { CLOTHBOUND_TSAN_ACQUIRE(runnable); }

// Invokes a callable on `target`'s thread via Qt::QueuedConnection while
// annotating the postEvent->deliver/destroy happens-before edge for
// ThreadSanitizer when system libQt6Core is uninstrumented.
// Compiles directly to QMetaObject::invokeMethod in non-TSan builds (zero
// overhead) and never suppresses real races inside `fn`.
template <typename Fn, std::enable_if_t<!std::is_member_function_pointer_v<std::decay_t<Fn>>, int> = 0>
inline bool invokeQueued(QObject *target, Fn &&fn) {
    if (!target)
        return false;
#if defined(__SANITIZE_THREAD__) || defined(CLOTHBOUND_TSAN_ACTIVE)
    struct TSanQueuedCallable final {
        std::decay_t<Fn> fn;

        explicit TSanQueuedCallable(Fn &&f) : fn(std::forward<Fn>(f)) {}
        TSanQueuedCallable(TSanQueuedCallable &&other) noexcept(
            std::is_nothrow_move_constructible_v<std::decay_t<Fn>>)
            : fn(std::move(other.fn)) {
            std::atomic_signal_fence(std::memory_order_release);
            CLOTHBOUND_TSAN_RELEASE(this);
        }
        TSanQueuedCallable(const TSanQueuedCallable &) = delete;
        TSanQueuedCallable &operator=(const TSanQueuedCallable &) = delete;
        TSanQueuedCallable &operator=(TSanQueuedCallable &&) = delete;
        ~TSanQueuedCallable() {
            CLOTHBOUND_TSAN_ACQUIRE(this);
            std::atomic_signal_fence(std::memory_order_acquire);
        }
        void operator()() {
            CLOTHBOUND_TSAN_ACQUIRE(this);
            std::atomic_signal_fence(std::memory_order_acquire);
            fn();
        }
    };
    TSanQueuedCallable wrapped(std::forward<Fn>(fn));
    return QMetaObject::invokeMethod(target, std::move(wrapped), Qt::QueuedConnection);
#else
    return QMetaObject::invokeMethod(target, std::forward<Fn>(fn), Qt::QueuedConnection);
#endif
}

template <typename Obj, typename Base, typename Ret,
          std::enable_if_t<std::is_base_of_v<QObject, Obj> && std::is_base_of_v<Base, Obj>, int> = 0>
inline bool invokeQueued(Obj *target, Ret (Base::*method)()) {
    if (!target)
        return false;
#if defined(__SANITIZE_THREAD__) || defined(CLOTHBOUND_TSAN_ACTIVE)
    return invokeQueued(static_cast<QObject *>(target), [target, method] { (target->*method)(); });
#else
    return QMetaObject::invokeMethod(target, method, Qt::QueuedConnection);
#endif
}

// Blocking cross-thread counterpart to invokeQueued() for Qt::BlockingQueuedConnection,
// annotating both caller->callee and callee->caller happens-before edges under TSan.
template <typename Fn, std::enable_if_t<!std::is_member_function_pointer_v<std::decay_t<Fn>>, int> = 0>
inline bool invokeBlockingQueued(QObject *target, Fn &&fn) {
    if (!target)
        return false;
#if defined(__SANITIZE_THREAD__) || defined(CLOTHBOUND_TSAN_ACTIVE)
    int doneToken = 0;
    struct TSanBlockingCallable final {
        std::optional<std::decay_t<Fn>> fn;
        void *doneToken;
        bool published = false;

        TSanBlockingCallable(Fn &&f, void *token) : fn(std::in_place, std::forward<Fn>(f)), doneToken(token) {}
        TSanBlockingCallable(TSanBlockingCallable &&other) noexcept(
            std::is_nothrow_move_constructible_v<std::decay_t<Fn>>)
            : fn(std::move(other.fn)), doneToken(other.doneToken), published(true) {
            std::atomic_signal_fence(std::memory_order_release);
            CLOTHBOUND_TSAN_RELEASE(this);
        }
        TSanBlockingCallable(const TSanBlockingCallable &) = delete;
        TSanBlockingCallable &operator=(const TSanBlockingCallable &) = delete;
        TSanBlockingCallable &operator=(TSanBlockingCallable &&) = delete;
        ~TSanBlockingCallable() {
            CLOTHBOUND_TSAN_ACQUIRE(this);
            std::atomic_signal_fence(std::memory_order_acquire);
            fn.reset();
            if (published) {
                std::atomic_signal_fence(std::memory_order_release);
                CLOTHBOUND_TSAN_RELEASE(doneToken);
            }
        }
        void operator()() {
            CLOTHBOUND_TSAN_ACQUIRE(this);
            std::atomic_signal_fence(std::memory_order_acquire);
            if (fn)
                (*fn)();
        }
    };
    TSanBlockingCallable wrapped(std::forward<Fn>(fn), &doneToken);
    const bool ok = QMetaObject::invokeMethod(target, std::move(wrapped), Qt::BlockingQueuedConnection);
    if (ok) {
        CLOTHBOUND_TSAN_ACQUIRE(&doneToken);
        std::atomic_signal_fence(std::memory_order_acquire);
    }
    return ok;
#else
    return QMetaObject::invokeMethod(target, std::forward<Fn>(fn), Qt::BlockingQueuedConnection);
#endif
}

template <typename Obj, typename Base, typename Ret,
          std::enable_if_t<std::is_base_of_v<QObject, Obj> && std::is_base_of_v<Base, Obj>, int> = 0>
inline bool invokeBlockingQueued(Obj *target, Ret (Base::*method)()) {
    if (!target)
        return false;
#if defined(__SANITIZE_THREAD__) || defined(CLOTHBOUND_TSAN_ACTIVE)
    return invokeBlockingQueued(static_cast<QObject *>(target), [target, method] { (target->*method)(); });
#else
    return QMetaObject::invokeMethod(target, method, Qt::BlockingQueuedConnection);
#endif
}

}  // namespace Clothbound
