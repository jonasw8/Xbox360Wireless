#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/hid/IOHIDDevice.h>
#include <IOKit/usb/IOUSBHostDevice.h>
#include <IOKit/usb/IOUSBHostFamilyDefinitions.h>
#include <IOKit/usb/IOUSBHostInterface.h>
#include <IOKit/usb/IOUSBHostPipe.h>
#include <IOKit/pwr_mgt/IOPM.h>
#include <kern/clock.h>
#include <mach/kmod.h>

#include "ReceiverProtocol.h"

namespace {

using ReceiverProtocol::OutputKind;
constexpr uint8_t rumbleReportID = 2;
constexpr uint8_t ledReportID = 3;
constexpr uint64_t guideHoldNanoseconds = 5'000'000'000ULL;

constexpr unsigned wakeRebuildMaxAttempts = 4;
constexpr unsigned wakePresenceRetries = 10;

void hexString(const uint8_t *bytes, size_t length, char *out, size_t capacity)
{
    static constexpr char digits[] = "0123456789abcdef";
    size_t used = 0;
    for (size_t i = 0; i < length && used + 2 < capacity; ++i) {
        out[used++] = digits[bytes[i] >> 4];
        out[used++] = digits[bytes[i] & 0x0f];
    }
    out[used] = '\0';
}

IOPMPowerState receiverPowerStates[] = {
    {1, 0, 0, 0},
    {1, kIOPMPowerOn | kIOPMDeviceUsable, kIOPMPowerOn, kIOPMPowerOn},
};

constexpr uint8_t reportDescriptor[] = {
    0x05, 0x01,       // Generic Desktop
    0x09, 0x05,       // Game Pad
    0xa1, 0x01,       // Application
    0x85, 0x01,       // Input report ID
    0x05, 0x09,       // Buttons
    0x19, 0x01, 0x29, 0x0f,
    0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x0f, 0x81, 0x02,
    0x75, 0x01, 0x95, 0x01, 0x81, 0x03,
    0x75, 0x08, 0x95, 0x01, 0x81, 0x03, // Padding keeps axis offsets stable
    0x05, 0x01,
    0x09, 0x30, 0x09, 0x31, 0x09, 0x33, 0x09, 0x34, // X/Y/Rx/Ry
    0x16, 0x00, 0x80, 0x26, 0xff, 0x7f,
    0x75, 0x10, 0x95, 0x04, 0x81, 0x02,
    0x09, 0x32, 0x09, 0x35, // Z/Rz analog triggers
    0x15, 0x00, 0x26, 0xff, 0x00,
    0x75, 0x08, 0x95, 0x02, 0x81, 0x02,
    0x06, 0x00, 0xff, // Vendor-defined wireless commands
    0x85, rumbleReportID, 0x09, 0x01, 0x09, 0x02,
    0x15, 0x00, 0x26, 0xff, 0x00,
    0x75, 0x08, 0x95, 0x02, 0x91, 0x02,
    0x85, ledReportID, 0x09, 0x03,
    0x15, 0x00, 0x25, 0x0f,
    0x75, 0x08, 0x95, 0x01, 0x91, 0x02,
    0xc0
};

}

class Xbox360WirelessGamepad final : public IOHIDDevice {
    OSDeclareDefaultStructors(Xbox360WirelessGamepad)

public:
    void setSlotIdentity(uint32_t value, uint8_t slot, const OSString *receiverSerial, const OSDictionary *calibration);
    void publish(const ReceiverProtocol::InputReport &report);

protected:
    IOReturn newReportDescriptor(IOMemoryDescriptor **descriptor) const override;
    OSString *newTransportString() const override;
    OSString *newManufacturerString() const override;
    OSString *newProductString() const override;
    OSNumber *newVendorIDNumber() const override;
    OSNumber *newProductIDNumber() const override;
    OSNumber *newLocationIDNumber() const override;
    OSString *newSerialNumberString() const override;
    IOReturn setReport(IOMemoryDescriptor *report, IOHIDReportType type, IOOptionBits options) override;

private:
    uint32_t location = 0;
    char slotSerial[80]{};
    bool calibrateLeftX = false;
    int32_t leftXLimits[4]{};
};

class Xbox360WirelessReceiver final : public IOService {
    OSDeclareDefaultStructors(Xbox360WirelessReceiver)

public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    void free() override;
    IOReturn setPowerState(unsigned long state, IOService *device) override;
    IOReturn queueHIDOutput(const Xbox360WirelessGamepad *sender, OutputKind kind,
                            uint8_t first, uint8_t second);

private:
    static void tick(OSObject *owner, IOTimerEventSource *timer);
    static void inputComplete(void *owner, void *, IOReturn status, uint32_t size);
    static void outputComplete(void *owner, void *, IOReturn status, uint32_t);
    void serviceTransfers();
    void discoverPipes();
    void shutdown();
    void setControllerPresent(bool present);
    IOReturn submitInput();
    void serviceOutput();
    void sendOutputPacket(const uint8_t (&packet)[12]);
    void trackGuide(bool pressed);
    void serviceGuideHold();
    void suspendTransfers();
    void resumeTransfers();
    bool rebuildPipesAfterWake();
    void queueWakeReset();
    static void resetUSBDevice(OSObject *owner, IOTimerEventSource *timer);

