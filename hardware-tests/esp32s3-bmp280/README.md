# ESP32-S3 BMP280 — Gate 1

Teste isolado de bring-up para o módulo BMP280. Este projeto não é o firmware
de produção e não executa compensação nem leituras periódicas.

## Baseline

- ESP-IDF 5.5.7
- Target ESP32-S3
- Alimentação do módulo: 3,3 V
- SDA candidato: GPIO21
- SCL candidato: GPIO47
- Endereço esperado: `0x77`
- Tabela de partições: igual ao firmware integrado; a partição `config` em
  `0x10000` deve ser preservada durante o flash.

Os GPIOs permanecem candidatos até a confirmação da placa exata, continuidade,
níveis elétricos e funcionamento em bancada. O teste não altera
`board_config.h`.

## Objetivo

O teste:

1. inicializa o controlador I²C master nativo do ESP-IDF;
2. varre endereços de `0x03` a `0x77`;
3. registra todos os dispositivos que respondem com ACK;
4. lê o registrador `CHIP_ID` (`0xD0`) de cada endereço respondente;
5. identifica BMP280 somente quando o valor lido é `0x58`;
6. registra um resumo serial com endereço e CHIP ID.

Um ACK isolado não confirma a identidade do dispositivo. O valor `0x58`
confirma o BMP280; o BME280 possui outro CHIP ID (`0x60`) e não faz parte do
escopo atual. BMP280 mede temperatura e pressão, mas não umidade relativa.

## Execução

```bash
source /home/fernando/.espressif/v5.5.7/esp-idf/export.sh
idf.py set-target esp32s3
idf.py build
idf.py -p <PORTA> flash monitor
```

Após alterar a montagem, reinicie a placa para repetir a varredura. Registre:

- modelo exato da placa;
- GPIOs efetivamente utilizados;
- tensão de VCC;
- existência e valor dos pull-ups;
- endereços detectados;
- CHIP IDs;
- resultado da inicialização;
- erros de timeout ou barramento.

Não execute `erase-flash` como parte deste teste. O projeto usa
`partitions.csv` compatível com `firmware/partitions.csv`; recompile o teste
antes de gravá-lo para não substituir a partição NVS `config`.

## Resultado atual

Na primeira execução de bancada, o endereço `0x77` respondeu e o registrador
`CHIP_ID` retornou `0x58`, confirmando o BMP280. Consulte
[`evidence/GATE1-2026-12-25-BMP280.md`](evidence/GATE1-2026-12-25-BMP280.md).

A integração de temperatura e pressão pode usar o componente compartilhado
`components/bmp280/`. A umidade permanece indisponível por limitação física do
BMP280 e deve ser exibida como `--`.
