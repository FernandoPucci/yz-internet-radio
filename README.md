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

A implementação deverá usar temporização não bloqueante (por exemplo, baseada em `millis()` no Arduino Core ou mecanismo equivalente no ESP-IDF). O firmware deve continuar inicializando os subsistemas durante a exibição. Os 5 segundos representam o tempo mínimo/nominal de apresentação; a transição não deverá expor uma tela principal com dados ou subsistemas ainda não prontos.

## Conceito do equipamento

| Elemento | Descrição |
|---|---|
| Unidade de processamento | ESP32-S3 |
| Conversão digital-analógica | DAC PCM5102A, conectado por I²S |
| Interface visual | Display TFT colorido de 2,8 polegadas |
| Controle físico | Encoder rotativo |
| Sensor ambiental | BME280 — temperatura, umidade relativa e pressão atmosférica |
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

    C <--> J[Display TFT 2,8"]
    C <--> K[Encoder]
    C <--> L[BME280]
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
- **BME280:** fornece as grandezas ambientais.
- **Painel Web:** permite administrar emissoras, favoritos, configurações e diagnósticos.

## Interface principal

A primeira versão prevê uma única tela, sem alternância de páginas ou telas secundárias. As informações abaixo deverão permanecer visíveis simultaneamente:

| Informação | Conteúdo |
|---|---|
| Data e hora | Relógio e data atuais |
| Temperatura | Leitura do BME280 |
| Umidade | Valor percentual identificado como **% UR** |
| Pressão atmosférica | Leitura do BME280 |
| Bateria | Indicador de nível, após validação do circuito de medição |
| Wi-Fi | Estado da conectividade |
| Estação | Nome da emissora selecionada |
| Stream | Codec/formato e bitrate, quando disponibilizados |
| Reprodução | Estado atual do player |
| Volume | Nível configurado |

O layout deverá ser compacto, colorido e legível no display de 2,8 polegadas. Quando uma informação não estiver disponível, a interface deverá indicar isso explicitamente, sem apresentar valores fictícios.

## Organização lógica do firmware

A implementação deverá manter responsabilidades separadas e interfaces claras entre os módulos. A estrutura final de diretórios será definida após a escolha do framework e do ambiente de build.

| Módulo lógico | Responsabilidade |
|---|---|
| `ConfigManager` | Configurações, valores padrão, validação e persistência |
| `WiFiManager` | Conexão, reconexão e estado da rede |
| `AudioEngine` | Stream, decoder, reprodução, volume e saída I²S |
| `DisplayManager` | Desenho e atualização da tela principal |
| `InputManager` | Leitura e tratamento do encoder |
| `SensorManager` | Aquisição e disponibilização dos dados do BME280 |
| `BatteryMonitor` | Monitoramento da bateria, após definição do circuito |
| `StationManager` | Modelo, consulta, seleção e gerenciamento das emissoras |
| `WebAdmin` | Interface administrativa e autenticação |

Os nomes acima representam uma proposta de separação lógica; não significam que todos os módulos já estejam implementados.

## Arquitetura de Web Radio

A arquitetura de descoberta e reprodução está sendo detalhada em **[docs/WEB_RADIO_ARCHITECTURE.md](docs/WEB_RADIO_ARCHITECTURE.md)**. O documento propõe múltiplas fontes de estações (Radio Browser, SHOUTcast, Icecast, listas M3U/PLS/XSPF e URLs personalizadas), separação entre `StationManager` e `AudioEngine`, tratamento de HTTP/ICY, buffers independentes, diagnóstico e validação da saída I²S com o PCM5102A.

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

## Engenharia de plataforma e SDD

A seleção do framework será conduzida por pesquisa documental, matriz comparativa e prova de conceito reproduzível. A decisão permanece em aberto até a conclusão dos testes.

- [Avaliação documental Arduino-ESP32 × ESP-IDF](docs/FRAMEWORK_EVALUATION.md)
- [Matriz comparativa e critérios de decisão](docs/FRAMEWORK_COMPARISON_MATRIX.md)
- [Plano de prova de conceito](docs/FRAMEWORK_POC_PLAN.md)
- [ADR 0001 — decisão de framework (pendente)](docs/ADR/0001-framework-de-firmware.md)
- [SDD — display TFT e bring-up SPI](docs/SDD_DISPLAY_TFT.md)

## Decisões técnicas e validação

O projeto mantém explícita a diferença entre o que já está definido e o que ainda precisa ser avaliado.

### Requisitos e definições atuais

- MCU: ESP32-S3.
- DAC: PCM5102A por I²S.
- Display: TFT colorido de 2,8 polegadas.
- Bring-up validado: controlador ILI9341, SPI em GPIO 12/11/10/9/8, driver
  `esp_lcd_ili9341` 2.1.0 sobre ESP-IDF 5.5.7.
- Encoder físico para interação.
- Sensor ambiental BME280.
- Saída analógica do DAC disponível para um transmissor Bluetooth externo.
- Painel Web administrativo com autenticação.
- Biblioteca de estações com estrutura de dados compartilhada entre firmware e painel.
- Validação dos subsistemas em bancada antes da PCB.

### Decisões pendentes

- Escolha entre **Arduino Core** e **ESP-IDF**.
- Biblioteca/estratégia definitiva para reprodução de streams.
- Orientação e renderização de texto do display TFT após o bring-up mínimo.
- Identificação do encoder e definição da pinagem.
- Definição dos GPIOs de I²S após identificar a placa ESP32-S3 e validar a montagem.
- Identificação da bateria, química, circuito de carga/proteção e método de medição.
- Definição do mecanismo de persistência e detalhes de implementação do painel Web.

Nenhuma pinagem ou circuito de bateria deve ser considerado definitivo antes da identificação dos componentes reais e da validação elétrica.

## Plano de desenvolvimento

O trabalho está organizado em marcos e Issues. A sequência prioriza as decisões de base e a validação do caminho de áudio antes da integração completa da interface.

| Marco | Foco | Issues |
|---|---|---|
| M0 | Fundação técnica e decisões arquiteturais | [#1](https://github.com/FernandoPucci/yz-internet-radio/issues/1) |
| M1 | Firmware, Wi-Fi e Audio Engine | [#2–#6](https://github.com/FernandoPucci/yz-internet-radio/issues/2) |
| M2 | Display, tela principal e encoder | [#7–#9](https://github.com/FernandoPucci/yz-internet-radio/issues/7) |
| M3 | BME280 e monitoramento da bateria | [#10–#11](https://github.com/FernandoPucci/yz-internet-radio/issues/10) |
| M4 | Modelo de emissoras, persistência e favoritos | [#12–#13](https://github.com/FernandoPucci/yz-internet-radio/issues/12) |
| M5 | Painel Web, autenticação e diagnóstico | [#14–#15](https://github.com/FernandoPucci/yz-internet-radio/issues/14) |

**Acompanhe o trabalho:** [Issues abertas](https://github.com/FernandoPucci/yz-internet-radio/issues) · [Quadro do projeto](https://github.com/users/FernandoPucci/projects/5)

## Referências técnicas

As referências abaixo foram reunidas para apoiar a pesquisa e as decisões de implementação. A presença de uma referência não significa que sua solução já tenha sido adotada.

### Áudio digital e DAC

- [PCM5102A — Texas Instruments (datasheet)](https://www.ti.com/lit/ds/symlink/pcm5102a.pdf)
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
