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
#include <kern/thread_call.h>
#include <mach/kmod.h>
#include <libkern/c++/OSData.h>

#include "ReceiverProtocol.h"
#include "XboxWirelessReports.h"

namespace {

using ReceiverProtocol::OutputKind;
constexpr OutputKind wakeCommands[] = {
    OutputKind::WakeCommand1, OutputKind::WakeCommand2, OutputKind::WakeCommand3
};
constexpr unsigned wakeCommandCount = sizeof(wakeCommands) / sizeof(wakeCommands[0]);
constexpr unsigned outputKindCount = static_cast<unsigned>(OutputKind::WakeCommand3) + 1;
// One vote per interface on this physical receiver, scoped to the current wake.
constexpr const char *wakeStallKeys[] = {"X360WakeUSBStall1", "X360WakeUSBStall2",
                                         "X360WakeUSBStall3", "X360WakeUSBStall4"};
constexpr const char *resetPendingKey = "X360WakeUSBResetPending";
bool hasUSBFlag(IOUSBHostDevice *device, const char *key)
{
    auto *value = device->copyProperty(key);
    if (!value) return false;
    value->release();
    return true;
}

constexpr char driverBuild[] = "1.3.15";
constexpr char hidProfile[] = "XboxOneWireless-02FD";
constexpr uint64_t guideHoldNanoseconds = 5'000'000'000ULL;
constexpr unsigned rumbleWatchdogMS = 1000;

uint64_t uptimeMS()
{
    uint64_t ticks, ns;
    clock_get_uptime(&ticks);
    absolutetime_to_nanoseconds(ticks, &ns);
    return ns / 1'000'000ULL;
}

IOPMPowerState receiverPowerStates[] = {
    {1, 0, 0, 0},
    {1, kIOPMPowerOn | kIOPMDeviceUsable, kIOPMPowerOn, kIOPMPowerOn},
};

}

class Xbox360WirelessGamepad final : public IOHIDDevice {
    OSDeclareDefaultStructors(Xbox360WirelessGamepad)

public:
    void setSlotIdentity(uint32_t value, uint8_t slot, const OSString *receiverSerial, const OSDictionary *calibration);
    void publish(const ReceiverProtocol::InputReport &report);
    void observeBattery(ReceiverProtocol::BatterySource source, uint8_t raw);
    void serviceBattery();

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
    IOReturn sendInput(const uint8_t *data, size_t length);
    XboxWirelessReports::BatteryDelivery batteryDelivery{};
    unsigned batteryAttempts = 0;
    IOReturn lastInputResult = kIOReturnNotReady;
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
    bool didTerminate(IOService *provider, IOOptionBits options, bool *defer) override;
    void free() override;
    IOReturn setPowerState(unsigned long state, IOService *device) override;
    IOReturn queueRumble(const Xbox360WirelessGamepad *sender, uint8_t strong, uint8_t weak);

private:
    static void tick(OSObject *owner, IOTimerEventSource *timer);
    static void inputComplete(void *owner, void *, IOReturn status, uint32_t size);
    static void outputComplete(void *owner, void *, IOReturn status, uint32_t);
    void serviceTransfers();
    void discoverPipes();
    bool waitingForUSBRecovery();
    static void resetAfterWake(void *owner, void *call);
    IOUSBHostDevice *usbDevice = nullptr;
    uint64_t stallVoteDeadline = 0;
    bool firstInputSeen = false;
    bool resetAttempted = false;
    void shutdown();
    void setControllerPresent(bool present);
    IOReturn submitInput();
    bool retryInputAfterError(IOReturn status);
    void serviceOutput();
    void sendOutputPacket(const uint8_t (&packet)[12]);
    void trackGuide(bool pressed);
    void serviceGuideHold();
    void suspendTransfers();
    void resumeTransfers();
    bool rebuildPipesAfterWake();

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
    unsigned outputCompletions[outputKindCount]{};
    uint64_t nextBatteryPoll = 0;
    bool batteryPollingEnabled = true;
    unsigned batteryAnnouncements = 0;
    unsigned batteryStatuses = 0;
    unsigned batteryRejected = 0;
    bool newBatteryCapture = true;
    bool capturedBatteryAnnouncement = false;
    unsigned batteryCandidateSamples = 0;
    int lastRawBattery = -1;
    ReceiverProtocol::BatterySource batterySource = ReceiverProtocol::BatterySource::None;
    bool opened = false;
    bool timerAttached = false;
    bool stopping = false;
    bool inputPending = false;
    bool inputReady = false;
    bool powerManagementStarted = false;
    bool suspended = false;
    bool powerOffOnSleep = true;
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
    uint64_t rumbleDeadline = 0;
    OutputKind outputInFlight = OutputKind::None;
    bool wakeLEDInFlight = false;
    unsigned connectionGeneration = 0;
    unsigned outputGeneration = 0;
    uint64_t outputDeadline = 0;
    unsigned outputRecoveries = 0;
    unsigned resumeCount = 0;
    bool rebuildOnWake = false;
    bool wakeInputNeedsArming = false;
    bool wakeLEDPending = false;
    unsigned nextWakeCommand = wakeCommandCount;
    bool controllerPresentBeforeSleep = false;
    unsigned wakePipeAttempts = 0;
    unsigned consecutiveInputErrors = 0;
    bool wakeAwaitingController = false;
    unsigned wakePresenceAttempts = 0;
    uint64_t nextWakePresence = 0;
    IOReturn outputStatus = kIOReturnSuccess;
    uint32_t outputLength = 0;
    bool outputCompleted = false;
    unsigned outputRetryTicks = 0;
    bool outputFailureLogged[outputKindCount]{};
    IOReturn inputStatus = kIOReturnSuccess;
    uint32_t inputLength = 0;
};

