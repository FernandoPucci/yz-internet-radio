<div align="center">

<img src="assets/yz-internet-radio-banner.svg" alt="YZ INTERNET RÁDIO — rádio de Internet open source baseado em ESP32-S3" width="100%">

# YZ INTERNET RÁDIO

**Rádio de Internet open source baseado em ESP32-S3**

Um projeto DIY de áudio conectado, com reprodução de streams pela Internet, interface física e visualização de informações em display colorido.

[![Status](https://img.shields.io/badge/status-em%20desenvolvimento-orange)](https://github.com/FernandoPucci/yz-internet-radio/issues)
[![Hardware](https://img.shields.io/badge/MCU-ESP32--S3-blue)](https://www.espressif.com/en/products/socs/esp32-s3)
[![Audio](https://img.shields.io/badge/audio-I²S%20%2B%20PCM5102A-0a8f8f)](https://www.ti.com/product/PCM5102A)
[![License](https://img.shields.io/badge/license-a%20definir-lightgrey)](#licença)

**[Issues e tarefas](https://github.com/FernandoPucci/yz-internet-radio/issues) · [GitHub Projects](https://github.com/users/FernandoPucci/projects/5)**

</div>

<!-- FIRMWARE_VERSION_START -->
## Versão atual do firmware

`90f2189-20261225-143437000`

- **Commit:** `90f2189`
- **Build:** `2026-12-25 14:34:37.000 UTC`

Última versão oficial gerada para a branch principal. O identificador
corresponde ao commit de origem usado para compilar o firmware; uma atualização
posterior desta seção pode estar em um commit de documentação diferente.
<!-- FIRMWARE_VERSION_END -->

---

## Visão geral

O **YZ INTERNET RÁDIO** é um rádio de Internet desenvolvido em torno do microcontrolador **ESP32-S3**. A proposta é construir um equipamento dedicado, com operação simples por controles físicos, tela colorida e uma arquitetura de firmware modular.

O desenvolvimento será incremental: cada subsistema deverá ser implementado e validado em bancada — inicialmente em protoboard — antes de avançar para a integração física e uma eventual PCB.

### Objetivos do projeto

- Reproduzir emissoras de rádio pela Internet a partir de URLs de streaming.
- Entregar áudio digital por I²S a um DAC externo.
- Apresentar informações de reprodução e condições ambientais em uma tela principal única.
- Permitir controle local por encoder.
- Disponibilizar um painel Web administrativo protegido por autenticação.
- Manter o projeto documentado, reproduzível e aberto à colaboração.

## Tela de inicialização (Boot Splash Screen)

Durante a partida, o display deverá apresentar uma tela de identidade visual do projeto, com a marca **YZ INTERNET RÁDIO**, a assinatura **by @PR2YZ**, a bandeira do Brasil e o endereço do repositório GitHub. A tela será exibida por aproximadamente **5 segundos** e então dará lugar à interface principal.

A imagem abaixo é uma referência visual da tela de inicialização. **A versão de documentação não utiliza barra de progresso**; a duração é uma especificação de comportamento do firmware, não um elemento obrigatório da arte.

<div align="center">
<img src="assets/boot-splash-concept.svg" alt="Conceito da tela de inicialização do YZ INTERNET RÁDIO, com assinatura by @PR2YZ, bandeira do Brasil e endereço do GitHub" width="100%">
</div>

A implementação deverá usar temporização não bloqueante, compatível com a arquitetura ESP-IDF. O firmware deve continuar inicializando os subsistemas durante a exibição. Os 5 segundos representam o tempo mínimo/nominal de apresentação; a transição não deverá expor uma tela principal com dados ou subsistemas ainda não prontos.

## Conceito do equipamento

| Elemento | Descrição |
|---|---|
| Unidade de processamento | ESP32-S3 |
| Conversão digital-analógica | DAC PCM5102A, conectado por I²S |
| Interface visual | Display TFT colorido de 2,8 polegadas |
| Controle físico | Encoder rotativo |
| Sensor ambiental | BMP280 — temperatura e pressão; sem canal de umidade |
| Conectividade | Wi-Fi para acesso aos streams e ao painel Web |
| Áudio Bluetooth | Transmissor Bluetooth externo alimentado pela saída analógica de linha do PCM5102A |

> **Importante:** o Bluetooth desta etapa não será implementado como um serviço controlado pelo ESP32-S3. A proposta atual é utilizar um transmissor Bluetooth externo conectado à saída analógica do DAC.

## Arquitetura funcional

O diagrama abaixo representa o fluxo lógico pretendido. Ele não deve ser interpretado como pinagem elétrica ou arquitetura de firmware já congelada.

```mermaid
flowchart LR
    A[Emissora / URL] --> B[Wi-Fi]
    B --> C[ESP32-S3]
    C --> D[Cliente de stream e decoder]
    D --> E[I²S]
    E --> F[DAC PCM5102A]
    F --> G[Saída analógica]
    G --> H[Transmissor Bluetooth externo]
    G --> I[Áudio local / amplificação]

    C <--> J[Display TFT 2,8 pol.]
    C <--> K[Encoder]
    C <--> L[BMP280]
    C <--> M[ConfigManager]
    C <--> N[Painel Web]
    M <--> O[Estações e favoritos]
```

### Blocos do sistema

- **ESP32-S3 / Firmware:** coordena conectividade, reprodução, interface, sensores e configurações.
- **Wi-Fi / Streaming:** estabelece a conexão com a emissora e recebe o fluxo de áudio.
- **Audio Engine:** gerencia o stream, o decoder, o estado de reprodução e a entrega de áudio ao I²S.
- **PCM5102A:** converte o áudio digital I²S em sinal analógico.
- **Display TFT:** apresenta o estado do rádio em uma única tela principal.
- **Encoder:** oferece interação física para seleção e controle.
- **BMP280:** fornece temperatura e pressão; umidade relativa não está
  disponível neste módulo.
- **Painel Web:** permite administrar emissoras, favoritos, configurações e diagnósticos.

## Interface principal

O modo de desligamento e relógio em standby da Issue #56 está documentado em
[docs/subsystems/standby/SDD.md](docs/subsystems/standby/SDD.md). A correção da
composição visual foi compilada, mas a nova validação física no TFT ainda está
pendente; os resultados devem ser registrados em
[VALIDATION.md](docs/subsystems/standby/VALIDATION.md).

A tela normal prevê uma única composição, sem alternância de páginas durante a
reprodução. O lifecycle de desligamento possui telas LVGL dedicadas de
animação e standby, documentadas no SDD da Issue #56. As informações abaixo
deverão permanecer visíveis simultaneamente na tela normal:

| Informação | Conteúdo |
|---|---|
| Data e hora | Relógio e data atuais |
| Temperatura | Leitura do BMP280, apresentada como `27,4C` com ícone de termômetro |
| Umidade | Indisponível no BMP280; não é exibida |
| Pressão atmosférica | Leitura do BMP280, apresentada como `948hPa` com ícone de gauge |
| Bateria | Indicador de nível, após validação do circuito de medição |
| Wi-Fi | Estado da conectividade no diagnóstico; ícone no header ainda não incluído |
| Estação | Nome da emissora selecionada |
| Stream | Codec/formato e bitrate, quando disponibilizados |
| Reprodução | Estado atual do player |
| Volume | Nível configurado |

O layout deverá ser compacto, colorido e legível no display de 2,8 polegadas. Quando uma informação não estiver disponível, a interface deverá indicar isso explicitamente, sem apresentar valores fictícios.

### Escopo efetivamente entregue nesta etapa

O foco desta entrega foi alterado para a integração do **BMP280** e sua
apresentação ambiental na UI. O sensor integrado fornece temperatura e pressão,
com ícones próprios no header e na parte inferior do standby. O relógio também
mantém os dígitos estáveis e alterna somente o `:` a cada 500 ms.

Esta decisão de escopo não representa a composição visual completa do produto.
Permanecem explicitamente para uma etapa posterior:

- ícone/indicador de Wi-Fi no header ou no standby; o estado de conectividade
  continua disponível no painel de diagnóstico e no WiFiService;
- indicador de bateria, enquanto o circuito de medição não estiver validado;
- qualquer campo, ícone ou estimativa de umidade, pois o módulo instalado é
  BMP280 e não possui esse canal.

Portanto, a ausência desses ícones nesta versão é deliberada, não uma falha de
leitura do BMP280 nem uma inferência de estado de rede a partir do sensor.

## Arquitetura de software

A arquitetura de firmware está definida no **[SDD geral](docs/architecture/SDD.md)** e segue quatro camadas:

1. **Drivers e Platform Services:** display, encoder, BMP280, I²S, Wi-Fi, storage e serviços ESP-IDF.
2. **Domain Services:** AudioEngine, StreamTransport, AudioDecoder, AudioOutput, StationManager, SensorManager e ConfigManager.
3. **Application Controller:** fronteira única de comandos, coordenação dos casos de uso, estado agregado e fila central de eventos.
4. **Presentation Adapters:** UI/LVGL e WebAdmin; enviam comandos ao Application Controller e apresentam estado/eventos, sem controlar diretamente os serviços de domínio.

A estrutura adotada é baseada em componentes compartilhados em `components/`, projeto integrado em `firmware/` e projetos autônomos em `hardware-tests/` que consomem os mesmos componentes quando promovidos. O Application Controller é proprietário da fila central; o encoder mantém sua fila privada e usa um Input Service para encaminhar eventos. Somente o contexto autorizado da UI acessa LVGL.

O inventário, os procedimentos e os links para cada aplicação de teste estão centralizados em **[Hardware Tests — inventário e guia de execução](hardware-tests/README.md)**. Consulte esse índice antes de executar um firmware de teste isolado.

### Subsistemas do produto

- **Display/UI:** [SDD Display](docs/subsystems/display/SDD.md) — TFT ILI9341, SPI, Boot Splash e LVGL; validado isoladamente.
- **Encoder:** [SDD Encoder](docs/subsystems/encoder/SDD.md) — primeiro HW-040, quadratura, detents, botão e eventos; validado isoladamente.
- **Wi-Fi:** WiFiService — conexão, reconexão e abstração de conectividade; pendente de validação.
- **Horário:** [TimeService](docs/subsystems/time/SDD.md) — horário local,
  timezone e sincronização SNTP; validação física pendente.
- **Áudio:** AudioEngine, StreamTransport, AudioDecoder e AudioOutput/I²S;
  pipeline de streaming implementado, caminho I²S/PCM5102A validado na
  montagem documentada e reprodução do stream de referência confirmada pelo
  usuário. Variantes de transporte (redirect, chunked, ICY e falhas
  injetadas), estabilidade prolongada e caracterização de desempenho/memória
  ainda requerem evidência individualizada.
- **BMP280:** componente I²C com compensação Bosch, snapshot latest-value de
  temperatura/pressão e integração ao Application Controller; umidade não faz
  parte do escopo. Gate 1 confirmou `CHIP_ID=0x58` em `0x77`; validação do
  firmware integrado ainda está pendente.
- **ConfigManager:** Issue #2 validada em hardware, com persistência NVS dedicada, snapshots versionados, recuperação após reabertura, oito perfis e teste de capacidade; proteção criptográfica de produção pendente.
- **StationManager e WebAdmin:** serviços futuros que seguem as mesmas fronteiras e não acessam diretamente a UI.

### TimeService e relógio

O relógio do header é fornecido pelo
[TimeService](docs/subsystems/time/SDD.md). A fonte é o relógio do sistema
sincronizado por SNTP; antes da primeira sincronização a UI exibe `--:--`.
O timezone lógico inicial é `America/Sao_Paulo`, representado por `BRT3`
(UTC−3 fixo). A lista de servidores e o lifecycle SNTP estão documentados no
SDD específico.

`CONFIG_LWIP_SNTP_MAX_SERVERS=4` define apenas a capacidade compilada. A
configuração efetiva deverá ser persistida e alterável pelo futuro WebAdmin,
sem novo build ou `menuconfig`.

### Plataforma de firmware

A decisão está formalizada no [ADR 0001 — ESP-IDF como framework principal](docs/ADR/0001-framework-de-firmware.md). ESP-IDF **5.5.7** é a baseline do firmware integrado, comprovada nos hardware tests de display e encoder. Alterações exigem justificativa técnica e revisão documental.

A integração híbrida com Arduino-ESP32 como componente do ESP-IDF poderá ser avaliada quando houver necessidade técnica concreta; não é requisito nem baseline.

#### Firmware integrado

O projeto ESP-IDF integrado fica em `firmware/`. A raiz do repositório não é
uma raiz ESP-IDF e os componentes compartilhados ficam em `components/`.

### Comandos físicos — firmware integrado

Com a placa conectada, substitua `<PORTA>` pela porta serial detectada
(por exemplo, `/dev/ttyACM0`). Estes comandos compilam, gravam e abrem o
monitor serial:

```bash
source /home/fernando/.espressif/v5.5.7/esp-idf/export.sh
cd firmware
idf.py --version
idf.py set-target esp32s3
idf.py build
idf.py -p <PORTA> flash monitor
```

Para atualizações rotineiras, com o ambiente ESP-IDF já carregado, o target
`esp32s3` configurado e a placa conectada, também é possível executar tudo
em uma única linha:

```bash
idf.py -p /dev/ttyACM0 build flash monitor
```

Execute o comando a partir da pasta `firmware/`. Ajuste a porta serial
conforme necessário. A etapa `build` compila o código local atualizado; não
baixa automaticamente alterações do GitHub. Para obter a versão mais recente
da branch principal, atualize primeiro o repositório com
`git pull --ff-only origin master`.

Em um `fullclean` ou na primeira configuração após mudar dependências, o
ESP-IDF pode exibir os avisos de reexecução do Component Manager/Kconfig
(`build.cmake:631` e `Missing kconfig option`). Eles são esperados quando os
componentes gerenciados atualizam a configuração; o critério de sucesso é a
mensagem final `Project build complete.`.

A compilação não substitui a validação física. Registre no monitor o boot,
a transição única da Boot Splash para a UI e os eventos do encoder.

O VS Code deve abrir a pasta `firmware/` como projeto ESP-IDF quando a extensão
precisar de uma raiz de projeto específica. Os diretórios `build/`,
`managed_components/` e o arquivo `sdkconfig` são locais/gerados; os arquivos
`sdkconfig.defaults` e `dependencies.lock`, quando existirem, são mantidos
para reprodutibilidade.

### Configurações avançadas e testes de hardware (menuconfig)

O firmware integrado possui opções próprias de diagnóstico e teste que podem
ser habilitadas pelo ESP-IDF. Elas ficam disponíveis em:

```bash
cd firmware
idf.py menuconfig
```

No menu de configuração, procure **Component config > Audio Output I2S** e
**Component config > WiFiService**. Os nomes das opções e seus efeitos são:

| Opção | Menu | Padrão | Finalidade |
|---|---|---:|---|
| `CONFIG_YZ_AUDIO_I2S_DIAGNOSTIC` | Audio Output I2S | Desabilitada | Habilita o modo integrado de diagnóstico I²S do PCM5102A e disponibiliza sua tela na UI. |
| `CONFIG_WIFI_SERVICE_RUN_LIFECYCLE_SELF_TEST` | WiFiService | Desabilitada | Executa durante o boot o self-test de criação, inicialização, start, stop, restart, deinitialization e destroy do WiFiService. Não realiza conexão a um Access Point. |
| `CONFIG_WIFI_SERVICE_RUN_DISCONNECT_SELF_TEST` | WiFiService | Desabilitada | Executa durante o boot um teste de conexão Station, solicita desconexão e verifica o estado final, link e IPv4. Requer uma rede/perfil Wi-Fi disponível para completar a etapa de conexão. |

#### Diagnóstico de áudio I²S / PCM5102A

Habilite `CONFIG_YZ_AUDIO_I2S_DIAGNOSTIC` para entrar no modo de diagnóstico
de áudio. Nesse modo:

- O firmware inicializa o componente `audio_output_i2s` e apresenta os
  indicadores da saída I²S na interface.
- A sequência de teste é iniciada somente após o comando do operador na tela
  de diagnóstico; ligar o modo não inicia automaticamente a transmissão.
- A sequência executada é
  `SILENCE → LEFT ONLY → SILENCE → RIGHT ONLY → STEREO`.
- O Wi-Fi e os self-tests do WiFiService são ignorados nesse modo.
- A configuração física validada para o módulo testado é BCLK=GPIO38,
  WS/LRCK=GPIO2 e DOUT=GPIO1; SCK do PCM5102A conectado ao GND, sem MCLK
  externo. Consulte o [SDD de áudio](docs/subsystems/audio/SDD.md) antes de
  conectar outro breakout ou revisão de módulo.

#### Self-tests do WiFiService

As opções do menu **WiFiService** são destinadas a validações de engenharia,
não ao uso normal do rádio:

- **Lifecycle self-test:** verifica o ciclo de vida do serviço e suas regras
  de chamadas duplicadas/idempotentes. Não substitui o teste de conexão Wi-Fi.
- **Disconnect self-test:** solicita uma conexão Station, em seguida solicita
  desconexão e verifica se o serviço reporta `DISCONNECTED`, link `DOWN`,
  IPv4 `LOST` e motivo `REQUESTED`.
- Os dois self-tests podem ser habilitados para uma execução de diagnóstico;
  o lifecycle é executado antes do teste de desconexão.
- Os self-tests são executados durante o boot e podem alterar temporariamente
  o estado de conectividade. Mantenha-os desabilitados no firmware de uso
  normal.

#### Aplicar ou reverter uma configuração

Depois de alterar as opções no `menuconfig`, salve a configuração, saia do
menu e compile/grave o firmware:

```bash
idf.py build
idf.py -p <PORTA> flash monitor
```

Para retornar ao comportamento normal, execute novamente
`idf.py menuconfig`, desmarque as opções de diagnóstico/teste que foram
habilitadas, salve e faça um novo build e flash. Em particular, mantenha
`CONFIG_YZ_AUDIO_I2S_DIAGNOSTIC`,
`CONFIG_WIFI_SERVICE_RUN_LIFECYCLE_SELF_TEST` e
`CONFIG_WIFI_SERVICE_RUN_DISCONNECT_SELF_TEST` desabilitadas no firmware
de produção.

**Atenção ao `sdkconfig`:** o ESP-IDF mantém as escolhas do `menuconfig`
no arquivo local `firmware/sdkconfig`. Esse arquivo pode conservar opções
habilitadas de compilações anteriores mesmo depois de atualizar a branch com
`git pull`. Portanto, atualizar o código não garante que o build local voltou
aos padrões. Confira as três opções no `menuconfig` antes de gerar uma imagem
de produção. Os valores padrão do projeto são definidos pelos arquivos
`Kconfig` dos componentes; `firmware/sdkconfig.defaults` não lista essas
três opções explicitamente.

As opções específicas do projeto são catalogadas aqui. O `menuconfig` também
expõe inúmeras configurações gerais do ESP-IDF e dos componentes gerenciados;
elas não são opções próprias do YZ INTERNET RÁDIO e devem ser alteradas
somente quando houver necessidade técnica documentada.

### Validação física registrada — Issue #22

O firmware integrado foi gravado e executado pelo usuário no hardware. Foram
confirmados:

- boot do firmware integrado e apresentação da Boot Splash/UI;
- ajuste visual da linha `Aguardando configuração`;
- rotação integrada do encoder nos dois sentidos com
  `transitions_per_detent=2`;
- comportamento final do contador após a calibração: `1` ficou sensível
  demais e o valor validado foi restaurado para `2`.

Essa evidência foi confirmada no equipamento pelo usuário; os logs completos
do monitor não estão versionados. Wi-Fi, áudio, BMP280 e WebAdmin continuam
fora da Issue #22.

### Auditoria de reprodutibilidade — Issue #22

Em 20/12/2026, os três projetos foram executados com ESP-IDF 5.5.7 após
`fullclean`, `set-target esp32s3` e `build`, todos concluindo com
`Project build complete.`:

| Projeto | Binário | Espaço livre |
|---|---:|---:|
| `firmware/` | `0xc0d00` | 25% |
| `hardware-tests/esp32s3-tft/` | `0xbe7d0` | 26% |
| `hardware-tests/esp32s3-encoder/` | `0x991e0` | 40% |

Os avisos de regeneração do Component Manager/Kconfig descritos acima
apareceram durante a primeira configuração e não impediram os builds.

Documentos de pesquisa que permanecem como referência:
- [Avaliação documental Arduino-ESP32 × ESP-IDF](docs/research/framework/FRAMEWORK_EVALUATION.md)
- [Matriz comparativa](docs/research/framework/FRAMEWORK_COMPARISON_MATRIX.md)
- [Plano de PoC](docs/research/framework/FRAMEWORK_POC_PLAN.md)

## Arquitetura de Web Radio

A arquitetura de descoberta e reprodução está sendo detalhada em **[Arquitetura de Web Radio](docs/architecture/WEB_RADIO_ARCHITECTURE.md)**. O documento propõe múltiplas fontes de estações (Radio Browser, SHOUTcast, Icecast, listas M3U/PLS/XSPF e URLs personalizadas), separação entre `StationManager` e `AudioEngine`, tratamento de HTTP/ICY, buffers independentes, diagnóstico e validação da saída I²S com o PCM5102A.

## Biblioteca de emissoras

A biblioteca inicial de estações será fornecida pelo firmware. Em uma etapa posterior, o painel Web permitirá administrar emissoras e favoritos.

As duas origens deverão utilizar **o mesmo modelo interno de dados** e o mesmo fluxo de gerenciamento. Isso evita manter uma estrutura para estações compiladas e outra incompatível para estações cadastradas pelo painel.

## Painel Web

O painel administrativo deverá permitir:

- Gerenciar emissoras e favoritos.
- Consultar e alterar configurações previstas pelo firmware.
- Consultar informações de diagnóstico, como conectividade Wi-Fi, estado do stream e versão do firmware.

### Requisitos de segurança

- Acesso administrativo protegido por autenticação.
- Senhas nunca armazenadas em texto puro.
- Armazenamento com algoritmo apropriado para password hashing e salt individual.
- Não utilizar MD5 ou SHA-256 simples para armazenar senhas.
- **Não haverá API REST pública nesta primeira versão.**

## Documentação técnica

O índice de documentos está em **[docs/README.md](docs/README.md)**. O inventário de hardware, software, bibliotecas, protocolos, técnicas e ferramentas está em **[inventário tecnológico](docs/reference/TECHNOLOGY_INVENTORY.md)**; ele diferencia tecnologias adotadas, implementadas, validadas e planejadas e aponta para os SDDs e procedimentos correspondentes.

## Arquitetura e documentação

A arquitetura geral do produto está consolidada no **[SDD — Arquitetura geral](docs/architecture/SDD.md)**. O SDD geral organiza responsabilidades, interfaces, fluxos, decisões e pendências, sem substituir os documentos específicos de cada subsistema.

### SDDs dos subsistemas validados

- [SDD — Display TFT](docs/subsystems/display/SDD.md): ILI9341, SPI, Boot Splash, LVGL e interface validada.
- [SDD — Encoder HW-040](docs/subsystems/encoder/SDD.md): quadratura, detents, botão, debounce e eventos.
- [SDD — ConfigManager](docs/subsystems/config-manager/SDD.md): modelo, persistência NVS, snapshots, migração e segurança.
- [SDD — BMP280](docs/subsystems/bmp280/SDD.md): temperatura, pressão,
  compensação, snapshots e ausência explícita de umidade.
- [Mapa centralizado de GPIOs](docs/hardware/GPIO_MAP.md).

### Plataforma de firmware

A decisão foi formalizada no [ADR 0001 — ESP-IDF como framework principal](docs/ADR/0001-framework-de-firmware.md). A Issue [#1](https://github.com/FernandoPucci/yz-internet-radio/issues/1) está concluída.

ESP-IDF é a plataforma principal. A integração híbrida com Arduino-ESP32 como componente do ESP-IDF poderá ser avaliada quando houver necessidade técnica concreta; não é requisito nem baseline atual.

Documentos de pesquisa que permanecem como referência:
- [Avaliação documental Arduino-ESP32 × ESP-IDF](docs/research/framework/FRAMEWORK_EVALUATION.md)
- [Matriz comparativa](docs/research/framework/FRAMEWORK_COMPARISON_MATRIX.md)
- [Plano de PoC](docs/research/framework/FRAMEWORK_POC_PLAN.md)

## Inventário tecnológico

O projeto mantém um **[Inventário Tecnológico](docs/reference/TECHNOLOGY_INVENTORY.md)** com o levantamento organizado de hardware, componentes, plataforma de firmware, bibliotecas, protocolos, ferramentas e referências técnicas utilizadas ou avaliadas no YZ INTERNET RÁDIO. O documento identifica o estado de maturidade de cada tecnologia — validada, implementada, decidida, proposta ou pendente — e aponta para as especificações e evidências relacionadas. Consulte também o [índice completo da documentação](docs/README.md) para acessar os SDDs, ADRs, mapas de hardware e documentos de pesquisa.

## Decisões técnicas e validação

O projeto diferencia hardware e software validados, decisões aprovadas e itens ainda pendentes.

### Confirmado ou validado

- MCU: ESP32-S3-WROOM-1 N16R8, 16 MB Flash e 8 MB PSRAM.
- Framework principal: ESP-IDF; versão 5.5.7 comprovada nos hardware tests.
- Display: TFT ILI9341 2,8", SPI, resolução física 240 × 320 e UI landscape 320 × 240.
- Pinagem TFT validada: GPIO 8–12, conforme [GPIO_MAP.md](docs/hardware/GPIO_MAP.md).
- Encoder HW-040 #1 validado: CLK GPIO 4, DT GPIO 5 e SW GPIO 6.
- DAC PCM5102A por I²S: caminho físico validado na montagem documentada; reprodução do stream de referência confirmada. A validação de estabilidade prolongada e desempenho sob carga simultânea continua pendente.
- Bluetooth: transmissor externo conectado à saída analógica do DAC.
- BMP280 identificado no Gate 1 por `CHIP_ID=0x58` em `0x77`; a validação
  física do firmware integrado e dos GPIOs candidatos 21/47 continua pendente.
- Produto Internet-only, sem SI4732.
- Desenvolvimento incremental, com validação dos subsistemas em bancada antes da PCB.

### Pendências técnicas

- Validar Wi-Fi e conectividade no hardware integrado.
- Ampliar a validação de estabilidade do pipeline de áudio sob carga e caracterizar a saída analógica; consultar o SDD de áudio para os limites já observados e pendências de medição.
- Selecionar decoder, codecs, buffers e estratégia de streaming.
- Validar o BMP280 no firmware integrado e concluir a validação dos GPIOs
  candidatos 21/47.
- Definir proteção criptográfica de credenciais para produção, painel Web e autenticação.
- Validar circuito de bateria e método de medição, se mantido no escopo do produto.

Nenhuma pinagem ou circuito ainda não validado deve ser tratado como definitivo. O segundo encoder permanece fora do escopo atual e sem GPIO reservado.

## Plano de desenvolvimento

A sequência atual da Etapa 1 prioriza a arquitetura e a integração incremental:

| Ordem | Foco | Issue |
|---|---|---|
| Concluída | Validação isolada do primeiro encoder | [#9](https://github.com/FernandoPucci/yz-internet-radio/issues/9) |
| Concluída | SDD geral e consolidação dos SDDs dos subsistemas | [#26](https://github.com/FernandoPucci/yz-internet-radio/issues/26) |
| Decisão concluída | ESP-IDF como framework principal; híbrido condicional | [#1](https://github.com/FernandoPucci/yz-internet-radio/issues/1) |
| Concluída | Firmware integrado: display + encoder | [#22](https://github.com/FernandoPucci/yz-internet-radio/issues/22) |
| Após #22 | Versionamento automático e exibição na Boot Splash | [#24](https://github.com/FernandoPucci/yz-internet-radio/issues/24) |

**Acompanhe o trabalho:** [Issues abertas](https://github.com/FernandoPucci/yz-internet-radio/issues) · [Quadro do projeto](https://github.com/users/FernandoPucci/projects/5)

## Referências técnicas

As referências abaixo foram reunidas para apoiar a pesquisa e as decisões de implementação. A presença de uma referência não significa que sua solução já tenha sido adotada.

### Áudio digital e DAC

- [PCM5102A — Texas Instruments (datasheet)](https://www.ti.com/lit/ds/symlink/pcm5102a.pdf)
- [I²S bus specification — Philips Semiconductors / NXP (UM11732)](https://www.nxp.com/docs/en/user-manual/UM11732.pdf)
- [What is the I²S communication protocol? — DigiKey](https://www.digikey.com.br/en/maker/tutorials/2023/what-is-the-i2s-communication-protocol)
- [ESP32 Audio Project — Internet Radio with I²S DAC](https://www.digikey.com.br/en/maker/projects/esp32-audio-project-part-i-internet-radio-with-is-dac/b8378782c8524ab78bc1335a2ddb57cb)

### Streaming e projetos de referência

- [ESP32-audioI2S — fork de referência do projeto](https://github.com/FernandoPucci/ESP32-audioI2S)
- [Icecast Protocol Specification](https://gist.github.com/ePirat/adc3b8ba00d85b7e3870)
- [M5StickC WebRadio — projeto semelhante](https://github.com/esikora/M5StickC_WebRadio)

## Como contribuir

Contribuições, testes e sugestões são bem-vindos. Antes de propor alterações arquiteturais:

1. Consulte as [Issues existentes](https://github.com/FernandoPucci/yz-internet-radio/issues).
2. Descreva o problema, a motivação e o impacto da mudança.
3. Preserve as decisões já validadas ou apresente justificativa técnica para revisá-las.
4. Sempre que possível, valide o subsistema isoladamente em bancada.
5. Atualize a documentação junto com o código.

## Licença

A licença open source ainda precisa ser definida e registrada no repositório. Até essa decisão, não presuma uma licença específica para reutilização ou redistribuição do código.

---

<div align="center">

**YZ INTERNET RÁDIO**  
*Projeto DIY • ESP32-S3 • Internet Radio*

</div>
