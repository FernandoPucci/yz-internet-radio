# Evidência — desconexão Station e regressão de build

| Campo | Valor |
|---|---|
| Data | 21/12/2026 |
| Commit funcional | `09e755e` |
| Framework | ESP-IDF 5.5.7 |
| Hardware-alvo | ESP32-S3-WROOM-1 N16R8 |
| Projeto | `firmware/` |
| Segredos | Nenhum utilizado ou registrado |

## Procedimento automatizado

1. Ativar `/home/fernando/.espressif/v5.5.7/esp-idf/export.sh`.
2. Executar `idf.py build` em `firmware/`.
3. Executar `components/config_manager/test/run_host_tests.sh`.
4. Verificar `git diff --check`.

## Resultado

- Build integrado concluído com sucesso.
- Compilação do componente `wifi_service` concluída com ESP-IDF 5.5.7.
- Imagem ESP32-S3 gerada em `firmware/build/yz_internet_radio.bin`.
- Tamanho observado: `0x14e6e0`; partição de aplicação: `0x200000`;
  espaço livre aproximado: 35%.
- Testes host do ConfigManager: `config_manager host tests: ok`.
- `git diff --check`: sem erros.

## Cobertura do incremento

O código implementa o processamento assíncrono de `disconnect()` no worker,
cancelamento de retry/backoff, motivo `REQUESTED`, atualização de link/IPv4 e
sequenciamento seguro de `disconnect()` seguido de `connect()`.

A validação física de uma solicitação explícita de `disconnect()` não foi
executada neste registro: o firmware integrado não possui comando de
manutenção para disparar essa API durante o runtime. As evidências físicas
existentes de Station, `CONNECTED`, `IP_ACQUIRED`, UI e encoder permanecem nos
registros G3-01 e G3-OWNERSHIP.
