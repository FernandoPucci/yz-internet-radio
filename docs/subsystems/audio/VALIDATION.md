# Registro de validação — Issue #5

**Data:** 2026-12-21  
**Branch:** `feature/issue-5-i2s-pcm5102a`  
**Baseline:** ESP-IDF 5.5.7 / ESP32-S3  
**GPIOs:** GPIO38=BCLK, GPIO2=WS/LRCK, GPIO1=DOUT — todos `candidate`

## Builds

- Firmware padrão: **aprovado**.
- Firmware com `CONFIG_YZ_AUDIO_I2S_DIAGNOSTIC=y`: **aprovado**.
- O build diagnóstico utilizou um `sdkconfig` temporário fora do repositório;
  o `firmware/sdkconfig` permanece com o diagnóstico desabilitado.
- Tamanho final observado:
  - padrão: `0x150760`, 34% livres na menor partição de aplicação;
  - diagnóstico: `0x0f5440`, 52% livres na menor partição de aplicação.

## Flash e boot

O firmware diagnóstico foi gravado em `/dev/ttyACM0`. O boot serial confirmou:

```text
ESP-IDF v5.5.7, target=esp32s3
I2S diagnostic mode enabled; Wi-Fi and network self-tests skipped
audio_i2s: initialized BCLK=38 WS=2 DOUT=1 sample_rate=48000
data_bits=32 slot_bits=32 dma_desc=4 dma_frames=256 MCLK=unused
main_ui: main UI ready: 320x240
```

Isso confirma inicialização do software, display/UI e configuração solicitada
ao driver. Não confirma atividade elétrica nos GPIOs nem funcionamento do DAC.

## Sequência e contadores

Durante a captura de boot não foi acionado o comando de início pela tela de
áudio. Portanto, a sequência `SILENCE → LEFT ONLY → SILENCE → RIGHT ONLY →
STEREO` e os contadores de frames/escritas ainda não foram observados em
execução neste registro.

Quando iniciada, a UI deve exibir:

- frames estéreo enviados;
- chamadas de escrita;
- falhas e timeouts de escrita;
- tempo de execução;
- último `esp_err_t`.

Não são declarados contadores de underrun ou overrun, pois o driver utilizado
não fornece essa medição diretamente nesta implementação.

## Pendências

- acionar a sequência pela UI e registrar os contadores;
- validar a topologia e a capacidade de carga do breakout PCM5102A;
- não conectar o KZ EDX Pro sem confirmar que a P2 suporta carga de 24 Ω;
- executar estabilidade por 60 minutos, inicialmente sem carga analógica se a
  saída segura não for identificada;
- manter os GPIOs como `candidate`;
- sem osciloscópio/analisador lógico, não medir frequência real, integridade,
  jitter, ruído, THD ou resposta analógica.
