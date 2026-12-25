# Inventário tecnológico — YZ INTERNET RÁDIO

- **Status:** documento de referência; descreve tecnologias adotadas, implementadas, validadas e ainda planejadas.
- **Hardware principal:** ESP32-S3-WROOM-1 N16R8 (16 MB Flash, 8 MB PSRAM).
- **Framework baseline:** ESP-IDF 5.5.7.
- **Fonte de configuração de dependências:** `firmware/dependencies.lock`.
- **Arquitetura normativa:** [SDD geral](../architecture/SDD.md).

> Este inventário consolida o conjunto tecnológico do projeto. Ele não substitui os SDDs, ADRs, READMEs de hardware tests ou o código-fonte. A presença de uma tecnologia nesta lista não significa, por si só, que ela esteja implementada ou validada.

## 1. Como interpretar os estados

Os estados descrevem a maturidade da tecnologia no escopo indicado:

| Estado | Significado |
|---|---|
| **VALIDATED** | Funcionamento observado e confirmado no hardware ou teste correspondente. |
| **IMPLEMENTED** | Existe implementação no firmware ou componente, mas a validação física/funcional completa pode continuar pendente. |
| **DECIDED** | Escolha aprovada para orientar a arquitetura; não implica implementação concluída. |
| **PROPOSED** | Tecnologia ou capacidade prevista em documento de arquitetura, ainda sem compromisso de implementação. |
| **PENDING** | Definição, integração ou validação ainda necessária. |

Uma tecnologia pode ter estados diferentes por camada. Por exemplo, o PCM5102A e o caminho I²S estão validados na montagem de diagnóstico, mas isso não equivale à validação de todos os cenários do pipeline completo de streaming.

## 2. Hardware

| Tecnologia / componente | Uso no projeto | Estado | Referência |
|---|---|---|---|
| ESP32-S3-WROOM-1 N16R8 | MCU principal, Wi-Fi integrado, execução do firmware | DECIDED; módulo identificado | [SDD geral](../architecture/SDD.md) |
| Flash de 16 MB | Armazenamento de firmware e dados | Identificada; particionamento em evolução | [SDD geral](../architecture/SDD.md) |
| PSRAM de 8 MB | Memória externa para buffers e recursos compatíveis | Identificada; estratégia de alocação deve ser medida | [SDD geral](../architecture/SDD.md) |
| TFT 2,8" com controlador ILI9341 | Interface visual SPI, resolução física 240 × 320 e UI landscape 320 × 240 | VALIDATED em bancada | [SDD Display](../subsystems/display/SDD.md) |
| Encoder rotativo HW-040 / KY-040 #1 | Entrada de rotação e botão | VALIDATED em bancada e integrado | [SDD Encoder](../subsystems/encoder/SDD.md) |
| DAC PCM5102A | Conversão de áudio digital I²S para saída analógica estéreo | DECIDED; caminho I²S e reprodução de referência validados na montagem documentada | [SDD Áudio](../subsystems/audio/SDD.md) |
| Transmissor Bluetooth externo | Recebe áudio analógico do DAC | DECIDED; não é um subsistema A2DP do ESP32 | [README principal](../../README.md) |
| BMP280 | Temperatura e pressão; sem umidade relativa | IMPLEMENTED; Gate 1 confirmado, integração física pendente | [SDD BMP280](../subsystems/bmp280/SDD.md) |
| Segundo encoder HW-040 | Entrada física adicional | PROPOSED; sem GPIO reservado | [Mapa de GPIOs](../hardware/GPIO_MAP.md) |
| Circuito/medição de bateria | Alimentação e indicação de nível | PENDING | [SDD geral](../architecture/SDD.md) |

### 2.1 GPIOs validados

O mapa centralizado é a fonte oficial para atribuições e estados elétricos. No estado documental consultado:

| Subsistema | GPIOs | Estado |
|---|---|---|
| Encoder #1 | GPIO4 (CLK), GPIO5 (DT), GPIO6 (SW) | VALIDATED |
| TFT ILI9341 | GPIO8 (RST), GPIO9 (DC), GPIO10 (CS), GPIO11 (MOSI), GPIO12 (SCLK) | VALIDATED |
| PCM5102A | GPIO38 (BCLK), GPIO2 (LRCK/WS), GPIO1 (DOUT) | VALIDATED |

