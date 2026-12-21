# YZ Internet Radio — Plano do Gate 3 da Issue #3

**Data do diagnóstico:** 2026-12-20
**Repositório:** `yz-internet-radio`
**Hardware-alvo:** ESP32-S3-WROOM-1 N16R8
**Framework obrigatório:** ESP-IDF 5.5.7
**Escopo:** conectividade Wi-Fi real em modo Station, sem SoftAP funcional e sem AudioEngine.

> Este documento registra o planejamento aprovado e o estado consolidado do
> Gate 3. A conexão Station, a reconexão básica após reinicialização, o
> lifecycle/ownership e a desconexão solicitada foram validados em build e
> hardware. Ensaios extensivos de falha, retry/backoff e recuperação durante
> reprodução são cobertura complementar.

## 1. Resultado executivo

O Gate 2 entregou corretamente a infraestrutura e o lifecycle do WiFiService.
O Gate 3 implementa a conexão Station assíncrona, seleção ordenada de perfis,
tentativas limitadas por perfil e backoff crescente para novas rodadas.
O incremento de 21/12/2026 implementa a desconexão Station solicitada;
troca de perfil ainda é deliberadamente `ESP_ERR_NOT_SUPPORTED` e SoftAP
funcional permanece fora do escopo.

O incremento Station do Gate 3 implementa a operação real somente no worker do
WiFiService,
mantendo:

- ownership exclusivo de `esp_wifi`, `esp_netif` e handlers;
- lifecycle `create → initialize → start → stop → deinitialize → destroy`;
- Command Queue e Internal Event Queue independentes;
- handlers ESP-IDF rápidos e não bloqueantes;
- event sink desacoplado, por valor e sem reentrância;
- ConfigManager como única fonte dos perfis persistidos;
- credenciais fora de status, eventos e logs;
- inicialização da UI independente do sucesso da conexão.

Nenhuma funcionalidade de provisionamento, SoftAP, APSTA ou AudioEngine deve
ser antecipada.

## 2. Diagnóstico do Git

### 2.1 Estado observado

> Esta subseção preserva o diagnóstico histórico que antecedeu a implementação
> do Gate 3. O estado atual e a classificação das evidências estão nas seções
> 11, 12 e 15.

- Branch local: `feature/issue-3-wifi-service`.
- `HEAD` local: `074573ffb995632768a09aa6ed91f2b122539f63`.
- Working tree: limpa; não há alterações staged, unstaged ou arquivos não
  rastreados.
- `origin/master`: `a693f1c8890db6f16eda914e8dba13323cbb5384`.
- `master` local: `c6a8aa0`; está um commit atrás de `origin/master`.
- `origin/feature/issue-3-wifi-service`:
  `05b652fd061bcadd9e06b5dfdc2990723eb059fb`.
- A branch local está sete commits à frente de `origin/master`.
- A branch local está um commit atrás do seu tracking branch remoto:
  `05b652f`, documentação da validação física do Gate 2.
- Não há commits locais não publicados nesta branch; há, entretanto, um
  commit publicado no remoto que ainda não está no checkout local.

### 2.2 Ação executada

Sem resetar nem descartar alterações:

1. `git status` confirmou working tree limpa antes da atualização;
2. a branch local foi atualizada por fast-forward até `05b652f`;
3. foi criada `feature/issue-3-wifi-gate-3-connectivity`;
4. nenhuma alteração foi feita em `master`;
5. nenhum merge foi realizado.

Nome sugerido:
`feature/issue-3-wifi-gate-3-connectivity`.

## 3. Estado atual do código

### 3.1 Já implementado

Em `components/wifi_service` já existem:

- lifecycle transacional e cooperativo;
- criação/destruição de `esp_netif` Station e SoftAP;
- ownership dos handlers de `WIFI_EVENT` e `IP_EVENT`;
- `esp_wifi_init`, modo Station e `esp_wifi_start` no `start()`;
- tarefa própria do serviço;
- Command Queue e Internal Event Queue;
- fallback reservado para eventos críticos;
- coalescência e contadores de overflow;
- snapshots protegidos por mutex;
- distinção estrutural entre interface, associação e IPv4;
- normalização inicial de motivos de desconexão;
- event sink por valor;
- getters de status, rede e perfis redigidos;
- limpeza de configurações SoftAP temporárias;
- cleanup cooperativo, timeout de parada e restart;
- proteção contra credenciais em eventos e logs do serviço.

O `wifi_service_config_t` possui parâmetros para backoff, scan, timeout de
tentativa e número máximo de tentativas por perfil. Os parâmetros de backoff,
timeout de tentativa e tentativas por perfil são usados pelo worker; o scan
explícito permanece reservado para incremento posterior.

### 3.2 Lacunas do diagnóstico inicial — histórico pré-implementação

> Os itens desta subseção são um registro do diagnóstico realizado antes da
> implementação do Gate 3. Eles não descrevem o comportamento atual e não
> devem ser lidos como pendências do incremento concluído. O estado atual está
> consolidado nas seções 11, 12 e 15.

Os itens abaixo registram o baseline encontrado antes da implementação do Gate
3 e não descrevem o comportamento atual:

1. `process_command()` trata `CONNECT`, `DISCONNECT` e
   `PROFILE_CHANGE` como não suportados.
2. Não há inclusão de `config_manager_credentials.h` nem chamada a
   `config_manager_get_wifi_credential()`.
3. Não há `wifi_config_t`, `esp_wifi_set_config()` ou
   `esp_wifi_connect()`.
