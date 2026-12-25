# SDD — WiFiService

## 1. Identificação

| Campo | Valor |
|---|---|
| Subsistema | Conectividade Wi-Fi |
| Componente | `components/wifi_service` |
| MCU | ESP32-S3-WROOM-1 N16R8 |
| Framework | ESP-IDF 5.5.7 |
| Estado | Station, lifecycle, ownership, retry/backoff cooperativo e desconexão solicitada implementados |
| Validação física | Conexão Station, reconexão após reinicialização, lifecycle e desconexão solicitada aprovados em ESP32-S3 |

Este documento materializa o contrato aprovado para o WiFiService. A
implementação atual cobre ownership, infraestrutura, filas, tarefa, lifecycle,
diagnóstico, snapshots, conexão Station, retry/backoff cooperativo e
desconexão Station solicitada. SoftAP funcional e troca de perfil continuam
fora do escopo desta Issue; a validação física específica de `disconnect()` está
registrada no self-test de hardware.

## 2. Escopo

### Incluído no Gate 2

- lifecycle do serviço e do driver;
- abstração de Station e SoftAP;
- estados de associação, IPv4 e interface;
- diagnóstico sem credenciais;
- filas de comandos e eventos internos;
- callback/event sink desacoplado;
- leitura de perfis através do ConfigManager;
- regras para futuras reconexões e provisionamento;
- cancelamento cooperativo da conexão Station, retry e backoff.
- criação transacional de interfaces e handlers;
- tarefa cooperativa e filas independentes;
- fallback reservado para eventos críticos e diagnóstico de overflow;
- integração não bloqueante no firmware integrado.

### Fora desta etapa

- scan real;
- SoftAP funcional;
- integração com Application Controller;
- portal Web da Issue #29;
- alteração do schema do ConfigManager;
- integração funcional com AudioEngine.

`connect()` e `disconnect()` iniciam operações Station de forma assíncrona.
`disconnect()` cancela tentativa, retry e backoff; uma desconexão solicitada
publica `WIFI_SERVICE_DISCONNECT_REASON_REQUESTED` e não inicia reconexão
automática. Alteração de perfil e SoftAP continuam aceitos somente como
contratos de fila e reportam `ESP_ERR_NOT_SUPPORTED` por evento de erro, sem
simular sucesso.

## 3. Fronteiras arquiteturais

O WiFiService é proprietário do lifecycle de:

- `esp_wifi`;
- interfaces `esp_netif` Station e SoftAP;
- handlers registrados no event loop;
- tarefa, filas e estado interno de conectividade.

No firmware integrado atual, `esp_event_loop_create_default()` e
`esp_netif_init()` não eram chamados por outro componente antes do WiFiService.
O serviço registra ownership do event loop somente quando sua criação retorna
`ESP_OK`; `ESP_ERR_INVALID_STATE` significa recurso preexistente e não
destruível pelo serviço. A infraestrutura global `esp_netif` é mantida pelo
processo: no ESP-IDF 5.5.7 `esp_netif_deinit()` ainda retorna
`ESP_ERR_NOT_SUPPORTED`.

As interfaces STA/AP, handlers associados, driver Wi-Fi, tarefa, filas e
primitivas de sincronização são recursos do serviço. O driver só é destruído
quando `esp_wifi_init()` foi concluído pelo próprio serviço.

O serviço não acessa NVS diretamente e não depende do Application Controller.
A integração futura ocorrerá por um event sink fornecido pela composição da
aplicação.

O event sink recebe eventos por valor. O WiFiService não transfere ownership
de memória interna e não mantém o contexto fornecido pelo consumidor.

Na Issue #51, a composição também fornece o `TimeService` ao callback de
eventos. Eventos com IPv4 pronto notificam
`TIME_SERVICE_NETWORK_EVENT_IPV4_ACQUIRED`; perda de IPv4 ou desconexão
notificam `TIME_SERVICE_NETWORK_EVENT_IPV4_LOST`. O callback não chama SNTP
nem LVGL e a notificação é não bloqueante. Os detalhes de horário, timezone e
lifecycle SNTP estão no [SDD do TimeService](../time/SDD.md).

## 4. Dependências

O contrato público depende somente de:

- `esp_common`, para `esp_err_t`;
- `freertos`, para `UBaseType_t`.

A implementação funcional adicionará as dependências nativas necessárias para
`esp_wifi`, `esp_netif` e `esp_event`, sem expô-las aos consumidores do
contrato.

