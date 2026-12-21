# SDD — Saída de áudio I²S / PCM5102A

- **Status:** PROVISIONAL; implementação determinística inicial, validação elétrica e funcional pendentes.
- **Issue:** [#5 — Integrar saída I²S do ESP32-S3 ao DAC PCM5102A](https://github.com/FernandoPucci/yz-internet-radio/issues/5)
- **Framework:** ESP-IDF 5.5.7
- **Componente:** `components/audio_output_i2s`

## 1. Escopo desta etapa

Esta etapa transmite PCM gerado localmente pelo firmware, sem Wi-Fi, HTTP ou
decoder. O componente não conhece LVGL, emissoras ou transporte de rede.

O modo é habilitado explicitamente por `CONFIG_YZ_AUDIO_I2S_DIAGNOSTIC`. Quando
habilitado, o firmware não inicia Wi-Fi. A transmissão só começa após o
operador selecionar a tela de áudio e pressionar o botão do encoder.

## 2. Pinagem candidata

| Sinal | ESP32-S3 | PCM5102A | Estado |
|---|---:|---|---|
| BCLK | GPIO38 | BCK | candidate |
| LRCK/WS | GPIO2 | LCK | candidate |
| DOUT | GPIO1 | DIN | candidate |
| MCLK/SCK | — | SCK | sem conexão inicial |

Os GPIOs não são definidos em `board_config.h` enquanto a validação física e
funcional não for concluída.

## 3. Contrato do componente

`audio_output_i2s` possui lifecycle explícito:

1. `create` aloca o contexto e o buffer de geração;
2. `initialize` cria e configura o canal TX I²S;
3. `start` habilita o canal DMA e a task de geração;
4. `stop` interrompe a task e desabilita o canal;
5. `toggle` é usado pelo comando de diagnóstico;
6. `get_snapshot` publica estado e contadores com mutex;
7. `destroy` libera o canal e os recursos.

A task de áudio só produz blocos PCM e chama `i2s_channel_write()` com timeout
finito. Ela nunca chama LVGL.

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

## 5. Formato inicial e DMA

Parâmetros iniciais, ainda sujeitos a medição:

- sample rate: 48 kHz;
- tom: 1 kHz;
- dados PCM: signed, estéreo, 32 bits;
- slot width: 32 bits;
- formato serial: I²S Philips;
- MCLK externo: não utilizado;
- DMA: 4 descritores × 256 frames;
- bloco gerado: 256 frames, 2048 bytes;
- duração de etapa: 2500 ms;
- fade: 240 samples;
- amplitude inicial: aproximadamente -12 dBFS.

A seleção de 32/32 bits mantém BCLK em `64 × 48 kHz = 3,072 MHz`, compatível
com o modo de três fios documentado para o PCM5102A. O DMA é um ponto inicial,
não um valor consolidado de produto.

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

## 8. Pendências de validação

- Registro executado: [VALIDATION.md](VALIDATION.md).
- confirmar continuidade GPIO38→BCK, GPIO2→LCK e GPIO1→DIN;
- confirmar VIN/GND e ausência de curto antes de energizar;
- identificar o esquema do breakout e a topologia da P2;
- confirmar o comportamento do terminal SCK sem MCLK externo;
- validar com instrumento a separação L/R, ruído e crosstalk;
- não conectar fone de 24 Ω diretamente à P2 sem confirmar estágio amplificador.