4. Não há scan real nem uso de `WIFI_EVENT_SCAN_DONE`.
5. `SCANNING`, `CONNECTING` e `RECONNECTING` não são alcançados pelo fluxo
   normal.
6. `active_profile_id`, `connection_attempt_count` e `reconnection_count`
   nunca são atualizados.
7. `WIFI_EVENT_STA_CONNECTED` muda o estado principal para `CONNECTED`, mas não
   copia SSID/RSSI do evento para `network`.
8. `IP_EVENT_STA_GOT_IP` não usa `ip_changed`; portanto não há emissão real de
   `IP_CHANGED`.
9. Eventos de autenticação e AP indisponível são declarados na API, mas uma
   desconexão atualmente publica apenas `DISCONNECTED` e `STATE_CHANGED`.
10. Não há timeout de associação nem timeout de obtenção de IPv4.
11. No baseline anterior, não havia política de cancelamento de conexão/retry
    para `disconnect()` ou troca de perfil; a política atual está implementada
    e validada para a desconexão solicitada.
12. Não há limpeza de credencial Station temporária, pois o fluxo ainda não
    existe.
13. `app_main` inicia o serviço, mas não solicita conexão e o sink apenas
    imprime um log.
14. O sink atual não demonstra uma estratégia de publicação não bloqueante
    para o Application Controller; logging direto deve ser tratado como
    caminho de diagnóstico temporário e revisado.
15. Há uma inconsistência contratual a resolver: o ConfigManager devolve os
    perfis na ordem interna de armazenamento; o WiFiService faz uma ordenação
    local por prioridade decrescente e `profile_id` crescente. A ordenação
    não está documentada no SDD do ConfigManager nem garantida pela
    implementação pública atual.

## 4. ConfigManager confirmado

As APIs disponíveis são:

- `config_manager_get_wifi_profiles()` em `config_manager.h`;
- `config_manager_get_wifi_credential()` em
  `config_manager_credentials.h`.

O contrato observado é:

- até oito perfis;
- SSID de 1 a 32 bytes;
- senha de 0 bytes para OPEN ou 8 a 63 bytes para WPA2-PSK;
- view pública sem senha;
- todos os perfis persistidos são elegíveis;
- não há `enabled`;
- `profile_id` é estável;
- `config_manager_get_wifi_credential()` copia para buffer do chamador e não
  devolve ponteiro interno;
- `credentials_encrypted` permanece `false`; a separação de headers não é
  proteção criptográfica contra leitura física.

O WiFiService deve consumir as duas APIs somente no contexto do seu worker,
nunca no handler ESP-IDF.

### Decisão aprovada sobre a ordenação

A ordenação é regra de seleção do consumidor WiFiService, não requisito de
ordenação física do ConfigManager. O WiFiService deve ordenar localmente por:

1. prioridade decrescente;
2. `profile_id` crescente em caso de empate.

Essa regra deve ser registrada formalmente no contrato do WiFiService e
testada com perfis empatados. Não haverá alteração do schema, da persistência
ou da ordem interna do ConfigManager no Gate 3.

## 5. Máquina de estados proposta

O estado principal e as dimensões independentes devem permanecer separados.

| Situação | Estado principal | Link Station | IPv4 |
|---|---|---|---|
| Serviço iniciado sem perfis | `NO_CONFIGURATION` | `DOWN` | `NONE` |
| Scan em andamento | `SCANNING` | `DOWN` | `NONE` |
| Configuração aplicada e tentativa em andamento | `CONNECTING` | `ASSOCIATING` | `NONE` |
| Associação obtida | `CONNECTED` | `ASSOCIATED` | `ACQUIRING` |
| Associação com DHCP concluído | `CONNECTED` | `ASSOCIATED` | `ASSIGNED` |
| Associação mantida, IP perdido | `CONNECTED` | `ASSOCIATED` | `LOST` |
| Falha de autenticação | `AUTHENTICATION_FAILED` | `DOWN` | `LOST` |
| Nenhum AP elegível encontrado | `AP_UNAVAILABLE` | `DOWN` | `LOST` |
| Queda após conexão | `DISCONNECTED` | `DOWN` | `LOST` |
| Nova tentativa após backoff | `RECONNECTING` | `DOWN` ou `ASSOCIATING` | `NONE` |
| parada confirmada | `STOPPED` | `DOWN` | `NONE` |
| overflow crítico ou erro estrutural | `ERROR` | `DOWN` | `NONE` |

`CONNECTED` continuará significando associação/autenticação no AP, nunca
Internet. `IPV4_ASSIGNED` continuará significando somente endereço obtido;
não haverá teste de Internet no Gate 3.

### Eventos

Fluxo inicial:

1. `STARTED`;
2. `CONNECTION_STARTED`;
3. `STATE_CHANGED` para `SCANNING` ou `CONNECTING`;
4. `CONNECTED` quando o driver reportar associação;
5. `IP_ACQUIRED` quando houver `IP_EVENT_STA_GOT_IP`.

Fluxo de falha:

- autenticação: `AUTHENTICATION_FAILED`;
- nenhum AP ou AP fora de alcance: `AP_UNAVAILABLE`;
- queda genérica: `DISCONNECTED`;
- perda de IPv4 após associação: `IP_LOST`;
- alteração de IPv4 com associação mantida: `IP_CHANGED`;
- nova rodada: `RECONNECTION_STARTED`;
- recuperação após perda: `RECONNECTION_COMPLETED` e `IP_ACQUIRED`.

