# Evidência — desconexão Station e regressão de build

| Campo | Valor |
|---|---|
| Data | 21/12/2026 |
| Commit da implementação | `09e755e` |
| Commit do self-test opcional | `b995519` |
| Framework | ESP-IDF 5.5.7 |
| Hardware-alvo | ESP32-S3-WROOM-1 N16R8 |
| Projeto | `firmware/` |
| Segredos | Nenhum utilizado ou registrado |

## Procedimento automatizado

1. Ativar `/home/fernando/.espressif/v5.5.7/esp-idf/export.sh`.
2. Executar `idf.py build` em `firmware/`.
3. Executar `components/config_manager/test/run_host_tests.sh`.
4. Verificar `git diff --check`.
5. Para a validação física explícita, habilitar temporariamente
   `CONFIG_WIFI_SERVICE_RUN_DISCONNECT_SELF_TEST`, executar `idf.py build`,
   gravar com `idf.py -p /dev/ttyACM0 flash` e monitorar o boot.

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

Como o firmware integrado não possui comando de manutenção para disparar essa
API durante o runtime, foi incluído um self-test opcional de hardware,
desabilitado por padrão. Ele cria um serviço isolado, solicita conexão,
solicita `disconnect()` e verifica `DISCONNECTED`, `REQUESTED`, link `DOWN` e
IPv4 `LOST`, antes de destruir o serviço. Não expõe credenciais.

Na execução física temporária com o self-test habilitado, o resultado foi
aprovado:

```text
I (4500) wifi_service: event=6 state=8 profile=1 disconnect=1 driver_reason=8 link=0 ipv4=3 ipv4_ready=false error=ESP_OK
I (4570) yz_firmware: WiFiService disconnect self-test: ESP_OK
```

O self-test foi então desabilitado novamente antes da gravação final do
firmware de produção.

## Regressão física de boot integrado

O firmware de produção do commit `b995519` foi gravado em `/dev/ttyACM0` com
`idf.py flash`, sem apagar a partição `config`, e monitorado por 16 segundos.
Hardware: ESP32-S3-WROOM-1 N16R8. O boot confirmou ESP-IDF 5.5.7,
inicialização do WiFiService, seleção do perfil `1`, associação ao AP,
aquisição de IPv4 e inicialização da UI:

```text
I (1160) app_init: ESP-IDF:          v5.5.7
I (1490) wifi_service: event=2 state=4 profile=1 disconnect=0
I (4060) wifi_service: event=3 state=5 profile=1 disconnect=0
I (5110) wifi_service: event=9 state=5 profile=1 disconnect=0 ipv4_ready=true
I (7070) yz_firmware: main UI readiness confirmed
```

Essa execução valida a regressão do boot integrado, Station, IPv4 e UI com o
self-test desabilitado. A chamada explícita `wifi_service_disconnect()` foi
validada separadamente pelo self-test físico acima.

## Referências e rastreabilidade

- [Issue #3 — WiFiService](https://github.com/FernandoPucci/yz-internet-radio/issues/3).
- [SDD do WiFiService](../SDD.md).
- [Plano do Gate 3](../GATE_3_PLAN.md).
- [Inventário central de Hardware Tests](../../../hardware-tests/README.md).