MCLK externo não é utilizado na montagem I²S validada; o pino SCK do PCM5102A foi conectado ao GND. Consulte o [mapa de GPIOs](../hardware/GPIO_MAP.md) e o [SDD de áudio](../subsystems/audio/SDD.md) antes de reproduzir a montagem. Não derive novas atribuições a partir desta tabela: o mapa central contém regras e histórico de validação.

## 3. Plataforma de software e linguagens

| Tecnologia | Papel | Estado |
|---|---|---|
| ESP-IDF 5.5.7 | Framework principal, APIs de hardware, build e integração | DECIDED; baseline do firmware integrado |
| FreeRTOS | Tasks, filas, sincronização e temporização | Adotado pela plataforma ESP-IDF |
| C | Linguagem principal dos componentes e firmware | Adotada |
| Python 3 | Scripts auxiliares, incluindo geração do identificador de firmware | Implementado em ferramentas do projeto |
| CMake | Sistema de build do ESP-IDF e componentes | Adotado |
| Kconfig / menuconfig | Configuração de componentes e opções de diagnóstico | Adotado |
| Git | Controle de versão e rastreabilidade | Adotado |
| GitHub | Repositório oficial, Issues, Pull Requests e planejamento | Adotado |
| YAML | Manifestos/configuração de dependências gerenciadas | Adotado pelo ESP-IDF Component Manager |

**Não é baseline:** Arduino-ESP32 como framework principal. Uma integração híbrida ESP-IDF + Arduino permanece possível somente mediante justificativa técnica e avaliação, conforme [ADR 0001](../ADR/0001-framework-de-firmware.md).

## 4. Bibliotecas e componentes de software

As versões abaixo são as declaradas no lockfile do firmware integrado. Não confundir componentes externos do ESP Component Registry com componentes nativos fornecidos pelo próprio ESP-IDF.

| Biblioteca / componente | Versão fixada | Responsabilidade | Estado |
|---|---:|---|---|
| `lvgl/lvgl` | 9.6.1 | Biblioteca gráfica da UI | Integrada; UI validada no hardware |
| `espressif/esp_lvgl_port` | 2.9.3 | Integração LVGL com ESP-IDF/Display | Integrada; display/UI validados |
| `espressif/esp_lcd_ili9341` | 2.1.0 | Driver do controlador ILI9341 | Integrado; display validado |
| `espressif/esp_audio_codec` | 2.2.1 | Decodificação de áudio, incluindo AAC/HE-AAC no pipeline implementado | Integrada; stream de referência reproduzido |
| `espressif/cmake_utilities` | 0.5.3 | Utilitários CMake requeridos por dependências | Dependência transitiva |

O lockfile também registra `idf: 5.5.7` como framework/target e declara como dependências diretas `esp_audio_codec`, `esp_lcd_ili9341`, `esp_lvgl_port` e `lvgl`.

### 4.1 Recursos nativos ESP-IDF utilizados

Estes recursos pertencem à plataforma ESP-IDF e não devem ser apresentados como bibliotecas externas independentes do lockfile:

- `esp_wifi` / APIs de Wi-Fi e eventos de rede;
- `esp_http_client` para transporte HTTP/HTTPS;
- `esp-tls`, Mbed TLS e bundle de certificados para TLS, conforme configuração;
- `esp_lcd`, SPI/GPIO e drivers de periféricos;
- driver I²S, DMA e APIs de alocação com capabilities;
- NVS para persistência;
- FreeRTOS para tasks, queues, mutexes e sincronização.

A configuração efetiva de cada recurso deve ser conferida no código, Kconfig e build da revisão em análise.

### 4.2 Componentes próprios relevantes