Cada evento deve carregar o `profile_id` relacionado, motivo bruto do driver,
motivo normalizado, erro da API quando houver e um snapshot por valor. Nenhum
evento deve carregar SSID ou senha como credential field; o snapshot pode
conter somente o SSID já permitido pelo contrato de diagnóstico.

### Timeout de DHCP/IP

Não é erro estrutural do serviço e não deve ativar o latch de `ERROR`. Se a
associação ocorrer mas `IP_EVENT_STA_GOT_IP` não chegar dentro de
`profile_attempt_timeout_ms`, o worker deve:

- manter o lifecycle e a interface operacional do serviço;
- registrar `ESP_ERR_TIMEOUT` em `last_error`;
- marcar IPv4 como não pronto/perdido;
- cancelar a tentativa e desconectar cooperativamente;
- publicar a falha operacional correspondente;
- seguir a política de próximo perfil/backoff.

O serviço deve permanecer apto a recuperar conectividade em uma nova rodada.
O latch de `ERROR` fica reservado para falha estrutural, overflow crítico ou
inconsistência irrecuperável. Não criar novos estados/eventos públicos sem
necessidade demonstrada durante a implementação.

## 6. Política de seleção e conexão

### 6.1 Ciclo de seleção

1. Obter snapshot dos perfis.
2. Ordenar por prioridade decrescente e `profile_id` crescente.
3. Validar limites e tipo de segurança.
4. Fazer scan assíncrono, com `show_hidden = true`, sem bloquear handler.
5. Relacionar APs encontrados com SSIDs dos perfis por bytes e tamanho.
6. Tentar candidatos elegíveis na ordem definida.
7. Para SSID oculto não observado no scan, permitir tentativa de fallback pelo
   SSID configurado.
8. Nunca incluir senha em comandos, diagnósticos ou eventos.

O scan deve ser iniciado com `esp_wifi_scan_start(..., false)` pelo worker.
`WIFI_EVENT_SCAN_DONE` deve carregar por valor o status e a contagem do scan.
A fila deve tratar esse evento como controle crítico da operação. O timeout
de scan deve ser implementado pelo worker usando notificação com prazo, não
por espera indefinida.

### 6.2 Tentativa de um perfil

No worker:

1. zerar buffers locais anteriores;
2. recuperar a view pública e confirmar o tipo de segurança;
3. para WPA2, obter a senha em buffer temporário de tamanho máximo do
   contrato mais espaço para a representação exigida pelo driver;
4. montar `wifi_config_t` em RAM;
5. configurar SSID, senha, método de scan e threshold compatível;
6. chamar `esp_wifi_set_config(WIFI_IF_STA, ...)`;
7. limpar os buffers temporários imediatamente após a cópia para o driver;
8. incrementar `connection_attempt_count`;
9. chamar `esp_wifi_connect()`;
10. aguardar eventos de associação e IP, respeitando cancelamento e timeout.

O buffer `wifi_config_t` deve ser zerado após o uso. O armazenamento interno
do driver é responsabilidade do ESP-IDF e não deve ser apresentado como
buffer do serviço. Ao trocar perfil, desconectar, parar, desinicializar ou
destruir, o serviço deve limpar todas as cópias que possuir.

Para perfil OPEN, não chamar a API de senha desnecessariamente e manter a
senha zerada. Para WPA2, qualquer comprimento inválido deve ser rejeitado sem
chamar o driver.

## 7. Política de falha e reconexão

### 7.1 Classificação

- `WIFI_REASON_AUTH_FAIL`, falha de handshake e motivos equivalentes:
  `AUTHENTICATION_FAILED`.
- `WIFI_REASON_ASSOC_FAIL`: `ASSOCIATION_FAILED`, separado de autenticação;
- `NO_AP_FOUND` e variantes de AP incompatível/fora do threshold:
  `AP_UNAVAILABLE`.
- timeout de operação ou DHCP: `ESP_ERR_TIMEOUT` no diagnóstico, sem
  declarar IP.
- perda depois de associação: `ASSOCIATION_LOST`/`DISCONNECTED`.
- `IP_EVENT_STA_LOST_IP` depois de IP atribuído: `IP_LOST`, mantendo link
  associado se o driver não reportar desconexão.

O motivo bruto permanece no status/evento para permitir análise sem depender de
uma enumeração incompleta. `WIFI_REASON_ASSOC_FAIL` não é classificado como
autenticação.

### 7.2 Retry

- `maximum_attempts_per_profile` limita tentativas consecutivas dentro de uma
  rodada.
- Um perfil que falha não bloqueia automaticamente perfis posteriores.
- Após percorrer os perfis, o serviço entra em backoff exponencial:
  `initial_backoff_ms`, dobrando até `maximum_backoff_ms`.
- O serviço continua tentando em baixa frequência enquanto estiver iniciado,
  para permitir recuperação do AP sem intervenção manual; isso é uma retry
  contínua limitada por teto de 30 s, não um loop agressivo.
- Ao obter IPv4, zerar o backoff e os contadores de uma nova rodada.
- `disconnect()` cancela conexão, retry e backoff no worker. O evento resultante
  usa `WIFI_SERVICE_DISCONNECT_REASON_REQUESTED` e não agenda reconexão.
- `request_profile_change()` permanece fora deste incremento e reporta
  `ESP_ERR_NOT_SUPPORTED` por evento de erro.
- `stop()` cancela scan, associação, DHCP aguardado e retry. Nenhum retry
  deve ser agendado após `stop()`.
- Comando `connect()` repetido durante uma rodada deve ser coalescido ou
  respondido como operação já em andamento, sem criar concorrência de
  tentativas.

