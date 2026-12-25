# Hardware Tests — inventário e guia de execução

Este diretório reúne projetos ESP-IDF independentes usados para bring-up,
verificação funcional e manutenção controlada de hardware do **YZ INTERNET
RÁDIO**. Cada pasta é uma aplicação autônoma: deve ser compilada a partir de
sua própria raiz, com seu próprio contexto de configuração e dependências.

Este documento é o índice central. O procedimento específico, a pinagem, os
resultados e os riscos de cada teste permanecem no README do respectivo
projeto. Consulte sempre o documento individual antes de compilar ou gravar.

## 1. Regras gerais

### 1.1 Ambiente

A baseline de firmware do projeto é **ESP-IDF 5.5.7**, alvo **ESP32-S3**.
Os projetos que declaram essa baseline devem ser executados com essa versão.
Ative o ambiente antes de usar `idf.py`:

```bash
source /home/fernando/.espressif/v5.5.7/esp-idf/export.sh
idf.py --version
```

A saída deve identificar ESP-IDF 5.5.7. Se o ESP-IDF estiver instalado em
outro caminho, ajuste somente o caminho do script de exportação.

### 1.2 Build, flash e monitor

Em cada projeto:

1. entre no diretório indicado no README individual;
2. configure o alvo ESP32-S3 quando o projeto exigir ou quando for a primeira
   compilação;
3. execute `idf.py build`;
4. confira a porta serial e execute `idf.py -p <PORTA> flash monitor`.

A compilação deve terminar com `Project build complete.`. Build aprovado
não equivale a validação física: somente marque uma validação de hardware
como concluída após observar o comportamento no equipamento e registrar a
evidência correspondente.

### 1.3 Cuidados de gravação e persistência

- Confirme o projeto/diretório atual antes de executar qualquer comando
  `flash`.
- Não execute `erase-flash`, `erase-region` ou comandos de apagamento como
  parte de uma atualização rotineira.
- Alguns testes usam ou modificam a NVS. Leia o README individual e confirme
  se a placa contém dados que precisam ser preservados.
- O teste ConfigManager pode requerer uma NVS limpa para iniciar uma rodada
  nova; o apagamento é uma preparação explícita, não uma etapa entre as fases
  de power cycle.
- O utilitário Wi-Fi Profile Maintenance deve preservar a partição `config`
  e nunca pode ser gravado com apagamento de Flash.
- Não conecte periféricos a GPIOs por suposição. Consulte
  [`docs/GPIO_MAP.md`](../docs/hardware/GPIO_MAP.md) e o README do teste.
- Não trate um firmware de teste isolado como firmware de produção.

## 2. Inventário

| Projeto | Finalidade | Estado documental/funcional | README |
|---|---|---|---|
| [`esp32s3-hello`](esp32s3-hello/) | Smoke test de boot e log serial do ESP32-S3 | Teste básico/histórico; não valida periférico específico | [README](esp32s3-hello/README.md) |
| [`esp32s3-tft`](esp32s3-tft/) | Bring-up do ILI9341, display platform, Boot Splash e UI LVGL | Validado em hardware; componentes promovidos ao firmware integrado | [README](esp32s3-tft/README.md) |
| [`esp32s3-encoder`](esp32s3-encoder/) | Validação isolada do encoder HW-040 | Validação funcional inicial concluída; driver compartilhado | [README](esp32s3-encoder/README.md) |
| [`esp32s3-config`](esp32s3-config/) | Capacidade, persistência, recuperação e fault injection do ConfigManager/NVS | Harness de teste controlado; não é firmware de produção | [README](esp32s3-config/README.md) |
| [`esp32s3-wifi-profile-maintenance`](esp32s3-wifi-profile-maintenance/) | Atualizar o perfil Wi-Fi 1 já existente na NVS `config` | Utilitário operacional de manutenção; uso pontual e controlado | [README](esp32s3-wifi-profile-maintenance/README.md) |
| [`esp32s3-bmp280`](esp32s3-bmp280/) | Scanner I²C e identificação por CHIP ID do módulo BMP280 | Gate 1 executado; CHIP ID `0x58` confirmou BMP280 | [README](esp32s3-bmp280/README.md) |

### 2.1 `esp32s3-hello` — smoke test de inicialização

Aplicação mínima que imprime a identificação do YZ INTERNET RÁDIO e um
contador crescente no monitor serial a cada dois segundos. É útil para
verificar que a cadeia básica de build, gravação, boot e console está
funcionando.

Não testa display, encoder, Wi-Fi, áudio, NVS ou qualquer outro periférico.
Não consome componentes compartilhados do projeto. Consulte
[`esp32s3-hello/README.md`](esp32s3-hello/README.md).

### 2.2 `esp32s3-tft` — display TFT

Aplicação de validação do display ILI9341 de 2,8 polegadas. Usa os
componentes compartilhados em `components/`, incluindo `board_config`,
`display_platform` e `ui`, e as dependências gerenciadas registradas em
`dependencies.lock` (LVGL 9.6.1, `esp_lvgl_port` 2.9.3 e
`esp_lcd_ili9341` 2.1.0).

O teste configura a orientação landscape, inicializa o painel, apresenta a
Boot Splash e executa a transição para a Main UI. O bring-up, as cores, as
orientações, os textos e o ciclo Splash → UI foram validados fisicamente,
conforme o [SDD Display](../docs/subsystems/display/SDD.md).

