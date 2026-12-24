# Registro de validação — Issue #5

**Data:** 2026-12-22
**Branch:** `feature/issue-5-i2s-pcm5102a`  
**Baseline:** ESP-IDF 5.5.7 / ESP32-S3  
**GPIOs:** GPIO38=BCLK, GPIO2=WS/LRCK, GPIO1=DOUT — todos `validated`
**Estado:** validação física concluída; teste contínuo de 60 minutos aprovado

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
ao driver.

## Sequência e contadores

O diagnóstico foi iniciado pela UI e executou a sequência:
`SILENCE → LEFT ONLY → SILENCE → RIGHT ONLY → STEREO`.

## Validação física

O módulo PCM5102A foi conectado ao ESP32-S3, e sua saída analógica foi
conectada à entrada de linha de um amplificador. A configuração física dos
jumpers do breakout foi a seguir. O pino SCK foi conectado diretamente ao GND;
não foi utilizado MCLK externo.

| Jumper | Posição da ponte | Nível lógico |
|---|---|---|
| Jumper 1 (lado inferior) | Centro para direita | LOW / GND |
| Jumper 2 (lado inferior) | Centro para direita | LOW / GND |
| Jumper 3 (lado inferior) | Centro para direita | LOW / GND |
| Jumper 4 (lado inferior) | Centro para esquerda | HIGH |

No módulo validado, o XSMT está associado ao Jumper 4 (lado inferior). A
ausência inicial de áudio foi solucionada selecionando HIGH nesse jumper, que
liberou o DAC da condição de soft mute. Nenhuma alteração no firmware foi
necessária.

Foi possível ouvir corretamente o tom no canal esquerdo isoladamente, o tom no
canal direito isoladamente e a reprodução estéreo. Os três modos funcionaram
perfeitamente.

### Resultado dos testes

| Critério | Resultado |
|---|---|
| Inicialização do driver I²S | PASS |
| Transmissão de frames PCM | PASS |
| LEFT ONLY | PASS |
| RIGHT ONLY | PASS |
| STEREO | PASS |
| Separação correta dos canais | PASS |
| Saída analógica do PCM5102A | PASS |
| Funcionamento físico do caminho I²S → DAC | PASS |
| Estabilidade contínua por 60 minutos, sem interrupções audíveis ou erros I²S | PASS |

A validação foi realizada sem osciloscópio ou analisador lógico. A reprodução
efetiva dos sinais de diagnóstico foi utilizada como evidência funcional do
caminho I²S → DAC.

Quando iniciada, a UI deve exibir:

- frames estéreo enviados;
- chamadas de escrita;
- falhas e timeouts de escrita;
- tempo de execução;
- último `esp_err_t`.

Não são declarados contadores de underrun ou overrun, pois o driver utilizado
não fornece essa medição diretamente nesta implementação.

## Limitações e pendências

- não conectar o KZ EDX Pro sem confirmar que a P2 suporta carga de 24 Ω;
- sem osciloscópio/analisador lógico, não medir frequência real, integridade,
  jitter, ruído, THD ou resposta analógica.

## Validação adicional — Issue #53

### Software

- Branch: `fix/issue-53-bitrate-refresh`.
- Teste host-side do `AudioEngine`: aprovado.
- Teste host-side da apresentação de bitrate: aprovado.
- O teste de formato cobre publicação inicial, ausência de evento redundante,
  mudança de bitrate, invalidação, nova sessão, atualizações rápidas, snapshot
  consistente e callback executado fora do mutex.
- A conversão da UI usa divisão inteira por 1000, com duas casas decimais;
  128000, 96000 e 192000 bps são apresentados como 128.00, 96.00 e
  192.00 kbps.
- O buffer encoded foi ampliado para 64 KiB, o buffer PCM externo para 128 KiB
  e o threshold inicial para 64 KiB, aumentando a tolerância a jitter de rede
  sem alterar o DMA interno.
- `firmware/sdkconfig` permanece inalterado e
  `CONFIG_YZ_AUDIO_I2S_DIAGNOSTIC` continua desabilitado no build padrão.

### Validação física pendente

A validação física específica da Issue #53 ainda não foi executada nesta
sessão. Portanto, não há evidência registrada de duas emissoras com mudança
real de bitrate durante a mesma reprodução. Não deve ser usado bitrate
estimado ou artificial como comprovação. Permanecem pendentes:

- confirmar atualização sem reconexão em pelo menos dois streams;
- confirmar troca de emissora sem retenção do bitrate anterior;
- confirmar apresentação de bitrate indisponível;
- confirmar reprodução contínua, sem estalos ou interrupções.

## Referências e rastreabilidade

- [Issue #5 — I²S / PCM5102A](https://github.com/FernandoPucci/yz-internet-radio/issues/5).
- [SDD do subsistema de áudio](SDD.md).
- [Implementação e validação da Issue #4 — Internet streaming](ISSUE_4_IMPLEMENTATION.md).
- [Mapa de GPIOs](../../hardware/GPIO_MAP.md).
- [Hardware test do display e plataforma ESP32-S3](../../../hardware-tests/README.md) — índice central dos testes de bancada.
- [ESP-IDF v5.5.7 — I²S peripheral API](https://docs.espressif.com/projects/esp-idf/en/v5.5.7/esp32s3/api-reference/peripherals/i2s.html).
- [Texas Instruments — PCM5102A](https://www.ti.com/product/PCM5102A).
