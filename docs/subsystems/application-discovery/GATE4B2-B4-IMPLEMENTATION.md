# Gates 4B-2 a 4B-4 — Implementação

## Estado

Implementação integrada concluída em working tree, sem commit, push, merge,
flash ou fechamento da Issue #12.

Baseline preservado:

- ESP-IDF 5.5.7.
- Branch `feature/issue-12-radio-browser-adapter`.
- Commit base `a851f93`.
- PCM external buffer de 512 KiB.
- PCM start threshold de 256 KiB.
- DMA I²S normal de `4 × 256 frames`.
- `firmware/build-diagnostic/` permanece não rastreado.

## Gate 4B-2

- Adicionado callback de cópia de `station_t` completo para páginas de
  descoberta.
- Adicionada seleção por token no Application Controller.
- Validação de request ID, geração de página e índice.
- Seleção remota permanece temporária.
- Entrega HLS é rejeitada antes de solicitar playback.
- Playback remoto é enfileirado após a seleção, sem chamada síncrona
  recursiva ao AudioEngine.
- O fluxo existente de request/audio/session identity foi preservado.

## Gate 4B-3

- Adicionados comandos de favoritar e desfavoritar.
- Persistência é fornecida por callback transacional da composição.
- Duplicidade e limite do StationManager permanecem autoritativos.
- Desfavoritamento em reprodução executa stop coordenado.
- O stop possui no máximo uma segunda tentativa.
- Segunda falha retorna `APPLICATION_CATALOG_ERR_STOP_FAILED`.
- Falhas de persistência não deixam catálogo parcialmente alterado.

## Gate 4B-4

- Adicionada tela de descoberta sobre a UI LVGL existente.
- Filtros rápidos por todas as emissoras, Brasil, rock e favoritas.
- Exibição de nome, país, tags e compatibilidade.
- Paginação bidirecional e biblioteca de favoritas.
- Página HTTP de até 20 resultados com janelas locais de quatro itens.
- Ações de reproduzir, favoritar e desfavoritar.
- Menu explícito de confirmação antes de reproduzir ou alterar favoritos.
- Seleção visual com destaque de linha.
- Estados de loading, erro, vazio e operação de favoritos.
- Provider/sink da UI não dependem de HTTP, JSON, RadioBrowser ou Storage.

## Validação executada

- Host Controller.
- Host Discovery.
- Host Catalog.
- Contrato de request identity.
- Build completo ESP-IDF 5.5.7 para ESP32-S3.

## Pendência física

Ainda não foi feito flash, por autorização explícita. Permanecem pendentes os
ensaios físicos de encoder, busca HTTPS real, reprodução remota, persistência
após reboot e monitoramento de heap/PSRAM durante áudio.
