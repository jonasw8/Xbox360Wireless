import Foundation
import GameController
import IOKit
import IOKit.hid
import IOKit.hidsystem

let product = "Xbox 360 Wireless Controller"
let profile = "XboxOneWireless-02FD"
let vendorID = 0x045e
let productID = 0x02fd
let transport = "Bluetooth"
let gamepadClass = "Xbox360WirelessGamepad"
let receiverClass = "Xbox360WirelessReceiver"
let build = "1.3.15"
let batteryPercent = [5, 40, 70, 100]

func hex(_ bytes: some Sequence<UInt8>) -> String {
    bytes.map { String(format: "%02X", $0) }.joined(separator: " ")
}

func property(_ service: io_registry_entry_t, _ key: String) -> AnyObject? {
    IORegistryEntryCreateCFProperty(service, key as CFString, kCFAllocatorDefault, 0)?.takeRetainedValue()
}

func number(_ service: io_registry_entry_t, _ key: String) -> Int? {
    (property(service, key) as? NSNumber)?.intValue
}

func forEachService(_ name: String, _ visit: (io_service_t) -> Void) {
    var iterator: io_iterator_t = 0
    let result = IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching(name), &iterator)
    guard result == KERN_SUCCESS else {
        print("Falha ao consultar \(name) no IORegistry (\(result)).")
        return
    }
    defer { IOObjectRelease(iterator) }
    while true {
        let service = IOIteratorNext(iterator)
        guard service != 0 else { break }
        defer { IOObjectRelease(service) }
        visit(service)
    }
}

// O VID/PID também pode identificar um Xbox comercial. Só aceitamos o filho da kext.
func slotIdentity(_ service: io_service_t) -> String? {
    guard service != 0, IOObjectConformsTo(service, gamepadClass) != 0,
          number(service, kIOHIDVendorIDKey) == vendorID,
          number(service, kIOHIDProductIDKey) == productID,
          property(service, kIOHIDTransportKey) as? String == transport,
          property(service, kIOHIDProductKey) as? String == product,
          property(service, "X360HIDProfile") as? String == profile,
          let serial = property(service, "PhysicalDeviceUniqueID") as? String,
          serial.hasPrefix("X360-"), serial.count > 5,
          property(service, kIOHIDSerialNumberKey) as? String == serial else { return nil }
    return serial
}

func slots() -> [String] {
    var names = [String]()
    forEachService(gamepadClass) { service in
        if let name = slotIdentity(service) { names.append(name) }
    }
    return names
}

func showBattery(_ service: io_service_t, includePackets: Bool) {
    if let level = number(service, "X360BatteryLevel"), batteryPercent.indices.contains(level) {
        let origin = property(service, "X360BatterySource") as? String ?? "desconhecida"
        let raw = number(service, "X360BatteryRaw").map { String(format: "0x%02X", $0) } ?? "?"
        print("  Bateria do receptor: nível \(level)/3, bruto \(raw), origem \(origin)")
        print("  Relatório esperado: 04 0\(level) · faixa da Apple \(batteryPercent[level])%")
    } else {
        print("  Aguardando uma leitura válida de bateria do receptor.")
    }
    if let data = property(service, "X360BatteryHIDReport") as? Data {
        print("  Último relatório enviado ao HID [\(hex(data))]")
    }
    if let count = number(service, "X360BatteryHIDCount") {
        print("  X360BatteryHIDCount = \(count) (tentativas)")
    }
    if let result = property(service, "X360BatteryHIDResult") as? NSNumber {
        print(String(format: "  X360BatteryHIDResult = 0x%08X", result.uint32Value))
    }
    var receiver: io_registry_entry_t = 0
    guard IORegistryEntryGetParentEntry(service, kIOServicePlane, &receiver) == KERN_SUCCESS else { return }
    defer { IOObjectRelease(receiver) }
    if let result = property(receiver, "X360RumbleResult") {
        print("  X360RumbleResult = \(result)")
    }
    guard includePackets else { return }
    for (label, countKey, packetKey) in [("Anúncios", "Announcements", "Announcement"),
                                         ("Status", "Statuses", "Status"),
                                         ("Candidatos rejeitados", "Rejected", "Rejected")] {
        let count = number(receiver, "X360Battery\(countKey)") ?? 0
        let packet = property(receiver, "X360BatteryLast\(packetKey)") as? String
        print("  \(label): \(count)\(packet.map { " | último: \($0)" } ?? "")")
    }
    let captures = [("Primeiro anúncio", "FirstAnnouncement")] +
        (1...4).map { ("Candidato \($0)", "Candidate\($0)") }
    for (label, key) in captures {
        if let packet = property(receiver, "X360Battery\(key)") as? Data {
            print("  \(label) (\(packet.count) bytes): \(hex(packet))")
        }
    }
}

