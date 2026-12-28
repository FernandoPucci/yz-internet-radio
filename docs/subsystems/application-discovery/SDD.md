# Application Discovery — Gates 4B-1 a 4B-4

## Fronteira

O fluxo permanece:

```text
UI -> Application Controller -> Discovery Backend -> RadioBrowser
```

O Controller não conhece HTTP, JSON ou `station_t` do RadioBrowser. O
componente RadioBrowser não conhece UI, StationStorage ou Controller. O
backend concreto é composto em `firmware/main/app_main.c`.

`application_discovery_page_t` é opaco. O backend aloca e libera a página.
Resultados remotos continuam temporários em RAM até uma ação explícita de
favoritar. A UI recebe somente cópias de views e tokens por valor.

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
`result_index`; o Controller copia para `application_station_view_t` ou para
`station_t`, através de callbacks distintos. O segundo callback nunca expõe
ponteiros pertencentes à página.

Seleção remota:

1. o Controller valida o token;
2. copia o `station_t` enquanto a página está protegida;
3. rejeita entrega HLS;
4. registra a estação como seleção temporária no StationManager;
5. solicita playback pelo fluxo de áudio existente.

A seleção não chama StationStorage e não altera a sessão de áudio quando o
token é inválido, expirado ou incompatível.

O playback remoto é enfileirado de forma assíncrona depois da seleção. O
Controller não chama o AudioEngine recursivamente enquanto processa o evento
de descoberta.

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
pendente, token, ownership, stop com timeout e segunda tentativa. O teste
`test_application_catalog.c` cobre cópia de modelo, seleção remota,
favoritamento, duplicidade, desfavoritamento com retry e `STOP_FAILED`.
Os testes não dependem da Internet pública. Os testes do RadioBrowser
exercitam parsing, cancelamento cooperativo e deadline global com HTTP
bloqueado por seam host.

## Favoritos e persistência

Favoritar e desfavoritar são comandos do Application Controller. A UI não
acessa StationManager ou StationStorage. A composição fornece ao Controller
um callback transacional que usa `station_storage_commit_manager_mutation()`.

Ao desfavoritar uma estação em reprodução, o Controller solicita stop pelo
command sink e aguarda os eventos de playback. Uma falha permite exatamente
uma nova solicitação. Após a segunda falha, o estado retorna
`APPLICATION_CATALOG_ERR_STOP_FAILED` e a favorita permanece no catálogo.

## Interface local

A UI mantém um provider e um command sink neutros em relação ao domínio. Uma
tela de resultados recebe uma página de até 20 emissoras e apresenta janelas
locais de quatro itens; navegar entre essas janelas não repete a requisição
HTTP. A
tela usa a resolução efetiva de `320 × 240`, navegação pelo encoder, filtros
rápidos (todas, Brasil, rock e favoritas), paginação bidirecional, menu de
confirmação para reproduzir/favoritar e biblioteca de favoritas. As cores de
compatibilidade verde, laranja e vermelho continuam visíveis por resultado. A
tela não retém páginas ou ponteiros do Adapter. A digitação livre por
caractere foi evitada: ela é impraticável com um único encoder. A descoberta
não usa o gesto de pressionar e girar, reservado ao controle global de telas;
rotação simples e clique são suficientes.

## Limitações de validação física

A busca HTTPS, a navegação no encoder, a seleção, a persistência após reboot e
o comportamento durante reprodução ainda precisam de validação no ESP32-S3.
Esta implementação não altera os buffers, limiar, DMA ou configuração TLS do
pipeline de áudio.
