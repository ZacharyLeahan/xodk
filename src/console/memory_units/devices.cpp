// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The memory units' kernel devices and the worker that serves them. A device takes reads, writes and flushes, and gives
// its geometry and size (IOCTL_DISK_GET_DRIVE_GEOMETRY, IOCTL_DISK_GET_PARTITION_INFO); opening a path on it reaches
// the kernel's file system, never this driver.
//
// The worker makes no file calls, directly or through logging: the file system holds its lock while it waits for the
// worker.

#include "console/memory_units/devices.h"

#include "console/memory_units/sector_requests.h"
#include "console/memory_units/usb_storage.h"
#include "runtime/kernel/kernel.h"

#include <thread>
#include <windows.h>
#include <xodk/runtime/threads.hpp>

namespace xodk::console::memory_units {

namespace {

// The worker's waiting work, in order of arrival: the kernel's requests by the list entry in each, the API's by theirs.
// Changed at DISPATCH_LEVEL, where the kernel may call the driver.
LIST_ENTRY kernelRequests;
LIST_ENTRY directRequests;
KEVENT workWaiting;

PDEVICE_OBJECT devices[MAX_UNITS];
volatile bool closed[MAX_UNITS]; // IsDeviceClosed

// Appends entry to list and wakes the worker.
void QueueWork(LIST_ENTRY *list, LIST_ENTRY *entry)
{
    KIRQL previous = KeRaiseIrqlToDpcLevel();
    InsertTailList(list, entry);
    KfLowerIrql(previous);
    KeSetEvent(&workWaiting, 0, FALSE);
}

// Takes the oldest entry of list; null when it is empty.
LIST_ENTRY *TakeWork(LIST_ENTRY *list)
{
    KIRQL previous = KeRaiseIrqlToDpcLevel();
    LIST_ENTRY *entry = nullptr;
    if (list->Flink != list) {
        entry = list->Flink;
        RemoveEntryList(entry);
    }
    KfLowerIrql(previous);
    return entry;
}

// --- The kernel's requests

struct DeviceExtension {
    size_t number;
};

size_t GetNumber(PDEVICE_OBJECT device)
{
    return static_cast<DeviceExtension *>(device->DeviceExtension)->number;
}

PIO_STACK_LOCATION GetStackLocation(PIRP request)
{
    return request->Tail.Overlay.CurrentStackLocation;
}

NTSTATUS StatusOf(AccessResult result)
{
    switch (result) {
    case AccessResult::SUCCESS:
        return STATUS_SUCCESS;
    case AccessResult::NOT_CONNECTED:
        return STATUS_DEVICE_NOT_CONNECTED;
    case AccessResult::OUT_OF_RANGE:
        return STATUS_INVALID_PARAMETER;
    case AccessResult::TIMED_OUT:
        return STATUS_IO_TIMEOUT;
    case AccessResult::OUT_OF_MEMORY:
        return STATUS_INSUFFICIENT_RESOURCES;
    default:
        return STATUS_IO_DEVICE_ERROR;
    }
}

// Ends request with status and, when it succeeded, the bytes it moved.
NTSTATUS CompleteRequest(PIRP request, NTSTATUS status, ULONG_PTR bytes)
{
    request->IoStatus.Status = status;
    request->IoStatus.Information = NT_SUCCESS(status) ? bytes : 0;
    IofCompleteRequest(request, IO_NO_INCREMENT);
    return status;
}

// Every request the worker carries out: queued here, at any level up to DISPATCH_LEVEL.
NTSTATUS NTAPI QueueRequest(PDEVICE_OBJECT, PIRP request)
{
    GetStackLocation(request)->Control |= SL_PENDING_RETURNED;
    QueueWork(&kernelRequests, &request->Tail.Overlay.ListEntry);
    return STATUS_PENDING;
}

// Writes go to the unit before they are reported done. What the unit itself still caches is flushed when it is unmounted.
NTSTATUS NTAPI FlushDevice(PDEVICE_OBJECT, PIRP request)
{
    return CompleteRequest(request, STATUS_SUCCESS, 0);
}

NTSTATUS NTAPI ControlDevice(PDEVICE_OBJECT device, PIRP request)
{
    const auto &control = GetStackLocation(request)->Parameters.DeviceIoControl;
    ULONG answerBytes = 0;
    if (control.IoControlCode == IOCTL_DISK_GET_DRIVE_GEOMETRY)
        answerBytes = sizeof(DISK_GEOMETRY);
    else if (control.IoControlCode == IOCTL_DISK_GET_PARTITION_INFO)
        answerBytes = sizeof(PARTITION_INFORMATION);
    else
        return IoInvalidDeviceRequest(device, request);
    if (control.OutputBufferLength < answerBytes)
        return CompleteRequest(request, STATUS_BUFFER_TOO_SMALL, 0);
    return QueueRequest(device, request);
}

DRIVER_OBJECT driverObject = {
    nullptr,
    nullptr,
    nullptr,
    {
        IoInvalidDeviceRequest,  // create
        IoInvalidDeviceRequest,  // close
        QueueRequest,            // read
        QueueRequest,            // write
        IoInvalidDeviceRequest,  // query information
        IoInvalidDeviceRequest,  // set information
        FlushDevice,             // flush buffers
        IoInvalidDeviceRequest,  // query volume information
        IoInvalidDeviceRequest,  // directory control
        IoInvalidDeviceRequest,  // file system control
        ControlDevice,           // device control
        IoInvalidDeviceRequest,  // internal device control
        IoInvalidDeviceRequest,  // shutdown
        IoInvalidDeviceRequest,  // cleanup
    },
};

// The unit's shape: the file system uses the sector size, the rest is for whoever asks.
void AnswerControl(PIRP request, ULONG code, const UnitSize &size)
{
    uint32_t eraseBytes = size.eraseSectors * SECTOR_BYTES;
    uint64_t volumeBytes = GetVolumeBytes(size.sectorCount);
    if (code == IOCTL_DISK_GET_DRIVE_GEOMETRY) {
        DISK_GEOMETRY geometry{};
        geometry.Cylinders.QuadPart = static_cast<LONGLONG>(volumeBytes / eraseBytes);
        geometry.MediaType = FixedMedia;
        geometry.TracksPerCylinder = 1;
        geometry.SectorsPerTrack = eraseBytes / FILE_SYSTEM_SECTOR_BYTES;
        geometry.BytesPerSector = FILE_SYSTEM_SECTOR_BYTES;
        *static_cast<DISK_GEOMETRY *>(request->UserBuffer) = geometry;
        CompleteRequest(request, STATUS_SUCCESS, sizeof(geometry));
        return;
    }
    PARTITION_INFORMATION partition{};
    partition.PartitionLength.QuadPart = static_cast<LONGLONG>(volumeBytes);
    partition.RecognizedPartition = TRUE;
    *static_cast<PARTITION_INFORMATION *>(request->UserBuffer) = partition;
    CompleteRequest(request, STATUS_SUCCESS, sizeof(partition));
}

void ServeKernelRequest(PIRP request)
{
    PIO_STACK_LOCATION location = GetStackLocation(request);
    size_t number = GetNumber(location->DeviceObject);
    UnitSize size{};
    AccessResult result = closed[number] ? AccessResult::NOT_CONNECTED : PrepareUnit(number, 0, &size);
    if (result != AccessResult::SUCCESS) {
        CompleteRequest(request, StatusOf(result), 0);
        return;
    }
    if (location->MajorFunction == IRP_MJ_DEVICE_CONTROL) {
        AnswerControl(request, location->Parameters.DeviceIoControl.IoControlCode, size);
        return;
    }
    // Reads and writes have the same parameters.
    ULONG length = location->Parameters.Read.Length;
    LONGLONG offset = location->Parameters.Read.ByteOffset.QuadPart;
    if (!IsValidTransfer(offset, length, GetVolumeBytes(size.sectorCount))) {
        CompleteRequest(request, STATUS_INVALID_PARAMETER, 0);
        return;
    }
    bool fromCache = (location->Flags & SL_CACHE_REQUEST) != 0;
    uint8_t *buffer = nullptr;
    if (fromCache)
        buffer = static_cast<uint8_t *>(location->Parameters.Read.CacheBuffer);
    else if (request->UserBuffer != nullptr)
        buffer = static_cast<uint8_t *>(request->UserBuffer) + location->Parameters.Read.BufferOffset;
    if (buffer == nullptr) {
        CompleteRequest(request, STATUS_INVALID_PARAMETER, 0);
        return;
    }
    auto firstSector = static_cast<uint32_t>(offset / SECTOR_BYTES);
    if (location->MajorFunction == IRP_MJ_WRITE) {
        result = WriteUnitSectors(number, 0, firstSector, length / SECTOR_BYTES, buffer);
    } else if (fromCache && length > 0) {
        // The cache's pages are write-protected; the disk's DMA does not mind, a copy does.
        ULONG protection = MmQueryAddressProtect(buffer);
        MmSetAddressProtect(buffer, length, PAGE_READWRITE);
        result = ReadUnitSectors(number, 0, firstSector, length / SECTOR_BYTES, buffer);
        MmSetAddressProtect(buffer, length, protection);
    } else {
        result = ReadUnitSectors(number, 0, firstSector, length / SECTOR_BYTES, buffer);
    }
    CompleteRequest(request, StatusOf(result), length);
}

// --- The API's requests

enum class DirectOperation : uint8_t {
    CAPACITY,
    READ,
    WRITE,
    FLUSH,
};

// On the stack of the thread that waits for it.
struct DirectRequest {
    LIST_ENTRY entry;
    DirectOperation operation;
    size_t number;
    uint32_t id;
    uint32_t firstSector;
    uint32_t sectorCount;       // for CAPACITY, the answer
    void *destination;          // READ
    const void *source;         // WRITE
    AccessResult result;
    KEVENT done;
};

void ServeDirectRequest(DirectRequest &request)
{
    switch (request.operation) {
    case DirectOperation::CAPACITY: {
        UnitSize size{};
        request.result = PrepareUnit(request.number, request.id, &size);
        request.sectorCount = size.sectorCount;
        break;
    }
    case DirectOperation::READ:
        request.result = ReadUnitSectors(request.number, request.id, request.firstSector, request.sectorCount, request.destination);
        break;
    case DirectOperation::WRITE:
        request.result = WriteUnitSectors(request.number, request.id, request.firstSector, request.sectorCount, request.source);
        break;
    case DirectOperation::FLUSH:
        request.result = FlushUnit(request.number, request.id);
        break;
    }
    KeSetEvent(&request.done, 0, FALSE);
}

AccessResult RunDirectRequest(DirectRequest &request)
{
    KeInitializeEvent(&request.done, NotificationEvent, FALSE);
    QueueWork(&directRequests, &request.entry);
    KeWaitForSingleObject(&request.done, Executive, KernelMode, FALSE, nullptr);
    return request.result;
}

// --- The worker

[[noreturn]] void RunWorker()
{
    // The thread that waits for a file call may share its priority with a title's drawing: the worker, which mostly
    // waits for the unit, goes first.
    static_cast<void>(runtime::threads::SetCurrentThreadPriority(runtime::threads::Priority::HIGHEST));
    for (;;) {
        KeWaitForSingleObject(&workWaiting, Executive, KernelMode, FALSE, nullptr);
        for (bool found = true; found;) {
            LIST_ENTRY *kernelEntry = TakeWork(&kernelRequests);
            if (kernelEntry != nullptr)
                ServeKernelRequest(CONTAINING_RECORD(kernelEntry, IRP, Tail.Overlay.ListEntry));
            LIST_ENTRY *directEntry = TakeWork(&directRequests);
            if (directEntry != nullptr)
                ServeDirectRequest(*CONTAINING_RECORD(directEntry, DirectRequest, entry));
            found = kernelEntry != nullptr || directEntry != nullptr;
        }
    }
}

bool CreateDevice(size_t number)
{
    std::string path = GetDevicePath(number);
    ANSI_STRING name;
    RtlInitAnsiString(&name, path.c_str());
    PDEVICE_OBJECT device;
    if (!NT_SUCCESS(IoCreateDevice(&driverObject, sizeof(DeviceExtension), &name, FILE_DEVICE_MEMORY_UNIT, FALSE, &device)))
        return false;
    static_cast<DeviceExtension *>(device->DeviceExtension)->number = number;
    device->SectorSize = FILE_SYSTEM_SECTOR_BYTES;
    device->Flags |= DO_DIRECT_IO;
    devices[number] = device;
    // Last: the kernel refuses to open a device that has it.
    device->Flags &= ~DO_DEVICE_INITIALIZING;
    return true;
}

}  // namespace

// --- For the other files

bool CreateDevices()
{
    static bool workerStarted = false;
    if (!AllocateTransferMemory())
        return false;
    if (!workerStarted) {
        InitializeListHead(&kernelRequests);
        InitializeListHead(&directRequests);
        KeInitializeEvent(&workWaiting, SynchronizationEvent, FALSE);
        std::thread(RunWorker).detach();
        workerStarted = true;
    }
    for (size_t number = 0; number < MAX_UNITS; number++) {
        if (devices[number] == nullptr && !CreateDevice(number))
            return false;
    }
    return true;
}

std::string GetDevicePath(size_t number)
{
    return "\\Device\\MU_" + std::to_string(number);
}

bool HasMountedVolume(size_t number)
{
    return devices[number] != nullptr && devices[number]->MountedOrSelfDevice != nullptr;
}

void CloseDevice(size_t number)
{
    closed[number] = true;
}

void OpenDevice(size_t number)
{
    closed[number] = false;
}

bool IsDeviceClosed(size_t number)
{
    return closed[number];
}

AccessResult RequestCapacity(size_t number, uint32_t id, uint32_t *sectorCount)
{
    DirectRequest request{};
    request.operation = DirectOperation::CAPACITY;
    request.number = number;
    request.id = id;
    AccessResult result = RunDirectRequest(request);
    *sectorCount = request.sectorCount;
    return result;
}

AccessResult RequestRead(size_t number, uint32_t id, uint32_t firstSector, uint32_t sectorCount, void *buffer)
{
    DirectRequest request{};
    request.operation = DirectOperation::READ;
    request.number = number;
    request.id = id;
    request.firstSector = firstSector;
    request.sectorCount = sectorCount;
    request.destination = buffer;
    return RunDirectRequest(request);
}

AccessResult RequestWrite(size_t number, uint32_t id, uint32_t firstSector, uint32_t sectorCount, const void *buffer)
{
    DirectRequest request{};
    request.operation = DirectOperation::WRITE;
    request.number = number;
    request.id = id;
    request.firstSector = firstSector;
    request.sectorCount = sectorCount;
    request.source = buffer;
    return RunDirectRequest(request);
}

AccessResult RequestFlush(size_t number, uint32_t id)
{
    DirectRequest request{};
    request.operation = DirectOperation::FLUSH;
    request.number = number;
    request.id = id;
    return RunDirectRequest(request);
}

}  // namespace xodk::console::memory_units