func showPlugin(_ service: io_service_t, _ serial: String) {
    var registryID: UInt64 = 0
    IORegistryEntryGetRegistryEntryID(service, &registryID)
    let client = IOHIDEventSystemClientCreateSimpleClient(kCFAllocatorDefault)
    let services = IOHIDEventSystemClientCopyServices(client) as? [IOHIDServiceClient] ?? []
    let location = number(service, kIOHIDLocationIDKey)
    for event in services {
        let eventID = IOHIDServiceClientGetRegistryID(event) as? NSNumber
        let sameLocation = location != nil &&
            (IOHIDServiceClientCopyProperty(event, kIOHIDLocationIDKey as CFString) as? NSNumber)?.intValue == location &&
            (IOHIDServiceClientCopyProperty(event, kIOHIDVendorIDKey as CFString) as? NSNumber)?.intValue == vendorID &&
            (IOHIDServiceClientCopyProperty(event, kIOHIDProductIDKey as CFString) as? NSNumber)?.intValue == productID
        guard (registryID != 0 && eventID?.uint64Value == registryID) ||
              sameLocation ||
              IOHIDServiceClientCopyProperty(event, "PhysicalDeviceUniqueID" as CFString) as? String == serial ||
              IOHIDServiceClientCopyProperty(event, kIOHIDSerialNumberKey as CFString) as? String == serial
        else { continue }
        let debug = IOHIDServiceClientCopyProperty(event, "ServicePluginDebug" as CFString) as? [String: Any]
        if let name = debug?["PluginName"] as? String {
            print("  ServicePluginDebug.PluginName = \(name)")
            return
        }
    }
    print("  ServicePluginDebug.PluginName indisponível.")
}

// Read counters only from direct clients of this gamepad. No app files are required.
func showClients(_ service: io_service_t) {
    var children: io_iterator_t = 0
    guard IORegistryEntryGetChildIterator(service, kIOServicePlane, &children) == KERN_SUCCESS else { return }
    defer { IOObjectRelease(children) }
    var clients = 0
    while true {
        let child = IOIteratorNext(children)
        guard child != 0 else { break }
        defer { IOObjectRelease(child) }
        guard let owner = property(child, "IOUserClientCreator") as? String,
              let app = owner.components(separatedBy: ", ").last,
              ["OpenEmu", "steam_osx", "WindowServer", "Life Is Strange", "LifeIsStrange"].contains(app),
              let debug = property(child, "DebugState") as? [String: Any] else { continue }
        let opened = (debug["ClientOpened"] as? NSNumber)?.boolValue == true
        let errors = (debug["SetReportErrCnt"] as? NSNumber)?.stringValue ?? "?"
        let ok = (debug["SetReportCnt"] as? NSNumber)?.stringValue ?? "?"
        print("  \(app) · aberto=\(opened) · escritas HID aceitas=\(ok) · erros=\(errors)")
        clients += 1
    }
    if clients == 0 { print("  Sem contadores de aplicativos disponíveis neste momento.") }
}

