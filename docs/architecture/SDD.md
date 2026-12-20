# SDD — Arquitetura geral do YZ INTERNET RÁDIO

- **Status:** baseline arquitetural consolidada; alguns subsistemas ainda estão em proposta ou pendentes de validação.
- **Projeto:** YZ INTERNET RÁDIO
- **Hardware principal:** ESP32-S3-WROOM-1 N16R8 (16 MB Flash, 8 MB PSRAM)
- **Framework principal:** ESP-IDF, conforme [ADR 0001](../ADR/0001-framework-de-firmware.md)
- **Versão comprovada nos hardware tests existentes:** ESP-IDF 5.5.7
- **Issue:** [#26 — Criar SDD geral e consolidar a arquitetura](https://github.com/FernandoPucci/yz-internet-radio/issues/26)

> Este documento descreve a arquitetura do produto e as responsabilidades dos subsistemas. Ele não substitui os SDDs específicos nem os relatórios de hardware tests. Informação validada, decisão, premissa e pendência são identificadas separadamente. Não inferir implementação a partir de diagramas conceituais.

## 1. Objetivo e escopo

O YZ INTERNET RÁDIO é um rádio dedicado à reprodução de emissoras pela Internet, baseado em ESP32-S3, com DAC externo, display TFT, controles físicos, conectividade Wi-Fi e painel Web administrativo.

O desenvolvimento é incremental. Cada subsistema deve ser implementado e validado isoladamente em bancada, inicialmente em protoboard, antes da integração física e de uma eventual PCB.

### 1.1 Incluído no produto

- Recepção de streams de áudio pela Internet via Wi-Fi.
- Decodificação de formatos suportados e saída estéreo I²S para o DAC PCM5102A.
- Saída analógica para conexão a amplificação ou transmissor Bluetooth externo.
- Interface visual em TFT, com LVGL.
- Controle local por encoder rotativo.
- Leitura ambiental pelo BME280, após validação.
- Gerenciamento de estações, favoritos e configurações.
- Painel Web administrativo protegido por autenticação.
- Identificação da versão do firmware na Boot Splash.

### 1.2 Fora do escopo atual

- Recepção de rádio AM/FM/SW por SI4732 ou outro tuner: o produto é Internet-only.
- Bluetooth A2DP implementado pelo ESP32-S3: a decisão atual é utilizar transmissor Bluetooth externo conectado à saída analógica do DAC.
- Touchscreen: o display validado não possui touch instalado.
- MicroSD: não faz parte da arquitetura funcional atual.
- Definição de PCB antes da validação dos subsistemas e do mapa elétrico.

## 2. Classificação de maturidade e evidência

Usar os seguintes estados em todo o documento:

- **VALIDATED:** funcionamento observado e confirmado no hardware ou teste correspondente.
- **DECIDED:** decisão arquitetural aprovada e registrada.
- **PROVISIONAL:** premissa adotada para orientar o trabalho, ainda sujeita a refinamento.
- **PENDING:** item não definido ou ainda não validado.
- **PROPOSED:** desenho ou interface conceitual, ainda não implementado.

Uma implementação isolada validada não significa que o subsistema já esteja integrado ao firmware de produção.

## 3. Requisitos de arquitetura

### 3.1 Requisitos funcionais

| ID | Requisito | Estado |
|---|---|---|
| FR-01 | Reproduzir streams de rádio pela Internet | PROPOSED |
| FR-02 | Entregar áudio estéreo digital ao PCM5102A por I²S | PROPOSED; DAC ainda não validado |
| FR-03 | Apresentar estado do sistema e reprodução no TFT | PROPOSED; hardware TFT validado isoladamente |
| FR-04 | Permitir interação local pelo primeiro encoder HW-040 | VALIDATED no hardware test; integração pendente |
| FR-05 | Gerenciar estações e favoritos | PROPOSED |
| FR-06 | Disponibilizar administração via painel Web | PROPOSED |
| FR-07 | Ler temperatura, umidade e pressão via BME280 | PENDING |
| FR-08 | Apresentar identificador da versão na Boot Splash | DECIDED / planejado na Issue #24 |

### 3.2 Requisitos não funcionais

- **NFR-01 — Continuidade de áudio:** rede, decoder, interface e logging não devem bloquear o caminho crítico de saída I²S.
- **NFR-02 — Memória:** considerar RAM interna e PSRAM; medir heap, maior bloco livre, buffers e estabilidade.
- **NFR-03 — Concorrência:** definir ownership de recursos, filas, sincronização e prioridades antes de congelar a implementação.
- **NFR-04 — Recuperação:** tratar falhas de Wi-Fi, HTTP/TLS, stream, decoder e I²S sem travamentos permanentes.
- **NFR-05 — Observabilidade:** logs e métricas devem permitir separar falhas de rede, origem, decoder, I²S e hardware analógico.
- **NFR-06 — Reprodutibilidade:** fixar framework, toolchain, componentes e dependências no firmware integrado.
- **NFR-07 — Segurança:** painel administrativo protegido; não armazenar senhas em texto puro nem expor credenciais nos logs.
- **NFR-08 — Modularidade:** drivers de hardware não devem conter regras de domínio ou depender diretamente da UI.
- **NFR-09 — Validação incremental:** não promover subsistemas para integração sem evidência e documentação.
- **NFR-10 — Dados honestos:** a UI deve representar indisponibilidade ou estado não configurado, sem inventar emissora, bitrate, RSSI ou dados de sensores.

## 4. Contexto e visão geral do sistema

O ESP32-S3 é o controlador central. A conectividade Wi-Fi recebe os streams e permite o acesso ao painel Web. O firmware coordena o pipeline de áudio, a interface local, os controles e os sensores.

O usuário interage pelo encoder e pelo painel Web. O display apresenta o estado do produto. O áudio digital sai pelo I²S para o PCM5102A e segue como sinal analógico para o equipamento externo.

Ver [diagrama de contexto](diagrams/context.mmd).

## 5. Arquitetura física de hardware

### 5.1 Componentes

| Componente | Papel | Estado |
|---|---|---|
| ESP32-S3-WROOM-1 N16R8 | MCU, Wi-Fi e execução do firmware | DECIDED; módulo identificado |
| Flash 16 MB | Armazenamento de firmware e dados conforme particionamento futuro | Identificado no módulo |
| PSRAM 8 MB | Memória externa para buffers e recursos, se necessário | Identificada no módulo |
| TFT 2,8" ILI9341 | Interface visual SPI, 240 × 320 físico | VALIDATED isoladamente |
| Encoder HW-040 #1 | Entrada rotativa e botão | VALIDATED isoladamente |
| PCM5102A | DAC estéreo I²S | DECIDED; validação pendente |
| BME280 | Temperatura, umidade e pressão | Previsto; validação pendente |
| Transmissor Bluetooth externo | Recebe sinal analógico do DAC | DECIDED como solução externa |
| Alimentação e medição de bateria | Alimentação do produto e indicador futuro | PENDING |

Ver [diagrama de blocos de hardware](diagrams/hardware-blocks.mmd) e [mapa de GPIOs](../GPIO_MAP.md).

### 5.2 Pinagem validada

| GPIO | Sinal | Estado |
|---:|---|---|
| 4 | Encoder #1 CLK | VALIDATED |
| 5 | Encoder #1 DT | VALIDATED |
| 6 | Encoder #1 SW | VALIDATED |
| 8 | TFT RESET | VALIDATED |
| 9 | TFT DC | VALIDATED |
| 10 | TFT CS | VALIDATED |
| 11 | TFT MOSI | VALIDATED |
| 12 | TFT SCLK | VALIDATED |

O TFT utiliza SPI2, modo 0, clock de 10 MHz no hardware test. O painel foi validado em landscape lógico 320 × 240. A configuração de cores usa RGB565 com ordem de componentes BGR e tratamento de bytes documentado no SDD do display.

### 5.3 Pinagem ainda não definida

- PCM5102A: BCLK, LRCK/WS e DOUT.
- BME280: interface e GPIOs.
- Segundo encoder: não reservar GPIOs nem antecipar implementação.
- Bateria: circuito de medição, divisor e GPIO ainda não definidos.

O mapa de GPIOs é a fonte central para atribuições. Estados candidate/reserved/available não significam validação elétrica. Nenhum GPIO deve ser escolhido sem conferir o módulo e a placa reais, funções de boot, USB/JTAG, Flash/PSRAM e conflitos.

## 6. Arquitetura de software e firmware

### 6.1 Framework e sistema de build

**DECIDED:** ESP-IDF é o framework principal do firmware, conforme ADR 0001.

**Abertura híbrida:** Arduino-ESP32 poderá ser integrado como componente do ESP-IDF se uma necessidade técnica concreta justificar seu uso. Não é o baseline nem uma dependência obrigatória. A integração exige avaliação de compatibilidade, ownership de periféricos, inicialização, memória, build, concorrência e manutenção, com justificativa registrada.

ESP-IDF 5.5.7 foi utilizado nos hardware tests de display e encoder. A versão/toolchain definitiva do firmware integrado será fixada na Issue #22 após verificar o ambiente e as dependências.

### 6.2 Camadas lógicas propostas

1. **Board / Hardware Configuration:** configuração de placa, GPIOs validados e parâmetros específicos de hardware.
2. **Drivers:** abstração de TFT, encoder, DAC/I²S e sensores.
3. **Platform Services:** Wi-Fi, relógio, storage, logging, versão e serviços do ESP-IDF.
4. **Domain Services:** AudioEngine, StationManager, ConfigManager e regras de operação.
5. **Application / UI:** coordenação de estados, comandos, LVGL e apresentação.
6. **Web Admin:** interface de administração e integração com os serviços autorizados.

A separação é lógica; os componentes e contratos definitivos serão estabelecidos durante a Issue #22 e os SDDs de cada subsistema.

Ver [diagrama de componentes de software](diagrams/software-components.mmd).

## 7. Subsistemas e responsabilidades

### 7.1 Display / UI

- **Estado:** VALIDATED isoladamente.
- **SDD:** [subsystems/display/SDD.md](../subsystems/display/SDD.md).
- **Hardware test:** [esp32s3-tft](../../hardware-tests/esp32s3-tft/).

O subsistema controla a TFT ILI9341 por SPI e apresenta Boot Splash e prova de UI LVGL. A UI validada usa landscape 320 × 240. A tela atual é uma prova visual com placeholders neutros; não representa funcionalidades de rádio implementadas.

### 7.2 Encoder / controles físicos

- **Estado:** VALIDATED isoladamente; integração ao firmware principal pendente.
- **SDD:** [subsystems/encoder/SDD.md](../subsystems/encoder/SDD.md).
- **Hardware test:** [esp32s3-encoder](../../hardware-tests/esp32s3-encoder/).
- **Issue:** [#9](https://github.com/FernandoPucci/yz-internet-radio/issues/9), fechada.

Somente o primeiro HW-040 faz parte do escopo atual. O driver validado detecta quadratura, detents, sentido físico e botão com debounce. O driver emite eventos independentes de UI e domínio. Volume, navegação e ações de rádio não fazem parte do hardware test.

### 7.3 Wi-Fi / conectividade

- **Estado:** PENDING.
- **SDD específico:** a criar.

Responsável por provisionamento/configuração, conexão, reconexão, estado da rede e disponibilização de conectividade aos clientes de stream e painel Web. Não há pinagem adicional definida para Wi-Fi, que utiliza o rádio integrado do ESP32-S3.

### 7.4 AudioEngine / streaming / I²S

- **Estado:** PROPOSED; DAC e caminho de áudio ainda não validados.
- **SDD específico:** a criar.
- **Referência funcional:** [WEB_RADIO_ARCHITECTURE.md](../WEB_RADIO_ARCHITECTURE.md).

Responsabilidades previstas:
- receber a URL selecionada;
- estabelecer e manter o stream;
- tratar HTTP/HTTPS, redirects, timeouts e ICY quando aplicável;
- remover framing/metadados ICY do payload entregue ao decoder;
- desacoplar rede e decoder por buffering;
- decodificar formatos aprovados;
- entregar PCM estéreo ao I²S;
- monitorar underflow/overflow, erros e reconexões.

O pipeline lógico proposto é:

`StationManager → Stream Client → Input Buffer → Decoder → PCM → I²S/DMA → PCM5102A`

A biblioteca de decoder, os formatos iniciais, o tamanho dos buffers, tarefas, prioridades, DMA e GPIOs I²S permanecem pendentes de prova prática.

### 7.5 StationManager

- **Estado:** PROPOSED.
- **SDD específico:** a criar.

Gerencia modelo interno de estações, descoberta, cadastro de URL, importação de playlists, seleção e favoritos. Não deve abrir streams nem decodificar áudio. Deve entregar ao AudioEngine uma descrição normalizada da estação selecionada.

### 7.6 BME280 / SensorManager

- **Estado:** PENDING.
- **SDD específico:** a criar.

Responsável por inicializar o sensor, obter temperatura, umidade relativa e pressão e disponibilizar leituras à aplicação. Interface, endereço, GPIOs, taxa de amostragem e política de falha ainda precisam ser definidos e validados.

### 7.7 ConfigManager / Storage

- **Estado:** PROPOSED.
- **SDD específico:** a criar.

Responsável por configurações persistentes, valores padrão, validação e migração de esquema quando aplicável. Tecnologia de persistência, partições, modelo de dados e política de recuperação ainda não foram decididos.

### 7.8 WebAdmin

- **Estado:** PROPOSED.
- **SDD específico:** a criar.

Painel administrativo protegido por autenticação para gerenciar estações, favoritos e configurações permitidas e consultar diagnósticos. Transporte, endpoints, autenticação, armazenamento de credenciais e política de sessão ainda serão especificados. Não há API REST pública prevista para a primeira versão.

### 7.9 Firmware Versioning

- **Estado:** DECIDED em requisitos; implementação planejada na Issue #24.
- **Issue:** [#24](https://github.com/FernandoPucci/yz-internet-radio/issues/24).

O identificador de versão deverá combinar os primeiros sete caracteres do hash do commit e timestamp no formato acordado no projeto: `<7-PRIMEIROS-CARACTERES-HASH-COMMIT>-<YYYYMMDD-HHmmSSS>`. Deve ser atualizado no fluxo de merge e gravado/incluído no firmware para exibição centralizada no rodapé da Boot Splash como `Versão.: <identificador>`. Detalhes de geração, persistência e atualização serão implementados após a fundação do firmware integrado.

## 8. Interfaces e contratos entre subsistemas

As interfaces abaixo são contratos lógicos propostos; não devem ser interpretadas como APIs já implementadas.

| Origem | Destino | Informação / contrato |
|---|---|---|
| Input / Encoder Driver | Application Controller | Eventos de rotação e botão |
| Application Controller | StationManager | Selecionar estação, favorito ou ação |
| StationManager | AudioEngine | Descrição normalizada da estação e URL |
| WiFi Service | Stream Client | Estado de conectividade e acesso à rede |
| Stream Client | Decoder | Bytes de áudio sem framing HTTP/ICY |
| Decoder | I²S Output | Blocos PCM, formato, sample rate e canais |
| I²S Output | PCM5102A | Sinais digitais I²S |
| SensorManager | UI / Application | Leituras ambientais e estado de validade |
| Domain / Config Services | WebAdmin | Configurações e diagnósticos autorizados |
| Application / UI | Display Driver | Atualização visual via LVGL |

Contratos concretos, ownership, filas e sincronização devem ser definidos durante a implementação e documentados nos SDDs dos subsistemas.

## 9. Inicialização e ciclo de vida

O fluxo conceitual de inicialização é:

1. Boot do ESP32-S3 e inicialização do runtime ESP-IDF.
2. Registrar identificador e informações de build do firmware.
3. Inicializar serviços básicos e configuração persistente.
4. Inicializar o display e apresentar a Boot Splash.
5. Inicializar drivers e serviços independentes, incluindo encoder.
6. Inicializar conectividade Wi-Fi e sensores conforme disponibilidade.
7. Inicializar serviços de estação, áudio e painel Web.
8. Sinalizar prontidão de cada subsistema à aplicação.
9. Fazer a transição da Splash para a UI quando o tempo mínimo e a prontidão visual forem satisfeitos.

O fluxo não determina que todos os serviços sejam bloqueantes para a inicialização da UI. Falhas de Wi-Fi, áudio ou sensor devem ser representadas como estados indisponíveis, sem impedir necessariamente a interface local.

A duração de referência da Splash é aproximadamente cinco segundos, com transição controlada e sem bloquear desnecessariamente a inicialização. A versão do firmware deve aparecer no rodapé conforme a Issue #24.

Ver [diagrama de inicialização](diagrams/startup-flow.mmd).

## 10. Fluxo de áudio

1. O usuário seleciona uma estação pela UI local ou pelo mecanismo administrativo.
2. StationManager entrega a descrição normalizada ao AudioEngine.
3. O cliente de stream utiliza a conectividade Wi-Fi.
4. O parser trata protocolo, cabeçalhos, redirects, framing e metadados.
5. O buffer de entrada desacopla variações de rede do decoder.
6. O decoder produz PCM.
7. O subsistema I²S transmite PCM ao PCM5102A usando DMA.
8. O DAC fornece saída analógica ao equipamento externo.

Ver [diagrama do fluxo de áudio](diagrams/audio-data-flow.mmd).

Nenhum codec, decoder, buffer, GPIO I²S ou parâmetro de DMA é considerado aprovado apenas por constar neste fluxo. Esses pontos exigem implementação e medição.

## 11. Concorrência, memória e observabilidade

A arquitetura deverá isolar o caminho crítico de áudio das operações de rede, UI, sensores, painel Web e logging.

A distribuição em tarefas FreeRTOS, prioridades, afinidade de core, tamanhos de stack, filas, ring buffers e uso de PSRAM ainda não foi definida. Deve ser baseada em medições no ESP32-S3 real.

Métricas candidatas:
- heap interno livre, mínimo histórico e maior bloco livre;
- PSRAM livre e alocações relevantes;
- ocupação mínima/média/máxima dos buffers;
- underruns e overruns;
- erros de Wi-Fi, DNS, HTTP/TLS, decoder e I²S;
- tempo até primeiro áudio e duração contínua;
- resets, watchdogs e brownouts.

Logging não deve bloquear a tarefa de saída I²S nem produzir carga excessiva.

## 12. Persistência, segurança e configuração

A persistência deverá contemplar, conforme definição futura, configurações de rede, estações, favoritos, volume e preferências da interface. O formato e a tecnologia ainda estão pendentes.

O painel Web deverá exigir autenticação administrativa. Senhas não podem ser armazenadas em texto puro nem registradas em logs. Algoritmo de password hashing, salt, sessão e proteção contra acesso indevido serão especificados antes da implementação do WebAdmin.

Credenciais, tokens e dados privados não devem ser versionados no GitHub.

## 13. Decisões arquiteturais

| ID | Decisão | Estado / referência |
|---|---|---|
| D-01 | Produto Internet-only, sem SI4732 | DECIDED |
| D-02 | ESP32-S3-WROOM-1 N16R8 como MCU | DECIDED |
| D-03 | PCM5102A como DAC I²S | DECIDED; validação pendente |
| D-04 | ESP-IDF como framework principal | DECIDED — [ADR 0001](../ADR/0001-framework-de-firmware.md) |
| D-05 | Possibilidade de Arduino como componente híbrido somente com justificativa técnica | DECIDED — ADR 0001 |
| D-06 | TFT ILI9341, sem touch nesta unidade | VALIDATED — [SDD Display](../subsystems/display/SDD.md) |
| D-07 | Primeiro encoder HW-040 nos GPIOs 4/5/6 | VALIDATED — [SDD Encoder](../subsystems/encoder/SDD.md) |
| D-08 | Saída analógica alimenta transmissor Bluetooth externo | DECIDED |
| D-09 | Segundo encoder não integra o escopo atual e não tem GPIO reservado | DECIDED |
| D-10 | GPIOs de I²S e BME280 permanecem indefinidos até validação | PENDING |
| D-11 | Versionamento por hash curto + timestamp e exibição na Splash | DECIDED em requisito; implementação na #24 |

## 14. Riscos e pendências

| ID | Item | Estado | Próxima ação / dependência |
|---|---|---|---|
| P-01 | Fixar versão/toolchain do firmware integrado | PENDING | Issue #22 |
| P-02 | Integrar display e encoder no firmware principal | PENDING | Issue #22 |
| P-03 | Validar Wi-Fi no hardware integrado | PENDING | Sequência da Etapa 1 |
| P-04 | Validar PCM5102A, pinagem e áudio I²S | PENDING | Issue/subsistema de áudio |
| P-05 | Definir decoder e formatos iniciais | PENDING | Pesquisa e PoC de áudio |
| P-06 | Definir arquitetura de tarefas e buffers | PENDING | Medições de áudio e concorrência |
| P-07 | Validar BME280 e interface | PENDING | Hardware test específico |
| P-08 | Definir persistência e particionamento | PENDING | SDD Config/Storage |
| P-09 | Definir autenticação e comunicação Web | PENDING | SDD WebAdmin |
| P-10 | Implementar versionamento automático | PENDING | Issue #24, após #22 |

## 15. Relação com Issues e documentação

- [Issue #1 — framework](https://github.com/FernandoPucci/yz-internet-radio/issues/1), concluída; decisão em [ADR 0001](../ADR/0001-framework-de-firmware.md).
- [Issue #7 — display TFT](https://github.com/FernandoPucci/yz-internet-radio/issues/7), validação concluída; [SDD Display](../subsystems/display/SDD.md).
- [Issue #9 — encoder](https://github.com/FernandoPucci/yz-internet-radio/issues/9), validação concluída; [SDD Encoder](../subsystems/encoder/SDD.md).
- [Issue #22 — fundação do firmware integrado](https://github.com/FernandoPucci/yz-internet-radio/issues/22).
- [Issue #24 — versionamento automático](https://github.com/FernandoPucci/yz-internet-radio/issues/24).
- [Issue #26 — SDD geral](https://github.com/FernandoPucci/yz-internet-radio/issues/26).
- [Mapa de GPIOs](../GPIO_MAP.md).
- [Arquitetura funcional de Web Radio](../WEB_RADIO_ARCHITECTURE.md).
- [Padrão de fontes do display](../DISPLAY_FONT_STANDARD.md).

## 16. Histórico

| Data | Alteração |
|---|---|
| 20/12/2026 | Criação da visão geral consolidando hardware, firmware, subsistemas validados, decisões e pendências. |
