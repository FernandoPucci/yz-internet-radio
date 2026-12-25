# SDD — Subsistema Display TFT de 2,8"

- **Status:** bring-up físico, orientação, texto, Boot Splash e UI LVGL
  observados no display; ajustes finais implementados, build final aprovado,
  ciclo Splash → UI confirmado no hardware e estabilidade visual prolongada
  confirmada
- **Issue:** [#7 — Inicializar display TFT de 2,8 polegadas](https://github.com/FernandoPucci/yz-internet-radio/issues/7)
- **Branch de referência:** `feature/issue-7-main-ui`
- **Commit-base:** `d420745`
- **Framework alvo:** ESP-IDF 5.5.7
- **Alvo:** ESP32-S3
- **Documento do subsistema:** `docs/subsystems/display/SDD.md`.
- **Escopo deste documento:** especificação do subsistema Display, incluindo o bring-up mínimo do LCD e a extensão
  posterior com Boot Splash e prova de UI LVGL.

> Este documento separa evidência de hipótese. Nenhuma sequência de inicialização de
> controlador será implementada enquanto o controlador real não tiver evidência
> suficiente.

## 1. Contexto

O projeto YZ INTERNET RÁDIO prevê uma interface visual em display TFT colorido e
registra a Issue #7 para identificar, inicializar e validar esse subsistema em
bancada. O escopo original desta documentação foi o bring-up mínimo: comunicação
SPI, desenho controlado, orientação e texto antes de qualquer integração gráfica.

Após a validação desse bring-up, a branch foi estendida com a Boot Splash e uma
prova de UI LVGL. Essa extensão não transforma a tela em um rádio funcional:
Wi-Fi, seleção de emissora, streaming e áudio continuam fora desta etapa.

O repositório contém documentação arquitetural, a referência visual da splash e
artefatos locais de uma prova de conceito anterior. Não há, no commit-base,
`CMakeLists.txt`, `main/` ou componente de firmware versionado para o display.
O diretório local `hardware-tests/esp32s3-hello` contém apenas `sdkconfig` e
`build/` gerados/ignorados. Portanto, a implementação deverá ser criada de forma
isolada e incremental após esta revisão.

## 2. Objetivo

Preparar um firmware mínimo, compilável com ESP-IDF 5.5.7, que:

1. inicialize o barramento SPI com a pinagem física confirmada;
2. use o driver nativo `esp_lcd` e o componente específico do controlador somente
   depois da identificação do controlador;
3. configure resolução, formato de pixel e orientação conforme documentação do
   controlador confirmado;
4. apresente padrões sólidos vermelho, verde, azul, branco e preto;
5. tente apresentar texto curto por um rasterizador mínimo, se isso não exigir
   uma dependência desnecessária;
6. registre parâmetros e erros no monitor serial;
7. mantenha o projeto isolado do firmware final;
8. como extensão posterior, apresente a Boot Splash e a prova de UI LVGL sem
   introduzir dependências fictícias de Wi-Fi, áudio ou emissoras.

## 3. Rastreabilidade da Issue #7

| ID | Requisito/decisão | Relação com #7 | Estado |
|---|---|---|---|
| R-01 | Identificar o controlador real antes da inicialização | Critério de aceite: modelo/controlador identificado | **Confirmado pelo usuário e validado no display** |
| R-02 | Validar interface SPI e pinagem em bancada | Escopo e critérios de aceite | **Confirmado pelo usuário após teste físico** |
| R-03 | Usar ESP-IDF 5.5.7 | Diretriz desta subetapa | **Confirmado no build** |
| R-04 | Preferir `esp_lcd` | Diretriz técnica desta subetapa | **Selecionado** |
| R-05 | Desenhar cores sólidas e validar atualização | Critérios de cores e atualização | **Confirmado pelo usuário após teste físico** |
| R-06 | Validar orientação e dimensões | Critério de aceite | **Confirmado após teste físico** |
| R-07 | Exibir texto simples, se possível | Critério de aceite | **Confirmado após teste físico** |
| R-08 | Registrar logs úteis | Diretriz de implementação | **Confirmado no monitor serial** |
| R-09 | Não integrar LVGL nem splash no bring-up original | Escopo explicitamente reduzido | **Concluído no bring-up; extensão posterior registrada** |
| R-10 | Alimentar e gravar pelo mesmo USB-C, sem fonte externa | Estado e plano de bancada informados | **Confirmado como procedimento** |
| R-11 | Não apresentar emissora, bitrate, Wi-Fi ou RSSI fictícios | Diretriz da revisão final | **Implementado e observado; estabilidade prolongada confirmada** |
| R-12 | Transicionar da Splash uma única vez após prazo mínimo e display pronto | Critério da Issue #7 | **Confirmado no log final e na estabilidade prolongada** |

## 4. Estado de evidências

### 4.1 Confirmado

Informações observadas ou informadas e validadas pelo usuário:

- Módulo controlador: **ESP32-S3-WROOM-1 N16R8**.
- Flash do módulo: **16 MB**; PSRAM: **8 MB**.
- Placa de desenvolvimento: variante genérica; fabricante e modelo da PCB
  ainda não identificados.
- Ambiente de desenvolvimento informado: Ubuntu 22.04, VS Code e ESP-IDF
  **5.5.7**.
- Um primeiro firmware já foi compilado, gravado e executado; a comunicação
  serial já foi validada.
- Porta serial observada anteriormente: `/dev/ttyACM0`; deve ser descoberta
  novamente no momento do teste.
- Display marcado `2.8" TFT SPI 240x320 V1.2`, com resolução indicada de
  **240 × 320**, interface SPI e conector de 14 pinos.
- O anúncio/documentação de compra informado pelo usuário identifica o
  controlador como **ILI9341**.
- O módulo não possui touchscreen nesta unidade; U2 está sem componente.
- O slot microSD existe, mas está fora desta etapa.
- O backlight acendeu no teste de alimentação.
- Com o backlight ligado, foi medida aproximadamente **3,3 V entre VCC e GND**.
- J1 foi fechado por solda, com continuidade verificada entre os pads.
- A alimentação atual é feita do pino 3V3 da placa ESP32-S3, alimentada pelo
  mesmo cabo USB-C conectado ao computador.
- VCC e GND estão ligados conforme a montagem validada.
- Pinagem dos fios efetivamente conectados:

  | Sinal | GPIO |
  |---|---:|
  | SCK | 12 |
  | SDI/MOSI | 11 |
  | CS | 10 |
  | DC | 9 |
  | RESET | 8 |
  | SDO/MISO | não conectado |

- `LED` não deverá ser alterado sem necessidade; o backlight já está aceso.
- Não devem ser conectados sinais de touch (`T_IRQ`, `T_DO`, `T_DIN`, `T_CS`,
  `T_CLK`) nem sinais do microSD.
- No repositório, o `sdkconfig` gerado localmente registra:
  - `CONFIG_IDF_INIT_VERSION="5.5.7"`;
  - `CONFIG_IDF_TARGET="esp32s3"`;
  - console UART 0 a 115200, com USB Serial/JTAG secundário habilitado;
  - nível de log padrão INFO.
- A branch de trabalho foi criada a partir de `master` atualizado em
  `6fe77c01c716687ffbb03c2f29ac7dd7b126f6d0`.
- O projeto isolado foi configurado e compilado com ESP-IDF **5.5.7**.
- O Component Manager resolveu `espressif/esp_lcd_ili9341` na versão **2.1.0**.
- A configuração do projeto de teste registra flash de **16 MB** e PSRAM
  **octal ESP-PSRAM64**, coerentes com o módulo N16R8 informado.

### 4.2 Hipóteses e parâmetros inicialmente selecionados

- **H-01 — ILI9341:** a identificação foi confirmada pelo usuário com base no
  anúncio/documentação de compra e validada pelo funcionamento do exemplar.
- **H-02 — ST7789 ou outro controlador:** referências públicas para o mesmo
  texto de PCB também mencionam ST7789 e outras variantes; não há evidência
  suficiente para escolher entre elas.
- **H-03 — Driver:** `espressif/esp_lcd_ili9341` 2.1.0 foi selecionado e
  compilou com ESP-IDF 5.5.7.
- **H-04 — Barramento:** `SPI2_HOST`, modo SPI 0 e clock de 10 MHz foram
  confirmados pelo funcionamento físico do painel.
- **H-05 — Formato:** 16 bpp, bytes RGB565 em ordem MSB-first e componentes
  BGR foram confirmados fisicamente; os offsets não foram alterados e as
  transformações de orientação foram confirmadas visualmente.

Referências públicas consultadas para delimitar as hipóteses, não para
confirmá-las:

- [Componente `esp_lcd_ili9341` no ESP Component Registry](https://components.espressif.com/components/espressif/esp_lcd_ili9341)
- [Exemplo SPI LCD do ESP-IDF](https://github.com/espressif/esp-idf/tree/master/examples/peripherals/lcd/spi_lcd_touch)
- [Referência pública que relata ILI9341/ST7789 para a inscrição V1.2](https://note.com/tomoac/n/ne5e67a8a5e9)
- [Discussão pública sobre a ausência de documentação única para a PCB V1.2](https://forum.arduino.cc/t/solved-cabling-a-2-8-tft-spi-240x320-v1-2-display-to-an-arduino-mega-or-uno/1176294)
- [Padrão de fontes do display TFT](../../display/DISPLAY_FONT_STANDARD.md)

### 4.3 Pendente

- Datasheet, esquema ou documentação do fabricante da unidade física.
- Identificação inequívoca da placa de desenvolvimento e seu esquemático.
- Conflitos com periféricos futuros ou com firmware existente; a busca no
  código disponível não encontrou atribuições para GPIOs 8–12, mas não há
  firmware-fonte versionado para provar disponibilidade sistêmica.
- Possibilidade de leitura de ID: SDO/MISO não está conectado no estado atual.
- Consumo do display e corrente fornecida pelo regulador da placa ESP32-S3.
- Confirmação explícita de estabilidade visual prolongada da UI do commit
  `e6c92c5`, após permanecer em operação por alguns minutos.

## 5. Escopo

### Incluído

- Projeto de teste isolado para ESP32-S3.
- Inicialização de SPI e sinais CS/DC/RESET.
- Inicialização de LCD somente após identificação documentada.
- Preenchimento de tela com cinco cores sólidas em sequência temporizada.
- Texto curto usando fonte bitmap 5x7 local, sem dependência adicional.
- Logs seriais de estado, parâmetros e erros.
- Build, flash e monitor pela USB-C do computador.
- Documentação dos resultados observados pelo usuário.
- Extensão posterior com Boot Splash RGB565 e UI LVGL em landscape 320 × 240,
  sem afirmar funcionalidades de rádio.

### Excluído

- No bring-up original, LVGL, Boot Splash Screen e a tela principal ficaram
  fora do escopo; a extensão posterior documentada nas seções seguintes inclui
  uma prova mínima desses elementos.
- Tela funcional definitiva do rádio.
- Wi-Fi, streaming, Audio Engine, encoder e BMP280.
- Touchscreen.
- MicroSD.
- Controle dinâmico do backlight, salvo diagnóstico necessário.
- Fonte externa, alteração adicional de J1 ou aumento de tensão.

## 6. Requisitos funcionais

| ID | Requisito | Critério de verificação |
|---|---|---|
| RF-01 | Inicializar o SPI nos GPIOs 12/11/10/9/8 conforme tabela validada | Log da configuração e observação de funcionamento sem remapeamento |
| RF-02 | Não enviar comandos específicos antes de confirmar o controlador | Revisão do SDD e do código antes do flash |
| RF-03 | Resetar e inicializar o controlador pela sequência documentada | Log sem erro e imagem controlada no painel |
| RF-04 | Configurar a resolução física correta | Imagem sem deslocamento e dimensões confirmadas |
| RF-05 | Exibir vermelho, verde, azul, branco e preto uniformes | Observação física de cada padrão |
| RF-06 | Atualizar padrões repetidamente sem travamento | Ciclo contínuo observado no monitor e display |
| RF-07 | Testar portrait e landscape quando suportado | Dimensões lógicas e orientação registradas |
| RF-08 | Exibir texto curto, se a etapa de cores for aprovada | Texto legível em posições conhecidas |
| RF-09 | Registrar falhas sem ocultar códigos de erro | Log serial capturado pelo usuário |

## 7. Requisitos não funcionais

- **NFR-01 — Versão:** preservar ESP-IDF 5.5.7; não usar Arduino Core,
  TFT_eSPI ou Arduino_GFX sem nova discussão e aprovação.
- **NFR-02 — Isolamento:** o projeto de display permanece isolado da arquitetura
  do rádio; a extensão LVGL é uma prova local e não implementa seus subsistemas.
- **NFR-03 — Segurança elétrica:** manter 3V3, GND, J1 e USB-C conforme a
  montagem validada; não paralelizar fontes.
- **NFR-04 — Reprodutibilidade:** registrar commit, versão do IDF, dependências,
  configuração SPI e comando usado.
- **NFR-05 — Diagnóstico:** erros devem identificar a fase (SPI, painel,
  desenho ou atualização), com parâmetros relevantes.
- **NFR-06 — Parada segura:** em caso de falha, não testar sequências aleatórias,
  não aumentar tensão e não trocar GPIOs sem evidência.
- **NFR-07 — Recursos:** evitar dependências gráficas grandes para um teste de
  cor; qualquer dependência adicional deverá ser justificada.

## 8. Hardware e alimentação

### 8.1 Pinagem de teste

| Display | ESP32-S3 | Estado |
|---|---:|---|
| SCK | GPIO 12 | Confirmado pelo usuário; disponibilidade na PCB pendente |
| SDI/MOSI | GPIO 11 | Confirmado pelo usuário; disponibilidade na PCB pendente |
| CS | GPIO 10 | Confirmado pelo usuário; disponibilidade na PCB pendente |
| DC | GPIO 9 | Confirmado pelo usuário; disponibilidade na PCB pendente |
| RESET | GPIO 8 | Confirmado pelo usuário; disponibilidade na PCB pendente |
| SDO/MISO | — | Não conectado intencionalmente |
| LED | — | Backlight já aceso; não alterar |
| VCC | 3V3 | Alimentação validada em bancada pelo usuário |
| GND | GND | Ligado |

### 8.2 J1 e regulador

J1 está fechado por solda. A continuidade e o funcionamento observado foram
registrados como evidência da montagem atual, não como prova da topologia
completa do circuito. A marcação visual de U1 como `662K` não é identificação
inequívoca de componente. O SDD não registra XC6206P332, AMS1117 ou qualquer
corrente nominal como fato confirmado.

O consumo do display não foi medido. O firmware não deve alterar a alimentação,
J1 ou LED para tentar corrigir uma falha de comunicação.

## 9. Arquitetura proposta

### 9.1 Organização

Organização do hardware test de bring-up/prova e dos componentes promovidos:

```text
hardware-tests/esp32s3-tft/
├── CMakeLists.txt
├── sdkconfig.defaults
├── main/
│   ├── CMakeLists.txt
│   ├── main.c
│   └── (consome components/)
components/
├── board_config/
├── display_platform/
└── ui/
```

O projeto é autônomo, fácil de remover ou promover depois. O `build/`,
`sdkconfig` e `managed_components/` são artefatos gerados e ignorados; o
`dependencies.lock` é mantido para reprodutibilidade. O `build/` existente do
`esp32s3-hello` não foi tratado como fonte. A promoção para `components/` foi
feita para que o firmware integrado e o hardware test usem os mesmos drivers.

### 9.2 Camadas

1. **Configuração:** constantes de GPIO, host SPI e parâmetros aprovados,
   concentradas em um único arquivo.
2. **SPI bus:** `spi_bus_initialize()` com MOSI/SCK; MISO permanece
   desabilitado enquanto não houver fio.
3. **Panel IO:** `esp_lcd` SPI com CS e DC.
4. **Controller panel:** componente específico escolhido após identificação,
   incluindo reset e sequência de init documentada.
5. **Pattern runner:** desenho de retângulo preenchido e transição
   temporizada.
6. **Text renderer:** fonte bitmap local 5x7, sem LVGL, somente após as cores.
7. **LVGL port:** `esp_lvgl_port` sobre `esp_lcd`, com buffers parciais DMA,
   callback de conclusão de transferência e `lv_display_flush_ready()`.
8. **Boot Splash:** asset RGB565 independente, exibido antes do registro do
   display LVGL e com transição temporizada em tarefa própria.
9. **Tela principal:** objetos LVGL criados somente após a Splash, protegidos
   pelo mutex do `esp_lvgl_port`.
10. **Diagnóstico:** `ESP_LOGI/W/E` para etapas, versão, parâmetros, memória e
    erros.

### 9.3 Ownership de LVGL na arquitetura integrada

Na integração ao firmware principal, o componente UI é o único proprietário
lógico do acesso a objetos e APIs LVGL. O Application Controller, drivers,
Input Service e serviços de domínio não podem chamar LVGL nem atualizar widgets
diretamente. Atualizações externas devem chegar à UI por mensagens/eventos ou
snapshots de estado publicados pela aplicação. O mecanismo de sincronização do
esp_lvgl_port continua obrigatório para o contexto autorizado de UI e para as
operações de flush; o mutex do port não autoriza que qualquer componente passe
a manipular widgets fora do contrato da UI.

O hardware test atual permanece uma aplicação isolada e pode ter sua própria
organização de tarefas. A regra de ownership acima é o contrato para a
arquitetura integrada descrita no [SDD geral](../../architecture/SDD.md).

### 9.4 Ciclo de inicialização proposto

1. Imprimir versão do firmware, alvo, versão do IDF e pinagem.
2. Validar que a configuração foi compilada para ESP32-S3.
3. Inicializar o host SPI e registrar sucesso/erro.
4. Criar o IO SPI do LCD.
5. Criar o painel do controlador **somente após R-01**.
6. Executar reset e init conforme datasheet/componente confirmado.
7. Configurar resolução, bpp, ordem de cor e orientação documentados.
8. Ligar o painel por API do driver, sem controlar o LED nesta etapa.
9. Executar os padrões de cores.
10. Executar orientação/texto apenas se os padrões forem aprovados.

Até R-01, os passos 5–8 são bloqueados. Uma tela branca com backlight não será
interpretada como prova de comunicação.

## 10. Identificação do controlador — gate obrigatório

Antes do código específico, seguir esta ordem:

1. Procurar marcação no CI, FPC, verso da placa, etiqueta, anúncio original,
   datasheet ou esquema do fornecedor.
2. Comparar a revisão física V1.2 e a pinagem de 14 pinos com a documentação
   encontrada, sem assumir que módulos com a mesma inscrição são idênticos.
3. Confirmar se o fabricante informa o controlador e a sequência de init.
4. Avaliar leitura de ID pela interface SPI. Isso exigiria conectar SDO/MISO
   temporariamente e documentar a alteração física antes de fazê-la; não será
   presumida nesta subetapa.
5. Se restarem dois controladores plausíveis, parar e apresentar as alternativas
   ao usuário. Não selecionar uma sequência por tentativa e erro.

Possíveis resultados:

- **Evidência suficiente para ILI9341:** avaliar `espressif/esp_lcd_ili9341`
  e seu exemplo; ainda realizar build no IDF 5.5.7.
- **Evidência suficiente para outro controlador:** selecionar o componente
  `esp_lcd` correspondente, se existir, e documentar a versão.
- **Sem identificação:** não implementar init específica; solicitar foto,
  datasheet, link do fornecedor ou confirmação adicional.

## 11. Dependências

| Dependência | Estado | Regra |
|---|---|---|
| ESP-IDF 5.5.7 | Confirmado no `sdkconfig` local; `idf.py` não está no PATH desta sessão | Ativar o ambiente correto antes do build |
| `esp_lcd` | Driver nativo proposto | Usar APIs da linha 5.5.7 |
| `espressif/esp_lcd_ili9341` | Selecionado, versão 2.1.0 | Compilado e validado no display com ESP-IDF 5.5.7 |
| `espressif/esp_lvgl_port` | Integrado, versão 2.9.3 | Port oficial sobre `esp_lcd`; versão fixada no lock |
| `lvgl/lvgl` | Integrado, versão 9.6.1 | UI em modo partial RGB565 |
| TFT_eSPI / Arduino_GFX | Fora do escopo | Não adicionar sem aprovação |
| Fonte de texto | Integrado | Liberation Sans e DejaVu Sans Bold convertidas para LVGL |

## 12. Build, flash e monitor

O ambiente foi ativado e os comandos de configuração/build foram executados:

```bash
# em um shell com ESP-IDF 5.5.7 ativado
idf.py --version
ls /dev/ttyACM*
idf.py set-target esp32s3       # somente se necessário após revisar configuração
idf.py build
idf.py -p /dev/ttyACM<N> flash monitor
```

Resultados do build anterior do bring-up:

- O firmware foi compilado, gravado e executado pela USB-C em `/dev/ttyACM0`;
  o monitor confirmou as sequências de portrait e landscape sem erro serial.
- A validação visual anterior confirmou cores, orientação, dimensões e texto.

Resultado do build desta revisão:

- `idf.py --version`: **ESP-IDF v5.5.7**.
- Target efetivo: **ESP32-S3**, conforme `sdkconfig`.
- `idf.py build`: concluído sem erros.
- Firmware gerado: `build/esp32s3_tft_ui.bin`, **766.320 bytes**
  (`0xBB170`).
- Bootloader gerado: **20.560 bytes** (`0x5050`).
- Tamanho da menor partição de aplicação: **1 MiB**; firmware deixou
  `0x44E90` bytes livres (**27%**).
- `idf.py size`: código flash 405.158 bytes, dados flash 268.336 bytes,
  DIRAM 145.191 bytes e imagem total de 766.197 bytes no relatório de tamanho.
- Flash configurado: modo DIO, 80 MHz, **16 MB**; PSRAM octal ESP-PSRAM64.
- Warnings relevantes: o IDF informou que `esp_blockdev` não contém
  `CMakeLists.txt` e que faltava uma opção Kconfig, mas o CMake regenerou o
  projeto e o build terminou com sucesso. Nenhum warning de compilação C foi
  emitido para os arquivos alterados.
- Flash e monitor do commit `e6c92c5` foram executados pelo usuário no
  hardware. O log confirmou Splash de **5009 ms**, transição única, UI pronta
  e ausência do warning de callback sobrescrito.

Primeiro teste físico realizado pelo usuário:

- Inicialização SPI/LCD funcionou.
- O display apresentou padrões de cor.
- Foi observada inversão aparente entre os padrões verde e azul.
- O diagnóstico identificou ordem de bytes RGB565 incompatível com o buffer
  `uint16_t` em little-endian.
- A correção foi aplicada com `SPI_SWAP_DATA_TX(..., 16)` e recompilada com
- sucesso.
- O segundo teste físico mostrou vermelho e azul trocados, confirmando que o
  exemplar usa ordem de componentes BGR; a configuração foi ajustada para
  `LCD_RGB_ENDIAN_BGR`.
- Após o ajuste BGR, o usuário confirmou que vermelho, verde, azul, branco e
  preto correspondem aos logs e são exibidos corretamente.

Regras:

- confirmar a porta no momento do teste; não fixar `/dev/ttyACM0` sem verificar;
- fechar o monitor antes de uma nova gravação, se necessário;
- usar o mesmo cabo USB-C para alimentação da placa e gravação;
- não usar fonte externa no display;
- não executar `erase-flash` sem motivo técnico claro e autorização;
- registrar a saída de `idf.py --version`, build e monitor.

### Implementação desta etapa

O bring-up agora executa, em ciclo contínuo e isolado:

- portrait com área lógica de **240 × 320**, usando `swap_xy=false`;
- portrait com `mirror_x=false` e `mirror_y=true`;
- landscape com área lógica de **320 × 240**, usando `swap_xy=true`,
  `mirror_x=false` e `mirror_y=false`;
- os cinco padrões de cor em cada orientação;
- texto bitmap local 5x7, ampliado 3x, em `(10, 10)`, com os rótulos
  `PORTRAIT` e `LANDSCAPE`.

O buffer de linha SPI foi dimensionado pela maior dimensão lógica
(`320 × 2` bytes), sem alterar GPIOs, alimentação ou frequência.

Validação física concluída: as cinco cores permaneceram corretas, as duas
orientações apresentaram as dimensões lógicas esperadas, os textos ficaram
legíveis na posição conhecida e as atualizações repetidas não apresentaram
corrupção.

### Implementação da UI LVGL

A implementação compartilhada mantém a inicialização do painel em
`components/display_platform/display_platform.c` e separa as responsabilidades:

- `boot_splash.c`: desenha o asset RGB565 validado e inicia a contagem de cinco
  segundos sem bloquear a tarefa principal durante a espera; a espera usa um
  deadline absoluto para compensar a quantização do tick;
- `main_ui.c`: inicializa o `esp_lvgl_port` e registra o display lógico
  landscape de 320 × 240 somente na transição;
- `display_platform.c`: preserva SPI2, 10 MHz, BGR, GPIOs 8–12 e o callback
  do LVGL como proprietário da conclusão de flush; a Splash aguarda a fila SPI
  por uma barreira síncrona antes de reutilizar sua linha DMA;
- `main_ui.c`: usa dois buffers LVGL DMA parciais de 24 linhas, com
  `swap_bytes=true`. O `esp_lvgl_port` é o único proprietário do callback de
  flush depois da transição;
- `components/ui/fonts/`: contém subconjuntos 4 bpp de Liberation Sans Regular 16 px,
  Bold 20 px, Bold Italic 18 px e DejaVu Sans Bold 14 px. Os subconjuntos
  incluem ASCII e os caracteres portugueses definidos no padrão.

A tela é deliberadamente uma prova de layout sem estado falso de rádio:
`Nenhuma emissora selecionada` e `Aguardando configuração`. Nesta revisão, a
área inferior passou a mostrar somente `Wi-Fi: não configurado` e
`Reprodução: parada`; não há nome de emissora, bitrate ou RSSI fictícios.

A UI LVGL já foi observada no display físico conforme a evidência visual
fornecida pelo usuário. O commit `e6c92c5` foi gravado e o ciclo completo
Splash → UI foi confirmado no monitor serial; a estabilidade visual
prolongada desta versão também foi confirmada sem artefatos, travamento ou
reset.

Na Issue #22, os mesmos componentes promovidos foram gravados no firmware
integrado. O usuário confirmou o boot integrado, a apresentação da Splash/UI
e o ajuste de posicionamento de `Aguardando configuração`. Os logs completos
dessa execução não estão versionados.

### Observação sobre a configuração local

O `sdkconfig.defaults` do teste foi configurado para ESP-IDF 5.5.7, alvo
ESP32-S3, flash de **16 MB** e PSRAM **octal ESP-PSRAM64**, coerentes com o
ESP32-S3-WROOM-1 N16R8 informado.

## 13. Estratégia de testes

### Teste A — pré-verificação

- confirmar ESP-IDF 5.5.7 no ambiente ativo;
- verificar os GPIOs 8–12 no esquemático da placa, quando a placa for
  identificada;
- conferir a ligação física da tabela;
- confirmar ausência de MISO, touch e microSD;
- confirmar VCC/GND, J1 e USB-C sem fonte paralela;
- revisar controlador, host SPI e parâmetros antes do flash.

### Teste B — inicialização

- build sem erros;
- flash pela USB-C;
- monitor serial aberto;
- logs de SPI, IO e painel sem erro;
- observar transição de backlight/tela branca para imagem controlada.

### Teste C — cores

- vermelho uniforme;
- verde uniforme;
- azul uniforme;
- branco uniforme;
- preto uniforme;
- sem faixas, deslocamento ou corrupção;
- repetição sem travamento.

### Teste D — orientação e texto

- portrait e landscape, conforme o controlador suportar;
- largura/altura lógica registradas;
- texto curto em posições conhecidas;
- atualização repetida sem corrupção.

### Teste E — UI LVGL

- conferir a Splash por pelo menos aproximadamente cinco segundos;
- conferir a transição única para `INFORMAÇÕES DO RÁDIO`;
- conferir `Nenhuma emissora selecionada`, `Aguardando configuração`,
  `Wi-Fi: não configurado` e `Reprodução: parada`;
- verificar texto português e quatro estilos de fonte;
- confirmar landscape 320 × 240 sem rotação por software;
- confirmar cores corretas com `LCD_RGB_ENDIAN_BGR` e `swap_bytes=true`;
- repetir invalidações e flushes sem faixas amarelas, tearing ou corrupção;
- registrar heap interno/PSRAM, watchdog, brownout e erros seriais.

Cada teste físico deve ser marcado como concluído somente após observação e
relato do usuário. Build local, log ou backlight sozinho não conclui o teste.

### Evidências separadas

- **Testes físicos anteriores confirmados pelo usuário:** inicialização do
  ILI9341, cores, orientação, dimensões, texto bitmap e atualizações repetidas;
  a UI LVGL também foi observada no display conforme a evidência visual
  fornecida.
- **Esta execução:** placeholders neutros, condição explícita de prontidão,
  transição única sem polling permanente e tratamento de erro foram
  implementados; o build foi concluído com ESP-IDF 5.5.7.
- **Validação física do commit `33c199e`:** o usuário confirmou que o ciclo
  passou integralmente, incluindo Splash, transição e UI sem artefatos. O log
  registrou `elapsed_ms=4990` e o warning de callback sobrescrito.
- **Validação física do commit `e6c92c5`:** o usuário gravou o firmware e
  enviou logs com `elapsed_ms=5009`, `main UI readiness confirmed` e
  `main UI transition completed`, sem warning de callback sobrescrito. A
  estabilidade visual prolongada foi confirmada sem artefatos, travamento ou
  reset.

## 14. Critérios de aceite desta subetapa

- [x] Controlador identificado por evidência documental e validado no exemplar.
- [x] Driver `esp_lcd` e componente compatível com IDF 5.5.7 selecionados.
- [x] Projeto mínimo compila.
- [x] Firmware é gravado pela USB-C do computador.
- [x] Inicialização executa no display físico.
- [x] Vermelho, verde, azul, branco e preto são exibidos corretamente.
- [x] Orientação e dimensões são verificadas.
- [x] Texto simples é exibido, se incluído.
- [x] Logs seriais úteis são capturados.
- [x] GPIOs, parâmetros SPI, controlador, driver e versão estão documentados.
- [x] UI LVGL implementada e observada no display físico conforme evidência
  fornecida pelo usuário.
- [x] Dados fictícios removidos da UI e substituídos por placeholders neutros.
- [x] Readiness do display e execução única da transição representados no código.
- [x] Flash final desta revisão executado após as correções.
- [x] Splash medida em pelo menos cinco segundos após a correção de
  quantização do tick (`5009 ms`).
- [x] Transição final Splash → UI observada sem o warning de callback
  sobrescrito.
- [x] Monitor serial final sem watchdog, brownout ou erros relevantes após as
  correções.
- [x] Estabilidade visual prolongada da UI final confirmada por alguns minutos,
  sem artefatos, travamento ou reset.

O bring-up mínimo, a orientação, o texto simples e o ciclo do commit `e6c92c5`
foram validados fisicamente conforme logs e confirmação do usuário. A UI LVGL
foi implementada nesta branch e os placeholders neutros foram verificados sem
artefatos. A estabilidade prolongada foi confirmada. Não foram implementadas
funcionalidades de Wi-Fi, streaming ou áudio.

## 15. Riscos e mitigação

| Risco | Consequência | Mitigação |
|---|---|---|
| Controlador não é ILI9341 | Init incorreta, tela branca ou corrupção | Gate documental; não testar sequências aleatórias |
| Módulos V1.2 não são uniformes | Documentação de outra unidade não se aplica | Comparar fotos, revisão, pinagem e evidência do exemplar |
| GPIO 8–12 conflitam na PCB | Boot ou periféricos afetados | Identificar placa e revisar esquemático antes do flash |
| SDO não conectado | Sem leitura de ID | Manter modo write-only ou solicitar ligação temporária aprovada |
| Corrente do display não medida | Reset, brownout ou sobrecarga | Não inferir capacidade; medir se houver sintoma |
| `sdkconfig` local divergente do N16R8 | Flash/PSRAM mal configuradas | Reconciliar configuração antes do build |
| Ambiente IDF ausente no shell | Build não reproduzível | Ativar export do ESP-IDF 5.5.7 e registrar versão; resolvido no build |

## 16. Issue #56 — ownership visual durante standby

O firmware integrado possui três telas LVGL distintas: normal, shutdown e
standby. A troca ocorre somente na task de UI, sob `lvgl_port_lock()`, usando
`lv_screen_load()`. A tela de shutdown não contém os labels do relógio ou da
data; portanto, `Desligando...` não compartilha composição com
`DATA INDISPONÍVEL`.

A Boot Splash usa desenho direto RGB565 apenas antes da criação da UI LVGL.
Seu cancelamento é decidido atomicamente com a task que faria a transição
normal. A correção visual foi compilada nos dois perfis, mas ainda precisa de
revalidação física no TFT. Os resultados devem ser registrados em
`docs/subsystems/standby/VALIDATION.md`.
| Dependência externa incompatível | Falha de build ou manutenção | Fixar versão após validar no IDF escolhido |
| Tela branca confundida com SPI funcional | Diagnóstico falso | Exigir padrões controlados e logs |

## 16. Pendências técnicas e operacionais

Os critérios de aceite desta etapa foram atendidos e as validações finais estão
registradas nas seções 12 a 14. Não há pendências de software ou de validação
funcional do display que impeçam o encerramento da Issue #7.

Permanecem fora do escopo desta issue, como melhorias ou verificações futuras,
sem bloquear seu fechamento:

1. Identificação formal da PCB e revisão de eventuais conflitos de GPIOs na
   integração definitiva.
2. Medição elétrica do consumo do display, caso seja necessária para o projeto
   de alimentação.
3. Leitura de ID pelo sinal SDO/MISO, que permanece intencionalmente desconectado.

Esses itens não invalidam o funcionamento já demonstrado no hardware de teste
e deverão ser tratados somente se forem necessários nas próximas etapas de
integração do produto.

## 17. Histórico

| Data | Alteração |
|---|---|
| 19/12/2026 | SDD criado na branch `feature/issue-7-display-tft`; controlador ainda bloqueante; nenhuma implementação de firmware realizada. |
| 19/12/2026 | Usuário confirmou ILI9341 pelo anúncio; teste isolado implementado e build concluído; flash e validação física pendentes. |
| 19/12/2026 | Primeiro teste físico confirmou SPI/LCD; corrigida ordem de bytes RGB565 após inversão observada entre padrões; novo flash pendente. |
| 19/12/2026 | Segundo teste físico confirmou troca RGB/BGR; configuração ajustada para BGR antes do próximo flash. |
| 19/12/2026 | Usuário confirmou funcionamento final das cinco cores, logs e inicialização pela USB-C. Orientação e texto permanecem pendentes. |
| 19/12/2026 | Implementados `swap_xy` para portrait/landscape e rasterizador bitmap 5x7 local; validação física pendente. |
| 19/12/2026 | Validadas fisicamente as duas orientações, dimensões lógicas, texto bitmap e atualizações repetidas sem corrupção. |
| 19/12/2026 | Boot Splash RGB565 e galeria de fontes validadas no projeto isolado; definido Liberation Sans como padrão e DejaVu Sans Bold para cabeçalhos. |
| 19/12/2026 | Criada a branch `feature/issue-7-main-ui`; integrada a UI LVGL 9.6.1 com `esp_lvgl_port` 2.9.3, buffers DMA parciais, fontes convertidas e transição não bloqueante após a Splash. |
| 19/12/2026 | Revisão final implementada na branch específica: removidos dados fictícios da UI, adicionados placeholders neutros, readiness explícito do display, transição única após o mínimo de cinco segundos e logs de erro sem retry. |
| 19/12/2026 | Build final da branch concluído com ESP-IDF 5.5.7; usuário confirmou flash, monitor e validação física integral do ciclo Splash → UI após estes ajustes. A saída serial detalhada não foi anexada. |
| 19/12/2026 | Após o log físico registrar 4990 ms e a sobrescrita do callback na transição, corrigidos o deadline mínimo da Splash e a barreira de conclusão da Splash; o commit `e6c92c5` foi compilado e validado no hardware com 5009 ms e sem warning de callback. |
| 19/12/2026 | Usuário confirmou estabilidade visual prolongada do `e6c92c5` sem artefatos, travamento ou reset; critérios técnicos da Issue #7 atendidos. |


## 18. Relação com a arquitetura geral

Este documento especifica o subsistema Display. A visão integrada do produto, suas interfaces com os demais subsistemas e os fluxos globais são definidos em [SDD geral](../../architecture/SDD.md). A validação experimental permanece no projeto isolado [hardware-tests/esp32s3-tft](../../../hardware-tests/esp32s3-tft/).
