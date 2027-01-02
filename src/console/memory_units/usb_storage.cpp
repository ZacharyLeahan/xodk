// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The memory units on the USB host. A memory unit is a USB mass-storage device (interface class 8) that speaks the
// bulk-only transport of the USB Mass Storage Class Bulk-Only Transport specification, revision 1.0: a 31-byte command
// block on the bulk OUT endpoint, the data on bulk IN or OUT, a 13-byte status on bulk IN. As the dashboard's driver
// does, every class-8 interface is taken whatever its subclass, and only READ CAPACITY(10), READ(10) and WRITE(10) are
// sent (no INQUIRY or TEST UNIT READY, which memory units need not answer).
//
// The hub walk (a title's thread) finds and removes units, and the memory unit worker runs the transfers. Both hold the
// USB host's lock while they use a unit's record; the worker lets go of it while it waits for a transfer, and a unit
// that is removed meanwhile has its transfer cancelled first (Disconnect).

#include "console/memory_units/usb_storage.h"

#include "console/memory_units/sector_requests.h"
#include "input/usb/front_port.h"
#include "input/usb/host_lock.h"
#include "input/usb/usb_host.h"
#include "runtime/kernel/kernel.h"

#include <algorithm>
#include <cstring>
#include <mutex>
#include <windows.h>