O backoff deve esperar por notificação do worker, permitindo que comando,
evento crítico ou parada interrompa a espera. Não usar `vTaskDelay()` longo
que torne `stop()` ou cancelamento lentos.

## 8. Concorrência, cleanup e segurança

### 8.1 Ownership

Todas as chamadas normais a `esp_wifi_*`, inclusive `set_config`,
`connect`, `disconnect`, `scan_stop` e o fechamento da rodada, devem ser
serializadas pelo serviço. O handler ESP-IDF somente copia payload mínimo e
publica na Internal Event Queue/fallback.

O worker é o proprietário de `esp_wifi_stop()` e `esp_wifi_deinit()`. `stop()`
somente sinaliza a parada, desabilita novos callbacks e aguarda a confirmação
do worker. Depois de confirmar `esp_wifi_stop()`, o worker permanece
quiescente em `STOPPED` até `deinitialize()`, quando executa
`esp_wifi_deinit()` e termina. Nenhum caminho público chama essas APIs
diretamente.

O timeout cooperativo validado no Gate 2 permanece obrigatório. `stop()` deve
aguardar a confirmação da tarefa até `cooperative_stop_timeout_ms`. Se uma
operação estiver aguardando evento, a notificação de parada deve acordá-la. Em
caso de timeout, o lifecycle permanece em `STOPPING`, o handle continua
válido, nenhum recurso é destruído e uma chamada posterior a `stop()` deve
poder concluir o encerramento antes de `deinitialize()`/`destroy()`.

`deinitialize()` usa o mesmo `cooperative_stop_timeout_ms`. Se o worker não
responder, o lifecycle permanece em `DEINITIALIZING`, o cleanup pendente fica
registrado e o handle, o worker, o driver, os handlers, as interfaces e as
filas são preservados. Uma chamada posterior pode aguardar uma operação em
andamento ou solicitar nova tentativa, sem chamadas concorrentes ao driver.
`DEINITIALIZED` só é publicado após confirmação de `esp_wifi_deinit()` e do
término do worker. `destroy()` não libera recursos em timeout ou falha.

Erro diferente de `ESP_ERR_WIFI_NOT_STARTED` em `esp_wifi_stop()` mantém o
lifecycle em `STOPPING`; erro diferente de `ESP_ERR_WIFI_NOT_INIT` em
`esp_wifi_deinit()` mantém o cleanup pendente. Os erros `NOT_STARTED` e
`NOT_INIT` são resultados terminais equivalentes à operação já concluída.
Estados operacionais do driver são acompanhados separadamente do lifecycle do
serviço, incluindo estados de parada, deinitialize e estado desconhecido para
falhas parciais.

O rollback de `start()` é transacional: driver não inicializado não requer
cleanup; driver inicializado requer `deinit`; driver iniciado requer `stop`
seguido de `deinit`; estado parcialmente encerrado é repetido pelo worker até
ser confirmado. Falha ou timeout deixa o serviço em rollback pendente, sem
destruir recursos prematuramente.

### 8.2 Eventos atrasados

Eventos produzidos pelo driver durante `esp_wifi_stop()` não podem contaminar
um restart posterior. O Gate 3 deve testar e, se necessário, introduzir uma
época/generation de operação ou uma barreira equivalente para descartar
eventos antigos depois do cleanup da fila. A implementação desta etapa usa
geração por ciclo, bloqueio de aceitação de eventos, espera dos handlers em
andamento e drenagem das filas/fallback antes de reabrir o próximo ciclo. Os
handlers continuam não bloqueantes e a Command Queue permanece separada da
Internal Event Queue.

### 8.3 Credenciais

Critérios obrigatórios:

- não registrar senha;
- não colocar senha em `wifi_service_event_t`;
- não retornar senha em getter;
- não manter senha em perfil público;
- zerar buffers após `set_config`;
- zerar credencial ao trocar perfil, cancelar, desconectar, parar,
  desinicializar e destruir;
- não imprimir o conteúdo de estruturas de erro do driver que possam conter
  configuração;
- manter explícito no SDD que a proteção contra leitura física da Flash não
  está implementada nesta bancada.

### 8.4 Event sink

O callback deve continuar sem getters, comandos, lifecycle, espera longa ou
ponteiros retidos. Para integração futura com Application Controller, copiar o
evento por valor para uma fila não bloqueante do consumidor. No Gate 3, a
saída serial pode ser um sink diagnóstico temporário, mas deve ser avaliada
quanto ao custo de `ESP_LOG*`; a responsividade da UI não pode depender de
logging síncrono do callback.

## 9. Integração no firmware

Manter a ordem existente:

1. NVS padrão;
2. ConfigManager;
3. WiFiService;
4. display;
5. Application Controller, encoder e Input Service;
6. UI.

Depois de `wifi_service_start()` retornar `ESP_OK`, solicitar conexão com
`wifi_service_connect()` sem aguardar resultado. O `start()` continua sem
esperar conexão e a UI continua independente.

Se `config_manager_init()` falhar, o firmware deve continuar localmente
responsivo, mas não deve fingir que existe configuração disponível. O
comportamento esperado é status degradado e diagnóstico controlado, sem
reinicializar display, encoder ou Application Controller.

Não integrar eventos ao Application Controller nesta etapa. O sink continua
sendo fornecido pelo composition root e será apenas diagnóstico/ponte futura.

## 10. Matriz de validação física

Todos os testes exigem log serial, snapshot de status, eventos observados,
diagnósticos e resultado observado na placa. Um teste não deve ser marcado
como aprovado por compilação ou inspeção de código.

