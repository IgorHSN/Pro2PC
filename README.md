# Pro2PC

Faz o Nintendo Switch 2 Pro Controller (`057E:2069`) funcionar no Windows por USB ou Bluetooth.
Os jogos veem um controle de Xbox 360 com vibração; emuladores recebem o giroscópio via DSU
(Cemuhook).

## Usar

1. Tenha o driver [ViGEmBus](https://github.com/nefarius/ViGEmBus/releases) instalado.
2. Baixe em [Releases](https://github.com/IgorHSN/Pro2PC/releases) uma das versões:
   - **Instalador** (`-instalador.exe`): cria atalhos e desinstalador; pede administrador.
   - **Portátil** (`-portable.zip`): extraia em uma pasta e abra o `Pro2PC.exe`; não
     instala nada nem pede administrador.
3. **Cabo:** conecte e pronto. **Bluetooth:** segure SYNC por 3 s, até as luzes correrem.
   Não pareie pelas Configurações do Windows: o controle recusa esse tipo de pareamento.

**Desconectar** solta o controle e remove o Xbox virtual sem fechar o app; **Conectar** volta a
procurar (no Bluetooth, segure SYNC de novo). O mesmo comando está no menu da bandeja.

**Tema** alterna entre automático (segue o Windows), claro e escuro. O anel colorido marca o controle
conectado e, para quem navega por Tab, a opção em foco.

Minimizar esconde o app na bandeja; fechar encerra e remove o Xbox virtual. As configurações ficam
em `Pro2PC.ini`, ao lado do executável ou, se a pasta for protegida, em `%LOCALAPPDATA%\Pro2PC`.

### Steam aberta

No cabo, só um programa por vez pode configurar o controle, e a Steam costuma fazer isso primeiro.
O app então entra em **modo compartilhado**: botões, analógicos e vibração funcionam, mas sem
giroscópio nem a calibração de fábrica. Ao fechar a Steam, ele assume o modo completo sozinho.
Para ter o modo completo com a Steam aberta, abra este app e conecte o controle **antes** dela.

Jogos abertos pela Steam podem receber o controle real e o virtual ao mesmo tempo. Se os comandos
saírem dobrados, desative a Entrada Steam no jogo ou esconda o controle real com o HidHide,
liberando o `Pro2PC.exe` nele.

### Giroscópio no Azahar

Na configuração de movimento/toque, escolha `CemuhookUDP`, servidor `127.0.0.1`, porta `26760`,
controle 0. Nos controles, mapeie os botões pelo Xbox 360.

### "Lembrar este PC no controle"

Desligado por padrão. Sem ele, o app não altera o vínculo com o console, mas é preciso segurar SYNC
a cada conexão Bluetooth. Ligado, o controle grava este PC, e o Switch 2 só volta a reconhecê-lo
depois de pareado de novo. Experimental.

## Solução de problemas

`pro2pc-cli.exe probe` mostra o que o Windows enxerga; `pro2pc-cli.exe run` mostra os dados ao
vivo. O registro da última execução fica em `Pro2PC.log`.

| Sintoma | O que fazer |
| --- | --- |
| Interface 1 sem driver WinUSB | Troque de porta/cabo e reconecte; o Windows o instala sozinho |
| Porta DSU em uso | Feche DS4Windows/BetterJoy ou mude `PortaDSU` no `.ini` |
| Analógico anda sozinho | Aumente a zona morta |
| Giroscópio deriva | Apoie o controle na mesa e clique em Calibrar |

## Compilar

`.\build.ps1` (Visual Studio ou Build Tools com C++; nada é baixado). Roda os testes e gera `dist`.
`.\build.ps1 -Release` também gera a versão portátil e o instalador, com o
[Inno Setup 6](https://jrsoftware.org/isinfo.php).
`py tests\cliente_independente.py build\Release\pro2pc-cli.exe` confere, sem o controle, o Xbox
virtual, a vibração e o DSU por fora do app.

## Limites

- O app só lê a memória do controle; nunca envia comandos de escrita, apagamento ou firmware.
- Sem áudio do fone, NFC ou HD Rumble completo (a vibração de Xbox é convertida).
- ZL e ZR são digitais neste controle.
- Um controle por vez.

## Fontes do protocolo

[ndeadly/switch2_controller_research](https://github.com/ndeadly/switch2_controller_research),
[SDL](https://github.com/libsdl-org/SDL/blob/main/src/joystick/hidapi/SDL_hidapi_switch2.c) (zlib),
[maxbruk/switch2pro-bridge](https://github.com/maxbruk/switch2pro-bridge) (MIT),
[jony25/switch2-pro-controller-windows](https://github.com/jony25/switch2-pro-controller-windows) (MIT),
[ViGEmClient](https://github.com/nefarius/ViGEmClient) (MIT). Projeto independente, sem relação com
a Nintendo.
