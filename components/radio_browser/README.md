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

MP3, HLS e reprodução permanecem fora deste componente.

As consultas são protegidas por um contador de operações ativas. `destroy`
aguarda consultas já iniciadas antes de liberar o objeto; o chamador não deve
iniciar novas chamadas usando o ponteiro depois de começar o `destroy`.
`deinitialize` impede novas consultas, mas não cancela uma requisição HTTP já
em andamento.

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

## Offline

A biblioteca local do `StationManager` e o `StationStorage` não dependem de
uma resposta do Radio Browser. Falhas de DNS, TLS, HTTP ou de todos os mirrors
retornam erro somente à operação de busca/descoberta.
