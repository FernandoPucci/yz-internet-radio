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
- último `esp_err_t` retornado;
- tempo de execução e ciclos completos da sequência.

`frames_sent` conta frames estéreo completos, com dois samples de 32 bits por
frame, derivados de `bytes_written`. O contador não comprova a integridade
elétrica do sinal no pino.

O driver utilizado não fornece um indicador direto de underrun ou overrun
analógico/I²S para esta implementação. Portanto, esses contadores não são
exibidos nem inferidos a partir de timeout de escrita. Um timeout é registrado
somente como falha/timeout da chamada de escrita.

## 5. Formato validado e DMA

Parâmetros efetivamente utilizados na validação:

- sample rate: 48 kHz;
- tom: 1 kHz;
- I²S TX: modo master;
- dados PCM: signed, estéreo, 32 bits;
- slot width: 32 bits;
- formato serial: I²S Philips;
- MCLK externo: não utilizado; SCK conectado ao GND;
- DMA: 4 descritores × 256 frames;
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

Para tolerar jitter de rede sem alterar o DMA interno, a sessão utiliza
`65536` bytes para o buffer encoded e `131072` bytes para o buffer PCM externo,
ambos preferencialmente em PSRAM. A reprodução começa após acumular `65536`
bytes de PCM. Em PCM S32 estéreo a 48 kHz, isso representa aproximadamente
341 ms de reserva total e 171 ms antes do início da reprodução. Underflows
continuam sendo contabilizados pelo snapshot do `audio_output_i2s`.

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