func showDriver(check: Bool) -> Int {
    if check {
        print("DiagnosticoControle \(build) · receptor e serviços HID")
        var builds = Set<String>()
        forEachService(receiverClass) { receiver in
            builds.insert(property(receiver, "X360DriverBuild") as? String ?? "desconhecida")
        }
        // A receiver may be active in the IOService tree without registering for matching.
        forEachService(gamepadClass) { child in
            if let version = property(child, "X360DriverBuild") as? String { builds.insert(version) }
            var parent: io_registry_entry_t = 0
            if IORegistryEntryGetParentEntry(child, kIOServicePlane, &parent) == KERN_SUCCESS {
                defer { IOObjectRelease(parent) }
                if let version = property(parent, "X360DriverBuild") as? String { builds.insert(version) }
            }
        }
        if builds.isEmpty { print("Versão da kext indisponível no IORegistry.") }
        for version in builds.sorted() {
            print("  X360DriverBuild = \(version)" + (version == build ? "" : " (esperada \(build))"))
        }
    }
    var count = 0
    forEachService(gamepadClass) { service in
        let vid = number(service, kIOHIDVendorIDKey) ?? 0
        let pid = number(service, kIOHIDProductIDKey) ?? 0
        let ids = String(format: "%04X:%04X", vid, pid)
        let link = property(service, kIOHIDTransportKey) as? String ?? "?"
        let mode = property(service, "X360HIDProfile") as? String ?? "ausente"
        if check { showClients(service) }
        guard let serial = slotIdentity(service) else {
            print("Filho ignorado: \(ids), \(link), X360HIDProfile = \(mode).")
            print("Esperado: 045E:02FD, Bluetooth, \(profile) e os dois identificadores X360- iguais.")
            return
        }
        count += 1
        print("\(serial) · \(ids) · \(link) · \(mode)")
        if check {
            if let device = IOHIDDeviceCreate(kCFAllocatorDefault, service) {
                print("  GCController.supportsHIDDevice = \(GCController.supportsHIDDevice(device))")
            } else {
                print("  Não foi possível obter o dispositivo HID.")
            }
            showPlugin(service, serial)
            if let result = property(service, "X360InputHIDResult") as? NSNumber {
                print(String(format: "  X360InputHIDResult = 0x%08X", result.uint32Value))
            }
            for key in ["X360LastSetReport", "X360LastNativeRumble"] {
                if let value = property(service, key) { print("  \(key) = \(value)") }
            }
            if let trace = property(service, "X360LastSetReport") as? String,
               trace.contains("length=13 data=0120") {
                print("  Aviso: possível confirmação GIP do modo USB. Feche a Steam por completo e abra novamente.")
            }
        }
        showBattery(service, includePackets: !check)
    }
    if count == 0 { print("Nenhum controle do perfil \(profile) conectado.") }
    return count
}

// A API pública do Game Controller não informa o serial do slot.
func xboxControllers() -> [GCController] {
    GCController.controllers().filter { $0.vendorName == product }
}

func waitForBattery() -> [GCController] {
    let deadline = Date().addingTimeInterval(8)
    var controllers = xboxControllers()
    repeat {
        let count = slots().count
        if count > 0 && controllers.count >= count && controllers.allSatisfy({ $0.battery != nil }) { break }
        RunLoop.main.run(until: Date().addingTimeInterval(0.25))
        controllers = xboxControllers()
    } while Date() < deadline
    return controllers
}

func showControllers(_ controllers: [GCController], expected: Int) -> Bool {
    print("Game Controller · filtro pelo nome exato “\(product)”")
    print("Controles encontrados: \(controllers.count) por nome, \(expected) pela kext.")
    if expected > controllers.count {
        for candidate in GCController.controllers() where candidate.vendorName != product {
            print("  Outro nome na API, sem associação confirmada: \(candidate.vendorName ?? "?") [\(candidate.productCategory)]")
        }
    }
    guard expected > 0 else {
        print("Sem filho HID compatível para confirmar o perfil.")
        return false
    }
    for (index, controller) in controllers.enumerated() {
        print("  Controle \(index + 1) [\(controller.productCategory)] · extendedGamepad = \(controller.extendedGamepad != nil)")
        if let battery = controller.battery {
            let state: String
            switch battery.batteryState {
            case .unknown: state = "desconhecida"
            case .discharging: state = "descarregando"
            case .charging: state = "carregando"
            case .full: state = "cheia"
            @unknown default: state = "desconhecida"
            }
            let level = battery.batteryLevel
            let percent = (0...1).contains(level) ? "\(Int((level * 100).rounded()))%" : "indisponível"
            print("    GCController.battery = \(percent) (\(state))")
        } else {
            print("    GCController.battery = nil")
        }
        if let haptics = controller.haptics {
            let names = haptics.supportedLocalities.map(\.rawValue).sorted()
            print("    GCController.haptics = disponível (\(names.joined(separator: ", ")))")
        } else {
            print("    GCController.haptics = nil")
        }
    }
    if expected != controllers.count {
        print("A contagem de controles por nome difere da contagem HID. Não é possível associar os slots.")
    }
    return controllers.count == expected && controllers.allSatisfy { $0.battery != nil }
}