Não existe dependência com Application Controller, UI, WebAdmin, AudioEngine
ou StreamTransport.

## 5. Perfis e ConfigManager

O ConfigManager permanece proprietário da persistência. O WiFiService somente
consumirá:

- `config_manager_get_wifi_profiles()`;
- `config_manager_get_wifi_credential()`.

Todos os perfis persistidos são elegíveis nesta issue. Não existe campo
`enabled` no schema atual e nenhum campo paralelo será criado.

A seleção será ordenada por:

1. prioridade decrescente;
2. `profile_id` crescente em caso de empate.

`wifi_service_get_profiles()` retorna snapshots sem credencial. Se a capacidade
for insuficiente, retorna `ESP_ERR_INVALID_SIZE`, informa a capacidade
necessária em `count` e não copia parcialmente os dados.

O WiFiService não adiciona, remove, atualiza ou invalida perfis
automaticamente.

## 5.1 Validação de argumentos e erros

As APIs não aceitam ponteiros obrigatórios nulos:

| API | Argumentos inválidos ou nulos | Outros erros contratuais |
|---|---|---|
| `wifi_service_config_default()` | ponteiro nulo: no-op, pois a função não retorna erro | — |
| `wifi_service_create()` | `service`/`config` nulos: `ESP_ERR_INVALID_ARG`; `*service` já preenchido: `ESP_ERR_INVALID_STATE` | configuração inválida: `ESP_ERR_INVALID_ARG`; alocação: `ESP_ERR_NO_MEM` |
| `initialize()` / `start()` | serviço nulo: `ESP_ERR_INVALID_ARG` | transição de lifecycle inválida: `ESP_ERR_INVALID_STATE` |
| `stop()` / `deinitialize()` / `destroy()` | serviço nulo: `ESP_ERR_INVALID_ARG` | timeout cooperativo: `ESP_ERR_TIMEOUT`; transição inválida: `ESP_ERR_INVALID_STATE` |
| `connect()` / `disconnect()` | serviço nulo: `ESP_ERR_INVALID_ARG` | serviço não iniciado: `ESP_ERR_INVALID_STATE`; fila cheia: `ESP_ERR_TIMEOUT` |
| `request_profile_change()` | serviço nulo ou `profile_id == 0`: `ESP_ERR_INVALID_ARG` | serviço não iniciado: `ESP_ERR_INVALID_STATE`; fila cheia: `ESP_ERR_TIMEOUT` |
| `get_status()` / `get_network_info()` | serviço ou saída nulos: `ESP_ERR_INVALID_ARG` | serviço não inicializado: `ESP_ERR_INVALID_STATE` |
| `get_profiles()` | serviço/count nulos: `ESP_ERR_INVALID_ARG`; `capacity > 0` com `profiles == NULL`: `ESP_ERR_INVALID_ARG` | capacidade insuficiente: `ESP_ERR_INVALID_SIZE`; serviço não inicializado: `ESP_ERR_INVALID_STATE` |
| `start_softap()` | serviço/config nulos: `ESP_ERR_INVALID_ARG` | validação abaixo, estado inválido ou fila cheia |
| `stop_softap()` | serviço nulo: `ESP_ERR_INVALID_ARG` | serviço não iniciado ou em parada: `ESP_ERR_INVALID_STATE`; SoftAP já parado: `ESP_OK`; fila cheia ao solicitar parada: `ESP_ERR_TIMEOUT` |

Para `get_profiles()`, `capacity == 0` é uma consulta de tamanho. Nesse caso
`profiles` pode ser `NULL` ou não; o ponteiro é ignorado. `count` continua
obrigatório. Com capacidade insuficiente, nenhum item é parcialmente copiado.

Na configuração recebida por `wifi_service_create()`:

- `task_stack_size`, `command_queue_length`,
  `internal_event_queue_length`, `cooperative_stop_timeout_ms`,
  `initial_backoff_ms`, `maximum_backoff_ms`, `scan_timeout_ms` e
  `profile_attempt_timeout_ms` devem ser maiores que zero;
- `maximum_backoff_ms` deve ser maior ou igual a `initial_backoff_ms`;
- `maximum_attempts_per_profile` deve ser maior que zero;
- `task_priority` deve estar entre `0` e `configMAX_PRIORITIES - 1`, conforme
  os limites do FreeRTOS incluídos em `FreeRTOS.h`;
- `event_sink` pode ser `NULL`; nesse caso nenhum evento é entregue;
- `event_sink_context` é ignorado quando `event_sink` é `NULL`;
- qualquer violação retorna `ESP_ERR_INVALID_ARG`.

