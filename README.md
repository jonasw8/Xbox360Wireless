# Xbox 360 Wireless for macOS

**1.3.15** · Intel `x86_64` · macOS 26 · [English](#english) · [Português](#português)

## English

Use an Xbox 360 wireless controller on an Intel Mac with the Xbox 360 USB receiver. A single IOKit kernel extension (kext) manages the receiver and exposes each connected controller to macOS as a HID gamepad. The diagnostic tool is optional.

**Keep the USB receiver plugged in.** The driver presents an Xbox One S profile (`045E:02FD`) with the logical transport `Bluetooth` so apps can interpret its reports. Some apps display **Xbox One** or **Xbox One S Wireless**. Pair the controller with the receiver using their sync buttons. Bluetooth pairing on the Mac is unnecessary.

### Compatibility

Hardware tests used one Xbox 360 wireless controller and a Microsoft `045E:0719` receiver on an Intel Mac running macOS 26. The project targets macOS 26.0 and has no Apple silicon build.

| Feature or app | Test result |
| --- | --- |
| System Settings → Game Controllers | The controller appeared in Settings and **Identify** triggered rumble on 1.3.13. Game Controller reported 100% with fresh batteries on 1.3.14. |
| Steam | Button and rumble tests passed with the Xbox One S profile. |
| OpenEmu 2.4.1 | Gameplay and manual remapping worked with 1.3.15. |
| Life Is Strange 2 | Gameplay worked through Steam. |
| Life Is Strange, Feral 1.0.3 | **Unresolved on 1.3.15.** The game reverted to Manual after exit. The profile in the user cache did not resolve detection. The `045E:028E` profile worked on 1.3.10. |
| Sleep and wake | Automatic reconnection worked on 1.3.10. Recovery is implemented in 1.3.15. A repeat test is pending. |

The driver handles both sticks, the D-pad, buttons, independent triggers, player LEDs and both rumble motors. Hold **Guide** for five seconds to turn off the controller.

### Limits and testing needs

- **Battery.** The receiver reports four levels. The Game Controller profile displays them as 5%, 40%, 70% and 100%. These are approximate bands. Lower levels still need hardware tests.
- **Calibration.** The `LeftXCalibration` entry in [Info.plist](Xbox360Wireless/Info.plist) is specific to one receiver and slot. It affects any controller paired to that slot. Other receivers use the original axis values. Check your own readings before changing the limits.
- **Hardware.** Matching rules include `045E:0291` and `045E:02A9`. These receivers, third-party models and four controllers in use at once remain untested.

### Build and diagnose

Use Xcode with the macOS SDK and kernel headers. Run the [build commands](#build) from the project root. They produce an unsigned kext and the diagnostic tool. Loading the kext is a separate step that depends on your Mac’s signing and boot configuration. Load only one version of the receiver driver at a time.

With the driver loaded, plug in the receiver and connect the controller. Run `./build/DiagnosticoControle --check` and look for `X360DriverBuild = 1.3.15`, `045E:02FD` and `extendedGamepad = true`. The tool prints in Portuguese. See the [diagnostic options](#diagnosticocontrole) below.

If OpenEmu ignores button assignments, run `--neutro` and leave the controller untouched for four seconds. Look for zero samples outside the reference range (28,672–36,863) on each axis. A stick that stays outside that range can block the next assignment. This check leaves calibration unchanged.

## Português

Use um controle Xbox 360 sem fio em um Mac Intel com o receptor USB do Xbox 360. Uma única extensão de kernel IOKit (kext) gerencia o receptor e apresenta cada controle conectado ao macOS como um gamepad HID. O utilitário de diagnóstico é opcional.

**Mantenha o receptor USB conectado.** Para que os aplicativos interpretem os comandos, a kext usa o perfil do Xbox One S (`045E:02FD`) e informa `Bluetooth` como transporte lógico. Alguns aplicativos exibem **Xbox One** ou **Xbox One S Wireless**. Use os botões de sincronização do receptor e do controle para emparelhá-los. Não é preciso configurar o Bluetooth do Mac.

### Compatibilidade

Os testes físicos usaram um controle Xbox 360 sem fio e um receptor Microsoft `045E:0719` em um Mac Intel com macOS 26. O projeto tem como alvo o macOS 26.0 e não inclui compilação para Apple silicon.

| Recurso ou aplicativo | Resultado dos testes |
| --- | --- |
| Ajustes do Sistema → Controles de Videogame | O controle apareceu nos Ajustes e **Identificar** acionou a vibração na 1.3.13. O Game Controller indicou 100% com pilhas novas na 1.3.14. |
| Steam | Os testes de botões e vibração funcionaram com o perfil do Xbox One S. |
| OpenEmu 2.4.1 | Os comandos nos jogos e o remapeamento manual funcionaram na 1.3.15. |
| Life Is Strange 2 | O controle funcionou no jogo iniciado pela Steam. |
| Life Is Strange, Feral 1.0.3 | **Pendente na 1.3.15.** Ao fechar, o jogo voltou ao modo Manual. O perfil no cache do usuário não resolveu a detecção. O perfil antigo `045E:028E` funcionou na 1.3.10. |
| Repouso e retomada | A reconexão automática funcionou na 1.3.10. A 1.3.15 mantém a recuperação USB e ainda precisa de um novo teste de repouso. |

A kext oferece suporte aos dois analógicos, direcional digital, botões, gatilhos independentes, LEDs de identificação do jogador e dois motores de vibração. Para desligar o controle, segure **Guide** por cinco segundos.

### Limitações e testes pendentes

- **Bateria.** O receptor informa quatro níveis. O perfil do Game Controller exibe as faixas aproximadas de 5%, 40%, 70% e 100%. Ainda falta validar os níveis mais baixos no controle físico.
- **Calibração.** A entrada `LeftXCalibration` do [Info.plist](Xbox360Wireless/Info.plist) vale para um receptor e um slot específicos. Ela afeta qualquer controle emparelhado nesse slot. Outros receptores usam os valores originais do eixo. Confira as leituras do seu controle antes de ajustar os limites.
- **Hardware.** Os IDs `045E:0291` e `045E:02A9` constam nas regras de detecção. Faltam testes com esses receptores, modelos de terceiros e quatro controles simultâneos.

### Compilação e diagnóstico

Use o Xcode com o SDK do macOS e os cabeçalhos do kernel. Execute os [comandos de compilação](#build) na raiz do projeto. Eles geram a kext sem assinatura e o diagnóstico. O carregamento da kext é uma etapa separada e depende da assinatura e da configuração de inicialização do Mac. Carregue apenas uma versão do driver do receptor por vez.

Com a kext carregada, conecte o receptor e ligue o controle. Execute `./build/DiagnosticoControle --check` e procure `X360DriverBuild = 1.3.15`, `045E:02FD` e `extendedGamepad = true`. Veja as [opções de diagnóstico](#diagnosticocontrole) abaixo.

Se o OpenEmu ignorar os botões durante o remapeamento, execute `--neutro` e deixe o controle solto por quatro segundos. O esperado é zero amostras fora da faixa de referência (28.672 a 36.863) em cada eixo. Um analógico que permanece fora dessa faixa pode bloquear a próxima atribuição. O teste preserva a calibração.

## Build

```sh
xcodebuild -project Xbox360Wireless.xcodeproj -scheme Xbox360Wireless \
  -configuration Release -derivedDataPath build \
  ARCHS=x86_64 CODE_SIGNING_ALLOWED=NO build
xcrun swiftc -O DiagnosticoControle.swift -o build/DiagnosticoControle
```

| Artifact / Artefato | Path / Caminho |
| --- | --- |
| Kext | `build/Build/Products/Release/Xbox360Wireless.kext` |
| Bundle ID | `br.com.jonasw8.Xbox360WirelessReceiver` |
| CLI | `build/DiagnosticoControle` |

## DiagnosticoControle

```sh
./build/DiagnosticoControle --check
./build/DiagnosticoControle --neutro
```

| Option / Opção | English | Português |
| --- | --- | --- |
| `--check` | Inspect the receiver, HID profile and Game Controller state. | Consulta o receptor, o perfil HID e o estado do Game Controller. |
| `--neutro` | Measure idle input for four seconds. | Mede o repouso dos comandos por quatro segundos. |
| `--battery` | Show the last battery reading from the receiver. | Mostra a última leitura de bateria do receptor. |
| `--hid-battery` | Wait up to 12 seconds for HID report 04. | Aguarda até 12 segundos pelo relatório HID 04. |
| `--gamecontroller-battery` | Read the battery level exposed by macOS. | Consulta o nível de bateria informado pelo macOS. |
| `--outputs` | Pulse each motor. Connect only one controller. | Aciona cada motor brevemente. Conecte apenas um controle. |
| No option / Sem opção | Monitor input for 20 seconds. | Monitora os comandos por 20 segundos. |

To report an issue, include your macOS version, receiver ID, driver version and steps to reproduce it. Remove serial numbers and device identifiers such as `PhysicalDeviceUniqueID` from logs before posting.

Ao relatar um problema, informe a versão do macOS, o modelo do receptor, a versão da kext e como reproduzir a falha. Antes de publicar os registros, remova números de série e identificadores individuais como `PhysicalDeviceUniqueID`.

## Tests / Testes

Run after building. No receiver is required.

Execute depois da compilação. Os testes dispensam o receptor.

```sh
clang++ -std=c++17 -Wall -Wextra -Werror -I Xbox360Wireless \
  Tests/Validar.cpp -o build/validar
./build/validar
sh Tests/Neutro.sh
/usr/bin/python3 Tests/Perfil.py
```

[Receiver protocol / Protocolo do receptor](Xbox360Wireless/ReceiverProtocol.h) · [HID reports / Relatórios HID](Xbox360Wireless/XboxWirelessReports.h) · [Test results / Resultados dos testes](Tests/Resultados.txt)

## Protocol references / Referências de protocolo

- [Linux xpad](https://github.com/torvalds/linux/blob/master/drivers/input/joystick/xpad.c)
- [xboxdrv wireless controller](https://github.com/xboxdrv/xboxdrv/blob/stable/src/xbox360_wireless_controller.cpp)
- [360Controller wireless HID device](https://github.com/360Controller/360Controller/blob/master/WirelessGamingReceiver/WirelessHIDDevice.cpp)
- [Microsoft XUSB wireless report format](https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-xusbi/05cdabf9-95ef-4e0b-9b11-6c4216702a87)