| Componente | Responsabilidade / fronteira |
|---|---|
| `application` | Application Controller, comandos, estado agregado e fila central de eventos |
| `board_config` | Configuração central de recursos da placa, incluindo GPIOs |
| `display_platform` | Abstração de display e integração de baixo nível |
| `ui` | UI LVGL; acesso restrito ao contexto autorizado de apresentação |
| `encoder` | Aquisição e interpretação dos eventos do encoder |
| `config_manager` | Persistência e recuperação da configuração em NVS |
| `wifi_service` | Lifecycle e conectividade Wi-Fi Station |
| `stream_transport` | Transporte de stream, HTTP/HTTPS, leitura e metadados ICY |
| `audio_decoder` | Decodificação dos formatos suportados pelo pipeline |
| `audio_engine` | Coordenação de reprodução e recursos da sessão de áudio |
| `audio_output_i2s` | Saída PCM por I²S/DMA e diagnóstico do PCM5102A |
| `firmware_version` | Geração do identificador de versão baseado no commit e timestamp |

A lista representa os componentes próprios relevantes à arquitetura integrada; a existência de um componente não implica que todos os casos de uso futuros estejam concluídos. Ver [SDD geral](../architecture/SDD.md) e SDDs de subsistemas.

## 5. Protocolos, interfaces e formatos

| Tecnologia | Aplicação | Estado |
|---|---|---|
| Wi-Fi (Station) | Conectividade de rede do rádio | Implementado; validação de conectividade deve seguir o status do firmware/Issue |
| TCP/IP e DNS | Transporte de rede e resolução de host | Utilizados pelo stack ESP-IDF |
| HTTP | Recepção de streams | Implementado |
| HTTPS / TLS | Streams protegidos e validação de certificados | Implementado; cenários de carga e estabilidade continuam sujeitos a medição |
| HTTP redirects | Seguir redirecionamentos de servidores de stream | Implementado no transporte |
| HTTP chunked transfer encoding | Receber respostas em blocos | Implementado no transporte |
| ICY metadata / `icy-metaint` | Extrair metadados in-band quando fornecidos pela emissora | Parser genérico implementado; disponibilidade depende do servidor |
| AAC / AAC-Plus / HE-AAC (AAC-SBR) | Codec do stream de referência | Decodificação integrada, reprodução e codec/bitrate observados na UI |
| PCM signed 16-bit estéreo | Formato de saída do decoder | Utilizado pelo pipeline |
| PCM signed 32-bit estéreo | Formato entregue ao componente I²S | Utilizado pelo pipeline |
| I²S Philips, estéreo | Interface digital ESP32-S3 → PCM5102A | VALIDATED na montagem documentada |
| SPI | Comunicação ESP32-S3 → TFT ILI9341 | VALIDATED |
| NVS | Persistência local do ConfigManager | VALIDATED |
| A2DP / Bluetooth | Transporte sem fio de áudio via transmissor externo | Fora do firmware ESP32; sinal analógico é fornecido pelo DAC |

A compatibilidade com um protocolo ou codec não garante que toda emissora o utilize corretamente. Codec, bitrate e metadados podem estar ausentes, incorretos ou variar por estação.

## 6. Técnicas de engenharia e arquitetura

| Técnica / padrão | Aplicação | Situação |
|---|---|---|
| Arquitetura em quatro camadas | Drivers/Platform Services, Domain Services, Application Controller e Presentation Adapters | DECIDED; contrato no SDD geral |
| Ownership explícito | Propriedade única de filas, estado mutável, periféricos e recursos concorrentes | Regra arquitetural |
| Event-driven / filas FreeRTOS | Desacoplamento entre entradas, aplicação e serviços | Implementado nos subsistemas integrados conforme seus contratos |
| Producer/consumer | Separação entre rede, buffer encoded, decoder e saída PCM | Implementado no pipeline de áudio |
| Backpressure e buffering | Absorver variação da rede e desacoplar etapas do pipeline | Implementado; parâmetros de desempenho sujeitos a medição |
| Reconexão cooperativa e timeouts | Recuperação de falhas de transporte | Implementado no fluxo de streaming |
| TLS com validação de certificados | Proteção do transporte HTTPS | Implementado conforme configuração do cliente |
| DMA | Transferência de dados do I²S | Implementado e validado no diagnóstico |
| Alocação por capabilities | Seleção de RAM interna, PSRAM e memória DMA-capable | Recurso ESP-IDF disponível; política/medição global de memória é trabalho de engenharia |
| NVS com snapshots alternados | Persistência resiliente da configuração | VALIDATED no ConfigManager |
| CRC32 e generation | Verificação de integridade e seleção de snapshot | VALIDATED no ConfigManager |
| Debounce e máquina de estados de quadratura | Leitura robusta do HW-040 | VALIDATED no encoder |
| Versionamento por Git SHA + timestamp UTC | Identificação reproduzível do firmware | Implementado |
| Testes isolados de hardware | Bring-up e validação incremental antes da integração | Adotado; inventário em `hardware-tests/README.md` |
| Build reproduzível e lockfile | Fixação de framework e componentes externos | Adotado |
| Observabilidade por logs/snapshots | Diagnóstico de estados, erros e contadores | Implementado por subsistema; cobertura global evolutiva |