Os getters não usam filas e retornam snapshots com estado operacional protegido
por `state_mutex` e diagnóstico protegido por `event_mux`. Falhas de fila não
impedem a consulta do status latched do serviço.

O estado operacional do snapshot é copiado sob `state_mutex`. Os contadores de
overflow, a coalescência e os metadados do fallback são um domínio separado,
copiado sob `event_mux`. O event handler atualiza somente esse domínio quando a
fila satura e nunca espera por `state_mutex`. A composição do snapshot ocorre
em duas seções curtas e protegidas, sem manter `event_mux` enquanto se espera
`state_mutex`; assim não há inversão de locks nem data race.

## 5.2 Limites de configuração SoftAP

- SSID: entre 1 e 32 bytes, sem NUL obrigatório;
- segurança aberta: senha com tamanho zero;
- WPA2-PSK: senha entre 8 e 63 bytes;
- tipo de segurança desconhecido: `ESP_ERR_NOT_SUPPORTED`;
- combinação de segurança e senha inválida: `ESP_ERR_INVALID_ARG` ou
  `ESP_ERR_INVALID_SIZE`, conforme o limite violado;
- `channel == 0`: `ESP_ERR_INVALID_ARG`;
- canal diferente de zero: validado contra o domínio regulatório atualmente
  configurado no ESP-IDF;
- o WiFiService não configura país, região, domínio regulatório ou faixa
  universal de canais;
- canal rejeitado pela configuração regulatória ativa:
  `ESP_ERR_INVALID_ARG`;
- `max_connections` deve estar entre 1 e 10; fora desse limite:
  `ESP_ERR_INVALID_ARG`.

O intervalo numérico efetivamente disponível para canais é responsabilidade da
configuração regulatória ativa do ESP-IDF e não é presumido por este contrato.

## 6. Estados

### 6.1 Estado de conectividade

```text
UNINITIALIZED
INITIALIZING
NO_CONFIGURATION
SCANNING
CONNECTING
CONNECTED
AUTHENTICATION_FAILED
AP_UNAVAILABLE
DISCONNECTED
RECONNECTING
SOFTAP_ACTIVE
STOPPED
ERROR
```

### 6.2 Dimensões independentes

O estado principal não substitui as seguintes dimensões:

- lifecycle da interface;
- associação Station;
- obtenção de IPv4;
- estado SoftAP;
- modo atual.

`CONNECTED` significa associação/autenticação concluída no Access Point. Não
significa acesso à Internet.

`IPV4_ASSIGNED` significa somente que o endereço foi obtido pela interface.
Nenhum teste externo de Internet será requisito para declarar o link Wi-Fi.

`IP_LOST` altera o estado IPv4 para `LOST`, mas não implica perda da associação.
A associação só é perdida após evento de desconexão do driver.

Na normalização de desconexões, `WIFI_REASON_ASSOC_FAIL` produz
`WIFI_SERVICE_DISCONNECT_REASON_ASSOCIATION_FAILED`; ele não é confundido com
falha de autenticação. O motivo bruto do driver permanece disponível no
snapshot e no evento.

## 7. Eventos e event sink

Os eventos incluem inicialização, início de conexão, associação, falha de
autenticação, falha de associação, AP indisponível, desconexão, reconexão,
aquisição/alteração/perda de IP, alteração de estado e lifecycle SoftAP.

Cada evento contém:

- tipo;
- timestamp monotônico;
- snapshot completo do status;
- estado anterior e atual;
- perfil relacionado, quando aplicável;
- motivo normalizado e motivo bruto do driver, quando aplicável;
- erro ESP-IDF, quando aplicável.

Não há ponteiros para memória interna no payload.

O callback:

- é executado em contexto controlado do serviço;
- deve ser curto e não bloqueante;
- não pode chamar nenhuma API `wifi_service_*` no mesmo serviço, incluindo
  getters, comandos e operações de lifecycle;
- não é reentrante;
- não pode reter o ponteiro recebido;
- deve copiar os dados se precisar armazená-los.

Durante `stop()`, novas emissões são desabilitadas. O serviço aguarda callbacks
em andamento e a tarefa até o timeout configurado. Após o retorno, nenhum novo
callback é iniciado. `destroy()` nunca libera recursos se o encerramento não
foi confirmado.

## 8. Filas

### 8.1 Command Queue

Recebe solicitações de conexão, desconexão, troca de perfil e SoftAP.

