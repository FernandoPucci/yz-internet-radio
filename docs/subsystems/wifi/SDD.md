# SDD — WiFiService

## 1. Identificação

| Campo | Valor |
|---|---|
| Subsistema | Conectividade Wi-Fi |
| Componente | `components/wifi_service` |
| MCU | ESP32-S3-WROOM-1 N16R8 |
| Framework | ESP-IDF 5.5.7 |
| Estado | Contratos públicos definidos; implementação funcional pendente |
| Validação física | Pendente |

Este documento materializa o contrato aprovado para o WiFiService. A criação
deste componente nesta etapa não implementa o driver, conexão, reconexão ou
SoftAP.

## 2. Escopo

### Incluído no contrato

- lifecycle do serviço e do driver;
- abstração de Station e SoftAP;
- estados de associação, IPv4 e interface;
- diagnóstico sem credenciais;
- filas de comandos e eventos internos;
- callback/event sink desacoplado;
- leitura de perfis através do ConfigManager;
- regras para futuras reconexões e provisionamento.

### Fora desta etapa

- inicialização funcional de `esp_wifi`;
- conexão ou desconexão;
- reconexão automática;
- scan real;
- SoftAP funcional;
- integração com Application Controller;
- portal Web da Issue #29;
- alteração do schema do ConfigManager;
- integração funcional com AudioEngine.

## 3. Fronteiras arquiteturais

O WiFiService é proprietário do lifecycle de:

- `esp_wifi`;
- interfaces `esp_netif` Station e SoftAP;
- handlers registrados no event loop;
- tarefa, filas e estado interno de conectividade.

O serviço não acessa NVS diretamente e não depende do Application Controller.
A integração futura ocorrerá por um event sink fornecido pela composição da
aplicação.

O event sink recebe eventos por valor. O WiFiService não transfere ownership
de memória interna e não mantém o contexto fornecido pelo consumidor.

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

## 7. Eventos e event sink

Os eventos incluem inicialização, início de conexão, associação, falha de
autenticação, AP indisponível, desconexão, reconexão, aquisição/alteração/
perda de IP, alteração de estado e lifecycle SoftAP.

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
- não deve executar operações de lifecycle no mesmo serviço;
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

- handlers não bloqueiam;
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
- `deinitialize()` após timeout retorna `ESP_ERR_INVALID_STATE` e não libera
  recursos;
- `destroy()` após timeout retorna `ESP_ERR_TIMEOUT`, mantém o handle válido e
  deve ser repetido depois que `stop()` concluir;
- `destroy()` só libera o handle depois de `stop()` e `deinitialize()` bem
  sucedidos;
- nenhum recurso é destruído enquanto a tarefa proprietária estiver viva.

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

## 12. Segurança e observabilidade

- senhas não são registradas;
- senhas não aparecem em status ou eventos;
- SSIDs podem ser exibidos como dados de diagnóstico;
- credenciais não são persistidas pelo WiFiService;
- erros e motivos do driver podem ser registrados sem conteúdo secreto;
- operações de logging não devem bloquear o caminho crítico de áudio.

## 13. Testes pendentes

Ainda não são possíveis nesta etapa:

- conexão Station;
- falha de autenticação;
- AP indisponível;
- reconexão;
- SoftAP;
- validação física;
- recuperação durante reprodução.

O build desta etapa valida somente a integração do componente contratual e a
consistência de dependências e documentação.
