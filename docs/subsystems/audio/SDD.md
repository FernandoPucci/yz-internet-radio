# SDD — Saída de áudio I²S / PCM5102A

- **Status:** VALIDATED para o caminho físico de diagnóstico I²S → PCM5102A; a
  implementação continua sendo o modo determinístico inicial do subsistema.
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

## 8. Limitações e próximos passos

- Registro executado: [VALIDATION.md](VALIDATION.md).
- A validação física foi realizada por reprodução efetiva dos sinais de
  diagnóstico, sem osciloscópio ou analisador lógico. Portanto, não foram
  medidos frequência real, integridade elétrica, jitter, ruído, THD ou
  crosstalk.
- não conectar fone de 24 Ω diretamente à P2 sem confirmar estágio amplificador.
