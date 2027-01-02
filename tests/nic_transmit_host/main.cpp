// SPDX-License-Identifier: MIT
// Copyright (c) 2027 Zach Leahan
// Deterministic single CPU scheduling model. No device access.
#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#ifdef NDEBUG
#error "This host test needs assertions."
#endif

namespace
{
using std::size_t;
using KIRQL = int;
using LONG = int;
constexpr int TRUE = 1, FALSE = 0, IO_NETWORK_INCREMENT = 0, MAX_BUFFERS_PER_PACKET = 4;
constexpr int REGISTER_TRANSFER_CONTROL = 0, TRANSFER_KICK = 1;
constexpr uint16_t TRANSMIT_VALID = 0x8000, TRANSMIT_LAST_PACKET = 1;
constexpr size_t transmitRingSize = 5;
struct TransmitBuffer {
    void *address;
    size_t length;
    void (*callback)(void *);
    void *context;
};
using TransmitRecord = TransmitBuffer;
struct Descriptor {
    uint32_t physicalAddress;
    uint16_t length, flags;
};
Descriptor transmitRing[transmitRingSize];

void OtherSender();
struct Records {
    TransmitRecord slots[transmitRingSize];
    TransmitRecord &operator[](size_t slot)
    {
        // The first record access in submission follows the producer's tail claim.
        OtherSender();
        return slots[slot];
    }
} transmitRecords;
std::atomic<size_t> transmitTail;
size_t transmitHead;
bool running = true, sharedWithDebugger = false;
int transmitFree, level, callbacks, control, shared;
bool deferred, interrupt, competing;
struct EarlyRelease {
};
void HandleTransmitted();

// Completion immediately after publication of the pending count, or at IRQL restore.
struct Pending {
    size_t value;
    operator size_t() const
    {
        return value;
    }
    void operator--(int)
    {
        --value;
    }
    void operator+=(size_t count)
    {
        value += count;
        if (interrupt) {
            interrupt = false;
            if (level == 0)
                HandleTransmitted();
            else
                deferred = true;
        }
    }
} transmitPending;

[[maybe_unused]] KIRQL KeRaiseIrqlToDpcLevel()
{
    assert(level == 0);
    level = 2;
    return 0;
}
[[maybe_unused]] void KfLowerIrql(KIRQL previous)
{
    assert(level == 2 && previous == 0);
    level = previous;
    if (deferred) {
        deferred = false;
        HandleTransmitted();
    }
}
void KeReleaseSemaphore(int *out, int, int count, int)
{
    *out += count;
}
alignas(4096) static unsigned char pages[5][4096];
bool pinned[5];
// The NIC has finished only the descriptor identified by permit. Stop a failing
// schedule at the first premature unlock, before reading a stale record.
int permit = -1;
void MmLockUnlockBufferPages(void *address, size_t length, int unlock)
{
    if (unlock && permit < 0)
        throw EarlyRelease{};
    int id = 0;
    while (id < 5 && pages[id] != address)
        ++id;
    assert(id < 5 && length == 64 && pinned[id] == bool(unlock));
    if (unlock)
        assert(permit == id);
    else
        assert(level == 0);
    pinned[id] = !unlock;
}
uint32_t MmGetPhysicalAddress(void *address)
{
    for (unsigned i = 0; i < 5; ++i)
        if (address == pages[i])
            return 4096 * (1 + i);
    std::abort();
}
int &Register(int)
{
    return control;
}
void SubmitSharedTransmit(const TransmitBuffer *, size_t)
{
    ++shared;
}
#include "methods.inc"

TransmitBuffer buffers[5];
size_t offset, second;

void OtherSender()
{
    if (!competing || level != 0)
        return;
    competing = false;
    SubmitTransmitBuffers(buffers + offset, second);
    // A delayed completion interrupt for earlier work arrives now.
    HandleTransmitted();
}

void Completed(void *address)
{
    assert(permit == callbacks && permit < 5 && address == pages[permit] && !pinned[permit]);
    ++callbacks;
}

// Return false only for premature release. Other invariant failures abort.
bool Exercise(size_t start, size_t a, size_t b, bool inject)
{
    for (int i = 0; i < 5; i++) {
        pinned[i] = false;
        transmitRing[i] = {};
        transmitRecords.slots[i] = {};
        buffers[i] = {pages[i], 64, Completed, pages[i]};
    }
    transmitFree = callbacks = control = level = 0;
    transmitPending.value = 0;
    transmitHead = transmitTail = start;
    deferred = false;
    permit = -1;
    offset = a;
    second = b;
    interrupt = inject;
    competing = b != 0;
    try {
        SubmitTransmitBuffers(buffers, a);
        OtherSender(); // A masked sender can run once the first submission returns.
        assert(!competing && !deferred && !interrupt && level == 0 && control == TRANSFER_KICK);
        assert(transmitFree == 0 && callbacks == 0 && transmitPending == a + b);
        for (size_t i = 0; i < a + b; i++) {
            auto &slot = transmitRing[(start + i) % 5];
            bool last = (i + 1 == a || i + 1 == a + b);
            assert(slot.flags == (TRANSMIT_VALID | (last ? TRANSMIT_LAST_PACKET : 0)));
            assert(slot.length == 63 && pinned[i] && slot.physicalAddress == 4096 * (1 + i));
            slot.flags = 0;
            permit = int(i);
            HandleTransmitted();
            assert(callbacks == int(i + 1) && transmitFree == callbacks);
            permit = -1;
        }
        HandleTransmitted();
        assert(transmitPending == 0 && transmitHead == transmitTail && transmitHead == (start + a + b) % 5);
        return true;
    } catch (EarlyRelease &) {
        return false;
    }
}
} // namespace

int main()
{
    // One to four reserved descriptors per packet, allowing both packets to fit.
    // Vary the starting slot to cross the end of the ring for either packet.
    int single = 0, pair = 0;
    for (size_t i = 0; i < 5; ++i) {
        for (size_t a = 1; a <= 4; ++a) {
            assert(Exercise(i, a, 0, false));
            single += !Exercise(i, a, 0, true);
            for (size_t b = 1; a + b <= 5; ++b)
                pair += !Exercise(i, a, b, false);
        }
    }
    sharedWithDebugger = true;
    SubmitTransmitBuffers(buffers, 1);
    assert(shared == 1 && level == 0);
    std::printf("early release: pending %d/20, second sender %d/50, controls 20/20, shared dispatch 1/1\n", single,
                pair);
    return single || pair;
}