### 6.1 Memória e desempenho

O hardware possui 8 MB de PSRAM, mas nem toda alocação pode ou deve ser movida para ela. A arquitetura de áudio documenta buffers encoded, buffers de decodificação pendente e buffers de conversão PCM preferencialmente em PSRAM; controle, stacks e buffers DMA sujeitos aos requisitos das APIs permanecem em memória interna.

A redistribuição definitiva deve respeitar requisitos de DMA, alinhamento, latência e acessibilidade durante operações de Flash/cache. O projeto ainda precisa manter uma auditoria quantitativa sob carga simultânea, com heap interno/PSRAM, maior bloco livre, capabilities, stacks e picos por subsistema. Não inferir margem de memória apenas pela capacidade nominal de 8 MB.

## 7. Ferramentas de desenvolvimento e validação

| Ferramenta | Uso |
|---|---|
| Ubuntu 22.04 LTS | Ambiente de desenvolvimento utilizado |
| Visual Studio Code | Edição e integração com ESP-IDF |
| ESP-IDF 5.5.7 e ESP-IDF Extension | Configuração, build, flash e monitor |
| `idf.py` | Build, menuconfig, flash, monitor e size |
| ESP-IDF Component Manager | Resolução e fixação de componentes |
| esptool | Identificação, gravação e inspeção do ESP32 |
| Git / GitHub | Branches, commits, Issues, PRs e histórico |
| Monitor serial | Logs de boot, estado e diagnóstico |
| Multímetro e inspeção de continuidade | Verificação elétrica e pinagem em bancada |
| Protoboard | Validação incremental de subsistemas antes da PCB |

### 7.1 Estrutura de validação

Os projetos independentes em `hardware-tests/` são aplicações ESP-IDF autônomas. O inventário e as instruções gerais ficam em [hardware-tests/README.md](../../hardware-tests/README.md); cada aplicação possui README próprio com procedimento, pinagem, resultados e riscos.

| Hardware test | Finalidade | Estado resumido |
|---|---|---|
| `esp32s3-hello` | Smoke test de boot e console serial | Teste básico/histórico |
| `esp32s3-tft` | Bring-up ILI9341, Boot Splash e UI LVGL | VALIDATED |
| `esp32s3-encoder` | HW-040, quadratura e botão | VALIDATED funcionalmente |
| `esp32s3-config` | Capacidade, persistência, recuperação e fault injection do ConfigManager | VALIDATED conforme SDD |
| `esp32s3-wifi-profile-maintenance` | Atualização controlada de perfil Wi-Fi já persistido | Utilitário operacional; não valida WiFiService |
| Diagnóstico I²S no firmware integrado | Sequência PCM e saída para PCM5102A | VALIDATED na montagem documentada; não é projeto autônomo em hardware-tests |

Build aprovado não é sinônimo de validação física. Consulte o README individual e registre evidências antes de promover qualquer item para VALIDATED.

## 8. Tecnologias planejadas ou em avaliação

Os itens abaixo aparecem nos documentos de arquitetura como possibilidades ou etapas futuras; não devem ser interpretados como recursos já entregues:

