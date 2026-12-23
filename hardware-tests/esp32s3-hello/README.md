# ESP32-S3 Hello — smoke test

[← Inventário central de Hardware Tests](../README.md)

## Objetivo

Aplicação ESP-IDF mínima para verificar a cadeia básica de build, gravação,
inicialização do ESP32-S3 e saída de logs no monitor serial.

O teste imprime a identificação do YZ INTERNET RÁDIO e um contador crescente
a cada dois segundos.

## Escopo

Incluído:

- inicialização de `app_main`;
- execução contínua de uma tarefa FreeRTOS com intervalo de dois segundos;
- saída de mensagens pelo sistema de logging do ESP-IDF;
- observação do contador no monitor serial.

Não incluído:

- inicialização de display, encoder, Wi-Fi, I²S, DAC ou sensores;
- leitura ou gravação de NVS;
- validação de GPIO ou de periférico externo;
- integração com os componentes compartilhados do firmware.

Este projeto é um smoke test básico, não um teste funcional do rádio e não
deve ser usado como firmware de produção.

## Implementação observada

- Projeto ESP-IDF autônomo chamado `yz_hello_test`.
- Ponto de entrada: `main/main.c`.
- Tag de log: `YZ_RADIO`.
- Mensagem inicial identifica o projeto como “Primeiro teste ESP32-S3”.
- Loop contínuo registra `Firmware funcionando! Contador: N`.
- Intervalo: 2000 ms, por meio de `vTaskDelay(pdMS_TO_TICKS(2000))`.

O código atual não declara GPIOs, periféricos ou dependências adicionais.

## Ambiente

O projeto utiliza ESP-IDF e tem como destino o ESP32-S3. A baseline de
desenvolvimento do repositório é ESP-IDF 5.5.7.

Ative o ambiente instalado:

```bash
source /home/fernando/.espressif/v5.5.7/esp-idf/export.sh
idf.py --version
```

## Build, gravação e monitor

Execute a partir da raiz do repositório:

```bash
cd hardware-tests/esp32s3-hello
idf.py set-target esp32s3
idf.py build
idf.py -p <PORTA> flash monitor
```

Substitua `<PORTA>` pela porta serial efetivamente identificada no sistema.
Em Linux, a porta pode ser, por exemplo, `/dev/ttyACM0`; confirme antes de
gravar.

Para interromper o monitor, use `Ctrl + ]`. A compilação deve terminar com
`Project build complete.`.

## Resultado esperado

No boot, o monitor deve exibir o cabeçalho do YZ INTERNET RÁDIO. Em seguida,
uma mensagem semelhante a esta deve aparecer aproximadamente a cada dois
segundos:

```text
I (....) YZ_RADIO: Firmware funcionando! Contador: 0
I (....) YZ_RADIO: Firmware funcionando! Contador: 1
I (....) YZ_RADIO: Firmware funcionando! Contador: 2
```

O valor do contador deve crescer continuamente até ocorrer um reset ou o
equipamento ser desligado.

## Critério de validação

O smoke test é considerado funcional quando:

- o projeto compila sem erros;
- o firmware é gravado no ESP32-S3;
- o boot chega a `app_main`;
- o cabeçalho e as mensagens periódicas aparecem no monitor serial;
- o contador avança sem reinicializações inesperadas durante a observação.

Não há evidência versionada de um ensaio prolongado ou de validação de
periférico neste projeto. Portanto, este README descreve o comportamento
implementado e o procedimento de teste, sem declarar uma certificação
adicional de hardware.

## Relação com o projeto

Este é um projeto autônomo de diagnóstico básico. Não compartilha componentes
com `firmware/` e não representa uma etapa funcional do produto. Para testes
de subsistemas específicos, consulte o
[ inventário central de Hardware Tests](../README.md).

## Referências do projeto

- [Inventário central de Hardware Tests](../README.md) — posição deste smoke test no conjunto de testes.
- [README do YZ INTERNET RÁDIO](../../README.md) — visão geral e comandos do firmware integrado.
- [SDD geral da arquitetura](../../docs/architecture/SDD.md) — arquitetura do produto; este smoke test permanece independente e não valida seus subsistemas.
- [ESP-IDF v5.5.7 — FreeRTOS](https://docs.espressif.com/projects/esp-idf/en/v5.5.7/esp32s3/api-reference/system/freertos_idf.html).