func testOutputs() -> Bool {
    var targets = [IOHIDDevice]()
    var count = 0
    forEachService(gamepadClass) { service in
        guard slotIdentity(service) != nil else { return }
        count += 1
        if let device = IOHIDDeviceCreate(kCFAllocatorDefault, service) { targets.append(device) }
    }
    guard count == 1, let device = targets.first, let name = slotIdentity(IOHIDDeviceGetService(device)) else {
        print("O teste exige exatamente um controle \(profile) da kext com identidade de slot válida.")
        return false
    }
    let result = IOHIDDeviceOpen(device, 0)
    guard result == kIOReturnSuccess else {
        print("IOHIDDeviceOpen falhou: \(result)")
        return false
    }
    defer { IOHIDDeviceClose(device, 0) }
    func send(_ bytes: [UInt8]) -> Bool {
        let status = bytes.withUnsafeBufferPointer { buffer in
            IOHIDDeviceSetReport(device, kIOHIDReportTypeOutput, CFIndex(bytes[0]),
                                 buffer.baseAddress!, buffer.count)
        }
        print("\(name) · HID OUT [\(hex(bytes))] · resultado \(status)")
        return status == kIOReturnSuccess
    }
    func pulse(_ strong: UInt8, _ weak: UInt8) -> Bool {
        let started = send([3, 0x0f, 0, 0, strong, weak, 0x0a, 0, 0])
        if started { Thread.sleep(forTimeInterval: 0.35) }
        // Sempre tentar a parada, inclusive após erro ao iniciar o pulso.
        let stopped = send([3, 0xff, 0, 0, 0, 0, 0, 0, 0])
        return started && stopped
    }
    guard pulse(50, 0) else { return false }
    Thread.sleep(forTimeInterval: 0.25)
    return pulse(0, 50)
}

// Associa o remetente do callback ao dispositivo verificado no momento da conexão.
var connectedSlots = [UnsafeMutableRawPointer: String]()
var receivedBattery = false

func observe(_ controller: GCController) {
    guard controller.vendorName == product, !slots().isEmpty,
          let pad = controller.extendedGamepad else { return }
    print("GameController: \(product) / \(controller.productCategory)")
    pad.leftThumbstick.xAxis.valueChangedHandler = { _, value in print("GC leftX=\(value)") }
    pad.buttonA.valueChangedHandler = { _, _, pressed in print("GC A=\(pressed)") }
    pad.dpad.right.valueChangedHandler = { _, _, pressed in print("GC D-pad direita=\(pressed)") }
}

// Relatório de entrada 01 do perfil 02FD, após a calibração feita pela kext.
struct NeutralSummary {
    struct Axis {
        var low = 65535
        var high = 0
        var outside = 0
        mutating func add(_ value: Int) {
            low = min(low, value)
            high = max(high, value)
            if !(28672...36863).contains(value) { outside += 1 }
        }
    }
    var axes = Array(repeating: Axis(), count: 4)
    var samples = 0, rejected = 0
    var maxLT = 0, maxRT = 0, hat = 0, buttons = 0

    mutating func add(_ bytes: UnsafeBufferPointer<UInt8>) {
        guard bytes.count == 16 || (bytes.count == 17 && bytes[0] == 1) else {
            rejected += 1
            return
        }
        let offset = bytes.count - 16
        func word(_ i: Int) -> Int {
            Int(bytes[offset + i]) | (Int(bytes[offset + i + 1]) << 8)
        }
        let lt = word(8), rt = word(10), dpad = bytes[offset + 12]
        guard lt <= 1023, rt <= 1023, dpad <= 8 else {
            rejected += 1
            return
        }
        samples += 1
        for i in axes.indices { axes[i].add(word(2 * i)) }
        maxLT = max(maxLT, lt)
        maxRT = max(maxRT, rt)
        if dpad != 0 { hat += 1 }
        if word(13) & 0x78db != 0 || bytes[offset + 15] & 1 != 0 { buttons += 1 }
    }