Pinagem validada registrada no mapa central:

| Sinal | GPIO |
|---|---:|
| TFT RST | 8 |
| TFT DC | 9 |
| TFT CS | 10 |
| TFT MOSI | 11 |
| TFT SCLK | 12 |

A tabela descreve a ligação validada no exemplar de teste. Antes de uma PCB,
ainda é necessário conferir o pinout e o esquemático da placa definitiva.
Consulte [`esp32s3-tft/README.md`](esp32s3-tft/README.md).

### 2.3 `esp32s3-encoder` — encoder HW-040

Aplicação independente para validar o primeiro encoder HW-040. Usa o
componente compartilhado do encoder e registra rotação, sentido, contador e
eventos do botão.

Pinagem validada: CLK GPIO4, DT GPIO5, SW GPIO6, alimentação 3V3 e GND.
O driver foi ajustado para duas transições por detent, polling de 1 ms,
debounce de 30 ms no botão, fila de 16 eventos e inversão de direção no
driver para corresponder ao sentido físico esperado.

A validação funcional inicial da Issue #9 foi concluída. Consulte
[`esp32s3-encoder/README.md`](esp32s3-encoder/README.md) e o
[SDD Encoder](../docs/subsystems/encoder/SDD.md).

### 2.4 `esp32s3-config` — ConfigManager e NVS

Harness de teste do componente ConfigManager. Usa dados sintéticos para
exercitar inclusão, consulta, atualização, remoção, reabertura, power cycle,
recuperação de snapshot anterior após fault injection e 1000 iterações de
atualização.

O teste pode alterar deliberadamente os dados da NVS e deve ser executado em
placa de bancada dedicada. O procedimento de power cycle exige desligamento
físico entre as fases. Não apague a Flash entre a solicitação de desligamento
e a retomada do teste.

Consulte [`esp32s3-config/README.md`](esp32s3-config/README.md) antes de
executar, especialmente as instruções de preparação de uma rodada limpa.

### 2.5 `esp32s3-wifi-profile-maintenance` — manutenção de perfil Wi-Fi

Firmware temporário que atualiza o perfil Wi-Fi `1` na partição NVS `config`
ou o cria quando a configuração está vazia. Não inicializa WiFiService, não
conecta a uma rede e não executa o firmware integrado. Solicita SSID e senha
pelo console USB Serial/JTAG, não ecoa a senha e verifica a persistência após
`deinit → init`.

Este utilitário deve ser gravado sem apagar a Flash. Depois da atualização,
retorne ao diretório `firmware/` e regrave o firmware de produção, também
sem apagar a NVS. Consulte
[`esp32s3-wifi-profile-maintenance/README.md`](esp32s3-wifi-profile-maintenance/README.md)
para o procedimento completo.

## 3. Relação com o firmware integrado

Os projetos em `hardware-tests/` são aplicações de validação independentes.
Quando um subsistema é promovido à arquitetura integrada, seu código
reutilizável reside em `components/` e é consumido por `firmware/`.
O projeto de teste pode permanecer como referência reproduzível de bring-up
ou manutenção, mas não substitui a aplicação integrada.

Situação dos subsistemas relacionados:

- **Display:** `display_platform` e `ui` são componentes compartilhados;
  o teste isolado `esp32s3-tft` permanece como referência de bring-up.
- **Encoder:** o driver compartilhado é exercitado pelo projeto
  `esp32s3-encoder`; a aplicação integrada possui sua própria composição
  com Application Controller e Input Service.
- **ConfigManager:** o teste `esp32s3-config` exercita persistência e
  recuperação em ambiente controlado; não é o firmware de produção.
- **Wi-Fi:** o utilitário de manutenção não substitui WiFiService. Ele apenas
  atualiza credenciais de um perfil existente.
- **Áudio/I²S:** atualmente não há projeto independente em
  `hardware-tests/`. O diagnóstico I²S/PCM5102A é uma opção de engenharia
  do firmware integrado, controlada por
  `CONFIG_YZ_AUDIO_I2S_DIAGNOSTIC` no `menuconfig`. Sua documentação de
  configuração permanece separada no README da raiz.

## 4. Documentação relacionada

- [README principal do projeto](../README.md)
- [SDD geral da arquitetura](../docs/architecture/SDD.md)
- [Mapa centralizado de GPIOs](../docs/hardware/GPIO_MAP.md)
- [SDD Display](../docs/subsystems/display/SDD.md)
- [SDD Encoder](../docs/subsystems/encoder/SDD.md)
- [SDD ConfigManager](../docs/subsystems/config-manager/SDD.md)
- [Issues do projeto](https://github.com/FernandoPucci/yz-internet-radio/issues)

## 5. Manutenção deste inventário

Ao criar, remover ou alterar um projeto de teste:

1. atualize esta tabela e a seção correspondente;
2. mantenha um README individual com objetivo, escopo, pinagem quando
   validada, ambiente, build/flash, resultados e riscos;
3. adicione no README individual um link de retorno para este inventário;
4. atualize os SDDs e o mapa de GPIOs quando houver mudança de decisão ou
   validação;
5. diferencie build aprovado de validação física e registre a evidência
   correspondente;
6. não mova automaticamente uma aplicação de teste para o firmware de
   produção sem revisar interfaces, ownership e arquitetura.
