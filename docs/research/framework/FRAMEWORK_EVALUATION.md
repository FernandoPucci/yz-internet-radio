# Avaliação de plataforma — Arduino-ESP32 × ESP-IDF

- Projeto: YZ INTERNET RÁDIO
- Status: pesquisa documental e análise preliminar; decisão não tomada
- Data de referência: 14/12/2026
- Hardware-alvo: ESP32-S3-WROOM-1 N16R8 (16 MB Flash, 8 MB PSRAM), DAC PCM5102A por I²S
- Issue de controle: [#1 — Gate de plataforma](https://github.com/FernandoPucci/yz-internet-radio/issues/1)

> Este documento reúne evidências documentais e análise técnica para orientar a prova de conceito. Não substitui testes no hardware real e não declara uma plataforma vencedora.

## 1. Resumo executivo

A escolha não deve ser tratada como “Arduino ou uma biblioteca ESP”. As alternativas reais são:

1. Arduino-ESP32 como framework principal.
2. ESP-IDF nativo.
3. ESP-IDF com Arduino-ESP32 como componente.

A opção 3 é oficialmente documentada pela Espressif e precisa entrar na comparação. A documentação descreve a integração como destinada a usuários avançados. As versões precisam ser fixadas em conjunto: a documentação consultada registra Arduino Core 4.0.0 compatível com ESP-IDF 5.5 na página de integração e a documentação de migração registra Arduino-ESP32 4.0 sobre ESP-IDF 6.1.1. Não misturar instruções de linhas distintas. [R1][R2][R3]

Hipótese de trabalho, não decisão: ESP-IDF nativo ou ESP-IDF com Arduino como componente parecem candidatos fortes para um produto que exige controle explícito de tarefas, memória, rede, I²S/DMA e diagnóstico. Entretanto, a biblioteca de áudio escolhida pode alterar substancialmente o custo e a viabilidade de cada alternativa. A PoC deve resolver isso.

## 2. Requisitos que influenciam a escolha

- Wi-Fi e reconexão.
- HTTP/HTTPS, redirects, leitura contínua e respostas chunked.
- Parsing de cabeçalhos e metadados ICY.
- Decoders inicialmente MP3 e AAC.
- Buffers de rede e PCM independentes.
- I²S TX com DMA para PCM5102A.
- Uso criterioso de RAM interna e PSRAM.
- Tarefas concorrentes para rede, decoder, I²S, interface, sensores e painel Web.
- Display TFT, encoder e BMP280.
- Telemetria, logging, testes e build reproduzível.

A memória é uma preocupação real. A Espressif explica que buffers dinâmicos de Wi-Fi e lwIP compartilham heap com a aplicação, que a configuração de buffers influencia throughput e memória disponível e que não existe configuração universal para todos os projetos. [R4]

O ESP32-S3 possui I²S em modo Standard, com slots estéreo e larguras de 8/16/24/32 bits. A documentação do periférico deve ser a referência para formato, clock, DMA e restrições do SoC. A API Arduino é uma camada de conveniência, não uma prova de que todos os requisitos de temporização e observabilidade estejam resolvidos. [R5]

## 3. Alternativas em avaliação

### A. Arduino-ESP32 como framework principal

O Arduino-ESP32 fornece APIs familiares e ecossistema amplo. A documentação Arduino-ESP32 lista suporte a I²S e Wi-Fi no ESP32-S3. [R6]

Vantagens:
- Curva inicial geralmente menor para prototipagem e integração de periféricos.
- Ecossistema amplo de bibliotecas Arduino.
- Há bibliotecas de áudio voltadas a rádio de Internet e DACs I²S.
- Menor atrito inicial para exemplos de display, encoder e sensores.

Riscos:
- Bibliotecas podem encapsular rede, decoder, tarefas e buffers, dificultando instrumentação e substituição isolada.
- Alocações dinâmicas e comportamento sob pressão de heap precisam ser medidos.
- Compatibilidade pode variar entre versões do Core, ESP-IDF e bibliotecas.
- O loop principal não deve executar operações bloqueantes de áudio; ainda será necessário projetar concorrência, filas e ownership dos buffers.

Comprovar:
- Se a biblioteca candidata permite observar/controlar buffer, decoder, I²S e reconexão.
- Se TFT, painel Web e sensores podem operar sem interrupções audíveis.
- Se heap interno e PSRAM permanecem estáveis em HTTPS e streams longos.

### B. ESP-IDF nativo

O ESP-IDF é o framework oficial da Espressif, organizado em componentes, com configuração Kconfig, build CMake e APIs nativas para periféricos, rede, FreeRTOS e memória. [R9]

Vantagens:
- Controle explícito da configuração do sistema e dos componentes.
- Acesso direto a Wi-Fi, HTTP client, TLS, I²S, heap/PSRAM, FreeRTOS e logging.
- Alinhamento com arquitetura em componentes independentes e interfaces testáveis.
- Instrumentação detalhada de filas, buffers, tempos, falhas e memória.
- HTTP client oficial suporta HTTPS via mbedTLS e modo de HTTP streaming. [R10]

Riscos:
- Maior custo inicial de configuração e integração.
- Pode exigir portar/adaptar bibliotecas que assumem APIs Arduino.
- É necessário selecionar, integrar e manter decoders e camada de áudio.
- Controle mais fino não produz automaticamente áudio melhor.

Comprovar:
- Disponibilidade de componentes/decoders MP3 e AAC com licença, manutenção e desempenho adequados.
- Complexidade real do pipeline stream, ICY, decoder, PCM e I²S.
- Esforço de integração do display, encoder, BMP280 e painel Web.

### C. ESP-IDF com Arduino-ESP32 como componente

A Espressif documenta o Arduino-ESP32 como componente de um projeto ESP-IDF. O projeto mantém o sistema de build, Kconfig e organização de componentes do IDF, permitindo usar APIs Arduino quando agregarem valor. [R1][R2]

Vantagens:
- Mantém build, configuração e gerenciamento de componentes do ESP-IDF.
- Permite reutilizar bibliotecas e APIs Arduino quando compatíveis.
- Combina APIs nativas IDF com abstrações Arduino.
- Pode facilitar a reutilização de biblioteca Arduino de áudio sem abandonar a estrutura IDF.

Riscos:
- Compatibilidade de versões é dependência explícita.
- Duas camadas aumentam a superfície de integração e podem criar duplicidade de inicialização ou conflitos de ownership de periféricos.
- Exige definir qual camada é dona de cada periférico e serviço.
- Nem toda biblioteca Arduino funciona automaticamente como componente IDF.

Comprovar:
- Compilação de biblioteca de áudio como componente.
- Compatibilidade de I²S, Wi-Fi e FreeRTOS com o restante do projeto.
- Ausência de conflitos de inicialização e dependências.
- Ganho real em relação ao Arduino principal.

## 4. Bibliotecas e frameworks de áudio candidatos

### ESP32-audioI2S

O projeto declara suporte a ESP32-S3, necessidade de PSRAM, DAC externo, compatibilidade testada com PCM5102A e codecs WAV, MP3, AAC, FLAC, Opus e Vorbis. Também declara suporte a streams ICY e playlists. [R7][R8]

Interpretação: candidato direto para a primeira prova de áudio, pois reúne várias funções necessárias. O risco é o grau de controle e observabilidade sobre o pipeline. Inspecionar API, código e versão fixada antes de decidir se será usado integralmente, parcialmente ou apenas como referência.

### Arduino Audio Tools

O projeto oferece componentes para pipelines, streams, codecs e I/O. Sua documentação diferencia suporte completo de suporte parcial/não testado em plataformas. A tabela de arquiteturas não prova automaticamente que todos os recursos funcionam no ESP32-S3; a combinação exata de I²S, URLStream, codec e versão precisa ser validada. [R11][R12]

Interpretação: candidato para pipeline modular, mas verificar individualmente os blocos necessários, dependências e suporte ao ESP32-S3.

### ESP-ADF

O ESP-ADF é o framework de áudio da Espressif e merece investigação documental. Antes de incluí-lo na PoC, confirmar suporte e manutenção para ESP32-S3, versões compatíveis do ESP-IDF, codecs MP3/AAC e custo de memória. Esta avaliação não declara compatibilidade completa nem o seleciona. [R14]

### Decoders isolados

Se nenhuma biblioteca completa atender à observabilidade, integrar decoders como componentes independentes e construir transporte, buffering e I²S no projeto. Oferece controle, mas amplia esforço de integração e manutenção. Licenças e obrigações de redistribuição precisam ser verificadas.


## 4.1 Inventário de serviços do produto sob ESP-IDF

A pesquisa da plataforma não pode se limitar ao caminho de áudio. O ESP-IDF deve ser avaliado como base do produto inteiro: conectividade, servidor Web, interface local, sensores, persistência, atualização e diagnóstico. A existência de APIs oficiais reduz a necessidade de camadas externas, mas não elimina o trabalho de integração nem comprova que todos os componentes atendem aos requisitos específicos do YZ.

| Subsistema do YZ | Recurso ESP-IDF / componente a avaliar | Aplicação no projeto | Questões para a PoC |
|---|---|---|---|
| Wi-Fi | `esp_wifi`, `esp_netif`, event loop | Provisionamento, conexão, reconexão e estado de rede | Reconexão sem bloquear áudio; coexistência Wi-Fi/BLE; consumo de heap |
| Streams | `esp_http_client`, mbedTLS | HTTP/HTTPS, redirects, leitura incremental e TLS | ICY, chunked, redirects, timeout, certificados e reconexão |
| Servidor Web | `esp_http_server` | Painel administrativo, APIs REST, configuração e cadastro de estações | Concorrência com streaming, limites de sockets, upload, autenticação e uso de RAM |
| Áudio/I²S | driver I²S, DMA e componentes de codec | PCM estéreo para PCM5102A | DMA, tamanho de buffer, clock, underrun, formatos e recuperação |
| Decodificação | `esp_audio_codec` / ESP-ADF / ESP-GMF ou decoder alternativo | MP3/AAC e possíveis formatos futuros | Licenças, memória, CPU, streaming incremental e latência |
| Display TFT | driver LCD/SPI do ESP-IDF; LVGL como componente opcional | Interface local e atualização de tela | Controlador exato do display, DMA, taxa de atualização e impacto sobre áudio |
| Encoder | GPIO, interrupções e/ou GPTimer | Navegação, seleção, volume e clique | Debounce, perda de eventos e interação com tarefas |
| Sensor ambiental | driver I²C e componente BMP280 | Temperatura e pressão; umidade indisponível | Endereço I²C, frequência de amostragem, tratamento de falha e dependência externa |
| Persistência | NVS e sistema de arquivos, se necessário | Wi-Fi, estações, favoritos, preferências e configuração | Limites de gravação, versionamento de schema, recuperação e partições |
| Atualização | OTA e tabela de partições | Atualização de firmware pelo painel ou mecanismo definido | Espaço para duas imagens, rollback, assinatura e estratégia de recuperação |
| Diagnóstico | ESP log, heap caps, watchdogs, event loop e métricas próprias | Telemetria, diagnóstico de falhas e suporte | Logs sem bloquear, métricas exportáveis e retenção de eventos |
| Bluetooth | BLE nativo do ESP32-S3; transmissor Bluetooth externo no escopo atual | BLE pode atender configuração/provisionamento; áudio segue pela saída analógica do PCM5102A para transmissor externo | Não planejar A2DP nativo no ESP32-S3: o chip não oferece Bluetooth Classic |

### Evidências e implicações

- **I²S:** o ESP32-S3 possui dois periféricos I²S e o driver nativo oferece modos Standard, TDM e PDM. Para o PCM5102A, o caso central é I²S TX em modo Standard estéreo. Isso favorece o controle de DMA, clocks e buffers no IDF. [R5]
- **I²C:** deve ser tratado separadamente de I²S. O barramento I²C atende o BMP280 e outros periféricos compatíveis; a configuração deve registrar controlador, pinos, frequência e endereços. O driver I²C é parte do ESP-IDF.
- **HTTP/HTTPS:** o ESP-IDF fornece cliente HTTP e servidor HTTP como componentes oficiais. O cliente é candidato ao transporte dos streams; o servidor é candidato ao painel administrativo. A presença dessas APIs não resolve automaticamente parsing ICY, catálogo de estações, autenticação, segurança ou UX; essas são responsabilidades da aplicação. [R10]
- **Áudio e codecs:** a biblioteca oficial `esp_audio_codec` declara suporte a MP3, AAC, FLAC, Opus, Vorbis e outros formatos, com compatibilidade documentada para ESP32-S3 em suas versões publicadas. A documentação alerta que AAC-Plus pode exigir mais CPU e memória e que a tarefa de decoder precisa de stack dimensionada. É necessário validar a versão exata e a licença de cada componente binário/fonte antes de aprovar. [R16]
- **Pipeline de áudio:** o ESP-GMF possui exemplo oficial de reprodução HTTP com pipeline `io_http → decoder → efeitos → saída`, direcionado a ESP32-S3-Korvo V3 por padrão, e declara compatibilidade com linhas específicas do ESP-IDF 5.4 e 5.5. É uma evidência concreta de caminho de integração, mas não prova suporte pronto ao nosso hardware PCM5102A nem ao parsing ICY exigido. [R17]
- **Display:** o IDF oferece drivers de LCD e interfaces SPI; LVGL pode ser integrado como componente. Precisamos confirmar o controlador exato do TFT 2,8", resolução, pinagem e se a atualização da tela pode ser isolada em tarefa de baixa prioridade.
- **Bluetooth:** o ESP32-S3 suporta Bluetooth LE, mas não Bluetooth Classic. Portanto, A2DP como transmissor de áudio pelo próprio S3 não é uma opção nativa. Isso não bloqueia o escopo atual, que prevê PCM5102A com saída analógica alimentando um transmissor Bluetooth externo. Se no futuro o requisito mudar para A2DP nativo, será necessário outro chip/arquitetura. [R18]
- **Flash e OTA:** os 16 MB de Flash dão margem para uma tabela de partições customizada, NVS, filesystem e imagens OTA, mas o layout deve ser calculado com os tamanhos reais do firmware e dos recursos. A documentação do IDF descreve partições NVS e esquemas OTA; não devemos assumir que a tabela padrão seja suficiente. [R19]

### Dor real de adotar ESP-IDF nativo

A dificuldade não é ausência de biblioteca para cada periférico. O IDF oferece APIs oficiais para a maioria dos blocos. A dor está em integrar esses blocos com contratos claros e sem interferência entre tarefas:

1. **Mais engenharia de integração:** precisamos definir interfaces, ciclo de vida, ownership de periféricos, filas, eventos, timeouts e política de erro. O framework não entrega a aplicação pronta.
2. **Áudio é o caminho crítico:** transporte HTTP, parser de resposta/ICY, decoder, buffer PCM e I²S precisam formar um pipeline com backpressure. Uma tarefa de display ou servidor Web não pode consumir tempo ou memória a ponto de causar underrun.
3. **Curva de build e configuração:** CMake, Kconfig, component manager, partition table, menuconfig, toolchain e versões exigem disciplina. A configuração é poderosa, mas menos imediata que instalar bibliotecas Arduino.
4. **Compatibilidade e manutenção:** componentes de terceiros podem acompanhar versões diferentes do IDF, depender de APIs internas ou trazer binários pré-compilados. É necessário fixar versões, auditar licenças e manter um inventário SBOM/dependências.
5. **Debug mais explícito:** falhas de heap, stack, deadlock, watchdog, TLS e concorrência exigem instrumentação e análise de logs. Isso é trabalho adicional, mas também oferece maior visibilidade sobre a causa.
6. **Portabilidade de bibliotecas:** uma biblioteca Arduino pode não compilar diretamente como componente IDF ou pode assumir que controla Wi-Fi/I²S globalmente. No modo híbrido, devemos definir uma única camada proprietária de cada periférico.

A assistência de IA pode acelerar leitura de documentação, geração de código, análise de logs, testes e depuração. Não elimina a necessidade de compilar, medir e testar no hardware real: temporização, ruído, estabilidade de RF/energia, comportamento de DMA e consumo real de memória não podem ser validados apenas por inspeção de código.

### Escopo obrigatório da pesquisa documental

- [ ] Wi-Fi, provisionamento, reconexão e coexistência com BLE.
- [ ] Cliente HTTP/HTTPS para streams e servidor HTTP para painel Web.
- [ ] Parsing ICY, redirects, chunked transfer e tipos de conteúdo.
- [ ] ESP-ADF, ESP-GMF e `esp_audio_codec`: arquitetura, codecs, compatibilidade, releases e licenças.
- [ ] I²S TX, DMA, PCM5102A, clocks e buffers.
- [ ] TFT 2,8", controlador real, SPI/LCD e LVGL.
- [ ] Encoder, GPIO, debounce e eventos.
- [x] BMP280 por I²C: componente próprio, compensação Bosch e licença sem dependência externa; validação física integrada permanece pendente.
- [ ] NVS, filesystem, tabela de partições, OTA e rollback.
- [ ] Heap interno, PSRAM, stack por tarefa, watchdog e observabilidade.
- [ ] Dependências transitivas, licenças, manutenção e versões compatíveis.
- [ ] Integração simultânea: áudio + Wi-Fi + painel Web + TFT + sensor durante teste prolongado.

## 7.1 Referências adicionais

- [R16] Espressif — ESP Audio Codec / Component Registry: https://components.espressif.com/components/espressif/esp_audio_codec
- [R17] Espressif — ESP-GMF example: Play HTTP Music: https://github.com/espressif/esp-gmf/blob/main/gmf_examples/basic_examples/pipeline_play_http_music/README.md
- [R18] Espressif — ESP32-S3 Bluetooth LE overview (Bluetooth Classic não suportado): https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-guides/ble/overview.html
- [R19] Espressif — ESP32-S3 partition tables: https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-guides/partition-tables.html


## 4.2 Requisito de alimentação por bateria LiPo

O YZ INTERNET RÁDIO deverá operar tanto alimentado por uma fonte externa quanto por uma bateria LiPo recarregável. A alimentação por bateria é requisito de arquitetura e deve ser considerada desde o dimensionamento elétrico, firmware, interface e validação de autonomia.

### Requisitos funcionais

- [ ] Operar a partir de bateria LiPo, com tensão regulada adequada a cada trilho.
- [ ] Permitir operação enquanto a bateria está sendo carregada, caso o circuito de carga escolhido suporte power-path/load sharing.
- [ ] Medir e apresentar nível de bateria, tensão e estado de carga com método de medição validado.
- [ ] Implementar aviso de bateria fraca e desligamento controlado antes da região insegura de descarga.
- [ ] Persistir configurações e estado necessário antes do desligamento por baixa tensão.
- [ ] Não interromper o áudio por atualizações de display, leitura de sensores ou telemetria de bateria.
- [ ] Medir autonomia em cenários representativos: streaming Wi-Fi, display ativo, painel Web habilitado e volume/saída definidos.
- [ ] Documentar carregamento, proteção, temperatura, limites de corrente e comportamento durante conexão USB/fonte externa.

### Arquitetura de energia a investigar

1. **Bateria:** confirmar química, número de células em série (1S ou outra configuração), capacidade nominal, corrente contínua e pico, conector e proteção existente. Não assumir capacidade ou tensão final sem identificar a bateria real.
2. **Carregador e power-path:** selecionar carregador compatível com a bateria e avaliar gerenciamento de carga com o sistema ligado. Um carregador simples sem power-path pode não alimentar corretamente a carga do sistema durante uso simultâneo.
3. **Reguladores:** definir trilhos necessários (por exemplo, 3,3 V para ESP32-S3 e periféricos; trilho separado se display/backlight ou outros módulos exigirem). Verificar eficiência em toda a faixa de tensão da bateria e corrente transitória.
4. **Picos de corrente:** dimensionar conversor, trilhas, conectores e capacitores para picos de Wi-Fi e periféricos. A Espressif recomenda alimentação de 3,3 V com capacidade de pelo menos 500 mA para o projeto básico e desacoplamento adequado; a corrente real do produto deve ser medida e pode exigir margem adicional. [R20]
5. **Medição da bateria:** avaliar divisor resistivo com ADC, circuito de fuel gauge ou monitor dedicado. Tensão de LiPo não representa linearmente o percentual de carga; se exibirmos porcentagem, calibrar com a célula e carga reais.
6. **Proteção:** definir proteção contra subtensão, sobrecorrente, curto-circuito, sobrecarga e temperatura, conforme bateria e carregador. Não depender apenas de uma rotina de firmware para proteção elétrica.
7. **Ruído:** verificar ruído conduzido pelo conversor DC/DC e retorno de corrente no DAC/saída analógica; separar caminhos de potência e áudio, revisar aterramento e medir ruído com Wi-Fi transmitindo.
8. **Firmware:** criar um serviço PowerManager responsável por telemetria, estados de alimentação, alertas, política de brilho/backlight e desligamento controlado. O serviço não deve alterar clocks ou suspender tarefas do pipeline de áudio de forma inesperada.

### Impacto na autonomia

A autonomia deve ser calculada a partir da energia utilizável da bateria e do consumo médio medido do conjunto, incluindo perdas de conversão:

`autonomia (h) ≈ energia utilizável (Wh) / potência média do sistema (W)`

A capacidade em mAh, isoladamente, não basta. Devemos medir corrente na bateria e tensão ao longo de sessões reais, registrar brilho do display, qualidade de Wi-Fi, volume/saída e estado do painel Web. Não prometer autonomia antes dessas medições.

### Estados de energia propostos

- **External Power:** fonte externa detectada; carregar e operar conforme capacidade do power-path.
- **Battery Normal:** operação normal, com telemetria periódica.
- **Battery Low:** alerta visual e eventual redução de backlight, sem degradar áudio.
- **Battery Critical:** interromper operações não essenciais, salvar estado e realizar desligamento seguro.
- **Charging:** indicar carga; permitir operação simultânea somente se o circuito de power-path tiver sido projetado e validado para isso.

### Evidência de baixo consumo do SoC e cautela

O datasheet do ESP32-S3 apresenta correntes de operação que variam significativamente conforme frequência, instruções executadas e estado dos periféricos; também documenta modos de baixo consumo. Esses números do SoC não representam o consumo do produto completo, especialmente com Wi-Fi ativo, display, DAC e conversores. Para rádio tocando stream continuamente, deep sleep não é um modo operacional aplicável. [R21]

### Questões pendentes antes do esquemático

- [ ] Identificar a bateria LiPo pretendida: tensão nominal, 1S/2S, capacidade e corrente máxima.
- [ ] Definir autonomia-alvo em horas e perfil de uso.
- [ ] Definir se o aparelho deverá tocar enquanto carrega.
- [ ] Selecionar carregador com power-path ou arquitetura equivalente.
- [ ] Escolher reguladores e medir eficiência em toda a faixa da bateria.
- [ ] Definir medição de carga e proteção independente do firmware.
- [ ] Medir consumo por subsistema e ruído na saída de áudio.
- [ ] Definir política de alerta, redução de brilho e desligamento seguro.

- [R20] Espressif — ESP32-S3 Hardware Design Guidelines, power supply: https://docs.espressif.com/projects/esp-hardware-design-guidelines/en/latest/esp32s3/schematic-checklist.html
- [R21] Espressif — ESP32-S3 Datasheet, current consumption and low-power modes: https://documentation.espressif.com/esp32_s3_datasheet_en.pdf

## 5. Comparação preliminar

Escala qualitativa: Forte, Adequado, Condicional ou A verificar. Classificações preliminares baseadas em documentação, não medições de bancada.

| Critério | Arduino principal | ESP-IDF nativo | IDF + Arduino |
|---|---|---|---|
| Facilidade de protótipo | Forte | Condicional | Adequado |
| Controle de build/Kconfig | Condicional | Forte | Forte |
| Acesso às APIs nativas IDF | Disponível, com limites da integração | Forte | Forte |
| Ecossistema Arduino | Forte | Condicional (portabilidade) | Forte, sujeito a compatibilidade |
| Pipeline de áudio pronto | Candidato direto | A verificar | Candidato, a validar como componente |
| Controle de tarefas/buffers | Adequado, exige disciplina | Forte | Forte |
| Instrumentação profunda | Adequado | Forte | Forte |
| Periféricos Arduino | Forte | Condicional | Forte |
| Risco de compatibilidade | Moderado | Moderado | Maior superfície |
| Complexidade inicial | Menor | Maior | Maior |
| Adequação preliminar ao YZ | Candidato | Candidato forte | Candidato forte |

Leitura: não há vencedor documental. Arduino reduz atrito inicial e possui biblioteca de áudio com compatibilidade declarada para ESP32-S3/PCM5102A. ESP-IDF oferece maior controle nativo. O híbrido pode combinar vantagens, mas aumenta a complexidade de compatibilidade. A PoC deverá resolver as incertezas.

## 6. Critérios eliminatórios

- Compilar de forma reproduzível para ESP32-S3 N16R8.
- Produzir áudio estéreo I²S estável pelo PCM5102A.
- Reproduzir HTTP e HTTPS com recuperação controlada.
- Não entregar bytes de framing/ICY metadata incorretamente ao decoder.
- Expor métricas mínimas de buffer, decoder e I²S.
- Não apresentar crescimento contínuo de memória, travamentos ou underruns sob a carga definida.
- Possuir licenças e dependências compatíveis com a distribuição planejada.

## 7. Referências técnicas

As páginas online são mutáveis. Registrar versão/commit efetivamente usados na PoC e, quando possível, guardar permalink versionado.

- [R1] Espressif — Arduino as an ESP-IDF component: https://docs.espressif.com/projects/arduino-esp32/en/latest/esp-idf_component.html
- [R2] Espressif — Arduino component on GitHub: https://github.com/espressif/arduino-esp32/blob/master/docs/en/esp-idf_component.rst
- [R3] Espressif — Arduino-ESP32 migration guide 3.x to 4.0: https://docs.espressif.com/projects/arduino-esp32/en/latest/migration_guides/3.x_to_4.0.html
- [R4] Espressif — ESP32-S3 Wi-Fi performance and power save: https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-guides/wifi-driver/wifi-performance-and-power-save.html
- [R5] Espressif — ESP32-S3 I²S peripheral: https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-reference/peripherals/i2s.html
- [R6] Espressif — Arduino-ESP32 libraries and peripheral support: https://docs.espressif.com/projects/arduino-esp32/en/latest/libraries.html
- [R7] ESP32-audioI2S repository: https://github.com/schreibfaul1/ESP32-audioI2S
- [R8] ESP32-audioI2S Wiki: https://github.com/schreibfaul1/ESP32-audioI2S/wiki
- [R9] Espressif — ESP-IDF build system: https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-guides/build-system.html
- [R10] Espressif — ESP HTTP Client for ESP32-S3: https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-reference/protocols/esp_http_client.html
- [R11] Arduino Audio Tools repository: https://github.com/pschatzmann/arduino-audio-tools
- [R12] Arduino Audio Tools supported architectures: https://github.com/pschatzmann/arduino-audio-tools/wiki/Supported-Architectures
- [R13] Espressif — ESP-IDF versions: https://docs.espressif.com/projects/esp-idf/en/latest/esp32/versions.html
- [R14] Espressif — ESP-ADF repository: https://github.com/espressif/esp-adf
- [R15] Texas Instruments — PCM5102A: https://www.ti.com/product/PCM5102A

## 8. Pendências

- [ ] Fixar versão de ESP-IDF para comparação.
- [ ] Fixar versão correspondente de Arduino-ESP32 e validar compatibilidade.
- [ ] Inspecionar dependências, licença e API da versão escolhida de ESP32-audioI2S.
- [ ] Inspecionar licença e suporte S3 dos componentes necessários do Arduino Audio Tools.
- [ ] Investigar ESP-ADF para ESP32-S3 e codecs MP3/AAC.
- [ ] Definir casos de teste e métricas comuns às três alternativas.
- [ ] Executar PoCs e anexar resultados em FRAMEWORK_POC_RESULTS.md.
- [ ] Registrar decisão final em ADR/0001-framework-de-firmware.md.

## 9. Estado

**DECISÃO NÃO TOMADA.** Pesquisa documental reduz o espaço de busca, mas não substitui a prova de conceito. Nenhum framework ou decoder está aprovado para produção.
