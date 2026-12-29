# Radio Browser Adapter

O componente encapsula o acesso ao diretório Radio Browser sem criar
dependência no `StationStorage`, no AudioEngine ou na UI.

## Escopo

- Descoberta de mirrors por `/json/servers`.
- Failover entre mirrors HTTPS.
- Cliente HTTP GET com bundle de certificados do ESP-IDF.
- Conversão dos campos Radio Browser para `station_t`.
- Busca por nome, país e tag com `offset`/`limit`.
- Resultados temporários em RAM.
- `radio_browser_search_until_request()` e
  `radio_browser_cancel_request()` para cancelamento por identidade.

MP3, HLS e reprodução permanecem fora deste componente.

As consultas são protegidas por um contador de operações ativas. `destroy`
aguarda consultas já iniciadas antes de liberar o objeto; o chamador não deve
iniciar novas chamadas usando o ponteiro depois de começar o `destroy`.
`deinitialize` impede novas consultas, mas não cancela uma requisição HTTP já
em andamento.

## Tempo e cancelamento

- `connection_timeout_ms`: 10 s por padrão, máximo de 60 s; limita conexão e
  leitura de cada tentativa HTTP.
- `operation_timeout_ms`: 30 s por padrão, máximo de 120 s; é um deadline
  global que inclui descoberta, todas as tentativas de mirror, leitura e
  parsing da resposta.
- Ao atingir o deadline, nenhum mirror adicional é tentado e
  `RADIO_BROWSER_ERR_DEADLINE` é retornado.
- `radio_browser_cancel()` solicita cancelamento cooperativo das operações
  ativas e retorna `RADIO_BROWSER_ERR_CANCELLED` quando elas observam o pedido.
  Uma leitura de socket já bloqueada pode concluir primeiro, limitada pelo
  timeout efetivo restante.
- O adaptador do Controller usa o request ID associado à operação. Um
  cancelamento antigo retorna `ESP_ERR_NOT_FOUND` e não incrementa a geração de
  cancelamento da operação mais nova.
- `destroy()` também solicita cancelamento, mas aguarda o contador de
  operações ativas antes de liberar mutexes e memória.

## Conversão

`url_resolved` tem preferência sobre `url`. O `stationuuid` é mantido como
`provider_id`, apenas como metadado externo. O resultado usa
`STATION_SOURCE_RADIO_BROWSER` e `favorite=false`.

Resultados remotos não são persistidos automaticamente. O fluxo esperado é:

```c
radio_browser_select_temporary(manager, &result);
radio_browser_promote_selected(manager, &id);
station_storage_commit_manager_mutation(...);
```

Assim, a seleção continua temporária até a promoção e a persistência continua
transacional.

## Descoberta de mirrors

`radio_browser_discover()` consulta `/json/servers` usando o deadline global da
própria operação, preserva os mirrors embutidos quando falha e mantém failover.
O Application Controller não chama essa operação automaticamente neste Gate;
`search_until` usa os mirrors já conhecidos e o deadline absoluto recebido.

## Offline

A biblioteca local do `StationManager` e o `StationStorage` não dependem de
uma resposta do Radio Browser. Falhas de DNS, TLS, HTTP ou de todos os mirrors
retornam erro somente à operação de busca/descoberta.