| ID | Cenário e pré-condição | Procedimento | Resultado esperado / aceite |
|---|---|---|---|
| G3-01 | Perfil WPA2 válido, AP 2,4 GHz disponível e DHCP ativo | Gravar firmware com o perfil persistido e iniciar | `CONNECTION_STARTED`, `CONNECTED`, `IP_ACQUIRED`; link `ASSOCIATED`, IPv4 `ASSIGNED`, IP válido, UI/encoder responsivos |
| G3-02 | Dois perfis elegíveis com prioridades diferentes | Disponibilizar ambos e observar tentativa | Ordem prioridade desc./ID asc.; `active_profile_id` correto; nenhuma senha em log |
| G3-03 | Primeiro perfil indisponível, segundo disponível | Desligar o primeiro AP e manter o segundo ativo | Falha do primeiro diagnosticada; tentativa do segundo conforme política; conexão no segundo sem loop agressivo |
| G3-04 | Senha incorreta | Persistir senha inválida para AP existente | `AUTHENTICATION_FAILED`, motivo bruto de autenticação, sem travamento; retry limitado por rodada |
| G3-05 | AP desligado/fora de alcance | Desligar AP antes de iniciar ou afastar a placa | `SCANNING`/`CONNECTING` seguido de `AP_UNAVAILABLE`; backoff respeitado; UI continua ativa |
| G3-06 | Associação rejeitada/timeout de associação | Usar AP controlado ou interromper associação | Motivo bruto preservado; estado final coerente; sem declarar `CONNECTED` sem evento real |
| G3-07 | AP associa, mas DHCP não responde | Usar rede de teste sem DHCP ou bloquear DHCP | Timeout com `ESP_ERR_TIMEOUT`, IPv4 não pronto, desconexão cooperativa e retry documentado |
| G3-08 | Perda de AP durante operação | Desligar AP após IP atribuído | `DISCONNECTED`/`RECONNECTION_STARTED`; link `DOWN`, IPv4 `LOST`; sem expor credencial |
| G3-09 | AP restaurado | Ligar novamente após backoff | Nova associação e `IP_ACQUIRED`; `RECONNECTION_COMPLETED`; backoff reiniciado |
| G3-10 | Perda temporária de sinal | Interromper comunicação RF de forma controlada | Estado e motivo atualizados; sem deadlock, watchdog ou corrupção de snapshot |
| G3-11 | Retorno do sinal | Restaurar condições de rádio | Reconexão conforme teto de tentativas/backoff; estado final `ASSOCIATED`/`ASSIGNED` |
| G3-12 | Perfil OPEN válido | Persistir AP aberto | Conexão sem consulta/despejo de senha; buffer de senha permanece zerado |
| G3-13 | Stop durante scan/conexão/retry | Solicitar `wifi_service_stop()` em cada fase | Cancelamento cooperativo, `STOPPED`, sem novos callbacks após confirmação e restart limpo |
| G3-14 | Comandos repetidos | Enviar connect/disconnect/profile change em sequência | Sem corrida ou conexão concorrente; overflow/coalescência contabilizados quando aplicável |
| G3-17 | Desconexão solicitada | Solicitar `disconnect()` conectado, conectando e em backoff | Operação aceita pela fila; worker cancela retry/backoff; estado `DISCONNECTED`, link `DOWN`, IPv4 `LOST`, motivo `REQUESTED`, sem reconexão automática |
| G3-15 | Ciclos repetidos | Executar conectar, desligar AP, recuperar e parar várias vezes | Sem crescimento observável de memória, filas presas, callbacks duplicados ou degradação da UI |
| G3-16 | Estabilidade da integração | Girar encoder e observar display durante scan, retry e reconexão | Encoder, display, Application Controller e UI permanecem responsivos |

### Histórico da ordem incremental de execução

O planejamento original dividiu os cenários em três conjuntos, sem ampliar a
arquitetura:

1. **Conexão básica:** G3-01 e G3-12, incluindo perfil WPA2, associação e
   obtenção de IP.
2. **Falhas e seleção:** G3-02 a G3-07, incluindo prioridade, senha,
   indisponibilidade, timeout e perfil alternativo.
3. **Reconexão e estabilidade:** G3-08 a G3-16, incluindo perda/retorno,
   stop, filas, ciclos e responsividade da integração.

Essa ordem foi usada como roteiro histórico. A classificação consolidada não
reabre os cenários já aprovados; a cobertura complementar restante está
explicitada nas seções 11.2 e 15.

Antes da execução, documentar o método de carga dos perfis no NVS `config`.
Usar fixture/harness de bancada ou perfil previamente persistido; não criar
portal, SoftAP ou fluxo de provisionamento para viabilizar o teste.

## 11. Critérios objetivos de aceite

### 11.1 Aceite técnico do incremento Station

O incremento Station é considerado tecnicamente concluído quando:

- perfil e credencial são lidos pelas APIs corretas do ConfigManager;
- a seleção implementada respeita prioridade e desempate por `profile_id`;
- conexão Station real é observada no ESP32-S3;
- associação e IPv4 são eventos/estados distintos;
- ausência de Internet não é declarada como falha do Wi-Fi;
- `disconnect()` cancela tentativa/retry/backoff e não inicia reconexão
  automática após solicitação explícita;
- o lifecycle/ownership permanece cooperativo e a UI não depende do sucesso da
  conexão;
- nenhum log, evento, getter ou diagnóstico contém senha;
- as evidências físicas e o SDD distinguem implementação, hardware,
  automação, limitação complementar e fora de escopo.