class Xbox360WirelessUSBConfigurator final : public IOService {
    OSDeclareDefaultStructors(Xbox360WirelessUSBConfigurator)

public:
    bool start(IOService *provider) override;
};

OSDefineMetaClassAndStructors(Xbox360WirelessUSBConfigurator, IOService)

bool Xbox360WirelessUSBConfigurator::start(IOService *provider)
{
    auto *device = OSDynamicCast(IOUSBHostDevice, provider);
    if (!device || device->isInactive() || !IOService::start(provider)) return false;

    // Leave an already configured receiver and its active interfaces alone.
    if (device->getConfigurationDescriptor() || device->getProperty("X360USBConfigurationResult")) {
        return false;
    }

    constexpr uint8_t configuration = 1;
    const auto *descriptor = device->getConfigurationDescriptorWithValue(configuration);
    IOReturn result = kIOReturnNotFound;
    if (descriptor && !device->isInactive() && !device->getConfigurationDescriptor()) {
        if (device->open(this)) {
            if (device->getConfigurationDescriptor() || device->isInactive()) {
                device->close(this);
                return false;
            }
            result = device->setConfiguration(configuration, true);
            device->close(this);
        } else {
            result = kIOReturnExclusiveAccess;
        }
    } else if (device->getConfigurationDescriptor()) {
        return false;
    }
    device->setProperty("X360USBConfigurationResult", static_cast<uint32_t>(result), 32);
    IOLog("Xbox360Wireless: USB configuration %u result=0x%08x\n",
          static_cast<unsigned>(configuration), static_cast<unsigned>(result));
    return result == kIOReturnSuccess;
}

OSDefineMetaClassAndStructors(Xbox360WirelessReceiver, IOService)
OSDefineMetaClassAndStructors(Xbox360WirelessGamepad, IOHIDDevice)

IOReturn Xbox360WirelessGamepad::newReportDescriptor(IOMemoryDescriptor **descriptor) const
{
    auto buffer = IOBufferMemoryDescriptor::withBytes(XboxWirelessReports::descriptor,
                                                       sizeof(XboxWirelessReports::descriptor), kIODirectionNone);
    if (!buffer) {
        return kIOReturnNoMemory;
    }
    *descriptor = buffer;
    return kIOReturnSuccess;
}

