# SDD — TimeService

## 1. Identificação

| Campo | Valor |
|---|---|
| Subsistema | Horário do sistema e sincronização SNTP |
| Componente | `components/time_service` |
| MCU | ESP32-S3-WROOM-1 N16R8 |
| Framework | ESP-IDF 5.5.7 |
| Estado | Implementado; validação física pendente |

O `TimeService` é o proprietário do horário civil utilizado pelo firmware.
Ele centraliza timezone, SNTP, detecção de sincronização e snapshots
consumidos pela UI.

## 2. Responsabilidades e fronteiras

O serviço:

- configura `TZ` e `tzset()`;
- resolve identificadores lógicos de timezone para regras POSIX;
- configura servidores SNTP nativos do ESP-IDF;
- inicializa o módulo SNTP no máximo uma vez por ciclo de vida;
- inicia ou reinicia o polling após obtenção de IPv4;
- mantém estado, validade e geração do horário;
- expõe snapshots thread-safe;
- aceita eventos de conectividade sem bloquear o callback do Wi-Fi.

O serviço não conhece emissoras, áudio ou LVGL, não persiste horário, não usa
RTC externo e não escolhe timezone com base na estação.

```text
WiFiService -- evento não bloqueante --> TimeService -- snapshot --> UI
```

## 3. API pública

### Lifecycle

```c
time_service_config_default()
time_service_create()
time_service_initialize()
time_service_start()
time_service_stop()
time_service_deinitialize()
time_service_destroy()
```

`initialize()` configura o timezone, sem esperar rede. `start()` cria a tarefa
do serviço; `stop()` encerra essa tarefa cooperativamente.

### Estado e snapshots

```c
time_service_get_status()
time_service_get_clock_snapshot()
```

O status informa estado, IPv4, lifecycle SNTP, validade, geração, último erro,
última sincronização e timezone lógico. O snapshot informa texto `HH:MM` ou
`--:--`, `struct tm` local, timestamp, geração e o prazo monotônico para a
próxima virada de minuto.

Na tela normal, a UI apresenta o texto compacto `HH:MM`. A tela de standby
aplica somente uma formatação visual própria, `HH : MM`, sem alterar o snapshot
ou duplicar a fonte civil. Data, mês e ano são derivados exclusivamente de
`struct tm`; quando `valid == false`, a UI apresenta estado explícito de espera
por SNTP. Os dois-pontos dos relógios são alternados visualmente pela UI a cada
500 ms, sem alterar o snapshot do TimeService.

### Rede

```c
time_service_notify_network_event()
```

A função publica uma mensagem sem espera. Somente a tarefa do `TimeService`
executa `esp_netif_sntp_init()`, `esp_netif_sntp_start()` e
`esp_netif_sntp_deinit()`.

### Timezone

```c
time_service_set_timezone()
time_service_get_timezone()
```

Identificadores suportados atualmente:

| Identificador | Regra POSIX | Observação |
|---|---|---|
| `America/Sao_Paulo` | `BRT3` | UTC−3 fixo |
| `UTC` | `UTC0` | Disponível para diagnóstico |

A tabela é centralizada no serviço. Adicionar outros fusos no futuro não exige
alterar `WiFiService` ou o contrato da UI.

## 4. Estados e transições

```text
NOT_INITIALIZED -> WAITING_SYNC
WAITING_SYNC -> SYNCED
WAITING_SYNC -> SYNC_ERROR
SYNC_ERROR -> WAITING_SYNC
SYNCED -> SYNCED
```

`WAITING_SYNC` representa serviço pronto aguardando IPv4 ou resposta NTP.
`SYNC_ERROR` representa falha operacional sem horário válido. Uma perda de
Wi-Fi não invalida `SYNCED`; o relógio do sistema continua avançando.

Após reboot sem rede, o serviço permanece em `WAITING_SYNC` e a UI exibe
`--:--`.

## 5. SNTP e servidores

O firmware configura:

```text
CONFIG_LWIP_SNTP_MAX_SERVERS=4
```

Servidores, em ordem:

```text
a.ntp.br
b.ntp.br
c.ntp.br
pool.ntp.org
```

A capacidade é definida em `firmware/sdkconfig.defaults` e a lista fica
centralizada em `time_service_config_default()`.

No ESP-IDF 5.5.7, o lwIP SNTP mantém a lista configurada. Com múltiplos
servidores, timeout de recepção ou Kiss-of-Death levam à tentativa do próximo
servidor válido; se não houver outro, o lwIP repete a tentativa. Após resposta
válida, o polling periódico é reagendado. O `TimeService` não implementa
redundância própria.

O intervalo inicial é uma hora, respeitando o mínimo de quinze segundos do
SNTP. A sincronização usa atualização imediata, não smooth sync.

## 6. Lifecycle SNTP

Primeiro IPv4:

```text
IPV4_ACQUIRED
  -> esp_netif_sntp_init(start=false)
  -> esp_sntp_set_sync_interval()
  -> esp_netif_sntp_start()
```

Reconexão:

```text
IPV4_ACQUIRED / IP_CHANGED -> esp_netif_sntp_start()
```