    IOUSBHostInterface *interface = nullptr;
    IOUSBHostPipe *inputPipe = nullptr;
    IOUSBHostPipe *outputPipe = nullptr;
    IOBufferMemoryDescriptor *inputBuffer = nullptr;
    IOBufferMemoryDescriptor *outputBuffer = nullptr;
    IOWorkLoop *loop = nullptr;
    IOTimerEventSource *timer = nullptr;
    IOLock *transferLock = nullptr;
    Xbox360WirelessGamepad *gamepad = nullptr;
    uint32_t slotLocation = 0;
    uint8_t slotIndex = 0;
    uint8_t outputEndpoint = 0;
    unsigned outputCompletions[6]{};
    uint64_t nextBatteryPoll = 0;
    int lastRawBattery = -1;
    ReceiverProtocol::BatterySource batterySource = ReceiverProtocol::BatterySource::None;
    bool opened = false;
    bool timerAttached = false;
    bool stopping = false;
    bool inputPending = false;
    bool inputReady = false;
    bool powerManagementStarted = false;
    bool suspended = false;
    bool powerOffOnSleep = false;
    bool presencePending = true;
    bool powerOffPending = false;
    bool ledPending = false;
    bool rumblePending = false;
    bool hasInputSinceConnect = false;
    bool guidePowerOffSent = false;
    uint64_t guidePressedAt = 0;
    uint8_t ledMode = 0;
    uint8_t strongMotor = 0;
    uint8_t weakMotor = 0;
    OutputKind outputInFlight = OutputKind::None;
    unsigned connectionGeneration = 0;
    unsigned outputGeneration = 0;
    uint64_t outputDeadline = 0;
    unsigned outputRecoveries = 0;
    unsigned resumeCount = 0;
    bool rebuildOnWake = false;
    bool wakeUSBReset = true;
    unsigned wakeRebuildAttempts = 0;
    unsigned presenceRetriesLeft = 0;
    uint64_t nextPresenceRetry = 0;
    unsigned batteryPackets = 0;
    bool wakeResetRequested = false;
    IOWorkLoop *wakeResetLoop = nullptr;
    IOUSBHostDevice *wakeResetDevice = nullptr;
    IOReturn outputStatus = kIOReturnSuccess;
    uint32_t outputLength = 0;
    bool outputCompleted = false;
    unsigned outputRetryTicks = 0;
    bool outputFailureLogged[6]{};
    IOReturn inputStatus = kIOReturnSuccess;
    uint32_t inputLength = 0;
};

OSDefineMetaClassAndStructors(Xbox360WirelessReceiver, IOService)
OSDefineMetaClassAndStructors(Xbox360WirelessGamepad, IOHIDDevice)

IOReturn Xbox360WirelessGamepad::newReportDescriptor(IOMemoryDescriptor **descriptor) const
{
    auto buffer = IOBufferMemoryDescriptor::withBytes(reportDescriptor, sizeof(reportDescriptor), kIODirectionNone);
    if (!buffer) {
        return kIOReturnNoMemory;
    }
    *descriptor = buffer;
    return kIOReturnSuccess;
}

OSString *Xbox360WirelessGamepad::newTransportString() const
{
    return OSString::withCString("USB");
}

OSString *Xbox360WirelessGamepad::newManufacturerString() const
{
    return OSString::withCString("Microsoft");
}

OSString *Xbox360WirelessGamepad::newProductString() const
{
    return OSString::withCString("Xbox 360 Wireless Controller");
}

OSNumber *Xbox360WirelessGamepad::newVendorIDNumber() const
{
    return OSNumber::withNumber(0x045e, 32);
}

OSNumber *Xbox360WirelessGamepad::newProductIDNumber() const
{
    // Use the Xbox 360 HID identity seen in Apple's naming path on the child only.
    return OSNumber::withNumber(0x028e, 32);
}

OSNumber *Xbox360WirelessGamepad::newLocationIDNumber() const
{
    return OSNumber::withNumber(location, 32);
}

void Xbox360WirelessGamepad::setSlotIdentity(uint32_t value, uint8_t slot,
                                                       const OSString *receiverSerial,
                                                       const OSDictionary *calibration)
{
    location = value;
    if (receiverSerial && receiverSerial->getLength() > 0) {
        snprintf(slotSerial, sizeof(slotSerial), "X360-%.*s-%u", 48,
                 receiverSerial->getCStringNoCopy(), static_cast<unsigned>(slot));
    } else {
        snprintf(slotSerial, sizeof(slotSerial), "X360-USB-%08x-%u",
                 value, static_cast<unsigned>(slot));
    }
    setProperty("PhysicalDeviceUniqueID", slotSerial);
    const auto *entry = calibration ? OSDynamicCast(OSArray, calibration->getObject(slotSerial)) : nullptr;
    if (!entry || entry->getCount() != 4) return;
    for (unsigned i = 0; i < 4; ++i) {
        const auto *value = OSDynamicCast(OSNumber, entry->getObject(i));
        if (!value) return;
        leftXLimits[i] = static_cast<int32_t>(value->unsigned32BitValue());
        if (leftXLimits[i] < -32768 || leftXLimits[i] > 32767) return;
    }
    calibrateLeftX = leftXLimits[0] < leftXLimits[1] && leftXLimits[1] <= leftXLimits[2] &&
                     leftXLimits[2] < leftXLimits[3];
}

OSString *Xbox360WirelessGamepad::newSerialNumberString() const
{
    return OSString::withCString(slotSerial);
}

