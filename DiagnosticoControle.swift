import Foundation
import GameController
import IOKit
import IOKit.hid

if CommandLine.arguments.contains("--battery") {
    var iterator: io_iterator_t = 0
    let status = IOServiceGetMatchingServices(kIOMainPortDefault,
        IOServiceMatching("Xbox360WirelessGamepad"), &iterator)
    guard status == KERN_SUCCESS else {
        print("Não foi possível consultar o IORegistry: \(status)")
        exit(1)
    }
    defer { IOObjectRelease(iterator) }
    var found = false
    while true {
        let service = IOIteratorNext(iterator)
        guard service != 0 else { break }
        found = true
        defer { IOObjectRelease(service) }
        let serial = IORegistryEntryCreateCFProperty(service, "PhysicalDeviceUniqueID" as CFString,
                                                     kCFAllocatorDefault, 0)?.takeRetainedValue() as? String
        let level = IORegistryEntryCreateCFProperty(service, "X360BatteryLevel" as CFString,
                                                    kCFAllocatorDefault, 0)?.takeRetainedValue() as? NSNumber
        let source = IORegistryEntryCreateCFProperty(service, "X360BatterySource" as CFString,
                                                     kCFAllocatorDefault, 0)?.takeRetainedValue() as? String
        let raw = IORegistryEntryCreateCFProperty(service, "X360BatteryRaw" as CFString,
                                                  kCFAllocatorDefault, 0)?.takeRetainedValue() as? NSNumber
        let packets = IORegistryEntryCreateCFProperty(service, "X360BatteryPackets" as CFString,
                                                      kCFAllocatorDefault, 0)?.takeRetainedValue() as? NSNumber
        let lastPacket = IORegistryEntryCreateCFProperty(service, "X360BatteryLastPacket" as CFString,
                                                         kCFAllocatorDefault, 0)?.takeRetainedValue() as? String
        if let level {
            let origin = source ?? "desconhecida"
            let names = ["vazia", "baixa", "média", "cheia"]
            let name = names[max(0, min(3, level.intValue))]
            // O protocolo só dá 4 níveis; não existe percentual real, então não estimamos um.
            let rawText = raw.map { String(format: "0x%02x", $0.intValue) } ?? "?"
            print("\(serial ?? "Xbox 360 Wireless"): bateria nível \(level.intValue) de 3 (\(name)), bruto \(rawText), origem \(origin), registros recebidos: \(packets?.intValue ?? 0)")
            if let lastPacket { print("  último pacote de bateria: \(lastPacket)") }
        } else {
            print("\(serial ?? "Xbox 360 Wireless"): aguardando relatório de bateria")
        }
    }
    if !found { print("Nenhum controle da kext conectado.") }
    exit(found ? 0 : 1)
}


let manager = IOHIDManagerCreate(kCFAllocatorDefault, 0)
let matching = [kIOHIDVendorIDKey: 0x045e, kIOHIDProductIDKey: 0x028e]
IOHIDManagerSetDeviceMatching(manager, matching as CFDictionary)

IOHIDManagerRegisterInputValueCallback(manager, { _, result, _, value in
    guard result == kIOReturnSuccess else { return }
    let element = IOHIDValueGetElement(value)
    let page = IOHIDElementGetUsagePage(element)
    let usage = IOHIDElementGetUsage(element)
    guard page == 9 || (page == 1 && usage == 0x30) else { return }
    print("HID page=\(page) usage=\(usage) value=\(IOHIDValueGetIntegerValue(value)) range=\(IOHIDElementGetLogicalMin(element))...\(IOHIDElementGetLogicalMax(element))")
}, nil)
IOHIDManagerScheduleWithRunLoop(manager, CFRunLoopGetCurrent(), CFRunLoopMode.defaultMode.rawValue)
let status = IOHIDManagerOpen(manager, 0)
if status != kIOReturnSuccess {
    print("IOHIDManagerOpen falhou: \(status). A captura GameController vai continuar.")
}

if CommandLine.arguments.contains("--outputs") {
    guard status == kIOReturnSuccess,
          let devices = IOHIDManagerCopyDevices(manager) as NSSet?,
          devices.count == 1,
          let device = devices.anyObject() else {
        print("Conecte exatamente um controle Xbox 360 Wireless e permita acesso ao HID.")
        exit(1)
    }

    let hidDevice = device as! IOHIDDevice
    func send(_ bytes: [UInt8]) -> Bool {
        let result = bytes.withUnsafeBufferPointer { buffer in
            IOHIDDeviceSetReport(hidDevice, kIOHIDReportTypeOutput, CFIndex(bytes[0]),
                                 buffer.baseAddress!, buffer.count)
        }
        print("HID saída ID \(bytes[0]): \(result)")
        return result == kIOReturnSuccess
    }
    let led = send([3, 6])
    var rumble = send([2, 128, 0])
    Thread.sleep(forTimeInterval: 0.5)
    rumble = send([2, 0, 128]) && rumble
    Thread.sleep(forTimeInterval: 0.5)
    rumble = send([2, 0, 0]) && rumble
    IOHIDManagerClose(manager, 0)
    exit(led && rumble ? 0 : 1)
}

func observe(_ controller: GCController) {
    guard let pad = controller.extendedGamepad else { return }
    print("GameController: \(controller.vendorName ?? "?") / \(controller.productCategory)")
    pad.leftThumbstick.xAxis.valueChangedHandler = { _, value in print("GC leftX=\(value)") }
    pad.buttonA.valueChangedHandler = { _, _, pressed in print("GC A=\(pressed)") }
    pad.dpad.right.valueChangedHandler = { _, _, pressed in print("GC D-pad direita=\(pressed)") }
}

let connection = NotificationCenter.default.addObserver(forName: .GCControllerDidConnect, object: nil, queue: .main) {
    if let controller = $0.object as? GCController { observe(controller) }
}
for controller in GCController.controllers() { observe(controller) }
print("Dispositivos HID filtrados: \((IOHIDManagerCopyDevices(manager) as NSSet?)?.count ?? 0)")
print("Durante 20 segundos: aperte A, D-pad direita, mova o analógico esquerdo totalmente à direita e solte. Depois repita para a esquerda.")
RunLoop.main.run(until: Date().addingTimeInterval(20))
NotificationCenter.default.removeObserver(connection)
IOHIDManagerClose(manager, 0)
