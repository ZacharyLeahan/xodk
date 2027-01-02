// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2027 XODK contributors

// Exercise the SDK's mutex methods with queue events controlled by the host.
#include <cassert>
#include <cstdint>
#include <cstdio>

namespace {

using LONG = int32_t;

struct WaitBlock {
    bool event = false;
};

struct WaitQueue {
    bool locked = false;
    WaitBlock *waiter = nullptr;
};

struct Mutex {
    LONG held = 0;
    WaitQueue queue;
};

using __libcpp_mutex_t = Mutex;

Mutex *MutexOf(__libcpp_mutex_t *m)
{
    return m;
}

struct Scheduler {
    Mutex m{};
    bool releaseOwner = false;
    bool inCompetitor = false, afterRetry = false, asTry = false;
    bool fastSuccess = false, fastOwns = false, woken = false;

    void LockQueue(WaitQueue *q)
    {
        if (releaseOwner) {
            // S already failed its initial CAS. Preempt before taking the
            // queue lock so original owner O can now release the mutex.
            releaseOwner = false;
            assert(m.held == 1);
            __libcpp_mutex_unlock(&m);
            assert(m.held == 0);
        }
        // Contending F can never enter this queue lock in the test. When
        // S wins the retry first, model only a competing trylock failure.
        assert(!q->locked && !inCompetitor);
        q->locked = true;
    }

    void UnlockQueue(WaitQueue *q)
    {
        assert(q->locked);
        q->locked = false;
    }

    WaitBlock *Dequeue(WaitQueue *q)
    {
        assert(q->locked);
        auto *w = q->waiter;
        q->waiter = nullptr;
        return w;
    }

    void Enqueue(WaitQueue *q, WaitBlock *w)
    {
        assert(q->locked && q->waiter == nullptr);
        q->waiter = w;
    }

    void KeSetEvent(bool *w, int, bool)
    {
        *w = true;
    }
    static constexpr bool FALSE = false;

    bool WaitFor(WaitBlock *w, void *)
    {
        // S waits. F now unlocks and hands ownership to S through its event.
        assert(fastOwns && m.held == 1 && !m.queue.locked);
        fastOwns = false;
        __libcpp_mutex_unlock(&m);
        assert(w->event && m.held == 1 && m.queue.waiter == nullptr);
        woken = true;
        return true;
    }

    void Compete()
    {
        // F runs while S still owns the queue lock, but fast paths both
        // ignore that lock. Use the extracted SDK routines, no synthetic
        // store to the held bit. Execution is sequential, never a host race.
        assert(m.queue.locked && !inCompetitor);
        inCompetitor = true;
        fastSuccess = asTry ? __libcpp_mutex_trylock(&m) : __libcpp_mutex_lock(&m) == 0;
        fastOwns = fastSuccess;
        inCompetitor = false;
    }

    bool TestRetry(bool tryInstead, bool after)
    {
        afterRetry = after;
        asTry = tryInstead;
        assert(__libcpp_mutex_lock(&m) == 0); // O acquires
        assert(m.held == 1);
        releaseOwner = true;
        assert(__libcpp_mutex_lock(&m) == 0); // S enters slow path
        if (fastOwns)
            return false;
        assert(!releaseOwner && m.held == 1 && !m.queue.locked && !m.queue.waiter);
        assert(fastSuccess == !after && woken == !after);
        __libcpp_mutex_unlock(&m);
        assert(m.held == 0);
        return true;
    }

#include "methods.inc"
};

}  // namespace

int main()
{
    bool lock = Scheduler{}.TestRetry(false, false);
    bool tryLock = Scheduler{}.TestRetry(true, false);
    bool control = Scheduler{}.TestRetry(true, true);
    std::printf("Exclusive ownership: lock %d, try_lock %d, try_lock after retry %d\n", lock, tryLock, control);
    return lock && tryLock && control ? 0 : 1;
}
