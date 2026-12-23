# Issue #4 — Handshake HTTPS e reprodução sob demanda

## Status

- Implementação de software da sessão de streaming concluída nesta etapa,
  incluindo timeout ocioso acumulado, política de `Content-Type`, separação
  ICY e projeção de formato pelo Application Controller.
- Build padrão, build diagnóstico e testes host-side do parser ICY concluídos.
- A referência da janela de inatividade foi corrigida: cada leitura positiva
  agora registra o instante atual, em vez de zerar a referência monotônica.
- O teste host-side do timeout comprova que uma leitura positiva reinicia a
  janela de 15 s; os builds padrão e diagnóstico continuam aprovados.
- Flash físico e execução do firmware foram realizados pelo usuário.
- Codec e bitrate do stream de referência foram observados corretamente na tela
  física durante a reprodução.
- O agente não executou novo flash nesta sessão.
- A Issue permanece aberta até a revisão do relatório final e autorização
  explícita de encerramento.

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
idf.py -B /tmp/opencode/issue4-diagnostic/build build
./components/config_manager/test/run_host_tests.sh
./components/stream_transport/test/run_host_tests.sh
git diff --check
```

Ambos os builds concluíram com sucesso. Nenhum flash foi executado pelo
agente nesta rodada; a execução física registrada abaixo foi realizada pelo
usuário.

Os testes host do ConfigManager, do parser incremental ICY e do rastreador de
inatividade também passaram. O teste do rastreador usa referências monotônicas
determinísticas para comprovar que uma leitura positiva em `t=14,999 s`
mantém o transporte ativo em `t=20,000 s` e só permite expiração após 15 s
sem nova atividade. A pasta `firmware/build-diagnostic/` existente foi
preservada e não foi utilizada.

O teste ICY cobre stream sem metadata, áudio separado de metadata, metadata
fragmentada byte a byte, bloco vazio e remoção do padding NUL. Ele não substitui
o teste de integração com `esp_http_client` real.

### Evidência física já fornecida pelo usuário

- ESP32-S3 inicializando normalmente;
- Wi-Fi conectado com IPv4;
- handshake HTTPS estabelecido;
- decoder AAC/AAC+ funcionando;
- I²S/PCM5102A funcionando;
- reprodução física do stream confirmada;
- codec e bitrate apresentados corretamente na tela;
- Start sob demanda, Stop e novas tentativas funcionando.

### Testes funcionais consolidados

Os cenários abaixo foram executados no equipamento e confirmados pelo
usuário:

| Cenário | Resultado |
|---|---|
| Encoder: clique simples na tela inicial não inicia nem interrompe áudio | PASS |
| Encoder: clique simples na tela de rádio inicia reprodução | PASS |
| Encoder: clique simples na tela de rádio interrompe reprodução | PASS |
| Encoder: pressionar + girar + soltar troca a tela | PASS |
| Encoder: giro sem pressão mantém a navegação definida | PASS |
| Navegação entre telas durante reprodução mantém o áudio | PASS |
| Estado `PLAYING` não apresenta `ESP_OK` como erro | PASS |
| Estado `ERROR` apresenta a falha real | PASS |
| `Stop` retorna a sessão para `STANDBY` | PASS |
| Nova sessão inicia após o cleanup da sessão anterior | PASS |
| Ciclos repetidos de Start/Stop sem sessão simultânea | PASS |
| Interrupção durante `CONNECTING`/`BUFFERING`/`PLAYING` | PASS |

Esta matriz registra a confirmação funcional do usuário. Logs seriais
completos e snapshots numéricos de heap não foram anexados a este repositório;
portanto, a matriz não deve ser interpretada como uma medição independente de
ausência de vazamento.

## Critérios de transporte e evidências individualizadas

A reprodução física do stream de referência não comprova, isoladamente, cada
variante de protocolo. Os seguintes critérios permanecem pendentes de
execução documentada:

| Critério | Status | Evidência atual |
|---|---|---|
| Redirecionamento HTTP | PENDENTE | Não há log/teste individual arquivado |
| Transferência `chunked` | PENDENTE | Parser nativo preservado; falta integração controlada |
| ICY metadata | PARCIAL | Teste host do parser passou; falta stream integrado controlado |
| Stream sem ICY | PARCIAL | Teste host passou; falta integração com cliente/decoder |
| Timeout de transporte | IMPLEMENTADO, TESTE HOST PASSOU, INTEGRAÇÃO PENDENTE | Janela ociosa padrão de 15 s; a reinicialização após leitura positiva foi coberta no host; falta injeção controlada no `esp_http_client` real |
| Erro HTTP | PENDENTE | Não há resposta HTTP de erro/log arquivado |
| Erro DNS | PENDENTE | Não há falha DNS controlada/log arquivado |
| Codec apresentado na UI | VALIDADO FISICAMENTE | Usuário confirmou a apresentação correta durante a reprodução do stream de referência |
| Bitrate apresentado na UI | VALIDADO FISICAMENTE | Usuário confirmou a apresentação correta durante a reprodução do stream de referência |

### Justificativa das pendências de integração

As pendências abaixo não significam que os respectivos caminhos não estejam
implementados. Elas permanecem abertas porque a rodada física executada usou
somente o stream real de referência, sem um servidor controlado capaz de
forçar cada condição individualmente, e sem logs seriais arquivados para cada
cenário:

- **Redirect:** a URL de referência não forneceu um redirecionamento observável;
  faltou um endpoint controlado `302 → URL final`.
- **Chunked:** a captura do stream indicou `Transfer-Encoding: chunked`, mas
  faltou comprovar no firmware, com servidor controlado, o recebimento dos
  blocos até o decoder e o áudio.
- **ICY e stream sem ICY:** o parser ICY foi aprovado host-side e a captura
  indicou `icy-metaint`, mas faltou executar no ESP32 um stream controlado com
  metadata e outro sem metadata, comprovando áudio e metadata na pipeline real.
- **Timeout:** a semântica da janela ociosa e sua reinicialização após leitura
  positiva foram cobertas por teste host-side, mas ainda não foi injetada no
  ESP32 uma conexão que permanecesse deliberadamente sem enviar dados.
- **Erros HTTP:** não foram executadas respostas controladas `404`, `403` ou
  `500` com registro serial do tratamento no firmware.
- **Erro DNS:** não foi executado um hostname inexistente ou uma falha de
  resolução controlada com registro serial correspondente.

Portanto, a evidência atual comprova a reprodução do stream de referência,
incluindo codec, bitrate, áudio e apresentação na UI, mas não substitui a
matriz de integração controlada necessária para fechar esses critérios.

O código contém suporte de implementação para parte desses caminhos, mas a
existência do código não é tratada como evidência de aceitação.

## Estado para encerramento

Os builds, testes automatizados disponíveis, reprodução física e cenários
funcionais principais estão registrados. A validação individual de codec e
bitrate na UI foi confirmada; permanecem pendentes os critérios de integração
de transporte listados acima. A Issue #4 ainda não foi fechada: falta executar
ou anexar essas evidências, revisar o relatório final do OpenCode e obter
autorização explícita para o encerramento.

## Restrições preservadas

- validação TLS permanece ativa via `esp_crt_bundle_attach`;
- nenhuma opção de bypass de hostname ou certificado foi adicionada;
- Mbed TLS, bundle, alocadores e política de reconexão Wi-Fi não foram
  alterados;
- o modo de diagnóstico I²S continua independente do streaming;
- a pinagem BCLK GPIO38, WS GPIO2 e DOUT GPIO1 permanece inalterada.

## Referências e rastreabilidade

- [Issue #4 — Internet streaming](https://github.com/FernandoPucci/yz-internet-radio/issues/4).
- [SDD do subsistema de áudio](SDD.md) — contrato de I²S, PCM5102A e integração.
- [Registro de validação do I²S/PCM5102A — Issue #5](VALIDATION.md).
- [Avaliação das bibliotecas de transporte e decoder](LIBRARY_EVALUATION.md).
- [Plano de teste da integração real do StreamTransport](TESTE_INTEGRACAO_STREAM.md).
- [SDD geral da arquitetura](../../architecture/SDD.md).
- [Mapa de GPIOs](../../hardware/GPIO_MAP.md).
- [ESP Audio Codec 2.2.1 — Espressif Component Registry](https://components.espressif.com/components/espressif/esp_audio_codec/versions/2.2.1).
