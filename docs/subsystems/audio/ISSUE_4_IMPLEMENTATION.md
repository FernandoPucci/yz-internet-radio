# Issue #4 — Handshake HTTPS e reprodução sob demanda

## Status

- Implementação de software da sessão de streaming concluída nesta etapa.
- Build padrão e build diagnóstico concluídos.
- Flash não executado nesta etapa.
- Reprodução física do stream já foi confirmada pelo usuário em execução anterior.
- Validação física final dos gestos do encoder ainda está pendente.

## Contrato final de interação

```text
Tela inicial + clique simples       → nenhuma ação de áudio
Tela de rádio + clique simples      → Play ou Stop
Pressionar + girar + soltar         → troca de tela
Giro durante a pressão              → suprime o BUTTON_CLICK
Navegação durante reprodução        → áudio continua
```

O `Input Service` reconhece a rotação durante a pressão e suprime somente o
`BUTTON_CLICK` correspondente. O `Application Controller` não associa mais
globalmente cliques ao áudio. A UI emite comandos explícitos `AUDIO_PLAY` ou
`AUDIO_STOP` somente quando a tela de rádio está ativa, mantendo a fronteira
UI → Application Controller → AudioEngine.

## Estados apresentados na tela de rádio

| Estado interno | Apresentação |
|---|---|
| `STANDBY` | `Aguardando reprodução` |
| `CONNECTING` | `Conectando...` |
| `BUFFERING` | `Preparando reprodução...` |
| `PLAYING` | `REPRODUZINDO` |
| `STOPPING` | `Encerrando reprodução...` |
| `ERROR` | `Erro: descrição da falha (código técnico)` |

O campo de erro só é exibido em `ERROR`. `ESP_OK` não é apresentado como
erro.

## Ordem efetiva da sessão

```text
UI AUDIO_PLAY
  → Application Controller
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
rejeitar comandos e callbacks atrasados. O shutdown repete o cleanup enquanto
existirem recursos de sessão, evitando liberar o `AudioEngine` prematuramente.
Um novo `Start` é rejeitado enquanto restarem recursos da sessão anterior.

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
idf.py -B /tmp/opencode/yz-internet-radio-build-diagnostic build
./components/config_manager/test/run_host_tests.sh
git diff --check
```

Ambos os builds concluíram com sucesso. Nenhum flash foi executado.

O teste host disponível do ConfigManager também passou. A pasta
`firmware/build-diagnostic/` existente foi preservada e não foi utilizada.

### Evidência física já fornecida pelo usuário

- ESP32-S3 inicializando normalmente;
- Wi-Fi conectado com IPv4;
- handshake HTTPS estabelecido;
- decoder AAC/AAC+ funcionando;
- I²S/PCM5102A funcionando;
- reprodução física do stream confirmada;
- Start sob demanda, Stop e novas tentativas funcionando.

Ainda pendem no hardware a validação dos cinco ciclos de START/STOP com
snapshots, interrupções em CONNECTING/BUFFERING/PLAYING e os gestos finais:
clique na tela inicial, Play/Stop na tela de rádio e navegação durante áudio.

## Restrições preservadas

- validação TLS permanece ativa via `esp_crt_bundle_attach`;
- nenhuma opção de bypass de hostname ou certificado foi adicionada;
- Mbed TLS, bundle, alocadores e política de reconexão Wi-Fi não foram
  alterados;
- o modo de diagnóstico I²S continua independente do streaming;
- a pinagem BCLK GPIO38, WS GPIO2 e DOUT GPIO1 permanece inalterada.
