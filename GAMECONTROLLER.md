# Building a Game Controller-compatible kext / Criando uma kext compatível com Game Controller

[English](#english) · [Português](#português) · [README](README.md)

## English

The implementation uses two IOKit classes in one kernel extension. `Xbox360WirelessReceiver` owns the USB transport for a slot. `Xbox360WirelessGamepad` is the `IOHIDDevice` child that macOS and applications see. The approach was tested on Intel macOS with a Microsoft `045E:0719` receiver.

1. **Match the receiver's USB interface.** Create an IOKit kernel extension target in Xcode and add an `IOKitPersonalities` entry with `IOProviderClass = IOUSBHostInterface`. Match the physical receiver VID/PID and interface class, subclass, and protocol `FF/5D/81`. On the tested receiver, interfaces 0, 2, 4, and 6 carry controller data. Open each matched interface and discover its interrupt IN and OUT endpoints from its descriptors. [Matching rules](Xbox360Wireless/Info.plist)
2. **Handle presence and build one HID child per connected slot.** Parse the receiver's presence messages and input reports before publishing a controller. Remove the child on disconnect. Keep its identity stable across reconnects by deriving the serial and `PhysicalDeviceUniqueID` from the receiver serial and slot. This identifies the slot within the receiver. [Receiver and HID classes](Xbox360Wireless/Xbox360Wireless.cpp)
3. **Publish a descriptor and matching reports.** Implement `newReportDescriptor` and advertise a Generic Desktop Game Pad collection. This project's HID child reports `045E:028E` over USB. Report ID 1 is a 14-byte input report with two button bytes, one padding byte, four signed little-endian 16-bit stick axes, and two unsigned 8-bit triggers. Place A/B/X/Y, shoulders, and stick clicks on button usages 1–8. Use 9–15 for Start, Back, Guide, and D-pad directions. Translate receiver packets to that layout before calling `handleReport` with `kIOHIDReportTypeInput`. Keep the descriptor and the serialized report in sync when changing either. [Packet conversion](Xbox360Wireless/ReceiverProtocol.h)
4. **Translate output in `setReport`.** On the tested setup, Game Controller's **Identify** sends an eight-byte output report beginning with `00 08 00`. Read the motor strengths from zero-based offsets 3 and 4. Queue the wireless receiver's 12-byte rumble command for that slot and forward zero strengths too, so the effect can stop. The project also declares HID output IDs 2 and 3 for its rumble and LED diagnostics. Serialize writes to the receiver and handle their completions. [Output handling](Xbox360Wireless/Xbox360Wireless.cpp)
5. **Verify each layer.** Build using the [README instructions](README.md#build-and-diagnose). First check that the USB interface has a receiver service, then that the HID child is present after connecting the controller. Confirm that a GameController client enumerates it with `GCController.controllers()`, and test buttons, D-pad, both sticks, and triggers. Test **Identify** for physical rumble. Finally, power-cycle the controller and check that its macOS profile is reused. [Apple Game Controller API](https://developer.apple.com/documentation/gamecontroller/gccontroller)

```sh
ioreg -r -c Xbox360WirelessReceiver -w0
ioreg -r -c Xbox360WirelessGamepad -w0
build/DiagnosticoControle --outputs
```

When **Identify** fails, compare the gamepad's HID output diagnostics `X360LastSetReport` and `X360LastNativeRumble` on the child with `X360RumbleResult` on the receiver. This separates receipt of a HID request, translation to a receiver command, and USB transfer completion. Confirm vibration on the controller itself.

The HID identity can influence the profile macOS and Steam choose. Any alternate identity should be tested together with the corresponding report layout. Battery reporting is a separate integration. The current IORegistry diagnostics do not establish that `GCController.battery` is populated. [Apple battery API](https://developer.apple.com/documentation/gamecontroller/gccontroller/battery)

## Português

A implementação usa duas classes IOKit na mesma extensão de kernel. `Xbox360WirelessReceiver` controla o transporte USB de um slot. `Xbox360WirelessGamepad` é o filho `IOHIDDevice` que o macOS e os aplicativos enxergam. A implementação foi testada no macOS Intel com o receptor Microsoft `045E:0719`.

1. **Associe a kext à interface USB do receptor.** Crie no Xcode um alvo de extensão de kernel IOKit e adicione uma entrada em `IOKitPersonalities` com `IOProviderClass = IOUSBHostInterface`. Use o VID/PID físico do receptor e a classe, subclasse e protocolo `FF/5D/81`. No receptor testado, as interfaces 0, 2, 4 e 6 transportam os dados dos controles. Abra cada interface correspondente e descubra os endpoints de interrupção IN e OUT pelos descritores USB. [Regras de associação](Xbox360Wireless/Info.plist)
2. **Trate a presença e crie um filho HID por slot conectado.** Decodifique as mensagens de presença e entrada do receptor antes de publicar o controle. Remova o filho quando o controle desconectar. Derive o serial e o `PhysicalDeviceUniqueID` do serial do receptor e do slot para manter a identidade nas reconexões. Essa identidade corresponde ao slot dentro do receptor. [Classes do receptor e do controle](Xbox360Wireless/Xbox360Wireless.cpp)
3. **Publique o descritor e relatórios HID compatíveis entre si.** Implemente `newReportDescriptor` e declare uma coleção Generic Desktop Game Pad. O filho HID deste projeto usa `045E:028E` via USB. O relatório de entrada ID 1 tem 14 bytes, com dois bytes de botões, um de preenchimento, quatro eixos de 16 bits com sinal em little-endian e dois gatilhos de 8 bits sem sinal. Use os botões HID 1–8 para A/B/X/Y, ombros e cliques dos analógicos. Use 9–15 para Start, Back, Guide e D-pad. Converta os pacotes do receptor e publique via `handleReport` com `kIOHIDReportTypeInput`. Ao mudar o layout, ajuste também o descritor. [Conversão dos pacotes](Xbox360Wireless/ReceiverProtocol.h)
4. **Traduza as saídas em `setReport`.** No ambiente testado, o botão **Identificar** envia um relatório de saída de oito bytes que começa com `00 08 00`. Leia as intensidades dos motores nos índices 3 e 4. Enfileire o comando wireless de 12 bytes para o slot e encaminhe também intensidades zero para encerrar a vibração. O projeto declara ainda os IDs de saída 2 e 3 para os diagnósticos de vibração e LED. Serialize as escritas USB e trate a conclusão delas. [Tratamento da saída](Xbox360Wireless/Xbox360Wireless.cpp)
5. **Valide cada etapa.** Compile conforme o [README](README.md#compilação-e-diagnóstico). Confira primeiro se o serviço do receptor está associado à interface USB e depois se o filho HID aparece ao conectar o controle. Confirme que um aplicativo GameController o enumera com `GCController.controllers()` e teste botões, D-pad, analógicos e gatilhos. Use **Identificar** para verificar a vibração física. Desligue e ligue o controle para conferir se o perfil é reutilizado. [API Game Controller da Apple](https://developer.apple.com/documentation/gamecontroller/gccontroller)

```sh
ioreg -r -c Xbox360WirelessReceiver -w0
ioreg -r -c Xbox360WirelessGamepad -w0
build/DiagnosticoControle --outputs
```

Se **Identificar** falhar, compare `X360LastSetReport` e `X360LastNativeRumble` no filho HID com `X360RumbleResult` no receptor. Assim é possível conferir se o macOS enviou o relatório, se a kext traduziu o comando e se o USB concluiu a transferência. Confirme a vibração no próprio controle.

A identidade HID pode influenciar o perfil escolhido pelo macOS e pela Steam. Teste qualquer identidade alternativa junto com o layout de relatório correspondente. A bateria é uma integração separada. Os dados de diagnóstico no IORegistry ainda não confirmam que `GCController.battery` esteja disponível. [API de bateria da Apple](https://developer.apple.com/documentation/gamecontroller/gccontroller/battery)