void Xbox360WirelessGamepad::publish(const ReceiverProtocol::InputReport &report)
{
    auto adjusted = report;
    if (calibrateLeftX) {
        int32_t raw = report.sticks[0] | (report.sticks[1] << 8);
        if (raw >= 32768) raw -= 65536;
        const auto x = static_cast<uint16_t>(ReceiverProtocol::calibratedAxis(
            raw, leftXLimits[0], leftXLimits[1], leftXLimits[2], leftXLimits[3]));
        adjusted.sticks[0] = static_cast<uint8_t>(x);
        adjusted.sticks[1] = static_cast<uint8_t>(x >> 8);
    }
    auto buffer = IOBufferMemoryDescriptor::withBytes(&adjusted, sizeof(adjusted), kIODirectionNone);
    if (buffer) {
        handleReport(buffer, kIOHIDReportTypeInput);
        buffer->release();
    }
}

IOReturn Xbox360WirelessGamepad::setReport(IOMemoryDescriptor *report,
                                                    IOHIDReportType type, IOOptionBits options)
{
    if (report) {
        uint8_t sample[16]{};
        const auto length = report->getLength();
        const auto count = report->readBytes(0, sample, length < sizeof(sample) ? length : sizeof(sample));
        char trace[140];
        int used = snprintf(trace, sizeof(trace), "type=%u options=0x%08x length=%llu data=",
                            static_cast<unsigned>(type), static_cast<unsigned>(options),
                            static_cast<unsigned long long>(length));
        for (size_t i = 0; i < count && used >= 0 && static_cast<size_t>(used) < sizeof(trace) - 3; ++i) {
            used += snprintf(trace + used, sizeof(trace) - static_cast<size_t>(used), "%02x", sample[i]);
        }
        setProperty("X360LastSetReport", trace);
    }
    if (type != kIOHIDReportTypeOutput || !report) return kIOReturnUnsupported;
    auto *receiver = OSDynamicCast(Xbox360WirelessReceiver, getProvider());
    if (!receiver) return kIOReturnOffline;

    uint8_t bytes[8]{};
    const auto length = report->getLength();
    if (length < 1 || length > sizeof(bytes) || report->readBytes(0, bytes, length) != length) {
        return kIOReturnBadArgument;
    }
    const auto reportID = static_cast<uint8_t>(options);
    uint8_t strong;
    uint8_t weak;
    if (reportID == 0 && ReceiverProtocol::decodeWiredRumble(bytes, length, strong, weak)) {
        if (strong || weak) {
            char trace[64];
            snprintf(trace, sizeof(trace), "strong=%u weak=%u",
                     static_cast<unsigned>(strong), static_cast<unsigned>(weak));
            setProperty("X360LastNativeRumble", trace);
        }
        return receiver->queueHIDOutput(this, OutputKind::Rumble, strong, weak);
    }
    if (length == 3 && bytes[0] == rumbleReportID) {
        return receiver->queueHIDOutput(this, OutputKind::Rumble, bytes[1], bytes[2]);
    }
    if (reportID == rumbleReportID && length == 2) {
        return receiver->queueHIDOutput(this, OutputKind::Rumble, bytes[0], bytes[1]);
    }
    if (length == 2 && bytes[0] == ledReportID && bytes[1] <= 15) {
        return receiver->queueHIDOutput(this, OutputKind::LED, bytes[1], 0);
    }
    if (reportID == ledReportID && length == 1 && bytes[0] <= 15) {
        return receiver->queueHIDOutput(this, OutputKind::LED, bytes[0], 0);
    }
    return kIOReturnBadArgument;
}

IOReturn Xbox360WirelessReceiver::queueHIDOutput(const Xbox360WirelessGamepad *sender,
                                                         OutputKind kind, uint8_t first, uint8_t second)
{
    IOLockLock(transferLock);
    const bool active = !stopping && !suspended && gamepad == sender;
    if (active && kind == OutputKind::Rumble) {
        strongMotor = first;
        weakMotor = second;
        rumblePending = true;
    } else if (active && kind == OutputKind::LED) {
        ledMode = first;
        ledPending = true;
    }
    IOLockUnlock(transferLock);
    return active ? kIOReturnSuccess : kIOReturnOffline;
}

bool Xbox360WirelessReceiver::start(IOService *provider)
{
    if (!IOService::start(provider)) {
        return false;
    }

    interface = OSDynamicCast(IOUSBHostInterface, provider);
    transferLock = IOLockAlloc();
    if (!interface || !transferLock || !(opened = interface->open(this))) {
        shutdown();
        return false;
    }

    discoverPipes();
    if (inputPipe && outputPipe) {
        inputBuffer = interface->createIOBuffer(kIODirectionIn, ReceiverProtocol::packetCapacity);
        outputBuffer = interface->createIOBuffer(kIODirectionOut, sizeof(ReceiverProtocol::presenceInquiry));
        loop = IOWorkLoop::workLoop();
        timer = IOTimerEventSource::timerEventSource(this, tick);
    }

    if (!inputBuffer || !outputBuffer || !loop || !timer ||
        loop->addEventSource(timer) != kIOReturnSuccess) {
        shutdown();
        return false;
    }

    timerAttached = true;
    if (const auto *descriptor = interface->getInterfaceDescriptor()) {
        slotLocation = descriptor->bInterfaceNumber;
        slotIndex = descriptor->bInterfaceNumber / 2;
    }
    const auto *location = OSDynamicCast(OSNumber, interface->getProperty("locationID"));
    if (location) {
        slotLocation |= location->unsigned32BitValue();
    }

    ledMode = 6 + slotIndex;
    setProperty("X360DriverBuild", "1.2.5");
    setProperty("X360OutputEndpoint", outputEndpoint, 8);
    setProperty("X360Slot", slotIndex + 1, 8);
    if (const auto *pid = OSDynamicCast(OSNumber, interface->getProperty("idProduct"))) {
        setProperty("X360ReceiverProductID", pid->unsigned32BitValue(), 16);
    }
    if (const auto *option = OSDynamicCast(OSBoolean, getProperty("PowerOffOnSleep"))) {
        powerOffOnSleep = option->isTrue();
    }
    if (const auto *option = OSDynamicCast(OSBoolean, getProperty("WakeUSBReset"))) {
        wakeUSBReset = option->isTrue();
    }
    setProperty("X360WakeUSBResetEnabled", wakeUSBReset);
    PMinit();
    powerManagementStarted = true;
    provider->joinPMtree(this);
    if (registerPowerDriver(this, receiverPowerStates, 2) != kIOReturnSuccess) {
        IOLog("Xbox360Wireless: could not register power management\n");
    } else {
        // This object is its own policy maker. Without an explicit desire for state 1
        // the power manager is not obliged to bring it back up after system sleep.
        changePowerStateTo(1);
    }
    timer->setTimeoutMS(1);
    return true;
}

