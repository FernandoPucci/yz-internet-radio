# Plano de teste — Integração real do StreamTransport

## Status

**PLANEJADO — ainda não executado.**

Este documento descreve a rodada futura para validar o `StreamTransport` com
`esp_http_client` real no ESP32-S3. A existência deste plano não constitui
evidência de execução nem encerra os critérios pendentes da Issue #4.

## Objetivo

Comprovar, na pipeline real `esp_http_client → StreamTransport → decoder →
I²S`, os cenários que não podem ser aceitos somente pelos testes host-side do
parser ICY ou pela reprodução do stream de referência:

- redirect e URL final;
- resposta HTTP chunked;
- stream com ICY;
- stream sem ICY;
- timeout por ausência de dados;
- respostas HTTP de erro;
- falha de resolução DNS.

## Pré-requisitos

1. ESP32-S3 com o firmware padrão, não o firmware de diagnóstico I²S.
2. Computador e ESP32 na mesma rede Wi-Fi, com uma porta TCP do computador
   acessível pelo ESP32.
3. Servidor HTTP controlado, executado no computador, capaz de produzir os
   endpoints da matriz abaixo.
4. Fixture de áudio AAC-ADTS válida e suficientemente longa para alimentar o
   decoder. Para o teste ICY, os blocos de metadata devem ser inseridos sem
   corromper o payload AAC.
5. URL selecionável por `CONFIG_YZ_AUDIO_STREAM_URL`; cada cenário pode exigir
   recompilação e novo flash, pois a URL atual é definida em build time.
6. Monitor serial ativo para salvar um log separado por cenário.

O teste local pode usar HTTP para validar o comportamento do transporte. A
validação HTTPS continua usando o stream com certificado válido e
`esp_crt_bundle_attach`; não se deve instalar bypass de hostname/certificado
nem alterar Mbed TLS.

## Servidor controlado

| Endpoint | Resposta esperada |
|---|---|
| `/redirect` | `302` com `Location` apontando para `/stream` |
| `/stream` | `200` e payload AAC válido |
| `/chunked` | `200`, `Transfer-Encoding: chunked` e payload AAC em vários chunks |
| `/icy` | `200`, `icy-metaint` e metadata `StreamTitle` intercalada |
| `/plain` | `200` e payload AAC sem headers ICY |
| `/stall` | headers e dados iniciais seguidos de ausência de dados por mais de 15 s |
| `/404` | `404` |
| `/403` ou `/500` | erro HTTP controlado |
| hostname `.invalid` | falha de DNS controlada |

O endpoint `/stall` deve manter a conexão aberta. Idealmente deve enviar ao
menos um bloco inicial, para provar que uma leitura positiva reinicia a
referência da janela de inatividade antes do período sem dados.

## Procedimento por cenário

1. Selecionar a URL do endpoint em `CONFIG_YZ_AUDIO_STREAM_URL`.
2. Compilar e gravar o firmware padrão.
3. Iniciar o servidor controlado e o monitor serial.
4. Inicializar o rádio, abrir a tela de stream e pressionar Play.
5. Aguardar a condição esperada e salvar o log serial.
6. Pressionar Stop e repetir para o próximo endpoint.

## Evidências obrigatórias

O log ou snapshot de cada cenário deve registrar, quando aplicável:

- status HTTP;
- URL original e URL final;
- quantidade de redirects;
- `chunked`;
- presença de `icy-metaint`;
- blocos de metadata recebidos;
- bytes de áudio recebidos;
- estado `PLAYING` ou `ERROR`;
- código do erro HTTP, DNS ou timeout;
- ausência de reset e cleanup correto após Stop/erro.

O teste ICY só será considerado integrado quando houver evidência simultânea de
metadata recebida e áudio entregue ao decoder/I²S. O teste sem ICY deve
comprovar áudio sem depender de metadata. A apresentação de codec e bitrate
deve continuar coerente quando o fixture fornecer esses dados.

## Critérios de aceite

| Critério | Resultado esperado |
|---|---|
| Redirect | conexão chega à URL final e registra o redirect |
| Chunked | todos os chunks são consumidos como áudio contínuo |
| ICY | metadata é separada e o áudio permanece decodificável |
| Sem ICY | áudio é entregue sem exigir metadata |
| Timeout | ausência prolongada de dados termina em `ESP_ERR_TIMEOUT` após a janela configurada |
| HTTP error | resposta não-2xx chega ao estado de erro sem iniciar áudio |
| DNS error | falha de resolução chega ao estado de erro sem reset |

## Restrições

Esta rodada não deve alterar:

- validação TLS ou `esp_crt_bundle_attach`;
- Mbed TLS;
- I²S, DMA ou pinagem BCLK GPIO38, WS GPIO2 e DOUT GPIO1;
- política de reconexão Wi-Fi;
- contrato de Stop/cleanup do `AudioEngine`.

Até que essa matriz seja executada e os logs sejam anexados, os critérios
permanecem **PENDENTES**.
