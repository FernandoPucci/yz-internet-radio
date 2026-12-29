# SDD — Saída de áudio I²S / PCM5102A

- **Status:** VALIDATED para o caminho físico de diagnóstico I²S → PCM5102A e
  reprodução Internet/AAC confirmada fisicamente pelo usuário. O pipeline de
  streaming, timeout ocioso acumulado, separação ICY e projeção de formato pelo
  Application Controller estão implementados. A validação funcional dos gestos
  da UI e dos ciclos repetidos de lifecycle foi confirmada pelo usuário.
  Evidências individualizadas de variantes HTTP/ICY, falhas de transporte e
  ainda estão pendentes; codec e bitrate foram observados corretamente na UI
  durante a reprodução física. O
  handshake HTTPS é separado da criação do pipeline de áudio para reduzir o
  pico de heap interno durante a validação X.509.
- **Issue:** [#5 — Integrar saída I²S do ESP32-S3 ao DAC PCM5102A](https://github.com/FernandoPucci/yz-internet-radio/issues/5)
- **Framework:** ESP-IDF 5.5.7
- **Componente:** `components/audio_output_i2s`

## 1. Escopo desta etapa

Esta etapa transmite PCM gerado localmente pelo firmware, sem Wi-Fi, HTTP ou
decoder. O componente não conhece LVGL, emissoras ou transporte de rede.

O modo é habilitado explicitamente por `CONFIG_YZ_AUDIO_I2S_DIAGNOSTIC`. Quando
habilitado, o firmware não inicia Wi-Fi. A transmissão só começa após o
operador selecionar a tela de áudio e pressionar o botão do encoder.

## 2. Pinagem validada

| Sinal | ESP32-S3 | PCM5102A | Estado |
|---|---:|---|---|
| BCLK | GPIO38 | BCK | validated |
| LRCK/WS | GPIO2 | LCK | validated |
| DATA OUT | GPIO1 | DIN | validated |
| MCLK/SCK | — | SCK aterrado | validated; sem MCLK externo |

Os GPIOs 38, 2 e 1 foram utilizados e validados na montagem física testada.
O pino SCK do PCM5102A foi conectado diretamente ao GND. O módulo funcionou
sem MCLK externo, utilizando a referência de clock BCK e o PLL interno do DAC.

### 2.1 Configuração física do breakout

No módulo validado, a serigrafia está espelhada em relação à orientação visual
inicialmente considerada. A posição dos seletores foi determinada pelo
acompanhamento das trilhas e por medições de continuidade.

Não utilizar isoladamente a nomenclatura H3 ou H4 para identificar a posição
física do seletor. Utilizar a nomenclatura dos jumpers pelo lado inferior da
placa:

| Jumper | Posição da ponte | Nível lógico |
|---|---|---|
| Jumper 1 (lado inferior) | Centro para direita | LOW / GND |
| Jumper 2 (lado inferior) | Centro para direita | LOW / GND |
| Jumper 3 (lado inferior) | Centro para direita | LOW / GND |
| Jumper 4 (lado inferior) | Centro para esquerda | HIGH |

No módulo físico validado, o sinal **XSMT está associado ao Jumper 4 (lado
inferior da placa)**. Selecionar HIGH nesse jumper libera o DAC da condição de
soft mute; os demais jumpers permanecem em LOW.

Essa associação foi identificada no módulo utilizado e não deve ser
generalizada para outras revisões de breakout sem conferir suas trilhas.

## 3. Contrato do componente

`audio_output_i2s` possui lifecycle explícito:

1. `create` aloca o contexto e o buffer de geração;
2. `initialize` cria e configura o canal TX I²S;
3. `start` habilita o canal DMA e a task de geração;
4. `stop` interrompe a task e desabilita o canal;
5. `toggle` é usado pelo comando de diagnóstico;
6. `get_snapshot` publica estado e contadores com mutex;
7. `destroy` libera o canal e os recursos.

Além do modo `DIAGNOSTIC`, o componente possui o modo `EXTERNAL_PCM`. Nesse
modo, a task I²S é a única proprietária do periférico e consome PCM estéreo
signed de 32 bits de um `StreamBuffer`. O produtor nunca acessa
`i2s_channel_write()` diretamente.

A task de áudio só produz blocos PCM e chama `i2s_channel_write()` com timeout
finito. Ela nunca chama LVGL.

### 3.1 Ordem de inicialização do stream

O `AudioEngine` mantém os recursos permanentes de controle em standby. Cada
sessão temporária segue esta ordem:

```text
START
  → StreamTransport connect
  → DNS/TCP/TLS + certificate bundle + HTTP headers
  → I²S/DMA
  → encoded stream
  → decoder e buffers de áudio
  → StreamTransport read
  → BUFFERING / PLAYING
```

Durante `connect`, o `StreamTransport` mantém o cliente HTTPS sob seu
ownership, mas não lê o corpo da resposta. A conexão inicial usa timeout de
20 s; a task de áudio aguarda uma janela compatível antes de declarar falha.
Para hosts `*.brasilstream.com.br`, a cadeia é validada contra a CA
intermediária Sectigo Public Server Authentication CA DV R36 embarcada, que
assina diretamente o certificado do servidor, evitando a ambiguidade da cadeia
cross-signed no bundle genérico.
Como o handshake TLS também exige memória interna para o AES, o mbedTLS usa
alocações em PSRAM (`CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC`); os recursos que
precisam ser internos, como DMA do I²S, continuam com capacidades explícitas.
A task de transporte só recebe autorização para ler depois que decoder, I²S e
buffers foram criados. O sink continua sendo o responsável por aplicar
backpressure no buffer encoded.

Os buffers encoded, de decodificação pendente e de conversão PCM são
preferencialmente alocados em PSRAM. O controle do stream e o buffer DMA do
I²S permanecem em memória interna conforme os requisitos das APIs.

Stop e ERROR usam a mesma rotina de cleanup. Ela interrompe a leitura,
aguarda as tasks, fecha o cliente HTTPS, destrói decoder/I²S e libera os
buffers antes de publicar STANDBY ou ERROR.

Na Issue #56, o `standby_controller` inicia esse cleanup em uma task própria,
em paralelo com a animação visual. O coordenador recebe o resultado pela
própria fila e não bloqueia a task LVGL. `audio_engine_stop()` é uma solicitação
assíncrona; `audio_engine_destroy()` só ocorre uma vez, após confirmação de que
não há recursos de sessão. Timeout ou falha mantém os handles válidos, registra
o diagnóstico e bloqueia STANDBY. A task de cleanup usa stack de 4096 bytes;
se a alocação falhar, o firmware registra o heap interno livre e o maior bloco
disponível.

## 4. Observabilidade do diagnóstico

O snapshot publicado pelo componente contém somente métricas observáveis pela
implementação:

- estado atual e etapa da sequência;
- sample rate, bits PCM, largura do slot e parâmetros DMA;
- frames efetivamente aceitos por `i2s_channel_write()`;
- número de chamadas de escrita;
- falhas de escrita e timeouts de escrita;
- bytes PCM produzidos e escritos;
- blocos normais, blocos de silêncio, leituras sem dados e blocos parciais;
- último timestamp de PCM recebido, última escrita I²S e maiores intervalos;
- ocupação mínima, máxima, média e atual do `StreamBuffer` PCM;
- último `esp_err_t` retornado;
- tempo de execução e ciclos completos da sequência.

`frames_sent` conta frames estéreo completos, com dois samples de 32 bits por
frame, derivados de `bytes_written`. O contador não comprova a integridade
elétrica do sinal no pino.

O driver utilizado não fornece um indicador direto de underrun ou overrun
analógico/I²S para esta implementação. Portanto, esses contadores não são
exibidos nem inferidos a partir de timeout de escrita. Um timeout é registrado
somente como falha/timeout da chamada de escrita.

`pcm_underflows` mantém a semântica de compatibilidade: conta chamadas em que
`xStreamBufferReceive()` retornou zero e a task gerou um bloco de silêncio.
`pcm_silence_blocks` e `pcm_empty_reads` registram o mesmo evento de forma
explícita. Esses campos indicam ausência de PCM no buffer da aplicação, não
um underrun físico confirmado no DMA.

## 5. Formato validado e DMA

Parâmetros efetivamente utilizados na validação:

- sample rate: 48 kHz;
- tom: 1 kHz;
- I²S TX: modo master;
- dados PCM: signed, estéreo, 32 bits;
- slot width: 32 bits;
- formato serial: I²S Philips;
- MCLK externo: não utilizado; SCK conectado ao GND;
- DMA diagnóstico: 4 descritores × 256 frames;
- bloco gerado: 256 frames, 2048 bytes;
- duração de etapa: 2500 ms;
- fade: 240 samples;
- amplitude inicial: aproximadamente -12 dBFS.

A seleção de 32/32 bits mantém BCLK em `64 × 48 kHz = 3,072 MHz`, compatível
com o modo de três fios documentado para o PCM5102A. Esses parâmetros
correspondem à configuração física validada do caminho de diagnóstico.

## 6. Sequência PCM

```text
SILENCE → LEFT ONLY → SILENCE → RIGHT ONLY → STEREO → repeat
```

O canal inativo recebe amostras zero. A geração usa fase acumulada inteira e
uma tabela senoidal, evitando cálculo de ponto flutuante por amostra.

## 7. UI e comandos

A UI consome um snapshot convertido por `app_main`. O comando de alternância
segue o caminho:

```text
UI LVGL → Application Controller → audio_output_i2s
```

A tela exibe o padrão, L/R ativos, frequência, formato, DMA, frames enviados,
escritas, falhas, timeouts, tempo e último erro. O estado do áudio não é
acessado diretamente pela task de áudio.

## 8. Formato e bitrate durante a reprodução

O `AudioDecoder` obtém `bitrate_bps` de `esp_audio_simple_dec_get_info()`,
após a biblioteca disponibilizar um frame PCM. O valor é fornecido pela
biblioteca em bits por segundo; não é estimado a partir do tráfego de rede.
Como a biblioteca pode atualizar essa informação após o processamento de cada
frame, o `AudioEngine` compara o formato recebido com o último formato
publicado e só publica um novo evento quando há mudança efetiva.

O caminho de propagação é:

```text
AudioDecoder
  → AudioEngine snapshot protegido por state_mutex
  → audio_engine_event_sink_t
  → Application Controller
  → UI Diagnostic Provider
  → LVGL
```

O snapshot é copiado enquanto `state_mutex` está retido, mas o callback é
executado somente depois da liberação do mutex. A invalidação do formato no
cleanup da sessão é publicada pelo evento de estado subsequente. O início de
uma nova sessão começa com formato inválido, garantindo que o primeiro formato
válido seja publicado mesmo quando coincide com o da sessão anterior.

A UI apresenta o valor em kilobits por segundo com duas casas decimais,
calculadas por divisão inteira, sem ponto flutuante:
`bitrate_kbps = bitrate_bps / 1000` e centésimos a partir do resto. Valores
inválidos ou zero são exibidos como `Bitrate: indisponivel`.

Os testes host-side de `audio_engine` cobrem primeiro valor, igualdade sem
evento redundante, mudança, invalidação, nova sessão, atualizações rápidas,
snapshot consistente e callback fora do mutex. Os testes de UI cobrem a
conversão de 128000, 96000 e 192000 bps e os valores indisponíveis.
A task diagnóstica consulta o provider e atualiza as telas a cada 100 ms; o
texto do bitrate é recalculado a cada 1000 ms para mudanças entre valores
válidos, ou imediatamente quando a disponibilidade muda. A propagação do
formato continua orientada a eventos e não depende desse polling para manter o
estado.

Para tolerar jitter de rede sem alterar o DMA interno, a sessão utiliza os
seguintes valores efetivos:

| Parâmetro | Valor |
|---|---:|
| Encoded buffer | 65536 bytes |
| Decode chunk | 4096 bytes |
| PCM conversion buffer | 16384 bytes |
| PCM start threshold | 262144 bytes |
| External PCM buffer | 524288 bytes |
| DMA descriptors | 4 |
| DMA frames | 128 |
| AudioEngine stack / priority | 8192 / 7 |
| I²S task stack / priority | 4096 / 6 |
| Transport stack / priority | 12288 / 5 |

Os buffers de áudio não-DMA são preferencialmente alocados em PSRAM. A
reprodução começa após acumular `262144` bytes de PCM. Em PCM S32 estéreo a
48 kHz, o threshold representa aproximadamente 683 ms de áudio e a capacidade
total de 524 KiB aproximadamente 1,37 s.

O snapshot do `AudioEngine` também expõe a ocupação observada do encoded
buffer, o maior nível de `decode_pending`, bytes recebidos, bytes entregues ao
decoder, bytes aceitos, tempo acumulado/máximo de processamento e os
diagnósticos do `AudioDecoder`. `pending` do AudioEngine é distinto do
`input_size` interno do AudioDecoder. `encoded_bytes_to_decoder` soma os bytes
apresentados em cada chamada e pode contar novamente dados em uma tentativa
repetida; `encoded_bytes_accepted` representa a aceitação do bloco pelo
AudioDecoder.

O `AudioDecoder` identifica separadamente os motivos de
`ESP_ERR_INVALID_SIZE`: falha de ressincronização, ressincronização sem
redução, overflow de `size_t`, rejeição de crescimento/capacidade e
`needed_size == 0`. Também registra `DATA_LACK`, chamadas sem progresso,
`raw.consumed`, tamanho PCM decodificado, tamanho solicitado de saída, maior
buffer interno, duração da sequência de `DATA_LACK` e maior tempo de
processamento. A instrumentação é baseada em contadores e snapshots; não
despeja o conteúdo do stream nem registra cada frame em operação normal.

Sob pressão de capacidade, o decoder preserva um candidato ADTS já alinhado
no offset zero, processa os frames completos que couberem e aceita somente os
bytes que ainda cabem no limite de 65536 bytes. O restante é mantido pelo
`decode_pending` do `AudioEngine` e a chamada retorna `ESP_ERR_TIMEOUT`, em vez
de transformar essa condição normal de backpressure em
`ESP_ERR_INVALID_SIZE`. A ressincronização continua podendo descartar um
prefixo quando encontra um candidato posterior ao offset zero.

Se `decode_pending` atingir sua capacidade de 16384 bytes, o evento fatal
emite `DECODE_PENDING_OVERFLOW` com a ocupação encoded, níveis máximos,
diagnóstico AAC e ocupação PCM/I²S. Esse evento indica que a produção encoded
superou a capacidade de processamento durante a sessão; não deve ser
interpretado automaticamente como falta de heap. Um bloco PCM que exceda o
buffer de conversão gera separadamente `PCM_CONVERSION_OVERFLOW`, incluindo
os tamanhos decodificado, convertido e disponível.

Durante reprodução, o primeiro underflow e cada centésimo underflow emitem
`PCM_UNDERFLOW` com ocupação, bytes produzidos/escritos e maiores intervalos.
O evento é limitado para não gerar log por bloco. O `AudioEngine` também
registra uma vez por alteração o sample rate PCM efetivamente informado pelo
decoder; isso permite separar cortes por buffer vazio de uma eventual taxa
incompatível.

Quando `audio_decoder_process()` retorna erro, o `AudioEngine` chama
`audio_decoder_get_diagnostics()` imediatamente, copia o resultado para
`audio_engine_snapshot_t.decoder_diagnostics` enquanto o decoder ainda existe e
só então solicita o cleanup. O log `AAC_DIAGNOSTICS` publica os campos da
captura em várias linhas. `captured=false`, `capture_error` e os campos
`*_valid` identificam explicitamente uma captura ausente ou um campo que não
foi produzido pela biblioteca; zero nesses campos não deve ser interpretado
como evidência de um valor observado.

O formato emitido na próxima falha é:

```text
E audio_engine: AAC_DIAGNOSTICS captured=true capture_error=ESP_OK decoder_error=ESP_ERR_INVALID_SIZE(0x00000104) accepted=0 pending=4096
E audio_engine: AAC_DIAGNOSTICS input_size=<n> input_capacity=<n> max_input_size=<n> last_received_bytes=4096 last_accepted_bytes=0 last_process_bytes=<n> last_candidate_offset=<n> last_frame_length=<n> last_frame_length_valid=<true|false>
E audio_engine: AAC_DIAGNOSTICS last_adts_header_valid=<true|false> last_adts_header=<14 hex digits> last_adts_rejection_reason=<name>(<n>) invalid_size_reason=<name>(<n>)
E audio_engine: AAC_DIAGNOSTICS resync_failure=<n> resync_no_reduction=<n> input_overflow=<n> growth_uint32=<n> growth_capacity=<n> needed_size_zero=<n>
E audio_engine: AAC_DIAGNOSTICS data_lack_count=<n> no_progress_count=<n> last_raw_consumed=<n> last_decoded_size=<n> last_needed_size=<n> last_library_result_valid=<true|false> last_library_error=<n>
```

## 9. Limitações e próximos passos

- Registro executado: [VALIDATION.md](VALIDATION.md).
- A validação física foi realizada por reprodução efetiva dos sinais de
  diagnóstico, sem osciloscópio ou analisador lógico. Portanto, não foram
  medidos frequência real, integridade elétrica, jitter, ruído, THD ou
  crosstalk.
- não conectar fone de 24 Ω diretamente à P2 sem confirmar estágio amplificador.
- `stream_transport`, `audio_decoder` e `audio_engine` estão integrados no
  firmware padrão, e a reprodução física do stream de referência já foi
  confirmada pelo usuário.
- Os ciclos START/STOP e os gestos finais foram confirmados pelo usuário no
  hardware. A estabilidade de memória ainda requer snapshots numéricos
  repetidos, e os critérios específicos de transporte permanecem pendentes de
  evidência individualizada.
- O modo diagnóstico deve continuar sendo validado separadamente; ele não
  inicializa Wi-Fi nem o `AudioEngine`.
## Diagnóstico INTERNAL|DMA (Gate 4B-1)

O log físico do firmware `1108a55` mostrou `internal_largest=4096`, mas
`dma_largest=352` e `dma_free=927` quando o AudioOutput tentou alocar o PCM
work buffer de 512 bytes. Portanto, o problema não era falta de heap interno
total nem uma consequência do Discovery Worker: era fragmentação/insuficiência
do heap interno com capacidade DMA depois da abertura do decoder AAC.

O caminho normal mantém o buffer PCM em `INTERNAL|DMA` e não move DMA para
PSRAM. `AudioEngine` agora cria e inicializa o AudioOutput antes de alocar o
controle interno do encoded stream, abrir o decoder AAC ou criar os demais
 buffers. Dentro do `AudioOutputI2S`, o próprio buffer PCM normal de 256 frames
 (2048 bytes stereo S32) é a primeira alocação da sessão, antes de mutexes,
 stream control e estruturas do driver. Assim, o buffer e depois os descritores
 I²S são reservados sem depender da fragmentação posterior. O componente
 registra pedido, heap DMA livre e maior bloco antes da alocação. O diagnóstico
 I2S continua usando seus defaults próprios; o caminho normal usa os mesmos
 parâmetros robustos de 4 descritores e 256 frames.

A confirmação física de AAC/HE-AAC, incluindo boot e reprodução após essa
alteração, foi registrada na placa conectada; o build ESP32-S3 continua sendo
repetido antes de cada gravação.