void Xbox360WirelessReceiver::discoverPipes()
{
    const auto *configuration = interface->getConfigurationDescriptor();
    const auto *descriptor = interface->getInterfaceDescriptor();
    if (!configuration || !descriptor) {
        return;
    }

    using namespace StandardUSB;
    const Descriptor *candidate = nullptr;
    while ((candidate = getNextAssociatedDescriptorWithType(configuration, descriptor, candidate,
                                                            kDescriptorTypeEndpoint))) {
        if (candidate->bLength < sizeof(EndpointDescriptor)) {
            continue;
        }
        const auto *endpoint = reinterpret_cast<const EndpointDescriptor *>(candidate);
        if ((endpoint->bmAttributes & 0x03) != 0x03) {
            continue;
        }
        auto &pipe = (endpoint->bEndpointAddress & 0x80) ? inputPipe : outputPipe;
        if (!pipe) {
            pipe = interface->copyPipe(endpoint->bEndpointAddress);
            if (pipe && !(endpoint->bEndpointAddress & 0x80)) {
                outputEndpoint = endpoint->bEndpointAddress;
            }
        }
    }
}

void Xbox360WirelessReceiver::stop(IOService *provider)
{
    if (powerManagementStarted) {
        PMstop();
        powerManagementStarted = false;
    }
    shutdown();
    IOService::stop(provider);
}

void Xbox360WirelessReceiver::free()
{
    if (transferLock) {
        IOLockFree(transferLock);
    }
    IOService::free();
}

void Xbox360WirelessReceiver::shutdown()
{
    if (transferLock) {
        IOLockLock(transferLock);
        stopping = true;
        IOLockUnlock(transferLock);
    }

    if (timerAttached) {
        loop->removeEventSource(timer);
        timerAttached = false;
        timer->cancelTimeout();
    }

    if (inputPipe) {
        inputPipe->abort(IOUSBHostPipe::kAbortSynchronous, kIOReturnAborted, nullptr);
    }
    if (outputPipe) {
        outputPipe->abort(IOUSBHostPipe::kAbortSynchronous, kIOReturnAborted, nullptr);
    }
    setControllerPresent(false);
    OSSafeReleaseNULL(timer);
    OSSafeReleaseNULL(loop);
    OSSafeReleaseNULL(inputBuffer);
    OSSafeReleaseNULL(outputBuffer);
    OSSafeReleaseNULL(inputPipe);
    OSSafeReleaseNULL(outputPipe);

    if (opened) {
        interface->close(this);
        opened = false;
    }
    interface = nullptr;
}

IOReturn Xbox360WirelessReceiver::setPowerState(unsigned long state, IOService *)
{
    if (!loop) return kIOPMAckImplied;
    loop->runAction([](OSObject *owner, void *wake, void *, void *, void *) -> IOReturn {
        auto *receiver = static_cast<Xbox360WirelessReceiver *>(owner);
        if (wake) receiver->resumeTransfers();
        else receiver->suspendTransfers();
        return kIOReturnSuccess;
    }, this, state ? this : nullptr);
    return kIOPMAckImplied;
}

void Xbox360WirelessReceiver::suspendTransfers()
{
    IOLockLock(transferLock);
    if (stopping || suspended) {
        IOLockUnlock(transferLock);
        return;
    }
    suspended = true;
    IOLockUnlock(transferLock);

    setProperty("X360PowerState", "suspended");
    setProperty("X360WakeStage", "suspended");
    IOLog("Xbox360Wireless: slot %u suspend\n", static_cast<unsigned>(slotIndex + 1));
    timer->cancelTimeout();
    // Only control endpoints accept a client filter. These are dedicated interrupt pipes.
    const auto inputAborted = inputPipe ? inputPipe->abort(IOUSBHostPipe::kAbortSynchronous, kIOReturnAborted, nullptr) : kIOReturnSuccess;
    auto outputAborted = outputPipe ? outputPipe->abort(IOUSBHostPipe::kAbortSynchronous, kIOReturnAborted, nullptr) : kIOReturnSuccess;
    if (outputPipe && outputAborted == kIOReturnSuccess && gamepad && powerOffOnSleep) {
        IOLockLock(transferLock);
        outputInFlight = OutputKind::PowerOff;
        outputCompleted = false;
        IOLockUnlock(transferLock);
        sendOutputPacket(ReceiverProtocol::powerOff);

        uint64_t deadline;
        clock_interval_to_deadline(100, kMillisecondScale, &deadline);
        IOLockLock(transferLock);
        while (!outputCompleted && IOLockSleepDeadline(transferLock, &outputCompleted, deadline, 0) == 0) {}
        const auto status = outputCompleted ? outputStatus : kIOReturnTimeout;
        const auto sent = outputCompleted ? outputLength : 0;
        IOLockUnlock(transferLock);
        if (status == kIOReturnTimeout) {
            outputAborted = outputPipe->abort(IOUSBHostPipe::kAbortSynchronous, kIOReturnAborted, nullptr);
        }
        if (status != kIOReturnSuccess || sent != sizeof(ReceiverProtocol::powerOff)) {
            IOLog("Xbox360Wireless: sleep power-off failed, status=0x%x bytes=%u\n",
                  static_cast<unsigned>(status), static_cast<unsigned>(sent));
        }
    }
    char summary[96];
    snprintf(summary, sizeof(summary), "input=0x%08x output=0x%08x",
             static_cast<unsigned>(inputAborted), static_cast<unsigned>(outputAborted));
    setProperty("X360SuspendAbortResult", summary);
    setControllerPresent(false);
    IOLockLock(transferLock);
    inputReady = false;
    if (outputAborted == kIOReturnSuccess) {
        outputInFlight = OutputKind::None;
        outputCompleted = false;
    }
    IOLockUnlock(transferLock);
}