namespace xodk::console::memory_units {

namespace {

// --- Units

constexpr uint8_t MASS_STORAGE_CLASS = 0x08;
constexpr uint8_t BULK_ONLY_PROTOCOL = 0x50;

// A connected unit: its interface, its bulk endpoints, where it is, and what READ CAPACITY gave.
struct Unit {
    IFACE_T *interface;    // null for a free record
    EP_INFO_T *bulkIn;
    EP_INFO_T *bulkOut;
    uint32_t id;           // MemoryUnit::id
    UnitSize size;         // zeros until READ CAPACITY answered
    int port;              // MemoryUnit::port
    char slot;             // MemoryUnit::slot
    bool written;          // written since it was plugged in or last flushed (FlushUnit)
};

Unit units[MAX_UNITS];          // by unit number
uint32_t lastId = 0;            // the id the last unit got
UnitRemoved unitRemoved = nullptr;

// The transfer that runs, if any, and the event its completion sets.
UTR_T transfer;
bool transferRunning = false;
KEVENT transferDone;

// The unit's controller slot: the hub in a controller has the slots on its ports 2 and 3.
char GetSlot(UDEV_T *device)
{
    UDEV_T *frontDevice = input::usb::GetFrontPortDevice(device);
    if (frontDevice == nullptr || frontDevice == device || input::usb::GetParentDevice(device) != frontDevice)
        return 0;
    return device->port_num == 2 ? 'A' : device->port_num == 3 ? 'B' : 0;
}

// The record for a unit on port and slot: a slot's own, else a free one, the port's own first. Null when all are taken.
Unit *GetFreeUnit(int port, char slot)
{
    size_t first = port > 0 ? static_cast<size_t>(port - 1) * 2 + (slot == 'B' ? 1 : 0) : 0;
    for (size_t step = 0; step < MAX_UNITS; step++) {
        Unit &unit = units[(first + step) % MAX_UNITS];
        if (unit.interface == nullptr)
            return &unit;
    }
    return nullptr;
}

// The library's probe: takes class-8 interfaces with a bulk endpoint each way. Runs in a hub walk, which holds the lock.
int Probe(IFACE_T *interface)
{
    const DESC_IF_T *descriptor = interface->aif->ifd;
    if (descriptor->bInterfaceClass != MASS_STORAGE_CLASS)
        return USBH_ERR_NOT_MATCHED;
    if (descriptor->bInterfaceProtocol != BULK_ONLY_PROTOCOL && descriptor->bInterfaceProtocol != 0)
        return USBH_ERR_NOT_MATCHED;
    EP_INFO_T *bulkIn = usbh_iface_find_ep(interface, 0, EP_ADDR_DIR_IN | EP_ATTR_TT_BULK);
    EP_INFO_T *bulkOut = usbh_iface_find_ep(interface, 0, EP_ADDR_DIR_OUT | EP_ATTR_TT_BULK);
    if (bulkIn == nullptr || bulkOut == nullptr)
        return USBH_ERR_NOT_MATCHED;
    int port = input::usb::GetFrontPort(interface->udev);
    char slot = GetSlot(interface->udev);
    Unit *unit = GetFreeUnit(port, slot);
    if (unit == nullptr)
        return USBH_ERR_MEMORY_OUT;
    *unit = Unit{interface, bulkIn, bulkOut, ++lastId, UnitSize{}, port, slot, false};
    interface->context = unit;
    return USBH_OK;
}

// The library's disconnection, in a hub walk or usb::Stop: cancels the unit's transfer, waits until the library has let
// go of it, and frees the record. The interface is gone when this returns.
void Disconnect(IFACE_T *interface)
{
    constexpr int CANCEL_WAIT_MS = 100;
    auto *unit = static_cast<Unit *>(interface->context);
    for (int endpoint = 0; endpoint < interface->aif->ifd->bNumEndpoints; endpoint++)
        usbh_quit_xfer(interface->udev, &interface->aif->ep[endpoint]);
    if (unit == nullptr)
        return;
    if (transferRunning && transfer.udev == interface->udev) {
        for (int waited = 0; transfer.bIsTransferDone == 0 && waited < CANCEL_WAIT_MS; waited++)
            Sleep(1);
    }
    *unit = Unit{};
    if (unitRemoved != nullptr)
        unitRemoved(static_cast<size_t>(unit - units));
}

UDEV_DRV_T driver = {Probe, Disconnect, nullptr, nullptr};

// The unit with number, when it is the one with id (0: any). The caller holds the lock.
Unit *GetConnectedUnit(size_t number, uint32_t id)
{
    Unit &unit = units[number];
    return unit.interface != nullptr && (id == 0 || unit.id == id) ? &unit : nullptr;
}

// --- Transfers

// How long a command may take in all, its retries included. The kernel holds the file system's lock meanwhile, so a
// unit that does not answer holds up every thread that uses files.
constexpr DWORD REQUEST_TIMEOUT_MS = 5000;
// How long a unit may take to accept a command block. A unit that is busy may, up to the time above, so it is then
// recovered and sent the command again; one that was pulled out does not take the recovery either, and is given up.
constexpr DWORD COMMAND_STAGE_TIMEOUT_MS = 1000;
// How long a data or status stage may stand still before the unit is asked whether it is still there. A unit that was
// pulled out does not always end the transfer with an error.
constexpr DWORD PRESENCE_CHECK_MS = 1000;
// How often a transfer that runs is looked at for an error that leaves it unfinished.
constexpr LONGLONG LOOK_INTERVAL_100NS = 10 * 10000;
// The controller reaches the first 64 MB.
constexpr ULONG_PTR HIGHEST_DMA_ADDRESS = 64 * 1024 * 1024 - 1;
constexpr size_t DATA_BYTES = MAX_COMMAND_SECTORS * SECTOR_BYTES;
constexpr size_t COMMAND_BYTES = PAGE_SIZE;

// A request on a unit: which unit, and when its current command started.
struct Request {
    size_t number;
    uint32_t id;
    DWORD start;
};

// Uncached contiguous memory for the data, then for the command and status blocks.
uint8_t *dataMemory = nullptr;
uint8_t *commandMemory = nullptr;

Request StartRequest(size_t number, uint32_t id)
{
    return Request{number, id, GetTickCount()};
}

bool HasTimeLeft(const Request &request)
{
    return GetTickCount() - request.start < REQUEST_TIMEOUT_MS;
}

// What a stage of a command is given up after.
enum class StageLimit : uint8_t {
    COMMAND,  // COMMAND_STAGE_TIMEOUT_MS: DEVICE_ERROR, for the command to be sent again
    REQUEST,  // the rest of the request's time: TIMED_OUT
};

// usbh_ctrl_xfer counts in 10 ms ticks.
constexpr uint32_t PRESENCE_TIMEOUT_TICKS = 50;
constexpr uint32_t RESET_TIMEOUT_TICKS = 20;

// Whether the unit answers GET_STATUS (USB 2.0, 9.4.5), asked twice: a busy unit may be slow to. Works beside a bulk
// transfer.
bool AnswersStatusRequest(const Request &request)
{
    constexpr int MAX_TRIES = 2;
    constexpr uint8_t DEVICE_TO_HOST = 0x80;
    constexpr uint8_t GET_STATUS_REQUEST = 0;
    constexpr size_t ANSWER_OFFSET = COMMAND_BYTES / 2; // the status block of a command is at the start of commandMemory
    std::lock_guard lock(input::usb::GetHostLock());
    const Unit *unit = GetConnectedUnit(request.number, request.id);
    for (int tries = 0; tries < MAX_TRIES && unit != nullptr; tries++) {
        uint32_t transferred;
        if (usbh_ctrl_xfer(unit->interface->udev, DEVICE_TO_HOST, GET_STATUS_REQUEST, 0, 0, sizeof(uint16_t), commandMemory + ANSWER_OFFSET,
                           &transferred, PRESENCE_TIMEOUT_TICKS) == USBH_OK)
            return true;
    }
    return false;
}

// A transfer's completion, in the library's DPC.
void TransferDone(UTR_T *)
{
    KeSetEvent(&transferDone, 0, FALSE);
}

// Runs one bulk transfer of length bytes through the DMA memory buffer, in or out, and waits for it. A failed transfer
// leaves the endpoint halted: RecoverUnit clears it.
AccessResult RunBulkTransfer(const Request &request, StageLimit limit, bool in, uint8_t *buffer, uint32_t length, uint32_t *transferred)
{
    *transferred = 0;
    DWORD start = GetTickCount();
    {
        std::lock_guard lock(input::usb::GetHostLock());
        Unit *unit = GetConnectedUnit(request.number, request.id);
        if (unit == nullptr)
            return AccessResult::NOT_CONNECTED;
        transfer = UTR_T{};
        transfer.udev = unit->interface->udev;
        transfer.ep = in ? unit->bulkIn : unit->bulkOut;
        transfer.buff = buffer;
        transfer.data_len = length;
        transfer.func = TransferDone;
        KeInitializeEvent(&transferDone, SynchronizationEvent, FALSE);
        if (usbh_bulk_xfer(&transfer) != USBH_OK)
            return AccessResult::DEVICE_ERROR;
        transferRunning = true;
    }
    // An error stops the endpoint's queue, and the parts of the transfer after it are then never done.
    bool timedOut = false;
    bool gone = false;
    DWORD lastCheck = start;
    while (transfer.bIsTransferDone == 0 && transfer.status >= 0 && !timedOut && !gone) {
        LARGE_INTEGER interval;
        interval.QuadPart = -LOOK_INTERVAL_100NS;
        KeWaitForSingleObject(&transferDone, Executive, KernelMode, FALSE, &interval);
        DWORD now = GetTickCount();
        timedOut = !HasTimeLeft(request) || (limit == StageLimit::COMMAND && now - start >= COMMAND_STAGE_TIMEOUT_MS);
        if (limit == StageLimit::REQUEST && now - lastCheck >= PRESENCE_CHECK_MS) {
            gone = !AnswersStatusRequest(request);
            lastCheck = GetTickCount();
        }
    }
    std::lock_guard lock(input::usb::GetHostLock());
    transferRunning = false;
    if (GetConnectedUnit(request.number, request.id) == nullptr)
        return AccessResult::NOT_CONNECTED;
    if (transfer.bIsTransferDone == 0) {
        // Cancelled at the start of the next USB frame, 1 ms.
        constexpr int CANCEL_WAIT_MS = 100;
        usbh_quit_utr(&transfer);
        for (int waited = 0; transfer.bIsTransferDone == 0 && waited < CANCEL_WAIT_MS; waited++)
            Sleep(1);
        if (gone)
            return AccessResult::NOT_CONNECTED;
        return timedOut && limit == StageLimit::REQUEST ? AccessResult::TIMED_OUT : AccessResult::DEVICE_ERROR;
    }
    *transferred = transfer.xfer_len;
    return transfer.status < 0 ? AccessResult::DEVICE_ERROR : AccessResult::SUCCESS;
}

// Clears an endpoint's halt in the unit and drops the library's queue for it, so both start again at data toggle 0.
bool ClearHalt(UDEV_T *device, EP_INFO_T *endpoint)
{
    bool cleared = usbh_clear_halt(device, endpoint->bEndpointAddress) == USBH_OK;
    usbh_quit_xfer(device, endpoint);
    return cleared;
}

// --- Bulk-only commands

constexpr uint32_t COMMAND_SIGNATURE = 0x43425355; // "USBC"
constexpr uint32_t STATUS_SIGNATURE = 0x53425355;  // "USBS"
constexpr uint8_t DIRECTION_IN = 0x80;
constexpr uint8_t PHASE_ERROR = 2;
constexpr uint8_t RESET_REQUEST_TYPE = 0x21;       // class request to the interface
constexpr uint8_t BULK_ONLY_RESET = 0xFF;
// The SCSI commands' operation codes: READ CAPACITY(10), READ(10), WRITE(10), SYNCHRONIZE CACHE(10).
constexpr uint8_t SCSI_READ_CAPACITY = 0x25;
constexpr uint8_t SCSI_READ = 0x28;
constexpr uint8_t SCSI_WRITE = 0x2A;
constexpr uint8_t SCSI_SYNCHRONIZE_CACHE = 0x35;
constexpr uint8_t COMMAND_LENGTH = 10;

struct [[gnu::packed]] CommandBlockWrapper {
    uint32_t signature;
    uint32_t tag;
    uint32_t dataLength;
    uint8_t flags;
    uint8_t lun;
    uint8_t commandLength;
    uint8_t command[16];
};

struct [[gnu::packed]] CommandStatusWrapper {
    uint32_t signature;
    uint32_t tag;
    uint32_t residue;
    uint8_t status;
};

static_assert(sizeof(CommandBlockWrapper) == 31);
static_assert(sizeof(CommandStatusWrapper) == 13);

uint32_t nextTag = 1; // the next command block's tag

// The specification's reset recovery: the class reset, then both endpoints' halts cleared. A unit may refuse the reset
// and still recover by the other two. NOT_CONNECTED when it answers none of them: it was pulled out, and the next hub
// walk removes it.
AccessResult RecoverUnit(const Request &request)
{
    std::lock_guard lock(input::usb::GetHostLock());
    Unit *unit = GetConnectedUnit(request.number, request.id);
    if (unit == nullptr)
        return AccessResult::NOT_CONNECTED;
    UDEV_T *device = unit->interface->udev;
    uint32_t transferred;
    bool wasReset = usbh_ctrl_xfer(device, RESET_REQUEST_TYPE, BULK_ONLY_RESET, 0, unit->interface->if_num, 0, nullptr, &transferred,
                                   RESET_TIMEOUT_TICKS) == USBH_OK;
    bool inCleared = ClearHalt(device, unit->bulkIn);
    if (!wasReset && !inCleared)
        return AccessResult::NOT_CONNECTED;
    return ClearHalt(device, unit->bulkOut) && inCleared ? AccessResult::SUCCESS : AccessResult::DEVICE_ERROR;
}

// Clears the halt a failed data or status stage left, so that the command's status can still be read.
AccessResult ClearStageHalt(const Request &request, bool in)
{
    std::lock_guard lock(input::usb::GetHostLock());
    Unit *unit = GetConnectedUnit(request.number, request.id);
    if (unit == nullptr)
        return AccessResult::NOT_CONNECTED;
    return ClearHalt(unit->interface->udev, in ? unit->bulkIn : unit->bulkOut) ? AccessResult::SUCCESS : AccessResult::DEVICE_ERROR;
}

// Sends the command, moves length bytes of dataMemory in or out, and reads the status. SUCCESS only when the unit took
// the command and all of the data moved. Leaves the unit ready for the next command, or says that it is gone.
AccessResult RunCommand(const Request &request, const uint8_t (&command)[COMMAND_LENGTH], bool dataIn, uint32_t length)
{
    CommandBlockWrapper wrapper{};
    wrapper.signature = COMMAND_SIGNATURE;
    wrapper.tag = nextTag++;
    wrapper.dataLength = length;
    wrapper.flags = dataIn ? DIRECTION_IN : 0;
    wrapper.commandLength = COMMAND_LENGTH;
    std::memcpy(wrapper.command, command, COMMAND_LENGTH);
    std::memcpy(commandMemory, &wrapper, sizeof(wrapper));
    uint32_t transferred = 0;
    uint32_t transferredData = 0;
    AccessResult result = RunBulkTransfer(request, StageLimit::COMMAND, false, commandMemory, sizeof(wrapper), &transferred);
    if (result == AccessResult::SUCCESS && length > 0) {
        result = RunBulkTransfer(request, StageLimit::REQUEST, dataIn, dataMemory, length, &transferredData);
        // A failed data stage still ends with a status, once the halt is cleared.
        if (result == AccessResult::DEVICE_ERROR)
            result = ClearStageHalt(request, dataIn);
    }
    if (result == AccessResult::SUCCESS) {
        result = RunBulkTransfer(request, StageLimit::REQUEST, true, commandMemory, sizeof(CommandStatusWrapper), &transferred);
        // A status endpoint that halted once is read again (the specification's error handling).
        if (result == AccessResult::DEVICE_ERROR) {
            result = ClearStageHalt(request, true);
            if (result == AccessResult::SUCCESS)
                result = RunBulkTransfer(request, StageLimit::REQUEST, true, commandMemory, sizeof(CommandStatusWrapper), &transferred);
        }
    }
    if (result == AccessResult::SUCCESS) {
        CommandStatusWrapper status;
        std::memcpy(&status, commandMemory, sizeof(status));
        bool valid = transferred == sizeof(status) && status.signature == STATUS_SIGNATURE && status.tag == wrapper.tag;
        if (valid && status.status == 0 && status.residue == 0 && transferredData == length)
            return AccessResult::SUCCESS;
        // A status that is valid leaves the unit ready, whatever it says; anything else needs the reset.
        if (valid && status.status != PHASE_ERROR)
            return AccessResult::DEVICE_ERROR;
        result = AccessResult::DEVICE_ERROR;
    }
    if (result == AccessResult::NOT_CONNECTED)
        return result;
    return RecoverUnit(request) == AccessResult::NOT_CONNECTED ? AccessResult::NOT_CONNECTED : result;
}

// Runs the command until it succeeds: a unit may refuse the first one after it was plugged in or reset.
AccessResult RetryCommand(const Request &request, const uint8_t (&command)[COMMAND_LENGTH], bool dataIn, uint32_t length)
{
    constexpr int MAX_TRIES = 3;
    AccessResult result = AccessResult::DEVICE_ERROR;
    for (int tries = 0; tries < MAX_TRIES && result == AccessResult::DEVICE_ERROR && HasTimeLeft(request); tries++)
        result = RunCommand(request, command, dataIn, length);
    return result;
}

uint32_t ReadBigEndian(const uint8_t *bytes)
{
    return (uint32_t{bytes[0]} << 24) | (uint32_t{bytes[1]} << 16) | (uint32_t{bytes[2]} << 8) | bytes[3];
}

// READ CAPACITY(10): the unit's size, kept when it has 512-byte sectors.
AccessResult SendReadCapacity(const Request &request, UnitSize *size)
{
    constexpr uint32_t ANSWER_BYTES = 8;
    const uint8_t command[COMMAND_LENGTH] = {SCSI_READ_CAPACITY};
    AccessResult result = RetryCommand(request, command, true, ANSWER_BYTES);
    if (result != AccessResult::SUCCESS)
        return result;
    uint8_t answer[ANSWER_BYTES];
    std::memcpy(answer, dataMemory, ANSWER_BYTES);
    uint32_t lastSector = ReadBigEndian(answer);
    uint32_t eraseSectors;
    if (!ReadBlockLength(ReadBigEndian(answer + 4), &eraseSectors) || lastSector == UINT32_MAX)
        return AccessResult::DEVICE_ERROR;
    *size = UnitSize{lastSector + 1, eraseSectors};
    std::lock_guard lock(input::usb::GetHostLock());
    Unit *unit = GetConnectedUnit(request.number, request.id);
    if (unit == nullptr)
        return AccessResult::NOT_CONNECTED;
    unit->size = *size;
    return AccessResult::SUCCESS;
}

// READ(10) or WRITE(10) of count sectors (at most MAX_COMMAND_SECTORS) from first, through dataMemory.
AccessResult TransferSectors(const Request &request, bool read, uint32_t first, uint32_t count)
{
    const uint8_t command[COMMAND_LENGTH] = {read ? SCSI_READ : SCSI_WRITE, 0,
                                             static_cast<uint8_t>(first >> 24), static_cast<uint8_t>(first >> 16),
                                             static_cast<uint8_t>(first >> 8), static_cast<uint8_t>(first),
                                             0, static_cast<uint8_t>(count >> 8), static_cast<uint8_t>(count), 0};
    return RetryCommand(request, command, read, count * SECTOR_BYTES);
}

// Fills in the request's unit id and its size, asking the unit for the size a few times: it may need a moment after it
// was plugged in.
AccessResult StartUnitRequest(size_t number, uint32_t id, Request *request, UnitSize *size)
{
    constexpr int MAX_CAPACITY_TRIES = 5;
    constexpr DWORD CAPACITY_RETRY_MS = 100;
    *request = StartRequest(number, id);
    *size = UnitSize{};
    {
        std::lock_guard lock(input::usb::GetHostLock());
        Unit *unit = GetConnectedUnit(number, id);
        if (unit == nullptr)
            return AccessResult::NOT_CONNECTED;
        request->id = unit->id;
        *size = unit->size;
    }
    if (size->sectorCount != 0)
        return AccessResult::SUCCESS;
    AccessResult result = AccessResult::DEVICE_ERROR;
    for (int tries = 0; tries < MAX_CAPACITY_TRIES && result == AccessResult::DEVICE_ERROR && HasTimeLeft(*request); tries++) {
        if (tries > 0)
            Sleep(CAPACITY_RETRY_MS);
        result = SendReadCapacity(*request, size);
    }
    return result;
}

bool IsInside(uint32_t firstSector, uint32_t sectorCount, uint32_t unitSectors)
{
    return firstSector <= unitSectors && sectorCount <= unitSectors - firstSector;
}

}  // namespace

// --- For the other files

void RegisterStorageDriver(UnitRemoved removed)
{
    std::lock_guard lock(input::usb::GetHostLock());
    unitRemoved = removed;
    // The library keeps one entry a driver, and usb::Stop clears them all.
    usbh_register_driver(&driver);
}

bool AllocateTransferMemory()
{
    if (dataMemory != nullptr)
        return true;
    dataMemory = static_cast<uint8_t *>(MmAllocateContiguousMemoryEx(DATA_BYTES + COMMAND_BYTES, 0, HIGHEST_DMA_ADDRESS, PAGE_SIZE,
                                                                   PAGE_READWRITE | PAGE_NOCACHE));
    if (dataMemory == nullptr)
        return false;
    commandMemory = dataMemory + DATA_BYTES;
    return true;
}

bool GetUnit(size_t number, MemoryUnit *unit)
{
    std::lock_guard lock(input::usb::GetHostLock());
    const Unit *connected = GetConnectedUnit(number, 0);
    if (connected == nullptr)
        return false;
    const DESC_DEV_T &descriptor = connected->interface->udev->descriptor;
    *unit = MemoryUnit{connected->id, connected->port, connected->slot, 0, connected->size.sectorCount, descriptor.idVendor, descriptor.idProduct};
    return true;
}

bool FindUnitNumber(uint32_t id, size_t *number)
{
    std::lock_guard lock(input::usb::GetHostLock());
    for (size_t index = 0; index < MAX_UNITS; index++) {
        if (id != 0 && GetConnectedUnit(index, id) != nullptr) {
            *number = index;
            return true;
        }
    }
    return false;
}

AccessResult PrepareUnit(size_t number, uint32_t id, UnitSize *size)
{
    Request request;
    return StartUnitRequest(number, id, &request, size);
}

AccessResult ReadUnitSectors(size_t number, uint32_t id, uint32_t firstSector, uint32_t sectorCount, void *buffer)
{
    Request request;
    UnitSize size;
    AccessResult result = StartUnitRequest(number, id, &request, &size);
    if (result != AccessResult::SUCCESS)
        return result;
    if (!IsInside(firstSector, sectorCount, size.sectorCount))
        return AccessResult::OUT_OF_RANGE;
    auto *destination = static_cast<uint8_t *>(buffer);
    while (sectorCount > 0) {
        uint32_t count = std::min(sectorCount, MAX_COMMAND_SECTORS);
        result = TransferSectors(request, true, firstSector, count);
        if (result != AccessResult::SUCCESS)
            return result;
        std::memcpy(destination, dataMemory, count * SECTOR_BYTES);
        firstSector += count;
        sectorCount -= count;
        destination += count * SECTOR_BYTES;
        // The time limit is for a unit that stopped answering, not for a long request that moves.
        request.start = GetTickCount();
    }
    return AccessResult::SUCCESS;
}

AccessResult WriteUnitSectors(size_t number, uint32_t id, uint32_t firstSector, uint32_t sectorCount, const void *buffer)
{
    Request request;
    UnitSize size;
    AccessResult result = StartUnitRequest(number, id, &request, &size);
    if (result != AccessResult::SUCCESS)
        return result;
    if (!IsInside(firstSector, sectorCount, size.sectorCount))
        return AccessResult::OUT_OF_RANGE;
    {
        std::lock_guard lock(input::usb::GetHostLock());
        Unit *unit = GetConnectedUnit(number, request.id);
        if (unit == nullptr)
            return AccessResult::NOT_CONNECTED;
        unit->written = true;
    }
    const auto *source = static_cast<const uint8_t *>(buffer);
    while (sectorCount > 0) {
        WriteCommand command = NextWriteCommand(firstSector, sectorCount, size.sectorCount, size.eraseSectors);
        if (command.NeedsRead()) {
            result = TransferSectors(request, true, command.commandFirst, command.commandSectors);
            if (result != AccessResult::SUCCESS)
                return result;
        }
        std::memcpy(dataMemory + command.dataOffset * SECTOR_BYTES, source, command.dataSectors * SECTOR_BYTES);
        result = TransferSectors(request, false, command.commandFirst, command.commandSectors);
        if (result != AccessResult::SUCCESS)
            return result;
        firstSector += command.dataSectors;
        sectorCount -= command.dataSectors;
        source += command.dataSectors * SECTOR_BYTES;
        request.start = GetTickCount();
    }
    return AccessResult::SUCCESS;
}

AccessResult FlushUnit(size_t number, uint32_t id)
{
    Request request = StartRequest(number, id);
    {
        std::lock_guard lock(input::usb::GetHostLock());
        Unit *unit = GetConnectedUnit(number, id);
        if (unit == nullptr)
            return AccessResult::NOT_CONNECTED;
        if (!unit->written)
            return AccessResult::SUCCESS;
        unit->written = false;
        request.id = unit->id;
    }
    // No block address and no count: the whole unit. Sent once, because a refusal is an answer too.
    const uint8_t command[COMMAND_LENGTH] = {SCSI_SYNCHRONIZE_CACHE};
    AccessResult result = RunCommand(request, command, false, 0);
    return result == AccessResult::DEVICE_ERROR ? AccessResult::SUCCESS : result;
}

}  // namespace xodk::console::memory_units
