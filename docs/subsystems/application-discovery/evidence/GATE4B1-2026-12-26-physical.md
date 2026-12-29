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

## Diagnóstico adicional da ordem de alocação

Uma execução posterior mostrou que o controle interno do `encoded_stream`
ainda era alocado antes do AudioOutput:

```text
after_encoded_stream: dma_free=1831 dma_largest=480
PCM DMA allocation: requested=512 free=1203 largest=480
```

O AudioEngine foi ajustado novamente para criar e inicializar o AudioOutput
antes de qualquer alocação do `encoded_stream`. A imagem dessa alteração foi
compilada; ainda falta gravá-la e repetir o playback físico.

Como a criação do AudioOutput ainda fazia mutexes e stream control antes do
buffer PCM, o componente `audio_output_i2s` foi ajustado para alocar o buffer
`INTERNAL|DMA` como sua primeira alocação. A nova imagem também foi compilada;
ela ainda precisa ser gravada para confirmar o resultado na placa.

Na repetição, após o handshake TLS, o maior bloco DMA observado foi de
`416 bytes`, abaixo dos `512 bytes` solicitados pelo buffer de 64 frames.
O caminho normal foi reduzido novamente para 32 frames (`256 bytes`), mantendo
o buffer em `INTERNAL|DMA`; o modo diagnóstico permanece com seus parâmetros
próprios.

Com o TLS 1.2 forçado, a falha seguinte deixou de ser timeout genérico e
revelou incompatibilidade na validação do bundle:

```text
PK verify failed with error 0x4290
Certificate matched but signature verification failed
mbedtls_ssl_handshake returned -0x3000
```

O endpoint entrega uma cadeia Sectigo R46 cross-signed. As tentativas com as
raízes R46 e USERTrust isoladas não fecharam a cadeia (`tls_flags=0x8`); o
transporte passou a usar a CA intermediária Sectigo Public Server
Authentication CA DV R36 embarcada, que assina diretamente o certificado do
servidor, especificamente para `brasilstream.com.br`. A validação HTTPS não
é desabilitada. Esta imagem ainda precisa ser compilada e confirmada na placa.

## Repetição após a correção DMA

Em nova tentativa física, a memória permaneceu saudável:

```text
before_http_client_init: dma_free=43075 dma_largest=31744
after_http_client_init:  dma_free=36687 dma_largest=31744
after_http_client_cleanup: dma_free=42763 dma_largest=31744
standby_after_cleanup:   dma_free=62535 dma_largest=31744
```

O fluxo falhou antes de abrir o decoder/I²S, com:

```text
esp-tls: Failed to open new connection in specified timeout
HTTP_CLIENT: Connection failed, sock < 0
result=ESP_ERR_HTTP_CONNECT(28674)
```

Não houve `INTERNAL|DMA`; os recursos foram recuperados após a falha.
No host, a mesma URL respondeu `HTTP/1.1 200 OK` por HTTP e HTTPS com
`Content-Type: audio/aacp`. Assim, permanece uma limitação de
interoperabilidade/conectividade entre o ESP-TLS/servidor, ainda não
caracterizada como defeito do pipeline de áudio.

## Limitações desta sessão

Não foi possível acionar deterministicamente o encoder/display para iniciar
playback AAC ou uma pesquisa HTTPS. Portanto permanecem pendentes, nesta
evidência, reprodução da Rádio Boa Nova, pesquisa remota, pesquisa vazia,
pesquisas sucessivas, cancelamento e recuperação de memória após pesquisa.
Nenhuma dessas validações é declarada como aprovada por este documento.

## Validação do handshake TLS e início do pipeline — firmware `6fbeed8`

O erro `esp-aes: Failed to allocate memory` ocorreu porque o mbedTLS ainda
usava apenas RAM interna (`CONFIG_MBEDTLS_INTERNAL_MEM_ALLOC`). A configuração
foi alterada para `CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC`, mantendo a verificação
HTTPS e a CA Sectigo intermediária. Host tests e build ESP-IDF 5.5.7 passaram,
e a imagem foi gravada em `/dev/ttyACM0`.

Após a gravação, o endpoint HTTPS abriu e o pipeline chegou ao I²S:

```text
stream_transport: after_http_client_open result=ESP_OK(0)
audio_engine: memory stage=after_tls_handshake
audio_i2s: PCM DMA allocation: requested=256 free=34087 largest=31744
audio_i2s: initialized ... dma_desc=2 dma_frames=32
audio_i2s: external PCM playback started
```

Não houve `Failed to verify peer certificate`, `esp-aes` ou falha de
handshake nessa execução. A validação física confirma a abertura HTTPS e a
inicialização do caminho PCM/I²S; a observação prolongada de áudio contínuo e
as demais pesquisas da aplicação permanecem fora desta evidência.

## Revalidação de estabilidade PCM — firmware `059790a`

O buffer normal de 32 frames produziu cortes e cliques audíveis. Como o mbedTLS
agora usa PSRAM, foi possível restaurar a margem de DMA para 4 descritores e
256 frames:

```text
audio_i2s: PCM DMA allocation: requested=2048 free=34043 largest=31744
audio_i2s: initialized ... dma_desc=4 dma_frames=256
audio_engine: memory stage=playing ... dma_largest=16384
audio_i2s: external PCM playback started
```

Na janela monitorada após essa alteração não houve erro de escrita I²S,
timeout, underflow reportado, falha AES ou falha TLS. A avaliação subjetiva
final da qualidade sonora fica pendente da confirmação do operador após a
gravação.