void Xbox360WirelessReceiver::resumeTransfers()
{
    IOLockLock(transferLock);
    const bool resume = suspended && !stopping;
    if (resume) {
        suspended = false;
        presencePending = true;
        outputRetryTicks = 0;
    }
    IOLockUnlock(transferLock);
    if (resume) {
        setProperty("X360PowerState", "resumed");
        setProperty("X360ResumeCount", ++resumeCount, 32);
        setProperty("X360WakeStage", "resumed, waiting to rebuild pipes");
        IOLog("Xbox360Wireless: slot %u resume\n", static_cast<unsigned>(slotIndex + 1));
        rebuildOnWake = true;
        wakeResetRequested = false;
        wakeRebuildAttempts = 0;
        presenceRetriesLeft = wakePresenceRetries;
        clock_interval_to_deadline(2000, kMillisecondScale, &nextPresenceRetry);
        timer->setTimeoutMS(slotIndex == 0 ? 250 : 750);
    }
}

void Xbox360WirelessReceiver::queueWakeReset()
{
    auto *device = interface->getDevice();
    if (!device || device->getProperty("X360WakeUSBResetPending")) return;

    auto *resetLoop = IOWorkLoop::workLoop();
    auto *resetTimer = IOTimerEventSource::timerEventSource(
        kIOTimerEventSourceOptionsPriorityWorkLoop, this, resetUSBDevice);
    if (!resetLoop || !resetTimer || resetLoop->addEventSource(resetTimer) != kIOReturnSuccess) {
        OSSafeReleaseNULL(resetTimer);
        OSSafeReleaseNULL(resetLoop);
        setProperty("X360WakeUSBReset", "could not schedule reset");
        return;
    }

    // Slot zero owns the reset because all four interfaces share one USB device.
    device->setProperty("X360WakeUSBResetPending", kOSBooleanTrue);
    setProperty("X360WakeUSBReset", "queued");
    wakeResetLoop = resetLoop;
    wakeResetDevice = device;
    device->retain();
    retain();
    const auto status = resetTimer->setTimeoutMS(1);
    if (status != kIOReturnSuccess) {
        wakeResetDevice = nullptr;
        wakeResetLoop = nullptr;
        setProperty("X360WakeUSBReset", static_cast<uint32_t>(status), 32);
        device->removeProperty("X360WakeUSBResetPending");
        resetLoop->removeEventSource(resetTimer);
        resetLoop->release();
        device->release();
        release();
    }
    resetTimer->release();
}

void Xbox360WirelessReceiver::resetUSBDevice(OSObject *owner, IOTimerEventSource *)
{
    auto *receiver = static_cast<Xbox360WirelessReceiver *>(owner);
    auto *device = receiver->wakeResetDevice;
    auto *resetLoop = receiver->wakeResetLoop;
    receiver->wakeResetDevice = nullptr;
    receiver->wakeResetLoop = nullptr;

    // reset() terminates the old USB device and its interfaces. Run it outside
    // the power callback and work loop so stop() can tear down the old slots.
    IOLog("Xbox360Wireless: resetting USB receiver after wake\n");
    const auto status = device->isInactive() ? kIOReturnNoDevice : device->reset();
    IOLog("Xbox360Wireless: wake USB reset result=0x%x\n", static_cast<unsigned>(status));
    if (status != kIOReturnSuccess) {
        receiver->setProperty("X360WakeUSBReset", static_cast<uint32_t>(status), 32);
        device->removeProperty("X360WakeUSBResetPending");
    } else if (!device->isInactive()) {
        // reset() succeeded but the device object survived: nothing will tear the slots
        // down, so release the other slots from their wait instead of stalling forever.
        receiver->setProperty("X360WakeUSBReset", "ok, device kept");
        device->removeProperty("X360WakeUSBResetPending");
    } else {
        receiver->setProperty("X360WakeUSBReset", "ok, device terminating");
    }

    device->release();
    resetLoop->release();
    receiver->release();
}