OSString *Xbox360WirelessGamepad::newTransportString() const
{
    // The HID child emulates the Xbox One S Bluetooth report protocol.
    // SDL selects a USB/GIP parser for the ambiguous "Wireless" string.
    // This does not change the USB receiver or its proprietary radio link.
    return OSString::withCString("Bluetooth");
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
    return OSNumber::withNumber(0x02fd, 32);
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
    setProperty("X360DriverBuild", driverBuild);
    setProperty("X360HIDProfile", hidProfile);
    setProperty("X360Slot", slot + 1, 8);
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
    const auto out = XboxWirelessReports::encode(adjusted);
    const auto result = sendInput(out.main, sizeof(out.main));
    if (lastInputResult != result) {
        lastInputResult = result;
        setProperty("X360InputHIDResult", static_cast<uint32_t>(result), 32);
    }
}

IOReturn Xbox360WirelessGamepad::sendInput(const uint8_t *data, size_t length)
{
    auto *buffer = IOBufferMemoryDescriptor::withBytes(data, length, kIODirectionNone);
    if (!buffer) return kIOReturnNoMemory;
    const auto result = handleReport(buffer, kIOHIDReportTypeInput);
    buffer->release();
    return result;
}

void Xbox360WirelessGamepad::observeBattery(ReceiverProtocol::BatterySource source, uint8_t raw)
{
    batteryDelivery.observe(source, raw, uptimeMS());
}

void Xbox360WirelessGamepad::serviceBattery()
{
    if (!batteryDelivery.remaining) return;
    uint8_t report[2];
    if (!batteryDelivery.takeDue(uptimeMS(), report)) return;
    const auto result = sendInput(report, sizeof(report));
    setProperty("X360BatteryHIDResult", static_cast<uint32_t>(result), 32);
    setProperty("X360BatteryHIDCount", ++batteryAttempts, 32);
    setProperty("X360BatteryHIDReport", report, sizeof(report));
}

IOReturn Xbox360WirelessGamepad::setReport(IOMemoryDescriptor *report,
                                            IOHIDReportType type, IOOptionBits options)
{
    if (type != kIOHIDReportTypeOutput || !report) return kIOReturnUnsupported;
    auto *receiver = OSDynamicCast(Xbox360WirelessReceiver, getProvider());
    if (!receiver) return kIOReturnOffline;

    uint8_t bytes[9]{};
    const auto length = report->getLength();
    const size_t sample = length > sizeof(bytes) ? sizeof(bytes) : static_cast<size_t>(length);
    if (!sample || report->readBytes(0, bytes, sample) != sample) return kIOReturnBadArgument;

    char trace[112];
    int used = snprintf(trace, sizeof(trace), "type=%u options=0x%08x length=%llu data=",
                        static_cast<unsigned>(type), static_cast<unsigned>(options),
                        static_cast<unsigned long long>(length));
    for (size_t i = 0; i < sample && used >= 0 && static_cast<size_t>(used) < sizeof(trace) - 3; ++i) {
        used += snprintf(trace + used, sizeof(trace) - used, "%02x", bytes[i]);
    }
    setProperty("X360LastSetReport", trace);

    uint8_t strong, weak;
    if (length > sizeof(bytes) ||
        !XboxWirelessReports::rumble(bytes, sample, strong, weak, static_cast<uint8_t>(options))) {
        return kIOReturnBadArgument;
    }
    const auto result = receiver->queueRumble(this, strong, weak);
    if (result == kIOReturnSuccess && (strong || weak)) {
        snprintf(trace, sizeof(trace), "strong=%u weak=%u",
                 static_cast<unsigned>(strong), static_cast<unsigned>(weak));
        setProperty("X360LastNativeRumble", trace);
    }
    return result;
}

