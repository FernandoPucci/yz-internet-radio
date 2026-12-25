# ESP32-S3 Wi-Fi profile 1 maintenance

[← Inventário central de Hardware Tests](../README.md)

Este é um firmware temporário para atualizar o perfil Wi-Fi `1` na partição
NVS `config`. Se a configuração estiver vazia, ele cria o perfil `1`; se
outros perfis existirem sem o ID `1`, encerra sem alterá-los. Ele não
inicializa WiFiService, display, encoder, Application Controller ou qualquer
operação de conexão.

O projeto usa somente o componente `config_manager` e a tabela de partições
idêntica à produção. Não há SSID ou senha no código-fonte.

## Procedimento

Execute a partir deste diretório com ESP-IDF 5.5.7:

```bash
source /home/fernando/.espressif/v5.5.7/esp-idf/export.sh
idf.py set-target esp32s3
idf.py build
```

Antes de qualquer gravação, confira:

```bash
cmp --silent partitions.csv ../../firmware/partitions.csv
echo $?
grep '^config,' partitions.csv
grep '^factory,' partitions.csv
grep -E 'CONFIG_IDF_TARGET=|CONFIG_ESPTOOLPY_FLASHSIZE' sdkconfig.defaults
```

O resultado esperado para a partição `config` é:

```text
config,     data, nvs,     ,      0x10000,
```

O firmware temporário deve ser gravado somente com `flash`, nunca com
`erase-flash`, `erase-region` ou qualquer comando de apagamento:

```bash
idf.py -p <PORTA_UART0> flash monitor
```

### Console interativo

Esta configuração usa o USB Serial/JTAG nativo como console primário
bidirecional. Portanto, a mesma porta USB original (`/dev/ttyACM0`) é usada
para logs e para entrada via `getchar()`. Não é necessário um conversor
CP2105 externo.

```bash
idf.py -p /dev/ttyACM0 monitor
```

O monitor solicitará o SSID e a senha. A senha não é ecoada pelo firmware e
não é impressa nos logs. Desabilite o eco local do terminal e não salve a
sessão serial que contenha a entrada local.

Se a NVS `config` estiver corrompida (por exemplo, após gravar um teste com
uma tabela de partições incorreta), o utilitário exibirá o erro e pedirá
`RESET`. Digite exatamente `RESET` somente se aceitar apagar exclusivamente a
partição `config` em `0x10000`; nenhuma outra partição será apagada. Em seguida,
o programa solicitará o SSID e a senha para recriar o perfil `1`.

O programa:

1. inicializa o ConfigManager ou recupera, mediante confirmação, uma NVS
   `config` corrompida;
2. verifica o perfil `1` ou confirma que a configuração está vazia;
3. lê SSID e senha pela serial;
4. chama `config_manager_update_wifi_profile(1, ...)` ou
   `config_manager_add_wifi_profile(...)` quando a configuração está vazia;
5. relê perfil e credencial e compara somente em RAM;
6. executa `deinit → init`;
7. relê e verifica novamente a persistência;
8. limpa buffers temporários e encerra.

## Retorno ao firmware de produção

Após a mensagem de conclusão, pare o monitor e volte ao projeto de produção:

```bash
cd ../../firmware
source /home/fernando/.espressif/v5.5.7/esp-idf/export.sh
idf.py build
idf.py -p <PORTA_UART0> flash monitor
```

Não use `erase-flash`. A partição `config` deve permanecer preservada entre os
dois firmwares.

## Referências do projeto

- [SDD do ConfigManager](../../docs/subsystems/config-manager/SDD.md) — API e semântica da persistência utilizada por este firmware temporário.
- [Hardware test de capacidade e recuperação do ConfigManager](../esp32s3-config/README.md).
- [Issue #2 — ConfigManager](https://github.com/FernandoPucci/yz-internet-radio/issues/2).
- [Inventário central de Hardware Tests](../README.md).
- [ESP-IDF v5.5.7 — NVS](https://docs.espressif.com/projects/esp-idf/en/v5.5.7/esp32s3/api-reference/storage/nvs_flash.html).