bool Xbox360WirelessReceiver::rebuildPipesAfterWake()
{
    const auto *descriptor = interface->getInterfaceDescriptor();
    if (!descriptor) return false;

    // SET_INTERFACE closes the previous interrupt pipes and aborts their I/O.
    const auto status = interface->selectAlternateSetting(descriptor->bAlternateSetting);
    if (status == kIOReturnSuccess) {
        OSSafeReleaseNULL(inputPipe);
        OSSafeReleaseNULL(outputPipe);
        discoverPipes();
        IOLockLock(transferLock);
        inputReady = false;
        outputCompleted = false;
        outputInFlight = OutputKind::None;
        outputDeadline = 0;
        IOLockUnlock(transferLock);
    }

    char trace[96];
    snprintf(trace, sizeof(trace), "status=0x%08x input=%u output=%u",
             static_cast<unsigned>(status), inputPipe != nullptr, outputPipe != nullptr);
    setProperty("X360WakePipes", trace);
    return status == kIOReturnSuccess && inputPipe && outputPipe;
}

void Xbox360WirelessReceiver::trackGuide(bool pressed)
{
    if (!pressed) {
        guidePressedAt = 0;
        guidePowerOffSent = false;
    } else if (!guidePressedAt) {
        uint64_t uptime;
        clock_get_uptime(&uptime);
        absolutetime_to_nanoseconds(uptime, &guidePressedAt);
        setProperty("X360Guide", "pressed");
    }
}

void Xbox360WirelessReceiver::serviceGuideHold()
{
    if (!guidePressedAt || guidePowerOffSent) return;
    uint64_t uptime;
    uint64_t now;
    clock_get_uptime(&uptime);
    absolutetime_to_nanoseconds(uptime, &now);
    if (now - guidePressedAt < guideHoldNanoseconds) return;

    IOLockLock(transferLock);
    powerOffPending = true;
    IOLockUnlock(transferLock);
    guidePowerOffSent = true;
    setProperty("X360Guide", "queued power-off");
    IOLog("Xbox360Wireless: slot %u Guide held, queued power-off\n",
          static_cast<unsigned>(slotIndex + 1));
}

void Xbox360WirelessReceiver::tick(OSObject *owner, IOTimerEventSource *)
{
    static_cast<Xbox360WirelessReceiver *>(owner)->serviceTransfers();
}

void Xbox360WirelessReceiver::serviceTransfers()
{
    if (rebuildOnWake) {
        if (wakeUSBReset) {
            if (slotIndex == 0 && !wakeResetRequested) {
                wakeResetRequested = true;
                queueWakeReset();
            }
            auto *device = interface->getDevice();
            if (device && device->getProperty("X360WakeUSBResetPending")) {
                timer->setTimeoutMS(250);
                return;
            }
        }
        if (!rebuildPipesAfterWake()) {
            if (++wakeRebuildAttempts < wakeRebuildMaxAttempts) {
                timer->setTimeoutMS(500);
                return;
            }
            // SET_INTERFACE keeps failing. Fall back to the pipes we already own
            // instead of stalling forever: they were only aborted, not closed.
            if (!inputPipe || !outputPipe) discoverPipes();
            if (!inputPipe || !outputPipe) {
                setProperty("X360WakeStage", "no pipes after wake, retrying");
                timer->setTimeoutMS(500);
                return;
            }
            inputPipe->clearStall(true);
            outputPipe->clearStall(true);
            IOLockLock(transferLock);
            inputReady = false;
            outputCompleted = false;
            outputInFlight = OutputKind::None;
            outputDeadline = 0;
            IOLockUnlock(transferLock);
            setProperty("X360WakeStage", "rebuild failed, reusing pipes");
            IOLog("Xbox360Wireless: slot %u wake rebuild failed, reusing pipes\n",
                  static_cast<unsigned>(slotIndex + 1));
        } else {
            setProperty("X360WakeStage", "pipes rebuilt");
        }
        rebuildOnWake = false;
    }

    bool ready;
    bool pending;
    uint32_t size;
    IOReturn status;

    IOLockLock(transferLock);
    if (stopping || suspended) {
        IOLockUnlock(transferLock);
        return;
    }
    ready = inputReady;
    pending = inputPending;
    size = inputLength;
    status = inputStatus;
    inputReady = false;
    IOLockUnlock(transferLock);

    // After a packet, poll again right away so bursts (input + status) are not dropped.
    unsigned delay = ready ? 1 : 4;
    bool resubmit = true;
    if (ready && status == kIOReturnSuccess && size <= ReceiverProtocol::packetCapacity) {
        ReceiverProtocol::InputReport report{};
        const auto *bytes = static_cast<const uint8_t *>(inputBuffer->getBytesNoCopy());
        uint8_t rawBattery = 0;
        const auto source = ReceiverProtocol::decodeBatteryStatus(bytes, size, rawBattery);
        if (source == ReceiverProtocol::BatterySource::Announcement && !gamepad) {
            setControllerPresent(true);
        }
        if (gamepad && source != ReceiverProtocol::BatterySource::None) {
            // Counts every battery record, even unchanged ones: tells "controller never
            // reports again" apart from "it reports the same value".
            char hex[2 * 32 + 1];
            hexString(bytes, size < 32 ? size : 32, hex, sizeof(hex));
            gamepad->setProperty("X360BatteryPackets", ++batteryPackets, 32);
            gamepad->setProperty("X360BatteryLastPacket", hex);
        }
        if (gamepad && source != ReceiverProtocol::BatterySource::None &&
            (lastRawBattery != rawBattery || batterySource != source)) {
            IOLog("Xbox360Wireless: slot %u battery raw=0x%02x source=%s\n",
                  static_cast<unsigned>(slotIndex + 1), static_cast<unsigned>(rawBattery),
                  source == ReceiverProtocol::BatterySource::Status ? "status" : "announcement");
            lastRawBattery = rawBattery;
            batterySource = source;
            gamepad->setProperty("X360BatteryRaw", rawBattery, 8);
            gamepad->setProperty("X360BatteryLevel", rawBattery >> 6, 8);
            gamepad->setProperty("X360BatterySource",
                source == ReceiverProtocol::BatterySource::Status ? "status" : "announcement");
        }
        switch (ReceiverProtocol::decode(bytes, size, report)) {
            case ReceiverProtocol::PacketKind::Connected:
                setControllerPresent(true);
                break;
            case ReceiverProtocol::PacketKind::Disconnected:
                setControllerPresent(false);
                break;
            case ReceiverProtocol::PacketKind::Input:
                if (!gamepad) {
                    setControllerPresent(true);
                }
                if (gamepad) {
                    // The first state packet confirms the radio link is ready.
                    if (!hasInputSinceConnect) {
                        hasInputSinceConnect = true;
                        IOLockLock(transferLock);
                        ledPending = true;
                        IOLockUnlock(transferLock);
                    }
                    trackGuide((report.buttons[1] & 0x04) != 0);
                    gamepad->publish(report);
                }
                break;
            case ReceiverProtocol::PacketKind::Ignore:
                break;
        }
    } else if (ready) {
        if (status == kUSBHostReturnPipeStalled) {
            inputPipe->clearStall(true);
        }
        IOLockLock(transferLock);
        presencePending = true;
        IOLockUnlock(transferLock);
        setControllerPresent(false);
        delay = 100;
        resubmit = false;
    }

    if (!pending && resubmit && submitInput() != kIOReturnSuccess) {
        delay = 100;
    }
    if (!gamepad && presenceRetriesLeft) {
        // The receiver can ignore the single inquiry sent right after wake; ask again.
        uint64_t nowAbs;
        clock_get_uptime(&nowAbs);
        if (nowAbs >= nextPresenceRetry) {
            --presenceRetriesLeft;
            clock_interval_to_deadline(2000, kMillisecondScale, &nextPresenceRetry);
            IOLockLock(transferLock);
            presencePending = true;
            IOLockUnlock(transferLock);
        }
    }
    serviceGuideHold();
    serviceOutput();
    timer->setTimeoutMS(delay);
}

