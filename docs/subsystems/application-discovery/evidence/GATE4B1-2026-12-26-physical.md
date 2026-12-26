# Gate 4B-1 — validação física parcial

Data: 2026-12-26
Target: ESP32-S3, revisão v0.2, USB-Serial/JTAG
Porta: `/dev/ttyACM0`
ESP-IDF: v5.5.7

## Evidências observadas

- `idf.py -p /dev/ttyACM0 flash`: concluído; SHA da imagem verificado.
- Boot ROM e bootloader: concluídos sem panic.
- PSRAM: 8 MiB encontrada; teste de memória OK.
- StationStorage: snapshot carregado (`generation=1`, `favorites=1`).
- Wi-Fi: associação a `Claro_mesh` concluída.
- IPv4: `192.168.1.143` recebido.
- NTP: `system time synchronized`.
- BMP280: leituras válidas, aproximadamente `29.0 C` e `947.2 hPa`.
- UI: LVGL iniciou, `main UI ready` e transição do splash concluída.
- Memória standby: `internal_free=110719`, `internal_largest=36864`,
  `dma_free=102931`, `dma_largest=36864`, PSRAM livre aproximadamente
  `8.28 MiB`.
- Não houve a falha `INTERNAL|DMA` durante boot; a criação do AudioOutput
  normal permanece lazy até iniciar playback.

## Diagnóstico posterior do playback

Uma execução de playback revelou a causa que não aparece no boot:

```text
audio_engine: after_decoder ... dma_free=927 dma_largest=352
audio_i2s: PCM DMA allocation: requested=512 free=703 largest=352
```

O AudioOutput foi então antecipado para reservar e inicializar seus recursos
DMA antes da abertura do decoder AAC. A imagem corrigida foi recompilada e
gravada; ainda falta repetir playback AAC/HE-AAC após essa última correção.

## Limitações desta sessão

Não foi possível acionar deterministicamente o encoder/display para iniciar
playback AAC ou uma pesquisa HTTPS. Portanto permanecem pendentes, nesta
evidência, reprodução da Rádio Boa Nova, pesquisa remota, pesquisa vazia,
pesquisas sucessivas, cancelamento e recuperação de memória após pesquisa.
Nenhuma dessas validações é declarada como aprovada por este documento.
