# StationManager — SDD do Gate 1B

## Escopo

O `StationManager` mantém em RAM o catálogo local de emissoras e a seleção
atual. Nesta versão não há persistência, JSON, HTTP, Radio Browser, áudio ou
UI.

A persistência de favoritas será responsabilidade de um componente posterior,
sem alterar a fronteira pública do StationManager.

## Modelo

O modelo público está definido em:

```text
components/station_manager/include/station_manager/station_model.h
```

Limites atuais:

| Campo | Limite |
|---|---:|
| Nome | 96 bytes |
| URL | 511 bytes |
| Código de país | 2 bytes |
| País | 64 bytes |
| Idioma | 32 bytes |
| Tags | 8 de 32 bytes |
| Codec | 32 bytes |
| Provider ID | 64 bytes |
| Favoritas | 50 registros |

`STATION_DELIVERY_UNKNOWN` e codec vazio são valores válidos quando os
metadados não estão disponíveis. O StationManager não avalia compatibilidade
de codec.

## Catálogo de fábrica

A primeira inicialização carrega a Rádio Boa Nova:

```text
Nome: Rádio Boa Nova
URL: https://8592.brasilstream.com.br/stream?rand=sPYg
Origem: STATION_SOURCE_FACTORY
ID: 0x0000000000000001
```

A URL é preservada integralmente.

Uma chamada posterior a `station_manager_initialize()` retorna
`ESP_ERR_INVALID_STATE` e não altera o catálogo, a seleção ou o contador de
IDs.

## IDs

IDs de fábrica ocupam a faixa inferior. IDs dinâmicos possuem o bit mais
significativo definido:

```text
Factory: 0x0000000000000001 ... 0x7FFFFFFFFFFFFFFF
Dynamic: 0x8000000000000001 ... 0xFFFFFFFFFFFFFFFF
```

O contador dinâmico é monotônico e protegido pelo mutex. IDs removidos não
são reutilizados durante a vida do manager. Seleções temporárias recebem um
ID reservado pelo mesmo contador; a promoção para favorita preserva esse ID.

## APIs e semântica

- `station_manager_add()` cria uma favorita e recebe um ID dinâmico.
- `station_manager_update()` atualiza metadados, preservando ID e origem.
- `station_manager_remove()` remove definitivamente do catálogo.
- `station_manager_set_favorite(id, false)` desfavorita; se a estação estiver
  selecionada, ela continua disponível como seleção temporária.
- `station_manager_set_favorite(id, true)` promove uma seleção temporária e
  preserva seu ID.
- `station_manager_select()` seleciona uma favorita.
- `station_manager_select_temporary()` seleciona uma emissora sem adicioná-la
  ao catálogo.
- `station_manager_clear_selection()` remove a seleção atual.

Somente cópias de estruturas são trocadas pela API. Ponteiros internos não são
expostos.

O contrato de snapshot storage-agnostic contém somente as favoritas, a
quantidade e o `next_dynamic_sequence`. Ele não contém seleção, seleção
temporária ou estado de reprodução. A substituição de snapshot valida todo o
conteúdo antes de trocar o catálogo sob o mutex.

## Validação de URL

A validação é sintática e aceita somente `http://` e `https://`, sem distinção
entre maiúsculas e minúsculas.

São verificados:

- autoridade e hostname não vazios;
- portas numéricas quando presentes;
- IPv6 entre colchetes;
- ausência de espaços, controles e DEL;
- UTF-8 válido;
- terminação NUL;
- limite de 511 bytes.

Username/password são aceitos quando o hostname permanece válido.

Não são verificadas conectividade, DNS, TLS, redirects, disponibilidade ou
codec. A URL não é normalizada nem modificada.

## Duplicidade

Uma estação é duplicata quando:

1. a URL integral é igual; ou
2. `source` e `provider_id` não vazio são iguais.

Não há comparação por nome, similaridade, país ou tags. A seleção temporária
também participa da verificação de duplicidade durante `add()`.

## Erros específicos

| Erro | Significado |
|---|---|
| `STATION_MANAGER_ERR_FAVORITE_LIMIT` | Limite de 50 atingido |
| `STATION_MANAGER_ERR_DUPLICATE` | Registro duplicado |
| `STATION_MANAGER_ERR_INVALID_ID` | ID ausente ou inválido |
| `STATION_MANAGER_ERR_INVALID_STATION` | Modelo ou URL inválidos |
| `STATION_MANAGER_ERR_SOURCE_IMMUTABLE` | Origem diferente durante update |

## Thread safety

Todas as operações públicas, exceto a destruição, são serializadas pelo mutex
interno. A destruição exige que o chamador garanta que não existem operações
concorrentes em andamento.

Os testes host cobrem:

- inclusão concorrente da mesma URL;
- inclusão concorrente de URLs distintas;
- seleção temporária concorrente;
- geração concorrente de IDs;
- disputa pelo limite de 50 favoritas.

## Memória medida

No toolchain host:

```text
sizeof(station_t) = 1.608 bytes
sizeof(station_manager_t) = 82.080 bytes
```

No target ESP32-S3, o manager usa um `SemaphoreHandle_t` em vez do mutex
`pthread_mutex_t` usado nos testes:

```text
sizeof(station_t) = 1.608 bytes
sizeof(station_manager_t) = 82.048 bytes
```

Estimativas do catálogo:

| Estrutura | Memória |
|---|---:|
| 50 estações | 80.400 B |
| Seleção temporária | 1.608 B |
| Cópia adicional de 50 estações | 80.400 B |

O handle do semáforo ocupa um ponteiro no manager. O objeto interno alocado
por `xSemaphoreCreateMutex()` pertence ao FreeRTOS e não é contabilizado por
`sizeof(station_manager_t)`; seu tamanho é dependente da configuração do
kernel. No toolchain/configuração atual, `sizeof(StaticSemaphore_t)` é 84
bytes. Esse valor representa o objeto FreeRTOS; metadados e alinhamento do
allocator não estão incluídos.

## Fora do Gate 1B

Não fazem parte desta implementação:

- FATFS ou wear leveling;
- JSON/cJSON no StationManager;
- CRC;
- Radio Browser;
- HTTP/HTTPS;
- AudioEngine;
- Application Controller;
- LVGL;
- alteração de partições ou sdkconfig.