IOReturn Xbox360WirelessReceiver::submitInput()
{
    IOLockLock(transferLock);
    inputPending = true;
    IOLockUnlock(transferLock);

    retain();
    IOUSBHostCompletion completion{this, inputComplete, nullptr};
    const auto result = inputPipe->io(inputBuffer, ReceiverProtocol::packetCapacity, &completion);
    if (result != kIOReturnSuccess) {
        IOLockLock(transferLock);
        inputPending = false;
        IOLockUnlock(transferLock);
        release();
    }
    return result;
}

void Xbox360WirelessReceiver::inputComplete(void *owner, void *, IOReturn status, uint32_t size)
{
    auto *receiver = static_cast<Xbox360WirelessReceiver *>(owner);
    IOLockLock(receiver->transferLock);
    receiver->inputPending = false;
    receiver->inputStatus = status;
    receiver->inputLength = size;
    receiver->inputReady = true;
    IOLockUnlock(receiver->transferLock);
    receiver->release();
}

void Xbox360WirelessReceiver::serviceOutput()
{
    uint8_t first = 0;
    uint8_t second = 0;
    IOLockLock(transferLock);
    uint64_t now;
    clock_get_uptime(&now);
    if (outputInFlight != OutputKind::None && !outputCompleted &&
        outputDeadline && now >= outputDeadline) {
        // USB interrupt requests use timeout zero. Recover a stuck transfer
        // from the work loop without reusing its DMA buffer before completion.
        clock_interval_to_deadline(500, kMillisecondScale, &outputDeadline);
        IOLockUnlock(transferLock);
        const auto aborted = outputPipe->abort(IOUSBHostPipe::kAbortSynchronous, kIOReturnAborted, nullptr);
        if (aborted == kIOReturnSuccess) {
            outputPipe->clearStall(true);
        }
        char recovery[96];
        snprintf(recovery, sizeof(recovery), "count=%u abort=0x%08x",
                 ++outputRecoveries, static_cast<unsigned>(aborted));
        setProperty("X360OutputRecovery", recovery);
        IOLockLock(transferLock);
    }
    if (outputCompleted) {
        const auto finished = outputInFlight;
        const auto status = outputStatus;
        const auto length = outputLength;
        const bool failed = status != kIOReturnSuccess || length != sizeof(ReceiverProtocol::presenceInquiry);
        const auto index = static_cast<unsigned>(finished);
        const bool logOutput = finished != OutputKind::None && finished != OutputKind::Presence &&
                               finished != OutputKind::BatteryStatus &&
                               (!failed || !outputFailureLogged[index]);
        outputFailureLogged[index] = failed;
        outputCompleted = false;
        outputInFlight = OutputKind::None;
        outputDeadline = 0;
        if (failed && (finished == OutputKind::Presence || outputGeneration == connectionGeneration)) {
            outputRetryTicks = 25;
            switch (finished) {
                case OutputKind::Presence: presencePending = true; break;
                case OutputKind::PowerOff: powerOffPending = gamepad != nullptr; break;
                case OutputKind::LED: ledPending = gamepad != nullptr; break;
                case OutputKind::Rumble: rumblePending = gamepad != nullptr; break;
                case OutputKind::BatteryStatus:
                case OutputKind::None: break;
            }
        }
        IOLockUnlock(transferLock);
        if (finished != OutputKind::None) {
            constexpr const char *keys[] = {
                nullptr, "X360PresenceResult", "X360PowerOffResult", "X360RumbleResult", "X360LEDResult",
                "X360BatteryQueryResult"
            };
            char summary[96];
            snprintf(summary, sizeof(summary), "completion=%u status=0x%08x bytes=%u",
                     ++outputCompletions[index], static_cast<unsigned>(status), static_cast<unsigned>(length));
            setProperty(keys[index], summary);
        }
        if (logOutput) {
            const char *name = finished == OutputKind::LED ? "LED" : finished == OutputKind::Rumble ? "rumble" : "power-off";
            IOLog("Xbox360Wireless: slot %u %s transfer status=0x%x bytes=%u\n",
                  static_cast<unsigned>(slotIndex + 1), name, static_cast<unsigned>(status), static_cast<unsigned>(length));
        }
        if (status == kUSBHostReturnPipeStalled) outputPipe->clearStall(true);
        IOLockLock(transferLock);
    }
    if (outputInFlight != OutputKind::None || outputRetryTicks) {
        if (outputRetryTicks) --outputRetryTicks;
        IOLockUnlock(transferLock);
        return;
    }

    OutputKind kind = OutputKind::None;
    if (powerOffPending) {
        powerOffPending = false;
        kind = OutputKind::PowerOff;
    } else if (ledPending) {
        ledPending = false;
        kind = OutputKind::LED;
        first = ledMode;
    } else if (rumblePending) {
        rumblePending = false;
        kind = OutputKind::Rumble;
        first = strongMotor;
        second = weakMotor;
    } else if (presencePending) {
        presencePending = false;
        kind = OutputKind::Presence;
    } else if (gamepad && now >= nextBatteryPoll) {
        clock_interval_to_deadline(5000, kMillisecondScale, &nextBatteryPoll);
        kind = OutputKind::BatteryStatus;
    }
    outputInFlight = kind;
    outputGeneration = connectionGeneration;
    if (kind != OutputKind::None) clock_interval_to_deadline(500, kMillisecondScale, &outputDeadline);
    IOLockUnlock(transferLock);
    if (kind == OutputKind::None) return;

    uint8_t packet[12];
    ReceiverProtocol::makeOutput(kind, first, second, packet);
    sendOutputPacket(packet);
}