- envio sem bloqueio;
- fila cheia retorna `ESP_ERR_TIMEOUT`;
- comandos não contêm credenciais;
- `stop()` usa sinalização própria e não depende da fila.

### 8.2 Internal Event Queue

Recebe eventos do ESP-IDF.

- handlers não bloqueiam em filas nem esperam `state_mutex`; atualizações do
  diagnóstico usam somente a seção crítica curta de `event_mux`;
- eventos críticos possuem um fallback reservado, sem alocação dinâmica;
- eventos coalescíveis podem ser substituídos pelo valor mais recente;
- eventos críticos não são descartados silenciosamente;
- filas são independentes para impedir que comandos atrasem eventos de
  desconexão, associação ou IP.

#### Fallback de eventos críticos

O processamento segue esta sequência:

1. o handler classifica o evento como crítico ou coalescível;
2. tenta publicar o registro completo na Internal Event Queue sem bloquear;
3. se a fila normal estiver cheia e o evento for crítico, grava o evento em um
   ring buffer reservado de fallback;
4. o registro de fallback preserva tipo, motivo do driver, dados de IP quando
   aplicável e um número de sequência monotônico;
5. o handler incrementa a métrica de overflow da fila normal e notifica a
   tarefa do serviço;
6. a tarefa drena primeiro os registros críticos em ordem de sequência e só
   depois processa comandos e eventos coalescíveis.

O fallback reservado é dimensionado para absorver a saturação transitória da
fila normal. Se o fallback também atingir sua capacidade, o serviço registra
um overflow crítico não recuperável, preserva o último motivo disponível,
desabilita novas transições otimistas e publica/retém `ERROR`; essa condição
não é silenciosa e impede que o serviço declare conectividade sem processar o
evento crítico.

O estado latched é armazenado diretamente no contexto protegido do serviço,
independentemente da disponibilidade das filas:

- `critical_event_fallback_overflow = true`;
- `critical_event_fallback_overflow_count` é incrementado;
- o último tipo, número de sequência e motivo bruto do driver são preservados;
- `last_error` assume `ESP_ERR_NO_MEM`;
- `state` assume `ERROR`;
- `interface_operational` e `ipv4_ready` assumem `false`;
- `last_disconnect_reason` é preservado quando o evento forneceu motivo
  normalizado.

`wifi_service_get_status()` continua capaz de consultar esse diagnóstico
latched mesmo com as filas cheias. O event sink recebe `ERROR` somente como
melhor esforço; o status é a fonte autoritativa. Enquanto o latch estiver
ativo, `start()` e comandos de conectividade retornam
`ESP_ERR_INVALID_STATE`, impedindo declarações otimistas. O latch só é
removido ao destruir o contexto e criar/inicializar um novo serviço; `stop()`
e restart não o apagam.

Os contadores de overflow e coalescência fazem parte do diagnóstico público.

## 9. Lifecycle

Sequência normal:

```text
create
  -> initialize
  -> start
  -> stop
  -> start                 restart permitido
  -> stop
  -> deinitialize
  -> destroy
```

Regras:

- `initialize()` repetido retorna `ESP_ERR_INVALID_STATE`;
- `start()` repetido retorna `ESP_ERR_INVALID_STATE`;
- `stop()` após parada concluída é idempotente;
- `start()` após `stop()` bem-sucedido é permitido;
- `stop()` durante conexão cancela conexão e reconexão pendentes;
- `start()` enquanto uma parada estiver em andamento retorna
  `ESP_ERR_INVALID_STATE`;
- `deinitialize()` exige serviço parado;
- timeout de parada retorna `ESP_ERR_TIMEOUT` e preserva o objeto;
- após timeout, o estado permanece `STOPPING`, novos callbacks não são
  iniciados e uma nova chamada a `stop()` pode concluir o encerramento;
- após timeout, `start()` continua rejeitado até uma parada bem-sucedida;
- `deinitialize()` usa o mesmo timeout cooperativo; após timeout permanece
  pendente e uma nova chamada pode concluir ou repetir a operação, sem liberar
  recursos;
- `destroy()` após timeout retorna `ESP_ERR_TIMEOUT`, mantém o handle válido e
  deve ser repetido depois que `stop()` concluir;
- `destroy()` só libera o handle depois de `stop()` e `deinitialize()` bem
  sucedidos;
- nenhum recurso é destruído enquanto a tarefa proprietária estiver viva;
- o worker permanece quiescente em `STOPPED` e é encerrado somente depois de
  `deinitialize()` confirmar `esp_wifi_deinit()`.
