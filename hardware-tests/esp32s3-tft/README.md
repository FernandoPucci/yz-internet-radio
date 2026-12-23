# ESP32-S3 TFT — ILI9341, Boot Splash e LVGL

[← Inventário central de Hardware Tests](../README.md)

## Objetivo

Aplicação ESP-IDF independente para bring-up e validação do display TFT de
2,8 polegadas com controlador ILI9341. O projeto exercita os componentes
compartilhados de configuração de placa, plataforma de display e interface
LVGL, mantendo um ponto de entrada de aplicação próprio para o teste isolado.

O resultado deste trabalho foi promovido aos componentes compartilhados
utilizados pelo firmware integrado. O projeto isolado permanece como
referência de validação e reprodução do subsistema.

## Escopo funcional

O fluxo de inicialização implementado é:

1. registra o início da aplicação e a versão do ESP-IDF;
2. registra informações de heap interno e PSRAM;
3. inicializa `display_platform`;
4. configura o display em landscape;
5. inicia a Boot Splash sem bloquear a inicialização principal;
6. aguarda o deadline da Splash em tarefa própria;
7. solicita uma única transição para a Main UI;
8. marca a UI como pronta somente após inicialização bem-sucedida.

A Main UI utiliza LVGL 9 e `esp_lvgl_port`. A Splash e a interface principal
são implementadas nos componentes compartilhados em `components/ui`.

O teste não implementa Wi-Fi, streaming, AudioEngine ou reprodução de áudio.

## Hardware e pinagem validada

- MCU de referência: ESP32-S3-WROOM-1 N16R8.
- Display: TFT 2,8 polegadas, controlador ILI9341.
- Resolução lógica de trabalho: 320 × 240 em landscape.
- Interface: SPI, modo write-only no bring-up documentado; MISO/SDO não é
  utilizado pelo caminho validado.
- Host SPI: SPI2.
- Clock SPI configurado: 10 MHz.
- Formato de cor/configuração: BGR, com `swap_bytes=true` no caminho LVGL.

| Sinal do display | GPIO ESP32-S3 |
|---|---:|
| RST | 8 |
| DC | 9 |
| CS | 10 |
| MOSI | 11 |
| SCLK | 12 |

A pinagem está registrada como validada em
[`docs/GPIO_MAP.md`](../../docs/hardware/GPIO_MAP.md). Isso representa o exemplar e
a montagem usados nos testes. Antes de consolidar uma PCB, confira o pinout
do módulo ESP32-S3 e o esquemático da placa definitiva.

Não há touch ou microSD integrados ao fluxo deste teste. O sinal SDO/MISO
permanece desconectado no modo write-only validado.

## Dependências e configuração

O projeto consome os componentes compartilhados do repositório por meio de
`EXTRA_COMPONENT_DIRS`:

- `board_config`;
- `display_platform`;
- `ui`.

As dependências gerenciadas estão fixadas em `dependencies.lock`:

| Componente | Versão |
|---|---:|
| ESP-IDF | 5.5.7 |
| `espressif/esp_lcd_ili9341` | 2.1.0 |
| `espressif/esp_lvgl_port` | 2.9.3 |
| `lvgl/lvgl` | 9.6.1 |

O arquivo `sdkconfig.defaults` configura Flash de 16 MB e PSRAM octal
ESP-PSRAM64, coerentes com o módulo N16R8 usado no projeto.

## Ambiente, build e gravação

Ative ESP-IDF 5.5.7 e execute a partir da raiz do repositório:

```bash
source /home/fernando/.espressif/v5.5.7/esp-idf/export.sh
cd hardware-tests/esp32s3-tft
idf.py --version
idf.py set-target esp32s3
idf.py build
idf.py -p <PORTA> flash monitor
```

Substitua `<PORTA>` pela porta serial da placa. A primeira configuração
pode executar o Component Manager para obter as dependências declaradas no
manifesto e registradas no lockfile. O critério de build aprovado é
`Project build complete.`.

Não execute comandos de apagamento de Flash como parte do procedimento
normal de gravação. Este teste não requer apagar a NVS do produto.

## Resultado esperado

- Inicialização do painel sem erros relevantes de SPI/LCD.
- Boot Splash apresentada durante aproximadamente cinco segundos.
- Transição única para a Main UI.
- Interface landscape 320 × 240.
- Textos e fontes em português legíveis.
- Cores corretas, sem faixas, tearing ou corrupção durante as atualizações.
- Logs confirmando a prontidão da Main UI e a conclusão da transição.

A UI de teste utiliza placeholders neutros, como `Nenhuma emissora selecionada`
e `Aguardando configuração`; não apresenta estação, bitrate, RSSI ou estado
de reprodução fictícios.

## Validação registrada

O SDD do subsistema registra o bring-up físico, as cinco cores, as duas
orientações, as dimensões lógicas, a exibição de texto, as atualizações
repetidas e a transição Splash → UI. A versão final descrita no SDD foi
observada sem artefatos, travamento ou reset durante a estabilidade prolongada.

Consulte o histórico e os critérios completos em
[`docs/subsystems/display/SDD.md`](../../docs/subsystems/display/SDD.md),
especialmente as seções de implementação, estratégia de testes, evidências e
critérios de aceite.

## Diagnóstico de problemas

- **Tela branca ou sem imagem:** confira alimentação, GND, continuidade e
  sinais SPI; backlight sozinho não comprova comunicação funcional.
- **Cores trocadas:** não altere RGB/BGR ou byte swap por tentativa. Compare
  com os parâmetros documentados no SDD e com a montagem validada.
- **Dimensões/orientação incorretas:** confira a configuração landscape e a
  implementação compartilhada de `display_platform`.
- **Falha de build/dependências:** confirme ESP-IDF 5.5.7, alvo ESP32-S3 e
  `dependencies.lock`; não atualize dependências sem validar compatibilidade.

## Relação com o firmware integrado

O teste isolado exercita os mesmos componentes compartilhados usados pelo
firmware integrado. Ele não é o firmware de produção e não deve ser usado
para avaliar Wi-Fi, streaming ou áudio.

A especificação do subsistema está em
[`docs/subsystems/display/SDD.md`](../../docs/subsystems/display/SDD.md);
a atribuição de sinais está em
[`docs/GPIO_MAP.md`](../../docs/hardware/GPIO_MAP.md). O inventário de todos os
projetos de teste está em [`hardware-tests/README.md`](../README.md).
