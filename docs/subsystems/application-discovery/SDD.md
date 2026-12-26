# Application Discovery — Gate 4B-1

## Fronteira

O fluxo permanece:

```text
UI -> Application Controller -> Discovery Backend -> RadioBrowser
```

O Controller não conhece HTTP, JSON ou `station_t` do RadioBrowser. O
componente RadioBrowser não conhece UI, StationStorage ou Controller. O
backend concreto é composto em `firmware/main/app_main.c`.

`application_discovery_page_t` é opaco. O backend aloca e libera a página; os
resultados não são persistidos neste Gate.

## Identidade e concorrência

Cada solicitação recebe um `discovery_request_id`. Existe no máximo:

- uma pesquisa ativa;
- uma pesquisa pendente.

Enquanto a ativa termina, a pendente usa política **latest-request-wins**:
uma solicitação nova substitui a pendente anterior. A ativa recebe
cancelamento cooperativo, mas só é substituída depois que seu backend retorna.
Um cancelamento valida o request ID e não pode afetar uma operação posterior.

`page_generation` é incrementado ao invalidar/substituir uma página. A consulta
de um resultado valida `discovery_request_id`, `page_generation` e
`result_index`; o Controller copia para `application_station_view_t`.

## Completion, mailbox e ownership

O Worker publica uma completion na fila de tamanho um. Se a fila estiver cheia,
usa uma mailbox de uma completion; se ambas estiverem ocupadas, libera a página
e registra o terminal como `ESP_ERR_TIMEOUT`. A mailbox tem um indicador
explícito de validade, portanto uma completion com erro `ESP_OK` não é
confundida com mailbox vazia.

Ownership:

1. o backend cria a página;
2. o Worker é proprietário até publicar a completion;
3. fila/mailbox transferem ownership ao Controller;
4. o Controller instala a página ou libera uma completion obsoleta;
5. ao substituir ou parar, a página instalada é liberada.

Toda liberação ocorre exatamente uma vez. A liberação da página instalada é
feita fora de `discovery_mutex`.

## Lifecycle

`discovery_stopped` é a barreira de término do Worker. O Worker não limpa
`discovery_task_started` nem o handle antes de sinalizar essa barreira; não
acessa mais o Controller depois do sinal. `stop()` é idempotente, impede novas
solicitações, cancela a ativa e só libera páginas depois de consumir a
barreira. Em timeout, nenhum recurso é liberado e uma nova chamada pode
repetir a espera. `destroy()` só libera o Controller após `stop()` retornar
`ESP_OK`.

`discovery_mutex` protege estado, fila lógica, página e mailbox. Chamadas
`backend.cancel()` são feitas fora dele. A ordem de lifecycle é:

```text
application_controller_stop/destroy
    -> Discovery Worker
    -> Application task
    -> páginas/completions
    -> RadioBrowser destroy
```

## Deadline e mirrors

O Worker cria um deadline absoluto e o passa ao backend. O backend firmware
usa `radio_browser_search_until_request()`, que associa o request ID ao
RadioBrowser. HTTP/TLS, leitura, parsing e failover compartilham o mesmo
deadline; não há reinício de timeout por mirror.

Neste Gate o Controller não executa descoberta automática de novos mirrors. O
RadioBrowser inicia com mirrors embutidos e mantém `radio_browser_discover()`
como operação explícita para o chamador que optar por atualizar a lista.
Search mantém o failover existente entre os mirrors conhecidos.

## Testes

`components/application/test/test_application_discovery.c` usa backend fake
controlável para validar latest-request-wins A/B/C, cancelamento de ativa e
pendente, token, ownership, stop com timeout e segunda tentativa. Os testes
não dependem da Internet pública. Os testes do RadioBrowser exercitam parsing,
cancelamento cooperativo e deadline global com HTTP bloqueado por seam host.

## Limitações

Não há UI de descoberta, seleção/reprodução de resultados remotos, favoritos
ou persistência adicional neste Gate.
