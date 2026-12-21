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

## Regressão física de boot integrado

O firmware do commit `681247c` foi gravado em `/dev/ttyACM0` com `idf.py
flash`, sem apagar a partição `config`, e monitorado por 20 segundos.
Hardware: ESP32-S3-WROOM-1 N16R8. O boot confirmou ESP-IDF 5.5.7,
inicialização do WiFiService, seleção do perfil `1`, associação ao AP,
aquisição de IPv4 e inicialização da UI:

```text
I (1160) app_init: ESP-IDF:          v5.5.7
I (1490) wifi_service: event=2 state=4 profile=1 disconnect=0
I (4040) wifi_service: event=3 state=5 profile=1 disconnect=0
I (5080) wifi_service: event=9 state=5 profile=1 disconnect=0 ipv4_ready=true
I (7070) yz_firmware: main UI readiness confirmed
```

Essa execução valida a regressão do boot integrado, Station, IPv4 e UI, mas
não constitui validação da chamada explícita `wifi_service_disconnect()`.
