# SDD — Arquitetura geral do YZ INTERNET RÁDIO

- **Status:** baseline arquitetural aprovada para orientar as implementações; detalhes de cada subsistema permanecem sujeitos aos seus SDDs e validações.
- **Projeto:** YZ INTERNET RÁDIO
- **Hardware principal:** ESP32-S3-WROOM-1 N16R8 (16 MB Flash, 8 MB PSRAM)
- **Framework:** ESP-IDF 5.5.7 como baseline do firmware integrado
- **ADR:** [0001 — Framework de firmware](../ADR/0001-framework-de-firmware.md)
- **Issue de consolidação:** [#26](https://github.com/FernandoPucci/yz-internet-radio/issues/26)

> Este SDD é o contrato arquitetural de referência do produto. Define camadas, responsabilidades, dependências permitidas, fluxos e ownership. Não substitui os SDDs específicos nem os relatórios de hardware tests. Diagramas representam contratos lógicos, não pinagem ou implementação física não validada.

## 1. Objetivo, escopo e princípios

O YZ INTERNET RÁDIO é um rádio dedicado à reprodução de emissoras pela Internet, baseado em ESP32-S3, com DAC externo, display TFT, controles físicos, Wi-Fi, sensor ambiental e painel Web administrativo.

O desenvolvimento é incremental. Cada subsistema deve ser implementado e validado isoladamente em bancada, inicialmente em protoboard, antes da integração física e de uma eventual PCB.

Princípios obrigatórios:

1. **Dependências em uma direção:** drivers e serviços de plataforma não dependem de UI ou de regras de domínio; serviços de domínio não dependem de UI/WebAdmin.
2. **Application Controller como fronteira:** comandos originados na UI local ou no WebAdmin entram pela interface da aplicação. Nenhuma dessas interfaces controla diretamente AudioEngine, StationManager, ConfigManager, WiFiService ou o serviço de aquisição do BMP280.
3. **Eventos tipados:** eventos de hardware, plataforma e domínio são encaminhados à aplicação por contratos definidos; produtores não chamam a UI diretamente.
4. **Ownership explícito:** cada estado mutável, fila, periférico e recurso concorrente tem um único proprietário lógico.
5. **Falha isolada:** indisponibilidade de Wi-Fi, áudio ou BMP280 não deve impedir a interface local de iniciar, salvo dependência explicitamente justificada.
6. **Validação incremental:** decisões elétricas e parâmetros de desempenho só são promovidos após evidência no hardware real.
7. **Documentação como contrato:** mudanças de arquitetura exigem justificativa e atualização deste SDD, dos SDDs afetados, diagramas e Issues antes ou junto da implementação.

### 1.1 Incluído no produto

- Recepção de streams de áudio pela Internet via Wi-Fi.
- Decodificação de formatos suportados e saída estéreo I²S para o DAC PCM5102A.
- Saída analógica para amplificação ou transmissor Bluetooth externo.
- Interface visual TFT com LVGL.
- Controle local pelo primeiro encoder rotativo HW-040.
- Leitura de temperatura e pressão pelo BMP280, após validação do firmware integrado.
- Umidade relativa não faz parte do produto porque o módulo instalado é BMP280.
- Gerenciamento de estações, favoritos e configurações.
- Painel Web administrativo protegido por autenticação.
- Identificação do firmware na Boot Splash.

### 1.2 Fora do escopo atual

- Recepção AM/FM/SW por SI4732 ou outro tuner: produto Internet-only.
- Bluetooth A2DP implementado pelo ESP32-S3: transmissor externo conectado à saída analógica do DAC.
- Touchscreen: display validado sem touch.
- MicroSD: não integra a arquitetura funcional atual.
- Segundo encoder: não antecipar pinagem, implementação ou dependências.
- Definição de PCB antes da validação dos subsistemas e do mapa elétrico.

## 2. Classificação de maturidade

Usar estes estados em todo o projeto:

- **VALIDATED:** funcionamento observado e confirmado no hardware/teste correspondente.
- **DECIDED:** decisão arquitetural aprovada e registrada.
- **PROVISIONAL:** contrato ou premissa adotada para orientar implementação, sujeita a refinamento documentado.
- **PENDING:** item não definido ou ainda não validado.
- **PROPOSED:** desenho conceitual ainda não implementado.

Uma implementação isolada VALIDATED não significa que o subsistema esteja integrado ao firmware de produção.

## 3. Requisitos arquiteturais

### 3.1 Requisitos funcionais

| ID | Requisito | Estado |
|---|---|---|
| FR-01 | Reproduzir streams de rádio pela Internet | PROPOSED |
| FR-02 | Entregar áudio estéreo digital ao PCM5102A por I²S | PROPOSED; DAC pendente de validação |
| FR-03 | Apresentar estado do sistema e reprodução no TFT | VALIDATED; integração física da Issue #22 confirmada |
| FR-04 | Permitir interação pelo primeiro encoder HW-040 | VALIDATED isoladamente e no firmware integrado |
| FR-05 | Gerenciar estações e favoritos | PROPOSED |
| FR-06 | Disponibilizar painel Web administrativo | PROPOSED |
| FR-07 | Ler temperatura e pressão via BMP280; representar umidade como indisponível | IMPLEMENTED; validação física integrada pendente |
| FR-08 | Apresentar identificador do firmware na Boot Splash | DECIDED; implementação na Issue #24 |

### 3.2 Requisitos não funcionais

- **NFR-01 — Continuidade de áudio:** rede, decoder, UI, sensores e logging não podem bloquear o caminho crítico I²S.
- **NFR-02 — Memória:** considerar RAM interna e PSRAM; medir heap, maior bloco livre, buffers e estabilidade.
- **NFR-03 — Concorrência:** respeitar ownership de filas, tarefas, periféricos e sincronização definidos neste documento.
- **NFR-04 — Recuperação:** tratar falhas de Wi-Fi, HTTP/TLS, stream, decoder, I²S e sensor sem travamentos permanentes.
- **NFR-05 — Observabilidade:** separar falhas de conectividade, transporte, decoder, saída I²S, UI e sensores.
- **NFR-06 — Reprodutibilidade:** fixar framework, toolchain, componentes e dependências no firmware integrado.
- **NFR-07 — Segurança:** proteger o painel administrativo e não expor credenciais em logs.
- **NFR-08 — Modularidade:** drivers não contêm regras de domínio nem dependem da UI.
- **NFR-09 — Validação incremental:** não promover subsistemas sem evidência e documentação.
- **NFR-10 — Dados honestos:** a UI representa indisponibilidade ou estado não configurado; não inventa emissora, bitrate, RSSI ou leituras ambientais.

## 4. Contexto do sistema

O ESP32-S3 é o controlador central. O Wi-Fi fornece conectividade à Internet e à rede local. O firmware coordena o pipeline de áudio, a interface local, os controles, o BMP280, a persistência e o painel Web.

O áudio digital segue por I²S até o PCM5102A e depois como sinal analógico para equipamento externo. O painel Web e a UI local são interfaces de apresentação e administração; ambos usam a mesma fronteira de aplicação.

Ver [diagrama de contexto](diagrams/context.mmd).

## 5. Arquitetura física

### 5.1 Componentes

| Componente | Papel | Estado |
|---|---|---|
| ESP32-S3-WROOM-1 N16R8 | MCU, Wi-Fi e execução do firmware | DECIDED; módulo identificado |
| Flash 16 MB | Firmware e dados conforme particionamento futuro | Identificada |
| PSRAM 8 MB | Buffers/recursos quando necessário | Identificada |
| TFT 2,8" ILI9341 | Interface SPI, 240 × 320 físico | VALIDATED isoladamente |
| Encoder HW-040 #1 | Entrada rotativa e botão | VALIDATED isoladamente |
| PCM5102A | DAC estéreo I²S | DECIDED; validação pendente |
| BMP280 | Temperatura e pressão; sem umidade | Gate 1 confirmado; integração física pendente |
| Transmissor Bluetooth externo | Recebe saída analógica do DAC | DECIDED |
| Alimentação/medição de bateria | Alimentação e indicador futuro | PENDING |

Ver [diagrama de blocos de hardware](diagrams/hardware-blocks.mmd) e [mapa de GPIOs](../hardware/GPIO_MAP.md).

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

O TFT utiliza SPI2, modo 0, clock de 10 MHz no hardware test. A UI foi validada em landscape lógico 320 × 240. Cores RGB565 com ordem BGR e tratamento de bytes estão descritos no SDD do display.

### 5.3 Pinagem pendente

- PCM5102A: BCLK, LRCK/WS e DOUT.
- BMP280: GPIOs e validação do firmware integrado; endereço `0x77` e `CHIP_ID=0x58` confirmados no Gate 1.
- Segundo encoder: sem GPIO reservado.
- Bateria: circuito de medição e GPIO.

O [mapa de GPIOs](../hardware/GPIO_MAP.md) é a fonte central. candidate/reserved/available não significam validação elétrica. Conferir módulo e placa reais, funções de boot, USB/JTAG, Flash/PSRAM e conflitos antes de qualquer atribuição.

## 6. Arquitetura de software

### 6.1 Framework e baseline

**DECIDED:** ESP-IDF é o framework principal, conforme ADR 0001. **Baseline do firmware integrado: ESP-IDF 5.5.7**, versão comprovada nos hardware tests de display e encoder e adotada para a fundação da Issue #22.

A versão do toolchain e as dependências exatas devem ser fixadas e documentadas no projeto integrado (versões, lockfiles e configuração reproduzível). Alterar a baseline exige justificativa técnica, verificação de compatibilidade e atualização deste SDD/ADR quando aplicável.

Arduino-ESP32 poderá ser integrado como componente ESP-IDF somente se uma necessidade técnica concreta justificar. Não é baseline nem dependência obrigatória; exige avaliação de compatibilidade, ownership de periféricos, inicialização, memória, build, concorrência e manutenção.

### 6.2 Camadas e fluxo de dependências

A arquitetura lógica é organizada em quatro camadas:

1. **Drivers e Platform Services**
    - Drivers de hardware: display, encoder, BMP280, I²S/DAC.
   - Serviços de plataforma: WiFiService, relógio, storage, logging e identidade de build.
   - Conhecem ESP-IDF e os recursos físicos que possuem; não conhecem UI nem regras de domínio.

2. **Domain Services**
    - AudioEngine, StreamTransport, AudioDecoder, AudioOutput, StationManager, ConfigManager e aquisição do BMP280.
   - Implementam capacidades do produto e dependem de interfaces de plataforma/abstrações, nunca de UI ou WebAdmin.

3. **Application Controller**
   - Fronteira única para comandos e casos de uso.
   - Traduz eventos de entrada em comandos de domínio, coordena serviços e publica estado/eventos de aplicação.
   - É proprietário da fila central de eventos e do modelo de estado agregado da aplicação.
   - Não chama LVGL nem contém drivers de periféricos.

4. **Presentation Adapters**
   - UI local (LVGL) e WebAdmin.
   - Enviam comandos ao Application Controller e consomem estado/eventos publicados pela aplicação.
    - Não chamam diretamente AudioEngine, StationManager, ConfigManager, WiFiService ou o driver BMP280.

Direção obrigatória dos comandos: **UI/WebAdmin → Application Controller → Domain Services**. Eventos e snapshots de estado retornam do Application Controller para os adapters de apresentação. Serviços de plataforma e domínio publicam eventos para a aplicação; não atualizam a UI diretamente.

Ver [diagrama de componentes e dependências](diagrams/software-components.mmd).

### 6.3 Estrutura de repositório e componentes

A estrutura de referência escolhida é:

```text
components/
├── board_config/
├── display_platform/
├── ui/
├── encoder/
├── application/
├── wifi_service/          # etapa futura
├── time_service/          # Issue #51; horário e SNTP
├── stream_transport/      # Issue #4; HTTP/HTTPS + ICY
├── audio_engine/          # Issue #4; coordenação de playback
├── audio_decoder/         # Issue #4; AAC/AAC-Plus
├── audio_output_i2s/      # Issue #5; diagnóstico PCM local inicial
├── station_manager/       # etapa futura
├── bmp280/                # componente implementado; integração física pendente
├── config_manager/        # Issue #2; implementação inicial
├── web_admin/             # etapa futura
└── firmware_version/      # etapa da Issue #24

firmware/
├── CMakeLists.txt
├── sdkconfig.defaults
└── main/
    ├── CMakeLists.txt
    ├── app_main.c
    └── standby_controller.c/.h

hardware-tests/
├── esp32s3-tft/
├── esp32s3-encoder/
└── esp32s3-bmp280/
```

Regras:

- `components/` na raiz contém componentes compartilháveis entre o firmware integrado e os projetos de hardware test.
- `firmware/` é um projeto ESP-IDF independente e consome os componentes compartilhados.
- Projetos em `hardware-tests/` permanecem executáveis isoladamente e devem consumir os mesmos componentes compartilhados quando estes forem promovidos; não manter cópias divergentes dos drivers definitivos.
- `EXTRA_COMPONENT_DIRS` ou mecanismo ESP-IDF equivalente deve apontar para os componentes compartilhados. Cada projeto mantém seu próprio `CMakeLists.txt`, `sdkconfig.defaults` e configuração de teste.
- Criar somente componentes necessários à etapa em andamento. Os diretórios futuros acima são mapa arquitetural, não ordem para criar stubs vazios.
- `firmware/main/app_main.c` limita-se à composição e inicialização de alto nível: inicializar configuração/serviços, criar Application Controller e iniciar a aplicação. Não contém lógica de domínio, leitura de encoder, chamadas LVGL ou pipeline de áudio.
- Cada componente declara dependências no próprio `idf_component.yml`/CMake. Dependências devem apontar para camadas inferiores ou interfaces explicitamente permitidas; ciclos são proibidos.
- Configurações comuns de placa ficam em `board_config`; nenhuma pinagem pendente pode ser preenchida por suposição.
- Arquivos gerados, `build/`, `managed_components/` e configurações locais seguem política de versionamento documentada no README e nos arquivos ignore do projeto.

A organização é uma decisão arquitetural. Nomes internos de APIs e detalhes de CMake podem ser refinados sem alterar as fronteiras acima.

## 7. Subsistemas e responsabilidades

### 7.1 Board Configuration

Centraliza identificação da placa, GPIOs confirmados e parâmetros específicos do hardware. Não escolhe automaticamente GPIOs pendentes. A fonte de verdade elétrica é [GPIO_MAP.md](../hardware/GPIO_MAP.md).

### 7.2 Display Platform e UI

- **Estado:** TFT validada isoladamente e no firmware integrado da Issue #22.
- **SDD:** [subsystems/display/SDD.md](../subsystems/display/SDD.md).
- **Hardware test:** [esp32s3-tft](../../hardware-tests/esp32s3-tft/).

Display Platform possui o driver ILI9341/SPI e fornece a capacidade de display. UI possui Boot Splash, telas e apresentação LVGL. A separação permite testar o driver sem acoplar a regras da aplicação.

**Ownership LVGL:** somente o contexto/tarefa de UI autorizado pode acessar objetos e APIs LVGL. O Application Controller e outros componentes nunca chamam LVGL diretamente. Atualizações externas chegam à UI por mensagens/eventos ou snapshots; o mecanismo de sincronização do port LVGL deve ser respeitado. Callbacks de hardware não atualizam widgets diretamente.

A Splash deve manter o contrato validado: exibição mínima aproximada de cinco segundos, transição não bloqueante, readiness visual e tratamento de falha conforme SDD do display. A versão será fornecida pelo componente de identidade de firmware da Issue #24.

Para a Issue #56, a UI mantém três telas LVGL distintas — normal, shutdown e
standby — e faz a troca exclusivamente no contexto autorizado da UI. A tela
direta da Splash não permanece ativa depois que a UI LVGL é criada.

### 7.3 Encoder / Input Service

- **Estado:** primeiro HW-040 VALIDATED isoladamente e no firmware integrado; Input Service e Application Controller validados por build e teste físico.
- **SDD:** [subsystems/encoder/SDD.md](../subsystems/encoder/SDD.md).
- **Hardware test:** [esp32s3-encoder](../../hardware-tests/esp32s3-encoder/).
- **Issue #9:** concluída.

O driver lê quadratura e botão, produz eventos tipados e não conhece UI, LVGL, áudio ou domínio. Um Input Service/adapter consome a fila privada do driver e encaminha eventos para a fila central da aplicação. Volume, navegação e ações de rádio são decisões do Application Controller, não do driver.

Somente o primeiro encoder integra o escopo atual.

### 7.4 Application Controller e eventos

O Application Controller é o único ponto de entrada para comandos originados nas interfaces de apresentação e o proprietário da fila central de eventos.

**Contrato de eventos:**

- Eventos possuem tipo, origem, payload tipado e timestamp monotônico quando relevante.
- Input Service, WiFiService, AudioEngine, SensorManager e outros produtores publicam eventos sem chamar UI.
- A fila central é criada e destruída pelo Application Controller; consumidores não a recriam nem mantêm filas concorrentes de aplicação.
- O Input Service traduz eventos do driver para eventos de aplicação. A fila privada de 16 posições já existente no driver do encoder permanece interna ao driver/adaptador e não substitui a fila central.
- Application Controller consome eventos, executa casos de uso e atualiza o estado agregado da aplicação.
- A implementação atual usa uma fila central de 32 eventos, publicação sem bloqueio indefinido e contador explícito de overflow; eventos excedentes são registrados e retornam erro ao produtor.
- UI e WebAdmin recebem projeções/snapshots de estado e notificações por interfaces de apresentação; não leem diretamente estruturas internas de serviços.
- Produtores não devem bloquear indefinidamente ao publicar. Política de capacidade, prioridade, descarte/coalescência e métricas de overflow deve ser definida na implementação da fila e documentada. Eventos de controle não podem ser silenciosamente perdidos.
- A fila central não é um canal para transportar blocos PCM ou payloads de stream. Dados volumosos usam buffers/ring buffers próprios do subsistema responsável.

O `standby_controller` recebe os eventos de entrada por um sink não bloqueante,
coordena o long press, os epochs de wake e as confirmações de apresentação.
Ele não acessa LVGL nem substitui a propriedade da fila central.

### 7.5 WiFiService

- **Estado:** implementação Station e desconexão solicitada disponíveis; troca
  de perfil, SoftAP e validações físicas incrementais ainda pendentes.
- **SDD específico:** [subsystems/wifi/SDD.md](../subsystems/wifi/SDD.md).

Responsabilidades: provisionamento/configuração de rede, conexão, reconexão, estado do link, IP e disponibilização de conectividade aos consumidores autorizados. Não conhece emissoras, decoder, UI ou WebAdmin.

WiFiService fornece estado/capacidade de rede por uma abstração de conectividade. StreamTransport e servidor Web dependem dessa abstração/stack de rede, não de chamadas diretas à implementação concreta de WiFiService. A política de provisionamento e credenciais está definida no SDD de Wi-Fi.

O WiFiService é independente do Application Controller e publica eventos por
um callback/event sink fornecido pela composição. O callback é não bloqueante,
recebe payload por valor e não transfere ownership de memória interna.

O serviço é proprietário do lifecycle de `esp_wifi`, `esp_netif`, handlers,
filas e tarefa de conectividade. Station, associação ao AP, obtenção de IPv4 e
estado operacional da interface são dimensões distintas. Perda de IPv4 não
implica perda da associação Wi-Fi.

O contrato prevê Command Queue e Internal Event Queue independentes. Comandos
não bloqueiam o processamento de eventos críticos do ESP-IDF; eventos críticos
possuem política de fallback e métricas de overflow. O schema atual do
ConfigManager permanece inalterado, todos os perfis persistidos são elegíveis
e SoftAP usa configuração runtime sem persistência própria.

O canal do SoftAP é validado conforme o domínio regulatório efetivamente
configurado no ESP-IDF. O WiFiService não escolhe país, região, domínio
regulatório ou uma faixa universal de canais.

### 7.6 TimeService

- **Estado:** implementado; validação física pendente.
- **SDD específico:** [SDD do TimeService](../subsystems/time/SDD.md).

O TimeService é o proprietário do horário civil, timezone e sincronização
SNTP. Ele usa as APIs nativas `esp_netif_sntp_*`, recebe notificações
não bloqueantes do WiFiService e não conhece UI, áudio ou emissoras.

O timezone inicial lógico é `America/Sao_Paulo`, representado por `BRT3`
(UTC−3 fixo). A conversão é centralizada no TimeService e protegida contra
concorrência porque `TZ` é estado global da biblioteca C.

O serviço mantém snapshots e uma geração de relógio. A UI consulta a geração
e obtém o snapshot somente na virada do minuto ou após sincronização NTP/
alteração de timezone. O Application Controller não transporta o relógio e
nenhum componente chama LVGL diretamente.

`CONFIG_LWIP_SNTP_MAX_SERVERS=4` define somente a capacidade máxima de
servidores. Valores efetivos de timezone e NTP são configuração de runtime,
com persistência futura no ConfigManager e edição pelo WebAdmin, sem exigir
novo build ou `menuconfig`.

### 7.6 Arquitetura de áudio

- **Estado:** PROVISIONAL; diagnóstico PCM local implementado, PCM5102A e caminho
  de áudio ainda pendentes de validação.
- **SDD específico:** [subsystems/audio/SDD.md](../subsystems/audio/SDD.md).
- **Referência funcional:** [WEB_RADIO_ARCHITECTURE.md](WEB_RADIO_ARCHITECTURE.md).

O áudio é dividido em componentes com fronteiras explícitas:

| Componente | Responsabilidade | Não deve fazer |
|---|---|---|
| AudioEngine | Ownership do estado de reprodução; start/stop/pause, seleção da origem, coordenação de transporte, decoder e saída; recuperação e eventos de playback | Implementar HTTP, parser ICY ou driver I²S diretamente |
| StreamTransport | Consumir URL e abstração de conectividade; HTTP/HTTPS, redirects, timeouts, chunked transfer, parsing ICY/metadados e reconexão do stream | Decodificar codecs, controlar UI ou depender da implementação concreta WiFiService |
| AudioDecoder | Converter bytes de áudio limpos em blocos PCM; reportar codec e formato PCM detectado | Abrir sockets, gerenciar estações ou configurar diretamente periférico I²S |
| AudioOutput / I2S | Receber PCM, aplicar ganho digital conforme o volume solicitado pelo AudioEngine, configurar/controlar I²S/DMA e entregar dados ao PCM5102A; tratar readiness, erro e reconfiguração do periférico | Conhecer URL, HTTP, ICY ou UI |
| PCM buffers | Desacoplar produtores/consumidores e absorver jitter de rede e variação de processamento | Ser transportados pela fila central de eventos |

Fluxo: StationManager fornece uma descrição normalizada da estação ao Application Controller; o caso de uso solicita reprodução ao AudioEngine; AudioEngine coordena StreamTransport → buffer de bytes → AudioDecoder → buffer PCM → AudioOutput/I²S → PCM5102A.

**Contratos de áudio:**

- O estado de reprodução (stopped, connecting, buffering, playing, paused, error e estados adicionais justificados) pertence ao AudioEngine. Application Controller mantém uma projeção para a aplicação/UI.
- StreamTransport fornece bytes de áudio sem framing de transporte e metadados de controle separados; metadados ICY não são enviados ao decoder como áudio.
- Existe buffering limitado obrigatório entre transporte e decoder e entre decoder e saída I²S. Os buffers são recursos internos do subsistema de áudio; tamanhos, alocação RAM/PSRAM e políticas de backpressure permanecem pendentes de medição.
- AudioDecoder informa formato PCM (sample rate, canais e representação de amostra) junto aos blocos produzidos.
- AudioEngine coordena mudanças de formato; AudioOutput é proprietário da configuração/reconfiguração segura de I²S/DMA. A reconfiguração deve evitar corrupção de buffer e transições audíveis indevidas, conforme limites medidos.
- AudioEngine é proprietário do valor lógico de volume e envia o nível solicitado ao AudioOutput. AudioOutput aplica o ganho digital no caminho PCM antes da saída I²S; o PCM5102A não recebe comandos de volume por I²S. Headroom, clipping e qualidade devem ser validados na implementação.
- UI e WebAdmin não chamam AudioEngine diretamente; enviam comandos ao Application Controller, que valida e encaminha a operação.
- Eventos de playback/erro/formato/underflow retornam pelo canal de eventos da aplicação. Dados PCM nunca trafegam nesse canal.

Biblioteca de decoder, codecs iniciais, tamanhos de buffers, tarefas, prioridades, afinidade de core, DMA e GPIOs I²S permanecem PENDING até PoC e validação no ESP32-S3 real.

### 7.7 StationManager

- **Estado:** PROPOSED.
- **SDD específico:** a criar.

Gerencia modelo de estações, catálogo, URLs, importação de playlists, seleção e favoritos. Não abre sockets, não trata HTTP e não decodifica áudio. Entrega descrição normalizada ao caso de uso da aplicação; Application Controller solicita ao AudioEngine a reprodução.

### 7.8 BMP280 / aquisição ambiental

- **Estado:** IMPLEMENTED; Gate 1 confirmado; validação física do firmware
  integrado pendente.
- **SDD específico:** [SDD BMP280](../subsystems/bmp280/SDD.md).

O componente `bmp280` é responsável pela comunicação I²C nativa, confirmação de
`CHIP_ID=0x58`, leitura dos coeficientes e compensação Bosch de temperatura e
pressão. Uma tarefa de aquisição executa conversões forced, mantém um snapshot
thread-safe latest-value e publica validade, timestamp e erro.

O Application Controller recebe o snapshot em uma fila de capacidade um e o
expõe ao adapter da UI. O driver não atualiza LVGL diretamente. O módulo
BMP280 não possui umidade; qualquer campo de umidade permanece explicitamente
indisponível, sem estimativa ou valor derivado.

O Gate 1 confirmou `0x77` em I²C a 100 kHz com SDA GPIO21 e SCL GPIO47. Os
GPIOs continuam `candidate` no mapa até a validação da placa exata, dos
pull-ups e da integração física.

### 7.9 ConfigManager / Storage

- **Estado:** VALIDATED para persistência, capacidade e recuperação; proteção criptográfica de produção pendente.
- **SDD específico:** [subsystems/config-manager/SDD.md](../subsystems/config-manager/SDD.md).

Gerencia configuração persistente, valores padrão, validação, migração e recuperação. Serviços autorizados solicitam operações por interfaces definidas; UI e WebAdmin não acessam diretamente o storage. A implementação inicial utiliza uma partição NVS dedicada de 64 KiB, dois snapshots com CRC/generation e até oito perfis Wi-Fi. A partição nunca é apagada automaticamente diante de erro; reset é uma operação explícita de manutenção. A proteção criptográfica contra leitura física permanece pendente de provisionamento de produção.

### 7.10 WebAdmin

- **Estado:** PROPOSED.
- **SDD específico:** a criar.

É um adapter de apresentação/administração sobre a rede local. Recebe requisições autenticadas, traduz operações em comandos do Application Controller e consulta snapshots/eventos disponibilizados pela aplicação. Não acessa diretamente AudioEngine, StationManager, ConfigManager, WiFiService ou SensorManager.

Transporte HTTP, endpoints, autenticação, sessão e armazenamento de credenciais serão especificados em SDD próprio. Não há API REST pública prevista para a primeira versão.

### 7.11 Firmware Versioning

- **Estado:** DECIDED em requisito; implementação na [Issue #24](https://github.com/FernandoPucci/yz-internet-radio/issues/24).

O identificador de produção deriva dos sete primeiros caracteres do SHA do commit integrado e do timestamp UTC de merge. A convenção detalhada e determinística é definida na Issue #24: `<7-char-sha>-<YYYYMMDD-HHmmssSSS>`. A identidade é gerada no build/CI e incorporada como dado constante ao firmware; não depende de Wi-Fi, NTP ou gravação em NVS durante runtime. O componente de versão fornece uma API única; Splash e logs apenas consultam e apresentam.

## 8. Contratos e dependências permitidas

| Origem | Destino | Contrato |
|---|---|---|
| Encoder Driver | Input Service | Eventos de hardware pela fila privada do driver |
| Input Service | Application Controller | Eventos tipados na fila central |
| WiFiService | Abstração de conectividade | Estado e capacidade de rede |
| WiFiService | Event sink da aplicação | Eventos de lifecycle, associação, IP e falha |
| WiFiService | TimeService | Notificações não bloqueantes de IPv4 |
| TimeService | Composição/UI | Snapshots genéricos de relógio |
| StreamTransport | Abstração de conectividade | Consome conectividade; não depende da implementação Wi-Fi |
| StationManager | Application Controller | Modelo/descrição normalizada da estação |
| Application Controller | AudioEngine | Comandos de reprodução e controle |
| AudioEngine | StreamTransport | Solicitação/controle de stream |
| StreamTransport | Byte Buffer / Decoder | Bytes de áudio sem framing HTTP/ICY |
| AudioDecoder | PCM Buffer / AudioEngine | Blocos PCM e metadados de formato |
| AudioEngine | AudioOutput | Configuração de formato e controle de saída |
| AudioOutput | PCM5102A | Sinais I²S |
| BMP280/acquisition task | Application Controller | Snapshot latest-value de temperatura, pressão, validade e falhas |
| ConfigManager | Application Controller / serviços autorizados | Leitura e alteração de configuração por interface |
| UI LVGL | Application Controller | Comandos e consumo de estado |
| WebAdmin | Application Controller | Comandos autenticados e consumo de estado |
| Application Controller | UI / WebAdmin | Eventos e snapshots de apresentação |

**Dependências proibidas:**

- Encoder Driver → LVGL/UI/AudioEngine/StationManager.
- Display Platform → Application Controller/serviços de domínio.
- AudioEngine/StreamTransport/AudioDecoder/AudioOutput → UI/WebAdmin.
- StreamTransport → implementação concreta de WiFiService.
- WiFiService → Application Controller concreto; a integração usa event sink.
- Driver/acquisition task BMP280 → UI/LVGL.
- UI ou WebAdmin → acesso direto a serviços de domínio ou storage.
- app_main → lógica de domínio, widgets LVGL ou manipulação de PCM.
- Dependências circulares entre componentes.

## 9. Inicialização, readiness e falhas

1. Boot ESP32-S3 e runtime ESP-IDF.
2. Inicializar Display Platform e configurar a orientação validada.
3. Criar Application Controller e sua fila central.
4. Inicializar Encoder Driver/Input Service e encaminhar eventos.
5. Desenhar a Boot Splash e iniciar sua tarefa de duração mínima.
6. Durante a Splash, manter o caminho de entrada e o estado da aplicação ativos.
7. Após o tempo mínimo, criar a UI LVGL uma única vez e iniciar o diagnóstico por snapshots da aplicação.
8. Inicializar o ConfigManager e disponibilizar seu status para os serviços
   autorizados.
9. Inicializar e iniciar o WiFiService somente após o contrato do ConfigManager
   estar disponível; a conexão permanece assíncrona e não bloqueante.
10. Iniciar TimeService e os demais serviços de forma independente quando
   disponíveis.
11. Cada subsistema publica readiness e falhas por contrato.

O TimeService é iniciado sem aguardar NTP. O SNTP só é iniciado após o
WiFiService informar IPv4 disponível; em reconexões, o módulo é reiniciado
com `esp_netif_sntp_start()` sem nova chamada a `esp_netif_sntp_init()`.

Wi-Fi, BMP280, áudio e WebAdmin não são pré-requisitos para a UI local estar disponível. Falhas devem ser representadas como estados degradados/indisponíveis e permitir recuperação sem reinicialização global quando tecnicamente possível.

A Splash mantém o contrato do SDD do display: duração mínima aproximada de cinco segundos, sem bloquear desnecessariamente a inicialização. A versão deve estar disponível desde a primeira apresentação, conforme Issue #24.

Ver [diagrama de inicialização](diagrams/startup-flow.mmd).

## 10. Fluxo de áudio

1. Usuário seleciona estação na UI ou WebAdmin.
2. Adapter envia comando ao Application Controller.
3. Application Controller valida o comando e solicita ao StationManager a descrição normalizada.
4. Application Controller solicita reprodução ao AudioEngine.
5. AudioEngine verifica readiness da conectividade e coordena StreamTransport.
6. StreamTransport realiza HTTP/HTTPS, redirects, framing e ICY; entrega bytes limpos ao buffer de entrada.
7. AudioDecoder consome bytes e produz blocos PCM com metadados de formato.
8. PCM buffer desacopla decoder e saída.
9. AudioEngine coordena AudioOutput; AudioOutput configura I²S/DMA e transmite PCM ao PCM5102A.
10. Estado, metadados e erros retornam ao Application Controller como eventos/snapshots; UI e WebAdmin apenas apresentam.

Ver [diagrama do fluxo de áudio](diagrams/audio-data-flow.mmd). Nenhum codec, decoder, buffer dimensionado, GPIO I²S ou parâmetro DMA está validado apenas por constar neste fluxo.

## 11. Concorrência, memória e observabilidade

A arquitetura isola o caminho crítico de áudio de rede, UI, sensores, WebAdmin e logging. Tarefas FreeRTOS, prioridades, afinidade de core, stacks, tamanhos dos buffers e uso de PSRAM serão definidos por PoC e medições, não por suposição.

Ownership mínimo:

- Application Controller: fila central de eventos e estado agregado da aplicação.
- Encoder Driver: estado de quadratura, debounce e fila privada de eventos do driver.
- UI: contexto autorizado de acesso LVGL.
- AudioEngine: estado de reprodução, volume lógico e coordenação do pipeline.
- AudioOutput: periférico I²S/DMA e sua configuração.
- WiFiService: lifecycle da conectividade Wi-Fi.
- TimeService: timezone, SNTP, validade do horário e snapshots civis.
- BMP280/acquisition task: agenda, snapshot e estado de aquisição do sensor.
- ConfigManager: acesso e integridade da persistência.

O WiFiService possui filas independentes para comandos e eventos internos,
timeout finito de parada cooperativa e não inicia novos callbacks após o
encerramento ser confirmado. Credenciais temporárias Station/SoftAP são
limpas em cancelamento, troca de perfil, parada, desinicialização e destruição.

As tarefas do Application Controller, Input Service e Encoder Driver possuem
parada cooperativa: o proprietário sinaliza `running=false`, aborta uma espera
FreeRTOS bloqueada quando necessário e aguarda a confirmação de término com
timeout finito antes de destruir filas, semáforos ou contexto. A Boot Splash é
uma tarefa one-shot que se auto-encerra após a transição; a tarefa diagnóstica
da UI permanece ativa durante o runtime do firmware.

Métricas candidatas: heap interno, maior bloco livre, PSRAM, ocupação dos buffers, underruns/overruns, erros de Wi-Fi/DNS/HTTP/TLS, decoder/I²S, tempo até primeiro áudio, resets, watchdogs e brownouts. Logging não pode bloquear tarefas de áudio ou aquisição.

## 12. Persistência e segurança

A persistência de configuração é responsabilidade do ConfigManager. A
implementação validada da Issue #2 utiliza a partição NVS dedicada `config` de
64 KiB, dois snapshots completos (`slot_a`/`slot_b`), CRC-32, geração
monotônica, schema versionado e até oito perfis Wi-Fi. A NVS padrão permanece
separada para usos do ESP-IDF e dados futuros do Wi-Fi. Configurações de
estações, favoritos, volume e preferências de UI ainda não fazem parte do
schema v1.

WebAdmin exige autenticação administrativa. Senhas não podem ser registradas em
logs; as credenciais Wi-Fi do ConfigManager permanecem sem proteção
criptográfica contra leitura física da Flash nesta etapa de bancada. Flash
Encryption, Secure Boot e provisionamento de eFuses continuam deliberadamente
fora do escopo atual e deverão ser definidos para produção.

## 13. Decisões arquiteturais registradas

| ID | Decisão | Estado |
|---|---|---|
| D-01 | Produto Internet-only, sem SI4732 | DECIDED |
| D-02 | ESP32-S3-WROOM-1 N16R8 | DECIDED |
| D-03 | PCM5102A como DAC I²S | DECIDED; validação pendente |
| D-04 | ESP-IDF como framework principal | DECIDED — ADR 0001 |
| D-05 | Arduino como componente híbrido somente com justificativa | DECIDED — ADR 0001 |
| D-06 | TFT ILI9341 sem touch nesta unidade | VALIDATED — SDD Display |
| D-07 | Encoder #1 HW-040 nos GPIOs 4/5/6 | VALIDATED — SDD Encoder |
| D-08 | Saída analógica alimenta transmissor Bluetooth externo | DECIDED |
| D-09 | Segundo encoder fora do escopo atual, sem GPIO reservado | DECIDED |
| D-10 | GPIOs I²S e BMP280 só são promovidos após validação física | DECIDED; GPIO21/47 continuam `candidate` |
| D-11 | Versionamento SHA curto + timestamp UTC na Splash | DECIDED — Issue #24 |
| D-12 | ESP-IDF 5.5.7 como baseline do firmware integrado | DECIDED |
| D-13 | Estrutura compartilhada `components/`, projeto `firmware/` e hardware tests consumidores | DECIDED |
| D-14 | Application Controller como fronteira única de comandos e proprietário da fila central | DECIDED |
| D-15 | UI e WebAdmin não acessam serviços de domínio diretamente | DECIDED |
| D-16 | AudioEngine, StreamTransport, AudioDecoder e AudioOutput separados | DECIDED |
| D-17 | BMP280 acessado por driver/acquisition task, sem dependência de UI; snapshot passa pelo Application Controller | DECIDED |
| D-18 | WiFiService independente do Application Controller, com event sink | DECIDED — Issue #3 |
| D-19 | ConfigManager é a única fonte de perfis persistidos; sem campo `enabled` nesta etapa | DECIDED — Issue #3 |
| D-20 | WiFiService é proprietário do lifecycle de Wi-Fi, interfaces e handlers | DECIDED — Issue #3 |
| D-21 | Command Queue e Internal Event Queue são separadas; callbacks são não bloqueantes | DECIDED — Issue #3 |
| D-22 | SoftAP usa configuração runtime e não persiste credenciais nesta etapa | DECIDED — Issue #3 |
| D-23 | TimeService é proprietário do horário, timezone e SNTP | DECIDED — Issue #51 |
| D-24 | Perda de Wi-Fi não invalida horário já sincronizado | DECIDED — Issue #51 |

## 14. Pendências e próximos SDDs

| ID | Item | Estado | Próxima ação |
|---|---|---|---|
| P-01 | Validação física do firmware integrado display + encoder | CONCLUÍDA | Evidência registrada no README e nesta revisão |
| P-02 | Wi-Fi e provisionamento | Station e desconexão implementados; validação física incremental pendente | Completar profile change/SoftAP e executar matriz física |
| P-03 | PCM5102A, pinagem e saída I²S | PENDING | Hardware test de áudio |
| P-04 | Decoder, codecs e transporte de stream | PENDING | Pesquisa, PoC e SDD de áudio |
| P-05 | Validação física do BMP280 integrado e dos GPIOs 21/47 | PENDING | Hardware test/SDD BMP280 |
| P-06 | Tarefas, prioridades, buffers e memória | PENDING | Medição por subsistema integrado |
| P-07 | Persistência e partições da Issue #2 | CONCLUÍDA | Manter testes de capacidade e recuperação |
| P-08 | WebAdmin, API e autenticação | PENDING | SDD WebAdmin |
| P-09 | Versionamento automático e exibição | PENDING | Issue #24 |
| P-10 | Bateria e medição | PENDING | Definir se permanece no escopo e validar circuito |
| P-11 | Validação física do TimeService e relógio | PENDING | Testar NTP, timezone, reconexão e header no ESP32-S3 |

Os SDDs específicos futuros devem seguir este contrato e detalhar APIs, estados, erros, concorrência, testes e critérios de validação sem contradizer as fronteiras acima. Mudanças necessárias devem propor atualização arquitetural antes da implementação dependente.

## 15. Sequência de implementação

1. **Issue #22:** concluída; firmware integrado display + encoder validado.
2. **Issue #24:** versionamento automático e exibição na Boot Splash.
3. **Wi-Fi:** SDD e validação de conectividade no hardware integrado.
4. **BMP280:** SDD, componente, integração do snapshot e validação física.
5. **Áudio:** SDD, validação elétrica do PCM5102A, PoC I²S, transporte, decoder e pipeline.
6. **ConfigManager:** Issue #2 concluída; persistência após reboot, capacidade e recuperação validadas no hardware de bancada.
7. **StationManager e WebAdmin:** conforme contratos e dependências definidos.

A ordem detalhada pode ser ajustada por Issues, mas nenhuma etapa pode violar os contratos deste SDD. Áudio, Wi-Fi e BMP280 fazem parte da arquitetura do produto e não estão descartados pela delimitação da #22.

## 16. Referências

- [ADR 0001 — Framework de firmware](../ADR/0001-framework-de-firmware.md)
- [SDD Display](../subsystems/display/SDD.md)
- [SDD Encoder](../subsystems/encoder/SDD.md)
- [Mapa de GPIOs](../hardware/GPIO_MAP.md)
- [SDD do TimeService](../subsystems/time/SDD.md)
- [Arquitetura funcional de Web Radio](WEB_RADIO_ARCHITECTURE.md)
- [Issue #22 — Firmware integrado](https://github.com/FernandoPucci/yz-internet-radio/issues/22)
- [Issue #24 — Versionamento](https://github.com/FernandoPucci/yz-internet-radio/issues/24)

## 17. Histórico

| Data | Alteração |
|---|---|
| 20/12/2026 | Primeira versão do SDD geral, com visão do produto, camadas e diagramas. |
| 20/12/2026 | Revisão arquitetural: contratos de dependência, Application Controller, fila central, ownership LVGL, separação do pipeline de áudio, WiFiService, sensor ambiental, estrutura de componentes compartilhados e baseline ESP-IDF 5.5.7 formalizados. |
| 20/12/2026 | Firmware integrado compilado com Display Platform, UI, Encoder Driver, Input Service e Application Controller; registro anterior à validação física integrada. |
| 20/12/2026 | Issue #22 validada no hardware: firmware gravado, Boot Splash/UI observada e encoder integrado calibrado com duas transições por detent. |
| 20/12/2026 | Issue #2 validada no hardware: recuperação de oito perfis após reabertura, 1000 atualizações, `generation=1034→2034`, e NVS com `used=61/free=1955/available=1829/total=2016`. |
| 20/12/2026 | Revisão intermediária da Issue #2: capacidade validada; reboot físico e fault injection do harness ainda pendentes naquele momento. |
| 20/12/2026 | Issue #2 concluída no hardware: power cycle com recuperação de oito perfis, fault recovery da geração 9 e 1000 atualizações até a geração 1009; NVS `used=61/free=1955/available=1829/total=2016`. |
| 20/12/2026 | Issue #2: cobertura CRUD explícita validada no harness, incluindo defaults, inclusão, consulta, atualização, remoção após reabertura e reinclusão; ciclo final `generation=1012→2012`. |
| 20/12/2026 | Issue #3: contratos do WiFiService definidos; lifecycle cooperativo, filas separadas, event sink desacoplado, perfis via ConfigManager, credenciais temporárias e estados independentes de associação/IP registrados. |
| 21/12/2026 | Issue #3: `disconnect()` implementado no worker; cancelamento de retry/backoff, motivo `REQUESTED`, IPv4 `LOST` e sequência segura `disconnect()` → `connect()` registrados. |
