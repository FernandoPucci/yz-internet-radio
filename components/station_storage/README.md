# StationStorage

O StationStorage persiste snapshots de favoritas do StationManager em uma
partição FATFS dedicada com wear leveling.

## Limites

- Schema JSON v1.
- 50 favoritas.
- Documento máximo de 192 KiB.
- Snapshots `STA_A.JSN` e `STA_B.JSN`.
- Arquivos temporários `STA_A.NEW` e `STA_B.NEW`.
- CRC32 IEEE sobre representação canônica sem `crc32`.

O componente não conhece Radio Browser, LVGL, AudioEngine ou StreamTransport.

## Lifecycle

```c
station_storage_create()
station_storage_initialize()
station_storage_load()
station_storage_save()
station_storage_deinitialize()
station_storage_destroy()
```

O filesystem é montado na partição `stations`. Uma partição completamente
apagada pode ser formatada automaticamente. Falhas de montagem em partições
não vazias não causam formatação destrutiva.

## Recuperação

O snapshot válido de maior `generation` é utilizado. Arquivos `.NEW` são
ignorados durante a carga. Snapshots corrompidos ou de schema desconhecido não
são removidos automaticamente.

Um snapshot vazio é válido. A Rádio Boa Nova só é persistida quando não há
snapshot final na primeira inicialização; defaults não são mesclados em
snapshots posteriores.

## Integração

O StationManager expõe um snapshot independente do mecanismo de armazenamento.
O StationStorage recebe e devolve esse snapshot, mas não acessa o estado interno
do manager.

As operações de mutação persistível devem ser serializadas pelo coordenador
que combina a mutação do StationManager com `station_storage_save()`. O
StationStorage só confirma sucesso depois de read-back e validação do slot
final.

Para esse fluxo, `station_storage_commit_manager_mutation()` serializa as
operações, preserva o high-water mark de IDs durante rollback e retorna
sucesso somente após a persistência validada.
