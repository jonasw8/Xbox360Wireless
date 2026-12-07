# Xbox 360 Wireless for macOS

[English](#english) · [Português](#português) · [Implementation guide / Guia de implementação](GAMECONTROLLER.md)

## English

Xbox360Wireless is an experimental IOKit kernel extension for Xbox 360 wireless gamepads connected through a USB receiver on Intel macOS. One kext drives the receiver and publishes each connected gamepad as an HID device visible in **System Settings → Game Controllers**.

### Compatibility

| Item | Status |
| --- | --- |
| Intel Mac, macOS 26.x | Tested with one controller. The Xcode project builds for `x86_64` and targets macOS 26.0. |
| Microsoft USB receiver `045E:0719` | Tested on hardware. |
| USB receiver IDs `045E:02A9` and `045E:0291` | Listed in the driver's matching rules. Hardware validation is pending. |
| Four controllers on one receiver | The driver handles four slot interfaces. Simultaneous use is untested. |
| Apple silicon, other macOS versions, third-party receivers | Compatibility is unverified. The project has no arm64 target. |

The hardware tested here is an Xbox 360 wireless gamepad and USB receiver. The HID child advertises `045E:028E`, the wired Xbox 360 identity used for compatibility with the macOS mapping. Game Controller and Steam may show an Xbox One category. This label describes the profile chosen by the software.

### Verified on hardware

- Recognition in System Settings and reuse of the same controller profile after turning the controller off and on.
- Buttons, D-pad, and analog sticks in **Life is Strange** launched through Steam and in **OpenEmu**.
- Player LED, shutdown by holding **Guide**, and vibration through **Identify** in System Settings.

### Known issues and pending work

- **Sleep and wake:** The receiver can stop communicating after wake. Replugging it may fail to restore its USB interfaces until the Mac restarts. The experimental USB reset was removed after producing a similar failure.
- **Steam Input:** Steam can label the device Xbox One Wireless and trigger vibration, but its controller test screen still fails to register button input. The game launched from Steam accepted input in testing.
- **Battery:** The diagnostic reads raw receiver reports. On the tested controller, the announcement returned the same value with fresh batteries and with cable power and no battery installed. The displayed level is provisional, dedicated status updates remain unverified, and native battery display in System Settings is pending.
- **Hardware coverage:** Simultaneous use of four controllers and the additional receiver IDs still need testing.

### Build and diagnose

Use Xcode with the macOS kernel headers. From the repository root:

```sh
xcodebuild -project Xbox360Wireless.xcodeproj -scheme Xbox360Wireless \
  -configuration Release -derivedDataPath build CODE_SIGNING_ALLOWED=NO build
xcrun swiftc DiagnosticoControle.swift -o build/DiagnosticoControle
```

The kext is built at `build/Build/Products/Release/Xbox360Wireless.kext`. Its bundle identifier is `br.com.jonasw8.Xbox360WirelessReceiver`. The build command produces an unsigned bundle. Loading it requires a signing and boot configuration that allows third-party kexts on the test Mac. Use only one version of the receiver driver at a time because older builds can register the same IOKit class names.

After loading the kext and connecting a gamepad:

```sh
build/DiagnosticoControle --battery
ioreg -r -c Xbox360WirelessReceiver -w0
```

See the [implementation guide](GAMECONTROLLER.md) for HID input, native rumble, and troubleshooting.

## Português

A Xbox360Wireless é uma extensão de kernel IOKit experimental para controles Xbox 360 sem fio conectados por um receptor USB no macOS Intel. Uma única kext controla o receptor e publica cada controle conectado como um dispositivo HID visível em **Ajustes do Sistema → Controles de Jogo**.

### Compatibilidade

| Item | Situação |
| --- | --- |
| Mac Intel, macOS 26.x | Testado com um controle. O projeto Xcode compila para `x86_64` com destino mínimo macOS 26.0. |
| Receptor USB Microsoft `045E:0719` | Testado no hardware. |
| Receptores USB `045E:02A9` e `045E:0291` | Incluídos nas regras de detecção. Validação no hardware pendente. |
| Quatro controles em um receptor | A kext trata as interfaces dos quatro slots. O uso simultâneo ainda precisa ser testado. |
| Apple silicon, outras versões do macOS e receptores de terceiros | Compatibilidade sem validação. O projeto não inclui alvo arm64. |

O hardware testado é um controle Xbox 360 Wireless com receptor USB. O dispositivo HID filho anuncia `045E:028E`, identidade do Xbox 360 com fio usada para compatibilidade com o mapeamento do macOS. O Game Controller e a Steam podem apresentar a categoria Xbox One. O rótulo corresponde ao perfil escolhido pelo software.

### Validado no hardware

- Reconhecimento nos Ajustes do Sistema e reutilização do mesmo perfil ao desligar e religar o controle.
- Botões, D-pad e analógicos no **Life is Strange** iniciado pela Steam e no **OpenEmu**.
- LED do jogador, desligamento ao segurar **Guide** e vibração pelo botão **Identificar** dos Ajustes do Sistema.

### Limitações e pendências

- **Repouso e retomada:** O receptor pode deixar de responder ao acordar. Retirar e recolocar o receptor pode deixar as interfaces USB indisponíveis até reiniciar o Mac. O reset USB experimental foi removido após provocar uma falha semelhante.
- **Steam Input:** A Steam pode exibir Xbox One Wireless e acionar a vibração, mas a tela de teste ainda não registra os botões. O jogo iniciado pela Steam recebeu os comandos no teste.
- **Bateria:** O diagnóstico lê os relatórios brutos do receptor. No controle testado, o anúncio trouxe o mesmo valor com pilhas novas e com alimentação por cabo sem bateria instalada. O nível exibido é provisório. A atualização por status dedicado e a exibição nativa nos Ajustes estão pendentes.
- **Cobertura de hardware:** Ainda falta testar quatro controles simultâneos e os outros IDs de receptor.

### Compilação e diagnóstico

Use o Xcode com os cabeçalhos do kernel do macOS. Na raiz do repositório:

```sh
xcodebuild -project Xbox360Wireless.xcodeproj -scheme Xbox360Wireless \
  -configuration Release -derivedDataPath build CODE_SIGNING_ALLOWED=NO build
xcrun swiftc DiagnosticoControle.swift -o build/DiagnosticoControle
```

A kext é gerada em `build/Build/Products/Release/Xbox360Wireless.kext`, com o identificador `br.com.jonasw8.Xbox360WirelessReceiver`. O comando gera um bundle sem assinatura. Para carregá-lo, o Mac de teste precisa de assinatura e configuração de inicialização que permitam kexts de terceiros. Use apenas uma versão do driver do receptor por vez, pois os builds antigos podem registrar os mesmos nomes de classe IOKit.

Depois de carregar a kext e conectar o controle:

```sh
build/DiagnosticoControle --battery
ioreg -r -c Xbox360WirelessReceiver -w0
```

Consulte o [guia de implementação](GAMECONTROLLER.md) para entrada HID, vibração nativa e diagnóstico.

## Protocol references / Referências de protocolo

- [Linux xpad](https://github.com/torvalds/linux/blob/master/drivers/input/joystick/xpad.c)
- [xboxdrv wireless controller](https://github.com/xboxdrv/xboxdrv/blob/stable/src/xbox360_wireless_controller.cpp)
- [360Controller wireless HID device](https://github.com/360Controller/360Controller/blob/master/WirelessGamingReceiver/WirelessHIDDevice.cpp)
- [Microsoft XUSB wireless report format](https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-xusbi/05cdabf9-95ef-4e0b-9b11-6c4216702a87)
