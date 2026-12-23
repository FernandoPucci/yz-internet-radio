# Avaliação inicial de bibliotecas de transporte e decoder

- **Issue:** #4 — Internet Streaming
- **Data:** 2026-12-22
- **Baseline:** ESP-IDF 5.5.7 / ESP32-S3-WROOM-1 N16R8
- **Status:** decoder/transport integrados no firmware; reprodução física do
  stream de referência confirmada pelo usuário. Testes específicos de
  redirects, chunked, falhas e integração ICY ainda estão pendentes.

## 1. Decisão inicial

O decoder recomendado para a primeira implementação é o componente oficial
`espressif/esp_audio_codec` na versão `2.2.1`.

A documentação da versão informa:

- suporte a AAC-LC e AAC-Plus;
- controle explícito da decodificação AAC-Plus;
- suporte a AAC com e sem cabeçalho ADTS;
- saída PCM signed de 16 bits;
- estéreo;
- compatibilidade declarada com ESP32-S3;
- API Simple Decoder para entrada fragmentada e streaming sem seek.

AAC-Plus é a família que contempla o uso de SBR observado no stream de
referência. A reprodução do stream real e a apresentação de codec e bitrate
foram confirmadas pelo usuário no hardware; a documentação não substitui os
testes controlados das demais variantes de transporte.

## 2. Transporte

O transporte inicial utilizará `esp_http_client`, componente nativo do
ESP-IDF, sem introduzir outro gerenciador de Wi-Fi.

Responsabilidades previstas para `stream_transport`:

- aguardar IPv4 disponibilizado pela composição do firmware;
- abrir HTTP/HTTPS;
- validar status e Content-Type;
- preservar URL original e final;
- tratar redirects conforme limite configurado;
- ler o corpo em blocos;
- separar ICY metadata quando `icy-metaint` estiver presente;
- entregar somente payload de áudio ao buffer do decoder;
- cancelar a operação cooperativamente.

O parser ICY incremental possui teste host-side para fragmentação, padding e
stream sem ICY. O suporte efetivo a chunked continua delegado ao
`esp_http_client` nativo e será coberto por teste de integração, não presumido
apenas pela existência do cliente HTTP.

## 3. Alternativas avaliadas

| Alternativa | AAC | AAC SBR/AAC-Plus | ESP-IDF 5.5.7 | ESP32-S3 | Licença/manutenção | Decisão |
|---|---|---|---|---|---|---|
| `espressif/esp_audio_codec` 2.2.1 | comprovado | declarado | componente oficial; precisa validar build | declarado | Espressif; licenças de terceiros documentadas | recomendada |
| ESP-ADF AAC decoder | comprovado | `boolplus_enable` documentado | integração maior e acoplada ao ADF | suportado pelo ecossistema | mantido pela Espressif; dependências amplas | reserva |
| FAAD2/FAAD via projeto externo | comprovado | SBR comprovado | integração manual | possível com PSRAM | exige auditoria de licença e port | não usar no primeiro slice |
| Helix AAC | AAC comprovado em projetos externos | suporte SBR não aprovado neste Gate | port não oficial | possível | licença e origem precisam auditoria | não aprovado |
| ESP32-audioI2S | AAC/FAAD presente | SBR presente na implementação observada | arquitetura Arduino/monolítica | declarado | integração e licença ainda não auditadas | referência, não dependência |

## 4. Evidências

1. [ESP Audio Codec 2.2.1 — Component Registry](https://components.espressif.com/components/espressif/esp_audio_codec/versions/2.2.1)
   - declara AAC-LC e AAC-Plus;
   - declara suporte a ESP32-S3;
   - documenta Simple Decoder para dados fragmentados;
   - documenta AAC de 16 bits, mono/dual e ADTS opcional;
   - registra teste de decoder em ESP32-S3R8.
2. [ESP-ADF AAC Decoder](https://docs.espressif.com/projects/esp-adf/en/latest/api-reference/codecs/aac_decoder.html)
   - documenta habilitação dinâmica de HE-AAC por `boolplus_enable`.
3. [ESP32-audioI2S](https://github.com/schreibfaul1/ESP32-audioI2S)
   - referência de integração de AAC/FAAD e SBR;
   - não será incorporado diretamente ao firmware.

## 5. Custos e riscos

O Component Registry informa, para o decoder AAC, aproximadamente 51,2 KiB de
heap em seu teste AAC e observa que AAC-Plus consome mais CPU e memória que
AAC-LC. Também recomenda stack maior para a task de decoder.

Esses números são referências do fornecedor, não medições deste projeto.
Devem ser medidos no firmware integrado com TLS, Wi-Fi, LVGL e buffers de
áudio ativos.

Riscos restantes:

- o stream pode usar configuração AAC diferente da observada no VLC;
- AAC-Plus pode exigir mais memória que o disponível na RAM interna;
    - a integração com servidor pode usar variantes ICY, chunked ou framing
      que ainda exigem teste controlado;
- a versão escolhida ainda precisa ser compilada e exercitada com vetor AAC
  SBR e com o stream de referência.

## 6. Evidência de transporte disponível

Uma captura do stream de referência em 2026-12-22 confirmou:

- `HTTP/1.1 200 OK`;
- `Content-Type: audio/aacp`;
- `Transfer-Encoding: chunked`;
- `icy-metaint: 16000` quando `Icy-MetaData: 1` é enviado;
- AAC ADTS estéreo, perfil HE-AAC, entrada observada em 22,05 kHz e saída
  esperada em 44,1 kHz.

Essa captura valida o formato do tráfego para os testes de software, mas não
substitui a reprodução no hardware.

## 7. Validações ainda necessárias

Após a integração ponta a ponta já exercitada no stream de referência, ainda é
necessário:

1. executar testes de integração do transporte com servidor controlado;
2. medir heap, maior bloco livre e stack com Wi-Fi/TLS/UI ativos;
3. testar Stop/Play, perda de Wi-Fi e reconexão sem travamento em uma matriz
   controlada;
4. anexar evidências individualizadas de redirects, chunked, ICY, stream sem
   ICY, timeout, erros HTTP e erro DNS.
