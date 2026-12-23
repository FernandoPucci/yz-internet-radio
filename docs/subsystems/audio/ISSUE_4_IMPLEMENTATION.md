# Issue #4 — Handshake HTTPS e reprodução sob demanda

## Status

- Implementação de software concluída.
- Build padrão concluído.
- Build com `CONFIG_YZ_AUDIO_I2S_DIAGNOSTIC=y` concluído.
- Flash e validação física ainda pendentes de revisão/autorização.

## Ordem efetiva da sessão

```text
BUTTON_CLICK
  → AudioEngine CONNECTING
  → StreamTransport connect
  → DNS/TCP/TLS + validação integral do certificate bundle
  → HTTP headers
  → buffers encoded/PCM + decoder AAC
  → I²S/DMA
  → StreamTransport start/read
  → BUFFERING
  → PLAYING
```

O transporte mantém o cliente HTTPS aberto após os headers, sem consumir o
corpo da resposta. A task de sessão aguarda o resultado do handshake e só
então cria os recursos de áudio. O stream começa a ser lido depois que o sink
encoded, decoder e saída I²S estão prontos.

## Ownership e cleanup

Recursos permanentes:

- task de controle do `AudioEngine`;
- estado, mutexes, fila de comandos e callback de eventos.

Recursos por sessão:

- task e cliente HTTP/HTTPS do `StreamTransport`;
- stream buffer encoded;
- decoder AAC e seus buffers;
- saída I²S, DMA, task PCM e buffer PCM;
- buffers de conversão e decodificação pendente.

`Stop` e `ERROR` convergem para o mesmo cleanup. A rotina desabilita novas
entregas, interrompe o transporte, aguarda tasks, destrói o cliente,
decoder/I²S e libera os buffers. O controle usa uma geração por sessão para
rejeitar comandos e callbacks atrasados.

Armazenamento de áudio não-DMA usa PSRAM preferencialmente. Controle de
`StreamBuffer` e memória DMA permanecem em heap interno.

## Instrumentação

Os logs de memória incluem:

- heap total e maior bloco;
- heap interno e maior bloco;
- heap DMA e maior bloco;
- PSRAM e maior bloco;
- presença de task, transporte, decoder, I²S e stream encoded.

Os pontos instrumentados são standby inicial, inicialização do cliente HTTP,
conexão HTTPS, handshake concluído, stream encoded, decoder, I²S, buffers,
PLAYING e cleanup.

## Validação executada

Comandos executados:

```text
idf.py build
idf.py -B build-diagnostic build
git diff --check
```

Ambos os builds concluíram com sucesso. Nenhum flash foi executado.

Ainda pendem no hardware os experimentos de handshake isolado, cinco ciclos
de START/STOP, interrupções em CONNECTING/BUFFERING/PLAYING e confirmação
quantitativa de que os snapshots retornam ao patamar de standby.

## Restrições preservadas

- validação TLS permanece ativa via `esp_crt_bundle_attach`;
- nenhuma opção de bypass de hostname ou certificado foi adicionada;
- Mbed TLS, bundle, alocadores e política de reconexão Wi-Fi não foram
  alterados;
- o modo de diagnóstico I²S continua independente do streaming;
- a pinagem BCLK GPIO38, WS GPIO2 e DOUT GPIO1 permanece inalterada.