    func show(_ name: String) -> Bool {
        print("\(name) · \(samples) amostras HID 01 · \(rejected) rejeitadas")
        guard samples > 0 else {
            print("Sem amostras válidas. Não foi possível avaliar o repouso.")
            return false
        }
        print("  Centro HID 32768 · referência de 12,5% (28672 a 36863)")
        for (label, axis) in zip(["LX", "LY", "RX", "RY"], axes) {
            let percent = String(format: "%.1f", Double(axis.outside) * 100 / Double(samples))
            print("  \(label) \(axis.low)…\(axis.high) · fora da faixa \(axis.outside)/\(samples) (\(percent)%)")
        }
        print("  Picos LT \(maxLT)/1023 e RT \(maxRT)/1023 · amostras com direcional ativo \(hat) · com botões ativos \(buttons)")
        if axes[0].outside == samples {
            print("  LX permaneceu fora da faixa em todas as amostras. Isso pode impedir o remapeamento.")
        }
        return rejected == 0
    }
}

var neutralBySlot = [String: NeutralSummary]()
var interruptedNeutral = false
var neutralListening = false

func capture(batteryOnly: Bool, neutralOnly: Bool = false) -> Bool {
    neutralListening = neutralOnly
    let manager = IOHIDManagerCreate(kCFAllocatorDefault, 0)
    let matching: [String: Any] = [kIOHIDVendorIDKey: vendorID, kIOHIDProductIDKey: productID,
                                   kIOHIDTransportKey: transport, kIOHIDProductKey: product]
    IOHIDManagerRegisterDeviceMatchingCallback(manager, { _, status, _, device in
        guard status == kIOReturnSuccess, let name = slotIdentity(IOHIDDeviceGetService(device)) else { return }
        connectedSlots[Unmanaged.passUnretained(device).toOpaque()] = name
        if neutralListening { neutralBySlot[name] = NeutralSummary() }
        print("HID conectado: \(name)")
    }, nil)
    IOHIDManagerRegisterDeviceRemovalCallback(manager, { _, _, _, device in
        if connectedSlots.removeValue(forKey: Unmanaged.passUnretained(device).toOpaque()) != nil && neutralListening {
            interruptedNeutral = true
        }
    }, nil)
    if neutralOnly {
        IOHIDManagerRegisterInputReportCallback(manager, { _, result, sender, type, reportID, bytes, length in
            guard let sender, let name = connectedSlots[sender] else { return }
            guard result == kIOReturnSuccess else {
                interruptedNeutral = true
                return
            }
            guard type == kIOHIDReportTypeInput, reportID == 1 else { return }
            guard length == 16 || length == 17 else {
                neutralBySlot[name]?.rejected += 1
                return
            }
            neutralBySlot[name]?.add(UnsafeBufferPointer(start: bytes, count: length))
        }, nil)
    } else if batteryOnly {
        IOHIDManagerRegisterInputReportCallback(manager, { _, result, sender, type, reportID, bytes, length in
            guard result == kIOReturnSuccess, type == kIOHIDReportTypeInput, reportID == 4,
                  let sender, let name = connectedSlots[sender] else { return }
            let payload = UnsafeBufferPointer(start: bytes, count: length)
            guard (length == 2 && payload[0] == 4) || length == 1,
                  let byte = payload.last, byte <= 3 else {
                print("\(name) · Relatório HID 4 inesperado [\(hex(payload))]")
                return
            }
            receivedBattery = true
            print("\(name) · HID IN [\(hex(payload))] · nível \(byte)/3 · faixa da Apple \(batteryPercent[Int(byte)])%")
        }, nil)
    } else {
        IOHIDManagerRegisterInputValueCallback(manager, { _, result, _, value in
            guard result == kIOReturnSuccess else { return }
            let element = IOHIDValueGetElement(value)
            let key = Unmanaged.passUnretained(IOHIDElementGetDevice(element)).toOpaque()
            guard let name = connectedSlots[key] else { return }
            let page = IOHIDElementGetUsagePage(element)
            let usage = IOHIDElementGetUsage(element)
            guard page == 9 || (page == 1 && (usage == 0x30 || usage == 0x39)) ||
                  (page == 0x0c && (usage == 0x223 || usage == 0x224)) ||
                  (page == 2 && (usage == 0xc4 || usage == 0xc5)) else { return }
            print("\(name) HID page=\(page) usage=\(usage) value=\(IOHIDValueGetIntegerValue(value)) range=\(IOHIDElementGetLogicalMin(element))...\(IOHIDElementGetLogicalMax(element))")
        }, nil)
    }
    IOHIDManagerSetDeviceMatching(manager, matching as CFDictionary)
    IOHIDManagerScheduleWithRunLoop(manager, CFRunLoopGetCurrent(), CFRunLoopMode.defaultMode.rawValue)
    let status = IOHIDManagerOpen(manager, 0)
    defer {
        IOHIDManagerClose(manager, 0)
        IOHIDManagerUnscheduleFromRunLoop(manager, CFRunLoopGetCurrent(), CFRunLoopMode.defaultMode.rawValue)
    }
    if status != kIOReturnSuccess {
        print("IOHIDManagerOpen falhou: \(status)")
        if batteryOnly || neutralOnly { return false }
        print("A captura Game Controller vai continuar.")
    }
    if neutralOnly {
        print("Deixe os analógicos, gatilhos e botões soltos por 4 segundos.")
        RunLoop.main.run(until: Date().addingTimeInterval(4))
        guard !neutralBySlot.isEmpty else {
            print("Nenhum controle 02FD da kext identificado durante a captura.")
            return false
        }
        if interruptedNeutral { print("Desconexão ou falha HID. Captura incompleta.") }
        var complete = !interruptedNeutral
        for name in neutralBySlot.keys.sorted() {
            if neutralBySlot[name]?.show(name) != true { complete = false }
        }
        return complete
    }
    if batteryOnly {
        print("Aguardando um novo relatório HID de bateria (ID 4) por até 12 segundos.")
        let deadline = Date().addingTimeInterval(12)
        while !receivedBattery && Date() < deadline {
            RunLoop.main.run(until: Date().addingTimeInterval(0.25))
        }
        if !receivedBattery { print("Nenhum novo relatório HID 4. Use --battery para consultar a última leitura da kext.") }
        return receivedBattery
    }
    let connection = NotificationCenter.default.addObserver(forName: .GCControllerDidConnect, object: nil, queue: .main) {
        if let controller = $0.object as? GCController { observe(controller) }
    }
    for controller in xboxControllers() { observe(controller) }
    print("Dispositivos HID filtrados: \(slots().count)")
    print("Durante 20 segundos: aperte A, D-pad direita, mova o analógico esquerdo totalmente à direita e solte. Depois repita para a esquerda.")
    RunLoop.main.run(until: Date().addingTimeInterval(20))
    NotificationCenter.default.removeObserver(connection)
    return true
}

