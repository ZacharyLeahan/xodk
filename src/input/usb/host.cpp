// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Starting and stopping the USB host, walking its hubs, and its device events, which the library's connection callbacks
// queue. Every call into the library is made under the host lock (input/usb/host_lock.h).

#include <xodk/input/usb.hpp>

#include "input/event_queue.h"
#include "input/usb/front_port.h"
#include "input/usb/host_lock.h"
#include "input/usb/usb_host.h"
#include "runtime/kernel/kernel.h"

#include <mutex>

namespace xodk::input::usb {

namespace {

constexpr size_t DEVICE_EVENT_CAPACITY = 16;

bool started = false;
EventQueue<DeviceEvent, DEVICE_EVENT_CAPACITY> deviceEvents;
uint32_t hubPollInterval = DEFAULT_HUB_POLL_INTERVAL_MS;
std::recursive_mutex hostLock;

void QueueEvent(UDEV_T *device, bool connected)
{
    deviceEvents.Push(DeviceEvent{device->port_num, device->descriptor.idVendor, device->descriptor.idProduct, connected});
}

void DeviceConnected(UDEV_T *device, int)
{
    QueueEvent(device, true);
}

void DeviceDisconnected(UDEV_T *device, int)
{
    QueueEvent(device, false);
}

// --- Starting transfers
//
// The library starts a transfer by taking descriptors from a pool and linking them into the controller's lists, and its
// interrupt handler (a DPC) takes and frees descriptors of the same pool. A DPC between the two steps of taking one
// gives the same descriptor to two transfers, so transfers are started at the DPC's own level, which keeps it out.

using StartTransfer = int (*)(UTR_T *transfer);

// The library's own routines, by the kind of transfer.
StartTransfer startControlTransfer = nullptr;
StartTransfer startBulkTransfer = nullptr;
StartTransfer startInterruptTransfer = nullptr;

template <StartTransfer *START>
int StartAtDpcLevel(UTR_T *transfer)
{
    KIRQL previous = KeRaiseIrqlToDpcLevel();
    int result = (*START)(transfer);
    KfLowerIrql(previous);
    return result;
}

// Puts StartAtDpcLevel in the library's table of the controller's routines, once.
void GuardTransferStarts()
{
    if (startControlTransfer != nullptr)
        return;
    startControlTransfer = ohci_driver.ctrl_xfer;
    startBulkTransfer = ohci_driver.bulk_xfer;
    startInterruptTransfer = ohci_driver.int_xfer;
    ohci_driver.ctrl_xfer = StartAtDpcLevel<&startControlTransfer>;
    ohci_driver.bulk_xfer = StartAtDpcLevel<&startBulkTransfer>;
    ohci_driver.int_xfer = StartAtDpcLevel<&startInterruptTransfer>;
}

}  // namespace

std::recursive_mutex &GetHostLock()
{
    return hostLock;
}

void Start()
{
    std::lock_guard lock(hostLock);
    if (started)
        return;
    deviceEvents.Clear();
    GuardTransferStarts();
    usbh_core_init();
    usbh_install_conn_callback(DeviceConnected, DeviceDisconnected);
    started = true;
}

void Stop()
{
    std::lock_guard lock(hostLock);
    if (!started)
        return;
    usbh_install_conn_callback(nullptr, nullptr);
    usbh_core_deinit();
    started = false;
}

bool IsStarted()
{
    return started;
}

bool PollHubs()
{
    std::lock_guard lock(hostLock);
    return usbh_pooling_hubs() != 0;
}

bool NextDeviceEvent(DeviceEvent *event)
{
    return deviceEvents.Pop(event);
}

void SetHubPollInterval(uint32_t milliseconds)
{
    hubPollInterval = milliseconds;
}

uint32_t GetHubPollInterval()
{
    return hubPollInterval;
}

UDEV_T *GetParentDevice(UDEV_T *device)
{
    if (device == nullptr || device->parent == nullptr || device->parent->iface == nullptr)
        return nullptr;
    return device->parent->iface->udev;
}

// The device of the chain on the root hub port (on consoles with an internal hub, on that hub's port).
UDEV_T *GetFrontPortDevice(UDEV_T *device)
{
    bool internalHub = (XboxHardwareInfo.Flags & XBOX_HW_FLAG_INTERNAL_USB_HUB) != 0;
    for (UDEV_T *usbDevice = device; usbDevice != nullptr;) {
        UDEV_T *parent = GetParentDevice(usbDevice);
        bool onFrontPort = internalHub ? (parent != nullptr && parent->parent == nullptr) : usbDevice->parent == nullptr;
        if (onFrontPort)
            return usbDevice;
        usbDevice = parent;
    }
    return nullptr;
}

// That device's port, mapped to the controller port numbers on the front.
int GetFrontPort(UDEV_T *device)
{
    UDEV_T *frontDevice = GetFrontPortDevice(device);
    if (frontDevice == nullptr)
        return 0;
    switch (frontDevice->port_num) {
    case 3:
        return 1;
    case 4:
        return 2;
    case 1:
        return 3;
    case 2:
        return 4;
    default:
        return 0;
    }
}

}  // namespace xodk::input::usb