IOReturn Xbox360WirelessReceiver::queueRumble(const Xbox360WirelessGamepad *sender,
                                             uint8_t strong, uint8_t weak)
{
    IOLockLock(transferLock);
    const bool active = !stopping && !suspended && gamepad == sender;
    if (active) {
        strongMotor = strong;
        weakMotor = weak;
        rumblePending = true;
        // Each new effect sample refreshes the deadline. A missing stop must
        // not leave the physical motors running after the client disappears.
        if (strong || weak) clock_interval_to_deadline(rumbleWatchdogMS, kMillisecondScale, &rumbleDeadline);
        else rumbleDeadline = 0;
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

    usbDevice = interface->getDevice();
    if (usbDevice) {
        usbDevice->retain();
        setProperty("X360USBDeviceID", usbDevice->getRegistryEntryID(), 64);
        if (slotIndex == 0) {
            const auto *config = interface->getConfigurationDescriptor();
            IOLog("Xbox360Wireless: USB attach id=0x%llx config=%u\n",
                  usbDevice->getRegistryEntryID(), config ? config->bConfigurationValue : 0);
        }
    }
    ledMode = 6 + slotIndex;
    setProperty("X360DriverBuild", driverBuild);
    setProperty("X360HIDProfile", hidProfile);
    setProperty("X360OutputEndpoint", outputEndpoint, 8);
    setProperty("X360Slot", slotIndex + 1, 8);
    if (const auto *pid = OSDynamicCast(OSNumber, interface->getProperty("idProduct"))) {
        setProperty("X360ReceiverProductID", pid->unsigned32BitValue(), 16);
    }
    if (const auto *option = OSDynamicCast(OSBoolean, getProperty("PowerOffOnSleep"))) {
        powerOffOnSleep = option->isTrue();
    }
    if (const auto *option = OSDynamicCast(OSBoolean, getProperty("BatteryPollingEnabled"))) {
        batteryPollingEnabled = option->isTrue();
    }
    setProperty("X360BatteryPollingEnabled", batteryPollingEnabled);
    PMinit();
    powerManagementStarted = true;
    provider->joinPMtree(this);
    if (registerPowerDriver(this, receiverPowerStates, 2) != kIOReturnSuccess) {
        IOLog("Xbox360Wireless: could not register power management\n");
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

bool Xbox360WirelessReceiver::didTerminate(IOService *provider, IOOptionBits options, bool *defer)
{
    if (provider == interface && opened && loop) {
        loop->runAction([](OSObject *owner, void *, void *, void *, void *) -> IOReturn {
            auto *receiver = static_cast<Xbox360WirelessReceiver *>(owner);
            IOLockLock(receiver->transferLock);
            receiver->stopping = true;
            IOLockUnlock(receiver->transferLock);
            receiver->timer->cancelTimeout();
            return kIOReturnSuccess;
        }, this);
        // IOKit can schedule stop only after this client closes its provider.
        opened = false;
        provider->close(this);
        IOLog("Xbox360Wireless: slot %u closed USB interface on termination\n",
              static_cast<unsigned>(slotIndex + 1));
    }
    return IOService::didTerminate(provider, options, defer);
}

void Xbox360WirelessReceiver::free()
{
    if (transferLock) {
        IOLockFree(transferLock);
    }
    OSSafeReleaseNULL(usbDevice);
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
    controllerPresentBeforeSleep = gamepad != nullptr;
    const bool wasRumbling = rumbleDeadline != 0 || rumblePending || outputInFlight == OutputKind::Rumble;
    IOLockUnlock(transferLock);

    if (usbDevice && slotIndex < 4) usbDevice->removeProperty(wakeStallKeys[slotIndex]);
    stallVoteDeadline = 0;
    setProperty("X360PowerState", "suspended");
    setProperty("X360WakeStage", "suspended");
    timer->cancelTimeout();
    // Only control endpoints accept a client filter. These are dedicated interrupt pipes.
    const auto inputAborted = inputPipe ? inputPipe->abort(IOUSBHostPipe::kAbortSynchronous, kIOReturnAborted, nullptr) : kIOReturnSuccess;
    auto outputAborted = outputPipe ? outputPipe->abort(IOUSBHostPipe::kAbortSynchronous, kIOReturnAborted, nullptr) : kIOReturnSuccess;
    if (outputPipe && outputAborted == kIOReturnSuccess && gamepad && (powerOffOnSleep || wasRumbling)) {
        const auto sleepCommand = powerOffOnSleep ? OutputKind::PowerOff : OutputKind::Rumble;
        IOLockLock(transferLock);
        outputInFlight = sleepCommand;
        outputCompleted = false;
        IOLockUnlock(transferLock);
        uint8_t sleepPacket[12];
        ReceiverProtocol::makeOutput(sleepCommand, 0, 0, sleepPacket);
        sendOutputPacket(sleepPacket);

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
        if (status != kIOReturnSuccess || sent != sizeof(sleepPacket)) {
            IOLog("Xbox360Wireless: sleep command failed, status=0x%x bytes=%u\n",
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
        firstInputSeen = false;
        resetAttempted = false;
        removeProperty("X360FirstInputBytes");
        rebuildOnWake = !inputPipe || !outputPipe;
        wakeInputNeedsArming = true;
        wakeLEDPending = true;
        nextWakeCommand = 0;
        wakeLEDInFlight = false;
        wakePipeAttempts = 0;
        consecutiveInputErrors = 0;
        wakeAwaitingController = true;
        wakePresenceAttempts = 0;
        nextWakePresence = 0;
        setProperty("X360WakeStage", "waiting to rearm input");
        removeProperty("X360WakeReadSubmit");
        removeProperty("X360WakeLEDResult");
        removeProperty("X360WakeCommand1Result");
        removeProperty("X360WakeCommand2Result");
        removeProperty("X360WakeCommand3Result");
        timer->setTimeoutMS(250);
    }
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
        if (interface->isInactive()) {
            rebuildOnWake = false;
            setProperty("X360WakeStage", "stopped: USB interface inactive");
            return;
        }
        setProperty("X360WakePipeAttempts", ++wakePipeAttempts, 32);
        if (rebuildPipesAfterWake()) {
            setProperty("X360WakeStage", "pipes rebuilt");
        } else {
            if (wakePipeAttempts < 4) {
                timer->setTimeoutMS(500);
                return;
            }
            rebuildOnWake = false;
            if (!inputPipe || !outputPipe) {
                setProperty("X360WakeStage", "stopped: USB pipes unavailable");
                return;
            }
            inputPipe->clearStall(true);
            outputPipe->clearStall(true);
            setProperty("X360WakeStage", "reusing existing pipes");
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

    unsigned delay = 4;
    if (ready && status == kIOReturnSuccess && size <= ReceiverProtocol::packetCapacity) {
        if (size && !firstInputSeen) {
            firstInputSeen = true;
            setProperty("X360FirstInputBytes", size, 32);
            if (usbDevice && slotIndex < 4) {
                usbDevice->removeProperty(wakeStallKeys[slotIndex]);
                stallVoteDeadline = 0;
                IOLog("Xbox360Wireless: USB first IN id=0x%llx slot=%u bytes=%u\n",
                      usbDevice->getRegistryEntryID(), slotIndex + 1, size);
            }
        }
        consecutiveInputErrors = 0;
        ReceiverProtocol::InputReport report{};
        const auto *bytes = static_cast<const uint8_t *>(inputBuffer->getBytesNoCopy());
        uint8_t rawBattery = 0;
        const auto source = ReceiverProtocol::decodeBatteryStatus(bytes, size, rawBattery);
        const auto kind = ReceiverProtocol::decode(bytes, size, report);
        constexpr const char *candidateKeys[] = {
            "X360BatteryCandidate1", "X360BatteryCandidate2",
            "X360BatteryCandidate3", "X360BatteryCandidate4"
        };
        const bool candidate = size >= 5 && bytes[0] == 0 && bytes[1] == 1 &&
                               bytes[2] == 0 && bytes[3] == 0x13;
        const bool announcement = size >= 18 && bytes[0] == 0 && bytes[1] == 0x0f &&
                                  bytes[2] == 0 && bytes[3] == 0xf0;
        if (newBatteryCapture && (announcement || candidate ||
            kind == ReceiverProtocol::PacketKind::Connected ||
            kind == ReceiverProtocol::PacketKind::Input)) {
            newBatteryCapture = false;
            capturedBatteryAnnouncement = false;
            batteryCandidateSamples = 0;
            removeProperty("X360BatteryFirstAnnouncement");
            for (const auto *key : candidateKeys) removeProperty(key);
        }
        if (announcement && !capturedBatteryAnnouncement) {
            if (auto *sample = OSData::withBytes(bytes, size)) {
                capturedBatteryAnnouncement = setProperty("X360BatteryFirstAnnouncement", sample);
                sample->release();
            }
        }
        if (candidate && batteryCandidateSamples < sizeof(candidateKeys) / sizeof(candidateKeys[0])) {
            if (auto *sample = OSData::withBytes(bytes, size)) {
                if (setProperty(candidateKeys[batteryCandidateSamples], sample)) ++batteryCandidateSamples;
                sample->release();
            }
        }
        if (source != ReceiverProtocol::BatterySource::None || (size >= 4 && bytes[3] == 0x13)) {
            constexpr char hex[] = "0123456789ABCDEF";
            char header[15]{};
            unsigned offset = 0;
            for (unsigned i = 0; i < size && i < 5; ++i) {
                if (i != 0) header[offset++] = ' ';
                header[offset++] = hex[bytes[i] >> 4];
                header[offset++] = hex[bytes[i] & 0x0f];
            }
            char summary[96];
            snprintf(summary, sizeof(summary), "length=%u header=%s byte17=0x%02x", size, header,
                     size > 17 ? static_cast<unsigned>(bytes[17]) : 0u);
            if (source == ReceiverProtocol::BatterySource::Announcement) {
                setProperty("X360BatteryAnnouncements", ++batteryAnnouncements, 32);
                setProperty("X360BatteryLastAnnouncement", summary);
            } else if (source == ReceiverProtocol::BatterySource::Status ||
                       source == ReceiverProtocol::BatterySource::CombinedStatus) {
                setProperty("X360BatteryStatuses", ++batteryStatuses, 32);
                setProperty("X360BatteryLastStatus", summary);
            } else {
                setProperty("X360BatteryRejected", ++batteryRejected, 32);
                setProperty("X360BatteryLastRejected", summary);
            }
        }
        if (!gamepad && (source == ReceiverProtocol::BatterySource::Announcement ||
                        kind == ReceiverProtocol::PacketKind::Input)) {
            setControllerPresent(true);
        }
        const bool hasBatteryStatus = source == ReceiverProtocol::BatterySource::Status ||
                                      source == ReceiverProtocol::BatterySource::CombinedStatus;
        if (gamepad && hasBatteryStatus) gamepad->observeBattery(source, rawBattery);
        if (gamepad && hasBatteryStatus &&
            (lastRawBattery != rawBattery || batterySource != source)) {
            lastRawBattery = rawBattery;
            batterySource = source;
            gamepad->setProperty("X360BatteryRaw", rawBattery, 8);
            gamepad->setProperty("X360BatteryLevel", rawBattery >> 6, 8);
            gamepad->setProperty("X360BatterySource",
                source == ReceiverProtocol::BatterySource::CombinedStatus ? "combined-status" : "status");
        }
        if (wakeAwaitingController &&
            (kind == ReceiverProtocol::PacketKind::Connected ||
             kind == ReceiverProtocol::PacketKind::Input ||
             source == ReceiverProtocol::BatterySource::Announcement)) {
            wakeAwaitingController = false;
            setProperty("X360WakeStage", "controller seen");
        }
        switch (kind) {
            case ReceiverProtocol::PacketKind::Connected:
                setControllerPresent(true);
                break;
            case ReceiverProtocol::PacketKind::Disconnected:
                newBatteryCapture = true;
                setControllerPresent(false);
                break;
            case ReceiverProtocol::PacketKind::Input:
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
        if (!retryInputAfterError(status == kIOReturnSuccess ? kIOReturnOverrun : status)) return;
        delay = 100;
    }

    if (!pending && delay == 4) {
        const auto result = submitInput();
        if (wakeInputNeedsArming) {
            setProperty("X360WakeReadSubmit", static_cast<uint32_t>(result), 32);
            if (result == kIOReturnSuccess) {
                wakeInputNeedsArming = false;
                clock_interval_to_deadline(2000, kMillisecondScale, &nextWakePresence);
                if (wakeAwaitingController) setProperty("X360WakeStage", "input armed");
            }
        }
        if (result != kIOReturnSuccess) {
            if (!retryInputAfterError(result)) return;
            delay = 100;
        }
    }
    if (gamepad) gamepad->serviceBattery();
    serviceGuideHold();
    if (!wakeInputNeedsArming && !rebuildOnWake) serviceOutput();
    timer->setTimeoutMS(delay);
}

bool Xbox360WirelessReceiver::retryInputAfterError(IOReturn status)
{
    constexpr unsigned maxConsecutiveErrors = 20;
    ++consecutiveInputErrors;
    if (consecutiveInputErrors == 1) {
        setProperty("X360LastInputError", static_cast<uint32_t>(status), 32);
        IOLog("Xbox360Wireless: slot %u USB input error 0x%x\n",
              static_cast<unsigned>(slotIndex + 1), static_cast<unsigned>(status));
    }
    const bool gone = status == kIOReturnNoDevice || interface->isInactive();
    if (gone || consecutiveInputErrors >= maxConsecutiveErrors) {
        setProperty("X360LastInputError", static_cast<uint32_t>(status), 32);
        setProperty("X360InputErrorCount", consecutiveInputErrors, 32);
        setProperty("X360WakeStage", gone ? "stopped: USB device gone" : "stopped: USB input retry limit");
        setControllerPresent(false);
        return false;
    }
    if (wakeAwaitingController && wakePipeAttempts == 0) {
        rebuildOnWake = true;
        wakeInputNeedsArming = true;
    } else if (status == kUSBHostReturnPipeStalled) {
        inputPipe->clearStall(true);
    }
    return true;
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

void Xbox360WirelessReceiver::resetAfterWake(void *owner, void *call)
{
    auto *receiver = static_cast<Xbox360WirelessReceiver *>(owner);
    auto *device = receiver->usbDevice;
    IOLockLock(receiver->transferLock);
    const bool active = !receiver->stopping && !receiver->suspended;
    IOLockUnlock(receiver->transferLock);
    // reset() can terminate every interface. Never call it on a USB or slot work loop.
    const auto id = device->getRegistryEntryID();
    const auto status = active && !device->isInactive() ? device->reset() : kIOReturnOffline;
    device->setProperty("X360WakeUSBResetResult", static_cast<uint32_t>(status), 32);
    IOLog("Xbox360Wireless: USB wake reset id=0x%llx result=0x%08x\n", id, status);
    device->removeProperty(resetPendingKey);
    thread_call_free(static_cast<thread_call_t>(call));
    receiver->release();
}

bool Xbox360WirelessReceiver::waitingForUSBRecovery()
{
    if (!stallVoteDeadline || !usbDevice) return false;
    if (hasUSBFlag(usbDevice, resetPendingKey)) return true;
    uint64_t now;
    clock_get_uptime(&now);
    if (now >= stallVoteDeadline) {
        usbDevice->removeProperty(wakeStallKeys[slotIndex]);
        stallVoteDeadline = 0;
        return false;
    }
    // Only interface zero can initiate the device-wide reset. Other slots
    // pause retries while we distinguish a shared failure from one slow pipe.
    if (slotIndex != 0 || resetAttempted) return true;
    for (const auto *key : wakeStallKeys) {
        if (!hasUSBFlag(usbDevice, key)) return true;
    }
    resetAttempted = true;
    auto call = thread_call_allocate(resetAfterWake, this);
    if (!call) {
        setProperty("X360WakeStage", "could not schedule USB reset");
        return true;
    }
    if (!usbDevice->setProperty(resetPendingKey, true)) {
        thread_call_free(call);
        return true;
    }
    setProperty("X360WakeStage", "resetting USB receiver");
    IOLog("Xbox360Wireless: USB wake reset requested id=0x%llx after four stalled slots\n",
          usbDevice->getRegistryEntryID());
    retain();
    thread_call_enter1(call, call);
    return true;
}

void Xbox360WirelessReceiver::serviceOutput()
{
    if (waitingForUSBRecovery()) return;
    uint8_t first = 0;
    uint8_t second = 0;
    IOLockLock(transferLock);
    uint64_t now;
    clock_get_uptime(&now);
    if (rumbleDeadline && now >= rumbleDeadline) {
        rumbleDeadline = 0;
        strongMotor = weakMotor = 0;
        rumblePending = gamepad != nullptr;
    }
    if (outputInFlight != OutputKind::None && !outputCompleted &&
        outputDeadline && now >= outputDeadline) {
        const bool stalledWakeLED = wakeLEDInFlight && !firstInputSeen && !inputReady &&
                                    usbDevice && slotIndex < 4;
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
        if (stalledWakeLED && outputCompleted && outputStatus != kIOReturnSuccess &&
            !(inputReady && inputStatus == kIOReturnSuccess && inputLength)) {
            IOLockUnlock(transferLock);
            usbDevice->setProperty(wakeStallKeys[slotIndex], true);
            clock_interval_to_deadline(3000, kMillisecondScale, &stallVoteDeadline);
            return;
        }
    }
    if (outputCompleted) {
        const auto finished = outputInFlight;
        const auto status = outputStatus;
        const auto length = outputLength;
        const bool failed = status != kIOReturnSuccess || length != sizeof(ReceiverProtocol::presenceInquiry);
        const auto index = static_cast<unsigned>(finished);
        const bool finishedWakeCommand = finished >= OutputKind::WakeCommand1 &&
                                         finished <= OutputKind::WakeCommand3;
        const bool logOutput = !finishedWakeCommand && finished != OutputKind::None && finished != OutputKind::Presence &&
                               finished != OutputKind::BatteryStatus &&
                               failed && !outputFailureLogged[index];
        outputFailureLogged[index] = failed;
        const bool finishedWakeLED = wakeLEDInFlight && finished == OutputKind::LED;
        wakeLEDInFlight = false;
        outputCompleted = false;
        outputInFlight = OutputKind::None;
        outputDeadline = 0;
        if (failed && !finishedWakeLED && !finishedWakeCommand && (finished == OutputKind::Presence || outputGeneration == connectionGeneration)) {
            outputRetryTicks = 25;
            switch (finished) {
                case OutputKind::Presence: presencePending = !wakeAwaitingController; break;
                case OutputKind::PowerOff: powerOffPending = gamepad != nullptr; break;
                case OutputKind::LED: ledPending = gamepad != nullptr; break;
                case OutputKind::Rumble: rumblePending = gamepad != nullptr; break;
                case OutputKind::WakeCommand1:
                case OutputKind::WakeCommand2:
                case OutputKind::WakeCommand3:
                case OutputKind::BatteryStatus:
                case OutputKind::None: break;
            }
        }
        IOLockUnlock(transferLock);
        if (finished != OutputKind::None) {
            constexpr const char *keys[] = {
                nullptr, "X360PresenceResult", "X360PowerOffResult", "X360RumbleResult", "X360LEDResult",
                "X360BatteryQueryResult", "X360WakeCommand1Result",
                "X360WakeCommand2Result", "X360WakeCommand3Result"
            };
            char summary[96];
            snprintf(summary, sizeof(summary), "completion=%u status=0x%08x bytes=%u",
                     ++outputCompletions[index], static_cast<unsigned>(status), static_cast<unsigned>(length));
            setProperty(keys[index], summary);
        }
        if (finishedWakeLED) {
            char summary[64];
            snprintf(summary, sizeof(summary), "status=0x%08x bytes=%u",
                     static_cast<unsigned>(status), static_cast<unsigned>(length));
            setProperty("X360WakeLEDResult", summary);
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
    } else if (wakeLEDPending) {
        wakeLEDPending = false;
        wakeLEDInFlight = true;
        kind = OutputKind::LED;
        first = controllerPresentBeforeSleep ? 2 + slotIndex : 0;
    } else if (nextWakeCommand < wakeCommandCount) {
        kind = wakeCommands[nextWakeCommand++];
    } else if (ledPending) {
        ledPending = false;
        kind = OutputKind::LED;
        first = ledMode;
    } else if (rumblePending) {
        rumblePending = false;
        kind = OutputKind::Rumble;
        first = strongMotor;
        second = weakMotor;
    } else if (!wakeAwaitingController && presencePending) {
        presencePending = false;
        kind = OutputKind::Presence;
    } else if (wakeAwaitingController && wakePresenceAttempts < 10 && now >= nextWakePresence) {
        presencePending = false;
        ++wakePresenceAttempts;
        clock_interval_to_deadline(2000, kMillisecondScale, &nextWakePresence);
        setProperty("X360WakePresenceAttempts", wakePresenceAttempts, 32);
        setProperty("X360WakeStage", wakePresenceAttempts == 10 ?
                    "last presence query sent" : "waiting for controller");
        kind = OutputKind::Presence;
    } else if (batteryPollingEnabled && gamepad && now >= nextBatteryPoll) {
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
        newBatteryCapture = true;
        IOLockLock(transferLock);
        auto *child = gamepad;
        gamepad = nullptr;
        ++connectionGeneration;
        ledPending = false;
        rumblePending = false;
        strongMotor = weakMotor = 0;
        rumbleDeadline = 0;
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