- falhas ao remover handlers ou limpar interfaces preservam os handles e o
  contexto; `deinitialize()` permanece em `STOPPED` para nova tentativa;
- falhas durante o rollback de `initialize()` deixam o serviço em `CREATED`
  com cleanup pendente, permitindo retry de `initialize()` ou `destroy()`;
- `start()` é rejeitado enquanto houver cleanup de deinitialize pendente.

`initialize()` cria as interfaces e registra handlers, mas não inicializa nem
inicia o driver Wi-Fi. `start()` inicializa o driver, cria a tarefa e chama
`esp_wifi_start()` sem carregar credenciais ou solicitar conexão. `stop()`
solicita ao worker a parada do driver e aguarda cooperativamente a confirmação;
após timeout o handle permanece válido e uma nova chamada pode concluir a
parada. O worker continua vivo e quiescente enquanto o lifecycle está em
`STOPPED`, permitindo que `deinitialize()` solicite ao próprio worker a
execução de `esp_wifi_deinit()`. Handlers, interfaces, filas e o handle só são
liberados depois da confirmação do deinitialize e do término do worker.

O timeout de `deinitialize()` reutiliza `cooperative_stop_timeout_ms`. Se o
worker não responder, o lifecycle permanece em `DEINITIALIZING` e o cleanup
fica pendente; uma nova chamada pode aguardar a operação em andamento ou
repetir a operação depois de uma falha. `DEINITIALIZED` nunca representa
apenas uma intenção de deinitialize. `ESP_ERR_WIFI_NOT_INIT` é aceito como
confirmação de que o driver já está desinicializado. Outros erros preservam
recursos e impedem `destroy()`.

O rollback de `start()` distingue driver não inicializado, inicializado,
iniciado e parcialmente encerrado. O worker executa as chamadas necessárias
em ordem; falha ou timeout deixa rollback pendente e impede destruição
prematura. O lifecycle do serviço e o estado operacional do driver são
domínios distintos.

Quando `connect()` é solicitado, os perfis são ordenados por prioridade
decrescente e `profile_id` crescente. Cada perfil respeita
`maximum_attempts_per_profile`; depois de uma rodada sem sucesso, o worker
agenda nova tentativa com backoff exponencial entre
`initial_backoff_ms` e `maximum_backoff_ms`. A espera usa notificação do
worker, portanto eventos, comandos e `stop()` podem interrompê-la sem
`vTaskDelay()` longo. A obtenção de IPv4 zera o backoff da próxima rodada.

Quando `disconnect()` é solicitado, o comando é aceito somente pela
`Command Queue` e processado no worker. O worker cancela retry/backoff e, se
houver associação ou tentativa ativa, chama `esp_wifi_disconnect()`. O evento
do driver é normalizado como `REQUESTED`, com link `DOWN`, IPv4 `LOST` e sem
novo retry. Se a operação já estiver em backoff ou desconectada, o worker
atualiza o snapshot sem chamar o driver. Chamadas repetidas são idempotentes.
Uma chamada `connect()` posterior pode iniciar novamente a seleção de perfis.

Como SoftAP funcional está fora deste gate, um `STOP_SOFTAP` aceito pela
Command Queue não altera o driver: a tarefa publica um evento de erro com
`ESP_ERR_NOT_SUPPORTED`. A semântica pública assíncrona permanece inalterada.

Credenciais Station e SoftAP são copiadas somente para armazenamento
temporário do serviço, nunca são colocadas em eventos ou logs e são limpas
em troca de perfil, cancelamento, parada, desinicialização e destruição.

## 10. Station e SoftAP

O modo Station é o modo normal de operação. O SoftAP utiliza configuração
runtime e é reservado para provisionamento e recuperação.

Não será usado APSTA nesta etapa.

Station → SoftAP:

1. cancelar conexão/reconexão Station;
2. encerrar a interface Station;
3. configurar e iniciar SoftAP;
4. publicar `SOFTAP_STARTED`.

SoftAP → Station:

1. encerrar SoftAP;
2. liberar sua configuração temporária;
3. reconfigurar Station;
4. entrar em `NO_CONFIGURATION`, `SCANNING` ou `CONNECTING`.

`SOFTAP_STOPPED` é um evento de lifecycle, não um estado principal. Após esse
evento, o estado operacional será um dos estados Station acima ou `STOPPED`,
conforme a operação solicitada.

Falha em qualquer transição resulta em `ERROR`, sem declarar o modo anterior
como operacional.