let args = Array(CommandLine.arguments.dropFirst())
switch args {
case []: exit(capture(batteryOnly: false) ? 0 : 1)
case ["--neutro"]: exit(capture(batteryOnly: false, neutralOnly: true) ? 0 : 1)
case ["--battery"]: exit(showDriver(check: false) > 0 ? 0 : 1)
case ["--hid-battery"]: exit(capture(batteryOnly: true) ? 0 : 1)
case ["--outputs"]: exit(testOutputs() ? 0 : 1)
case ["--check"], ["--gamecontroller-battery"]:
    let check = args == ["--check"]
    print("Aguardando \(product) por até 8 segundos.")
    let controllers = waitForBattery()
    let expected = check ? showDriver(check: true) : slots().count
    let success = showControllers(controllers, expected: expected)
    if check {
        print("""
        Testes manuais
          Sem opções            Capturar botões, direcional e analógico por 20 segundos.
          --neutro              Medir o repouso dos analógicos e botões por 4 segundos.
          --hid-battery         Capturar o próximo relatório 04 por até 12 segundos.
          --outputs             Acionar e parar cada motor de um único controle.
        """)
    }
    exit(success ? 0 : 1)
default:
    print("Uso: DiagnosticoControle [--check | --neutro | --battery | --hid-battery | --gamecontroller-battery | --outputs]")
    exit(args == ["--help"] ? 0 : 2)
}