Esses critérios estão atendidos pelas evidências de G3-01, do lifecycle e de
`G3-17` registradas na seção 15 e em
`evidence/G3-DISCONNECT-2026-12-21-build.md`.

### 11.2 Cobertura complementar não bloqueante

Os seguintes ensaios aumentariam a cobertura, mas não reabrem o aceite técnico
do incremento Station:

- perda do AP durante operação, observando todas as rodadas de retry/backoff;
- fallback entre múltiplos perfis e associação rejeitada/timeout;
- injeção de falhas de rollback e timeouts de lifecycle;
- ciclos físicos prolongados com medição de heap e watchdog;
- recuperação da reprodução durante áudio.

A recuperação da reprodução depende do AudioEngine, StreamTransport, decoder,
buffers e AudioOutput. Ela permanece explicitamente diferida para o pipeline
de áudio e não é critério de aceite da Issue #3.

## 12. Estado das etapas de implementação

O planejamento abaixo foi consolidado após a implementação; não representa
mais uma lista de tarefas abertas:

| Etapa | Estado real |
|---|---|
| Contrato, ownership e lifecycle | concluída e validada em build/hardware |
| Contexto operacional, estados, deadlines e cancelamento | concluída |
| Perfis, credenciais temporárias e seleção Station | concluída e validada no fluxo WPA2 |
| Associação, desconexão e eventos Station/IP | concluída e validada em hardware |
| Retry/backoff cooperativo e reconexão básica | implementada; reconexão após reinicialização validada |
| `disconnect()` solicitado, inclusive cancelamento de retry/backoff | concluída e validada no self-test físico |
| Integração assíncrona com firmware, UI e encoder | concluída e validada no boot integrado |
| Documentação e evidências | concluídas e publicadas |

O scan explícito não será implementado neste incremento: a conexão Station usa
`WIFI_ALL_CHANNEL_SCAN`. Troca de perfil e SoftAP continuam como contratos
reservados e retornam `ESP_ERR_NOT_SUPPORTED`; não são tarefas pendentes da
Issue #3. A recuperação durante reprodução depende do AudioEngine e permanece
diferida.

Não introduzir novas abstrações arquiteturais nesta sequência. Qualquer
mudança futura além do worker, filas, estado, integração existente e contratos
necessários deve ser justificada por uma falha observada ou por requisito
demonstrado.

## 13. Estratégia de commits

Sequência sugerida, sem misturar validação documental com mudança funcional:

1. `feat(wifi): add station operation state and attempt context`
2. `feat(wifi): load and apply config manager station profiles`
3. `feat(wifi): process station and ip events`
4. `feat(wifi): add bounded reconnect and cancellation policy`
5. `test(wifi): add gate 3 diagnostic and hardware validation support`
6. `docs(wifi): record gate 3 contract and hardware evidence`

Cada commit deve compilar no baseline ESP-IDF 5.5.7. Nenhum commit deve
registrar validação física antes de o teste ter sido executado.

## 14. Documentação de fechamento

Esta rodada consolida:

- `docs/subsystems/wifi/SDD.md`: estados, eventos, seleção, retry, timeout,
  segurança, testes e classificação das evidências;
- este plano: aceite técnico Station, limitações complementares e itens fora do
  escopo;
- `docs/subsystems/wifi/evidence/G3-DISCONNECT-2026-12-21-build.md`: build,
  self-test físico e regressão do firmware de produção.

`docs/architecture/SDD.md` não exige alteração de contrato: ownership,
integração e fronteiras arquiteturais permanecem os mesmos. README e ADR
também não precisam ser ampliados por este incremento.

Toda seção de validação deve usar explicitamente as classificações:

- implementado;
- validado em hardware;
- validado somente em teste automatizado;
- pendente;
- não aplicável / fora do Gate 3.

## 15. Evidência física e estado consolidado

### Estado atual — 21/12/2026

| Item | Classificação atual | Evidência |
|---|---|---|
| Conexão Station, associação e DHCP | validado em hardware | boot integrado com `CONNECTED` + `IP_ACQUIRED` |
| Reconexão básica após power cycle | validado em hardware | ciclos subsequentes de associação e IPv4 |
| Retry/backoff e reconexão após perda do AP | implementado; ensaio físico controlado complementar | cobertura adicional, sem bloquear o aceite Station |
| Lifecycle e ownership | validado em hardware | `G3-OWNERSHIP-2026-12-21-selftest.log` |
| Desconexão solicitada | validado em hardware | self-test com `REQUESTED`, link `DOWN` e IPv4 `LOST` |
| UI, encoder e integração | validado em hardware | boot integrado e evidências anteriores |
| Recuperação da reprodução | diferido | depende do AudioEngine e pipeline de áudio |

O self-test de desconexão foi executado com configuração temporária e
desabilitado antes da gravação final do firmware de produção. SoftAP, troca de
perfil e scan explícito são fora do escopo, não pendências de validação desta
Issue.

### G3-05 — AP indisponível — validado em hardware

Firmware `e6a0fe9` gravado no ESP32-S3-WROOM-1 N16R8 com ESP-IDF 5.5.7.
O serviço selecionou o perfil `1` e iniciou a tentativa sem bloquear a
inicialização da UI.

Resultado observado:

```text
event=5 state=7 profile=1 disconnect=3 driver_reason=201
event=12 state=7 profile=1 disconnect=3 driver_reason=201
```

Interpretação:

- `driver_reason=201`: `WIFI_REASON_NO_AP_FOUND`;
- `disconnect=3`: `WIFI_SERVICE_DISCONNECT_REASON_AP_UNAVAILABLE`;
- `state=7`: `WIFI_SERVICE_STATE_AP_UNAVAILABLE`;
- link Station `DOWN`;
- IPv4 `LOST`;
- `error=ESP_OK`, portanto não houve erro estrutural;
- display, UI, encoder e Application Controller permaneceram responsivos.

O cenário G3-05 está aprovado para esta execução. Naquela captura, o cenário
G3-01 (`CONNECTED` + `IP_ACQUIRED`) não foi observado; o aceite atual de G3-01
está registrado no resultado físico posterior.

### Tentativa G3-01 — não validada: AP indisponível

Em 21/12/2026, foi compilado e gravado no ESP32-S3-WROOM-1 N16R8 o firmware
`37319a7`, gerado com ESP-IDF 5.5.7 e origem
`37319a7d264c92359b66c7053434b43359cc013b`. A gravação foi realizada pela
porta `/dev/ttyACM0`, identificada como Espressif USB-Serial/JTAG.

O boot confirmou ESP-IDF 5.5.7, flash de 16 MB, PSRAM de 8 MB e a seleção do
perfil `1`. O serviço iniciou a tentativa:

```text
event=2 state=4 profile=1 disconnect=0 driver_reason=0
event=12 state=4 profile=1 disconnect=0 driver_reason=0
```

Entretanto, o Access Point correspondente não estava disponível durante a
captura:

```text
event=5 state=7 profile=1 disconnect=3 driver_reason=201
event=12 state=7 profile=1 disconnect=3 driver_reason=201
```

Interpretação:

- `driver_reason=201`: `WIFI_REASON_NO_AP_FOUND`;
- não houve `CONNECTED` (`event=3`, `state=5`);
- não houve `IP_ACQUIRED` (`event=9`);
- não houve aquisição de IPv4 (`ipv4_ready=false`);
- o resultado é compatível com G3-05, não com o aceite de G3-01;
- display, Application Controller, encoder, LVGL e UI concluíram a
  inicialização e a transição para a tela principal;
- não houve interação manual do encoder nesta captura, portanto a
  responsividade interativa permanece sem evidência completa.

Para aquela captura, G3-01 não foi aprovado por ausência do AP. O resultado foi
posteriormente substituído pela execução física com `CONNECTED` +
`IP_ACQUIRED` registrada abaixo.

Uma segunda execução foi realizada no mesmo hardware após novo flash do
firmware `37319a7`. O resultado Wi-Fi permaneceu o mesmo:

```text
event=5 state=7 profile=1 disconnect=3 driver_reason=201
event=12 state=7 profile=1 disconnect=3 driver_reason=201
```

Nesta execução, após a transição para a UI principal, o monitor registrou
eventos físicos do encoder:

```text
event=ROTATE_CW
event=ROTATE_CCW
event=BUTTON_PRESSED
event=BUTTON_RELEASED
event=BUTTON_CLICK
```

Essa evidência confirma responsividade do encoder e da integração local durante
a tentativa, mas não altera o resultado daquela captura: o AP estava ausente e
não havia DHCP observável. A conexão Station foi validada posteriormente.

### Execução G3-01 solicitada — não validada: AP não observado pelo driver

Em 21/12/2026 foi repetida a validação após confirmação externa de que o AP do
perfil `1` estaria disponível. O firmware atual foi recompilado e gravado pela
porta `/dev/ttyACM0` no ESP32-S3-WROOM-1 N16R8:

- origem: `37319a7d264c92359b66c7053434b43359cc013b`;
- versão local: `37319a7-20261221-092256373`;
- framework: ESP-IDF 5.5.7;
- flash: 16 MB;
- PSRAM: 8 MB;
- captura serial integral:
  [`evidence/G3-01-2026-12-21-0922-serial.log`](evidence/G3-01-2026-12-21-0922-serial.log).

O serviço carregou o perfil `1` e iniciou a tentativa:

```text
event=2 state=4 profile=1 disconnect=0 driver_reason=0
event=12 state=4 profile=1 disconnect=0 driver_reason=0
```

Contudo, o driver não observou o AP durante a janela de monitoramento:

```text
event=5 state=7 profile=1 disconnect=3 driver_reason=201
event=12 state=7 profile=1 disconnect=3 driver_reason=201
```

Assim, os critérios obrigatórios não foram satisfeitos:

- `CONNECTED` (`event=3`): não observado;
- `state=5`: não observado;
- `IP_ACQUIRED` (`event=9`): não observado;
- `ipv4=2`: não observado;
- `ipv4_ready=true`: não observado.

A UI foi inicializada e o log confirmou display, Application Controller,
encoder, LVGL e transição para a tela principal. Nesta execução não houve
eventos de rotação ou botão no período capturado; a responsividade interativa
do encoder permanece evidenciada somente pela execução anterior. O resultado
de conectividade é diagnóstico de AP não observado pelo driver, não uma falha
de código corrigida nesta atividade.

Para aquela captura, não foram avaliados retry, fallback de perfis ou
reconexão; a conexão Station foi validada posteriormente em execução
independente.

### Resultado físico posterior de G3-01

Após a atualização do perfil Wi-Fi 1 e a gravação do firmware integrado com as
alterações do commit `de3ab27`, o operador confirmou a sequência funcional
`CONNECTED` + `IP_ACQUIRED`. A placa:

- leu o perfil persistido após reinicialização;
- associou-se ao AP;
- obteve endereço IPv4 por DHCP;
- exibiu SSID, estado, RSSI e IP na tela de diagnóstico Wi-Fi;
- manteve a tela de diagnóstico do encoder e a navegação por botão + giro;
- foi reiniciada por power cycle e reconectou em ciclos subsequentes.

Foi observada uma falha transitória de autenticação no primeiro power cycle,
seguida de duas reconexões bem-sucedidas. Esse resultado valida o caminho
funcional de persistência, conexão e DHCP, mas não constitui validação de uma
política de retry automático.

### Revisão técnica do commit `de3ab27`

A revisão posterior confirmou:

- o refresh periódico de RSSI é executado pelo worker do `WiFiService`, sem
  task da UI chamar APIs do driver;
- o getter de status copia o snapshot protegido antes de o provider adquirir o
  lock do LVGL;
- a UI pode observar snapshots de momentos diferentes entre Application
  Controller e WiFiService, mas não observa dados parcialmente escritos dentro
  de cada serviço.

Após esta implementação, a validação automatizada e física básica desta
correção foi concluída. Os pontos arquiteturais tratados nesta etapa e as
pendências residuais são:

1. `esp_wifi_stop()` e `esp_wifi_deinit()` foram removidos dos caminhos
   públicos de `stop()`, rollback de `start()` e `deinitialize()`: ownership
   exclusivo do worker implementado; build e self-test automatizado/físico
   aprovados. Timeout, falhas injetadas e ciclos físicos adicionais não foram
   cobertos no ensaio complementar.
2. `WIFI_REASON_ASSOC_FAIL` agora é classificado como
   `ASSOCIATION_FAILED`, separado de `AUTH_FAIL` e dos timeouts de handshake;
    validação física específica desse motivo não foi coberta no ensaio
    complementar.
3. Os parâmetros de retry/backoff agora são usados pelo worker para tentativas
   limitadas por perfil e novas rodadas com backoff interrompível. A
   reconexão após power cycle foi observada em hardware; a matriz controlada de
   perda do AP e falhas forçadas permanece cobertura complementar.

Rollback, timeouts e falhas forçadas continuam explicitamente fora da
validação já executada. Isso não reabre o aceite técnico do incremento Station.

### Matriz de validação desta etapa

| Cenário | Classificação atual | Evidência exigida |
|---|---|---|
| initialize/start | implementado; validado somente em teste automatizado e hardware | build, self-test e lifecycle observado |
| stop | implementado; validado somente em hardware pelo self-test | log do worker, `STOPPED`, sem chamada externa |
| stop idempotente | implementado; validado somente em hardware pelo self-test | segunda chamada `ESP_OK`, sem novo stop |
| restart | implementado; validado somente em hardware pelo self-test | novo ciclo sem evento antigo |
| rollback de start | implementado; ensaio complementar não executado | falha injetada e cleanup confirmado |
| deinitialize | implementado; validado somente em hardware pelo self-test | `DEINITIALIZED` somente após worker terminar |
| destroy | implementado; validado somente em hardware pelo self-test | ausência de task/handles após destroy |
| timeout de stop/deinitialize | implementado; ensaio complementar não executado | handle preservado e nova chamada concluindo |
| retry/backoff/reconexão | implementado; reconexão básica validada em hardware; ensaio controlado complementar | tentativas limitadas, backoff interrompível e recuperação após perda do AP |

Evidência do self-test:
[`evidence/G3-OWNERSHIP-2026-12-21-selftest.log`](evidence/G3-OWNERSHIP-2026-12-21-selftest.log).

As falhas forçadas de rollback, timeout e das APIs de stop/deinitialize não
foram executadas: o firmware atual não possui um seam de fault injection
controlado, e provocar essas falhas por chamadas externas alteraria o
ownership que esta etapa está validando. Elas permanecem sem evidência
automatizada ou física.

## 16. Fora do escopo confirmado

- portal Web;
- provisionamento SoftAP;
- APSTA;
- gerenciamento de redes;
- persistência de SoftAP;
- integração com AudioEngine;
- recuperação de reprodução;
- HTTP/HTTPS, streaming e codecs;
- teste de acesso à Internet;
- alteração do schema de perfis;
- merge automático.

## 17. Incremento de desconexão Station — 21/12/2026

O commit `09e755e` implementa `wifi_service_disconnect()` no worker do
WiFiService. A operação:

- cancela conexão, retry, backoff, deadlines e o marcador de reconexão;
- chama `esp_wifi_disconnect()` somente no worker quando há tentativa ou
  associação Station ativa;
- publica `DISCONNECTED` com motivo `REQUESTED`, link `DOWN` e IPv4 `LOST`;
- não agenda reconexão automática após solicitação explícita;
- adia um `connect()` recebido durante a confirmação da desconexão;
- descarta um evento de desconexão atrasado após timeout controlado da
  confirmação.

O build integrado e os testes host disponíveis foram executados com sucesso.
A validação física específica foi realizada por self-test opcional de hardware,
desabilitado por padrão no firmware de produção. O log confirmou
`WiFiService disconnect self-test: ESP_OK`, com estado `DISCONNECTED`, motivo
`REQUESTED`, link `DOWN` e IPv4 `LOST`. A evidência está em
[`evidence/G3-DISCONNECT-2026-12-21-build.md`](evidence/G3-DISCONNECT-2026-12-21-build.md).

O scan explícito continua fora deste incremento: a conexão Station mantém
`WIFI_ALL_CHANNEL_SCAN`, sem `WIFI_EVENT_SCAN_DONE`. A decisão é manter essa
estratégia até existir necessidade concreta demonstrada por teste ou pela
Issue #29.