void Xbox360WirelessReceiver::sendOutputPacket(const uint8_t (&packet)[12])
{
    constexpr auto length = sizeof(packet);
    retain();
    auto *destination = outputBuffer->getBytesNoCopy();
    if (!destination || outputBuffer->getCapacity() < length) {
        outputComplete(this, nullptr, kIOReturnNoSpace, 0);
        return;
    }
    outputBuffer->setLength(length);
    memcpy(destination, packet, length);
    IOUSBHostCompletion completion{this, outputComplete, nullptr};
    // Interrupt endpoints do not support a per-request timeout.
    const auto status = outputPipe->io(outputBuffer, static_cast<uint32_t>(length), &completion, 0);
    if (status != kIOReturnSuccess) outputComplete(this, nullptr, status, 0);
}

void Xbox360WirelessReceiver::outputComplete(void *owner, void *, IOReturn status, uint32_t size)
{
    auto *receiver = static_cast<Xbox360WirelessReceiver *>(owner);
    IOLockLock(receiver->transferLock);
    receiver->outputStatus = status;
    receiver->outputLength = size;
    receiver->outputCompleted = true;
    IOLockWakeup(receiver->transferLock, &receiver->outputCompleted, false);
    IOLockUnlock(receiver->transferLock);
    receiver->release();
}

void Xbox360WirelessReceiver::setControllerPresent(bool present)
{
    if (present && !gamepad) {
        auto *child = new Xbox360WirelessGamepad;
        if (!child) {
            return;
        }
        if (!child->init() || !child->attach(this)) {
            child->release();
            return;
        }
        const auto *device = interface->getProvider();
        const auto *serial = device ? OSDynamicCast(OSString, device->getProperty("USB Serial Number")) : nullptr;
        const auto *calibration = OSDynamicCast(OSDictionary, getProperty("LeftXCalibration"));
        child->setSlotIdentity(slotLocation, slotIndex, serial, calibration);
        if (!child->start(this)) {
            child->detach(this);
            child->release();
            return;
        }
        IOLockLock(transferLock);
        gamepad = child;
        presenceRetriesLeft = 0;
        batteryPackets = 0;
        lastRawBattery = -1;
        batterySource = ReceiverProtocol::BatterySource::None;
        nextBatteryPoll = 0;
        ++connectionGeneration;
        for (auto &logged : outputFailureLogged) logged = false;
        ledMode = 6 + slotIndex;
        ledPending = true;
        IOLockUnlock(transferLock);
        hasInputSinceConnect = false;
    } else if (!present && gamepad) {
        IOLockLock(transferLock);
        auto *child = gamepad;
        gamepad = nullptr;
        ++connectionGeneration;
        ledPending = false;
        rumblePending = false;
        powerOffPending = false;
        IOLockUnlock(transferLock);
        trackGuide(false);
        child->terminate();
        child->release();
    }
}

extern "C" kern_return_t Xbox360Wireless_start(kmod_info_t *, void *)
{
    return KERN_SUCCESS;
}

extern "C" kern_return_t Xbox360Wireless_stop(kmod_info_t *, void *)
{
    return KERN_SUCCESS;
}