- **StationManager e catálogo de estações:** Radio Browser, SHOUTcast, Icecast e URLs personalizadas.
- **Importação de playlists:** M3U, PLS e XSPF.
- **WebAdmin:** painel administrativo autenticado para estações, favoritos, configurações e diagnóstico.
- **BMP280:** validação elétrica/funcional do firmware integrado e dos GPIOs
  candidatos; consulte o [SDD BMP280](../subsystems/bmp280/SDD.md).
- **Medição de bateria:** circuito, leitura e calibração.
- **Segundo encoder:** definição de interface, GPIOs e comportamento.
- **Segurança de armazenamento:** avaliar NVS Encryption, Flash Encryption e Secure Boot para uma versão de produção; não declarar esses mecanismos ativos sem evidência de configuração.
- **Auditoria de memória:** medições quantitativas e análise de buffers/stacks em operação simultânea.
- **PCB:** somente após validação dos subsistemas e consolidação do mapa elétrico.

Para catálogo e reprodução, consulte [Arquitetura de Web Radio](../architecture/WEB_RADIO_ARCHITECTURE.md), cujo conteúdo é explicitamente uma proposta arquitetural para pesquisa e validação.

## 9. Rastreabilidade documental

| Assunto | Documento de referência |
|---|---|
| Visão geral, build, versão e estado do produto | [README principal](../../README.md) |
| Índice de documentação | [docs/README.md](../README.md) |
| Arquitetura, camadas, ownership e requisitos | [SDD geral](../architecture/SDD.md) |
| Framework e decisão ESP-IDF | [ADR 0001](../ADR/0001-framework-de-firmware.md) |
| Mapa central de GPIOs | [GPIO_MAP.md](../hardware/GPIO_MAP.md) |
| Display TFT / LVGL | [SDD Display](../subsystems/display/SDD.md) |
| Encoder HW-040 | [SDD Encoder](../subsystems/encoder/SDD.md) |
| ConfigManager / NVS | [SDD ConfigManager](../subsystems/config-manager/SDD.md) |
| Áudio / I²S / PCM5102A | [SDD Áudio](../subsystems/audio/SDD.md) |
| Descoberta e reprodução de estações | [Arquitetura de Web Radio](../architecture/WEB_RADIO_ARCHITECTURE.md) |
| Inventário e procedimentos dos testes de hardware | [Hardware Tests README](../../hardware-tests/README.md) |
| Dependências externas e versões exatas | [firmware/dependencies.lock](../../firmware/dependencies.lock) |

## 10. Manutenção deste inventário

Atualize este documento no mesmo conjunto de trabalho sempre que uma mudança:

1. adicionar, remover ou substituir um componente de hardware;
2. alterar framework, toolchain, biblioteca ou versão fixada;
3. introduzir um protocolo, codec ou formato;
4. promover uma tecnologia de PROPOSED/PENDING para IMPLEMENTED ou VALIDATED;
5. alterar arquitetura, ownership, estratégia de memória ou procedimento de teste.

Antes de marcar um item como VALIDATED, vincule a evidência correspondente (SDD, hardware test, logs ou registro de validação). Ao atualizar uma versão de dependência, confira o lockfile real; não copie versões de documentação antiga. Preserve as distinções entre hardware identificado, decisão aprovada, código implementado e comportamento observado.

---

## Referências externas

- [ESP-IDF Programming Guide — ESP32-S3, v5.5.7](https://documentation.espressif.com/projects/esp-idf/en/v5.5.7/esp32s3/index.html)
- [ESP-IDF — Support for External RAM](https://documentation.espressif.com/projects/esp-idf/en/v5.5.7/esp32s3/api-guides/external-ram.html)
- [ESP-IDF — Memory Types](https://documentation.espressif.com/projects/esp-idf/en/v5.5.7/esp32s3/api-guides/memory-types.html)
- [ESP-IDF — Heap Memory Allocation](https://docs.espressif.com/projects/esp-idf/en/v5.5.7/esp32s3/api-reference/system/mem_alloc.html)
- [PCM5102A — Texas Instruments](https://www.ti.com/product/PCM5102A)
- [I²S bus specification — NXP](https://www.nxp.com/docs/en/user-manual/UM11732.pdf)
- [Icecast Protocol Specification](https://gist.github.com/ePirat/adc3b8ba00d85b7e3870)