`esp_netif_sntp_init()` não é repetido enquanto o serviço permanecer
inicializado. `esp_netif_sntp_deinit()` ocorre somente na desinicialização.

Perda de IPv4 não destrói o módulo SNTP nem apaga horário válido.

## 7. Timezone e concorrência

O ESP-IDF 5.5.7 documenta a configuração por `TZ` e `tzset()`. O suporte
direto a nomes IANA não é presumido; por isso, `America/Sao_Paulo` é uma
identificação lógica mapeada internamente para `BRT3`.

`BRT3` significa UTC−3 fixo e não representa regras históricas de horário de
verão. Essa limitação é suficiente para o horário civil atual de São Paulo,
mas permanece documentada.

O mutex do serviço protege alteração de `TZ`, `tzset()`, conversões
`localtime_r()`, status, snapshots e gerações. Alterar timezone incrementa a
geração e força nova leitura visual.

## 8. Integração com WiFiService

O callback `wifi_event_sink()` em `firmware/main/app_main.c` encaminha:

- eventos com `status.ipv4_ready == true` como `IPV4_ACQUIRED`;
- perda de IPv4/desconexão como `IPV4_LOST`.

O callback não chama SNTP, não chama LVGL e não bloqueia. A operação é
consumida pela tarefa do `TimeService`.

O WiFiService continua proprietário de `esp_wifi`, `esp_netif`, handlers,
conexão, reconexão e estados de associação/IPv4.

## 9. Integração com LVGL

O header apresenta:

```text
[HH:MM]          YZ INTERNET RÁDIO
```

- relógio em `x=0`, totalmente à esquerda;
- título centralizado;
- relógio branco `#FFFFFF`;
- título ciano;
- nenhum indicador Wi-Fi no header;
- painel diagnóstico inferior inalterado.

Antes da sincronização, o texto é `--:--`.

A tarefa diagnóstica consulta uma geração/validade leve a cada ciclo e obtém o
snapshot completo somente na inicialização, na virada do minuto, quando a
geração muda ou durante o standby. A consulta leve não chama SNTP/NTP nem
substitui o texto do relógio por placeholders. Horas e minutos são labels
independentes e só recebem `lv_label_set_text()` quando mudam; o `:` é um
widget separado, ocultado/mostrado a cada 500 ms. Toda operação LVGL ocorre sob
`lvgl_port_lock()`.

O próximo minuto é calculado a partir do horário civil do sistema, mas a espera
usa tempo monotônico. Não há contador incremental nem atualização visual por
segundo dos dígitos; somente o separador visual alterna a cada 500 ms.

## 10. Configuração e falhas

`CONFIG_LWIP_SNTP_MAX_SERVERS=4` é somente uma capacidade de firmware. Não é
uma configuração destinada ao usuário final e deve ser definida no build uma
única vez para reservar espaço para até quatro servidores.

Os valores efetivos de timezone e servidores NTP devem ser tratados como
configuração de runtime: persistidos pelo `ConfigManager` e editáveis pelo
WebAdmin quando esse componente estiver disponível. A alteração deverá ser
encaminhada ao `TimeService`, que reaplicará a configuração sem `menuconfig`
nem novo flash. O WebAdmin ainda é um componente futuro nesta etapa; portanto,
a página de configuração não faz parte desta implementação.

Arquivos principais:

- `components/time_service/include/time_service/time_service.h`;
- `components/time_service/src/time_service.c`;
- `firmware/sdkconfig.defaults`;
- `firmware/main/app_main.c`.

Não foram adicionadas dependências externas.

Limitações:

- sem IPv4, o SNTP não inicia;
- após reboot sem rede, não há garantia de horário civil correto;
- após perda de rede, a precisão depende do relógio do sistema;
- `BRT3` não é uma base IANA completa;
- disponibilidade NTP depende de DNS e conectividade.

O callback SNTP apenas enfileira um registro pequeno; não executa LVGL,
logging pesado ou operações bloqueantes.

## 11. Testes e evidências

### Executados

| Teste | Resultado |
|---|---|
| Compilação ESP-IDF 5.5.7 / ESP32-S3 | Alvos `__idf_time_service`, `__idf_ui` e `__idf_main` compilados |
| Integração do `time_service` | Compilada em configuração normal e diagnóstica |
| Configuração com quatro servidores | Alvos compilados com `CONFIG_LWIP_SNTP_MAX_SERVERS=4` |
| `git diff --check` | Executado sem erros |

O link final de uma tentativa foi interrompido por falta de espaço em `/tmp`;
não é registrado como build final aprovado.

### Pendentes de validação física

- primeira sincronização NTP;
- timezone de São Paulo;
- `--:--` antes da sincronização;
- virada de minuto;
- correção SNTP;
- perda e reconexão Wi-Fi;
- posição no display 320×240;
- regressão de áudio, encoder e LVGL.

## 12. Referências

- [SDD geral da arquitetura](../../architecture/SDD.md)
- [SDD do WiFiService](../wifi/SDD.md)
- [SDD do display](../display/SDD.md)
- [README principal](../../README.md)
- [Diagrama de componentes](../../architecture/diagrams/software-components.mmd)
- [Diagrama de inicialização](../../architecture/diagrams/startup-flow.mmd)
