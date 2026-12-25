# SDD — BMP280

## 1. Estado e escopo

- **Estado:** implementação integrada; validação física do firmware integrado
  ainda pendente.
- **Hardware test:** `hardware-tests/esp32s3-bmp280/`.
- **Componente:** `components/bmp280/`.
- **Evidência de identificação:** `CHIP_ID=0x58` em `0x77`, registrada em
  [`GATE1-2026-12-25-BMP280.md`](../../../hardware-tests/esp32s3-bmp280/evidence/GATE1-2026-12-25-BMP280.md).

O módulo instalado é tratado como **BMP280**, não BME280. O BMP280 fornece
temperatura e pressão. Ele não possui canal de umidade; portanto, umidade
relativa não faz parte deste escopo e a UI deve exibir `--` nessa posição.
Um `CHIP_ID=0x60` identifica BME280 e não deve ser aceito silenciosamente pelo
componente BMP280.

## 2. Contrato elétrico

| Parâmetro | Valor atual | Estado |
|---|---:|---|
| Interface | I²C master nativo do ESP-IDF | implementado |
| Controlador | `I2C_NUM_0` | candidato de integração |
| SDA | GPIO21 | `candidate` no mapa de GPIOs |
| SCL | GPIO47 | `candidate` no mapa de GPIOs |
| Velocidade | 100 kHz | implementado |
| Endereço esperado | `0x77` | confirmado no Gate 1 |
| Alimentação | 3,3 V | requisito elétrico |
| CHIP ID | `0x58` | confirmado no Gate 1 |

Para `0x77`, o SDO deve estar em 3,3 V; CSB deve permanecer em 3,3 V para
selecionar I²C. A placa real, pull-ups, continuidade e conflitos de GPIO ainda
devem ser conferidos antes de promover GPIO21/GPIO47 para `validated`.

## 3. Implementação

O componente usa as APIs nativas `i2c_new_master_bus`,
`i2c_master_bus_add_device`, `i2c_master_probe` e
`i2c_master_transmit_receive`. A compensação de temperatura e pressão segue
as fórmulas do datasheet Bosch e usa os coeficientes de calibração lidos dos
registradores `0x88`–`0x9F`.

O ciclo de aquisição:

1. cria o barramento e o device I²C sem bloquear o boot por uma leitura;
2. confirma o endereço e `CHIP_ID=0x58` na tarefa do sensor;
3. lê a calibração;
4. inicia uma conversão em modo forced a cada 5 segundos;
5. publica um snapshot thread-safe com temperatura, pressão, timestamp e erro;
6. repete após 5 segundos quando o sensor está ausente ou uma leitura falha.

O snapshot é latest-value: o consumidor nunca precisa processar todas as
leituras intermediárias. A indisponibilidade do BMP280 não impede a UI, o
Wi-Fi ou o áudio de iniciarem.

## 4. Fronteiras de software

```text
BMP280 driver/acquisition task
        │ latest-value snapshot
        ▼
Application Controller
        │ application state snapshot
        ▼
UI/LVGL
```

O driver não conhece LVGL. O Application Controller mantém uma fila de
capacidade um para o estado ambiental e protege o snapshot agregado com
mutex. O callback de aquisição apenas publica dados; não atualiza widgets.

O header da tela normal apresenta relógio, título, ícones coloridos e os dois
valores em uma única linha compacta:

- termômetro laranja/vermelho seguido de `<valor>,<décimo>C`;
- gauge azul/amarelo seguido de `<valor>hPa`;
- por exemplo: `19:30 YZ INTERNET RADIO [termômetro] 21,7C [gauge] 948hPa`.
- A tela de standby repete os mesmos valores em tamanho maior na parte
  inferior, também identificados pelos ícones.
- não exibe um campo de umidade, porque o BMP280 não mede umidade;
- placeholders para temperatura e pressão quando não há leitura válida;
- estado de Wi-Fi separado, sem usar o valor do sensor para inferi-lo.

O escopo visual desta entrega foi deliberadamente concentrado no BMP280:
temperatura e pressão são os únicos indicadores ambientais promovidos ao header
e ao standby. O ícone de Wi-Fi e outros indicadores de produto, como bateria,
ainda não foram incluídos; a conectividade permanece representada pelos
serviços e pela tela de diagnóstico. Isso não altera o contrato do WiFiService
nem transforma o BMP280 em fonte de estado de rede.

## 5. Critérios de validação

### Gate 1 — identificação isolada

Concluído no hardware test:

```text
I2C responder detected at 0x77
address 0x77 CHIP_ID=0x58
```

### Gate 2 — integração do firmware

Pendente no hardware:

- firmware integrado inicia sem regressão de TFT, encoder, Wi-Fi e áudio;
- tarefa registra `BMP280 ready`;
- logs apresentam temperatura e pressão plausíveis;
- a UI exibe leituras sem sobrepor relógio/título;
- ausência/desconexão do sensor mantém `--` e não reinicia o sistema.

Build local não substitui essa validação física.

## 6. Limitações conhecidas

- Não há leitura, cálculo ou estimativa de umidade.
- GPIO21/GPIO47 continuam candidatos, apesar da resposta observada no Gate 1.
- O componente suporta o endereço configurado `0x77`; suporte a `0x76` deve ser
  uma decisão explícita de configuração, não uma suposição de montagem.
- O teste isolado identifica o chip, mas não valida precisão metrológica,
  estabilidade prolongada ou qualidade dos pull-ups.