## 11. Integrações futuras

### Issue #29

A Issue #29 poderá:

- solicitar início/parada do SoftAP;
- fornecer configuração runtime;
- consultar status;
- consumir eventos;
- usar o Application Controller para operações persistentes de perfil.

O portal Web não faz parte deste componente.

### AudioEngine

O AudioEngine poderá consumir eventos de perda/recuperação de conectividade e
alteração de IP. O WiFiService não controla streams, buffers, decoder ou
AudioOutput.

### Issue #51 — TimeService

O WiFiService não controla horário nem servidores NTP. Ele somente informa
eventos de IPv4 e reconexão através do event sink da composição. O TimeService
mantém o horário já sincronizado durante uma perda temporária e solicita nova
sincronização quando o IPv4 retorna.

## 12. Segurança e observabilidade

- senhas não são registradas;
- senhas não aparecem em status ou eventos;
- SSIDs podem ser exibidos como dados de diagnóstico;
- credenciais não são persistidas pelo WiFiService;
- erros e motivos do driver podem ser registrados sem conteúdo secreto;
- operações de logging não devem bloquear o caminho crítico de áudio.

## 13. Validação e limitações conhecidas

### 13.1 Validações concluídas

- **Conexão Station — validada em hardware:** o firmware integrado leu o
  perfil persistido, associou-se ao AP e produziu `CONNECTED` seguido de
  `IP_ACQUIRED`, com IPv4 atribuído.
- **Reconexão básica — validada em hardware:** após power cycle e em ciclos
  subsequentes, o serviço voltou a associar-se e obter IPv4. Isso valida a
  recuperação de boot, mas não substitui o ensaio controlado de perda do AP
  durante a operação.
- **Lifecycle e ownership — validados em hardware:** o self-test confirmou
  `create → initialize → start → stop → restart → deinitialize → destroy`,
  incluindo `stop()` idempotente.
- **Desconexão solicitada — validada em hardware:** o self-test opcional
  confirmou `DISCONNECTED`, motivo `REQUESTED`, link `DOWN`, IPv4 `LOST` e
  ausência de reconexão automática.
- **Regressão integrada — validada em hardware:** boot, PSRAM, display,
  Application Controller, encoder, Input Service, LVGL, UI e Station
  permaneceram operacionais.

As evidências estão em:

- `docs/subsystems/wifi/evidence/G3-DISCONNECT-2026-12-21-build.md`;
- `docs/subsystems/wifi/evidence/G3-OWNERSHIP-2026-12-21-selftest.log`;
- `docs/subsystems/wifi/evidence/G3-01-2026-12-21-0922-serial.log`.

### 13.2 Limitações e testes complementares

Os itens abaixo são limitações de cobertura complementar, não lacunas do
contrato Station implementado:

- ensaio físico controlado de perda do AP durante operação, com observação de
  todas as rodadas de retry/backoff e `RECONNECTION_COMPLETED`;
- fallback entre múltiplos perfis;
- injeção de falhas para rollback de `start()`, timeouts de `stop()`/
  `deinitialize()` e falhas de `esp_wifi_stop()`/`esp_wifi_deinit()`;
- sequência física de `disconnect()` durante conexão e backoff, além do caso
  conectado coberto pelo self-test;
- recuperação de reprodução durante áudio.

SoftAP, troca de perfil e scan explícito não são testes pendentes desta Issue:
permanecem deliberadamente fora do escopo. A conexão utiliza
`WIFI_ALL_CHANNEL_SCAN`; o AudioEngine e a recuperação de reprodução pertencem
ao pipeline de áudio futuro.

O build integrado também valida símbolos públicos, consistência de
dependências e compilação do componente. Os testes host específicos do
WiFiService continuam inexistentes; a regressão host disponível é a do
ConfigManager.
*** End of File

## Referências e rastreabilidade

- [Issue #3 — WiFiService](https://github.com/FernandoPucci/yz-internet-radio/issues/3).
- [Plano e evidências do Gate 3](GATE_3_PLAN.md).
- [Evidência de desconexão Station e regressão de build](evidence/G3-DISCONNECT-2026-12-21-build.md).
- [Inventário central de Hardware Tests](../../../hardware-tests/README.md).
- [SDD geral da arquitetura](../../architecture/SDD.md).
- [ESP-IDF v5.5.7 — Wi-Fi API](https://docs.espressif.com/projects/esp-idf/en/v5.5.7/esp32s3/api-reference/network/esp_wifi.html).
