# ESP32-S3 Encoder HW-040

[← Inventário central de Hardware Tests](../README.md)

Projeto de hardware test independente para o primeiro encoder HW-040.

## Pinagem

| HW-040 | ESP32-S3 |
|---|---:|
| CLK | GPIO 4 |
| DT | GPIO 5 |
| SW | GPIO 6 |
| + | 3V3 |
| GND | GND |

O módulo não deve ser alimentado com 5 V. Os GPIOs 4, 5 e 6 foram
validados em bancada e permanecem registrados em `docs/GPIO_MAP.md`.

## Driver

O driver usa polling e uma tabela de transições de quadratura. No HW-040
validado, duas transições válidas completam um detent. Não há
um debounce temporal genérico para CLK/DT, pois isso poderia descartar
transições válidas.

O SW possui debounce próprio de 30 ms, é ativo em nível baixo e usa o
pull-up interno do ESP32-S3. O evento de clique é emitido somente após a
sequência pressionar/liberar estabilizar.

Parâmetros principais:

- amostragem: 1 ms configurado;
- debounce do botão: 30 ms;
- transições por detent: 2, conforme validação do módulo real;
- fila de eventos: 16 posições.

O sentido elétrico observado no módulo ficou invertido em relação à
convenção física esperada. A aplicação usa `invert_direction = true` no
driver para que direita incremente e esquerda decremente. A correção não é
feita na UI.

## Build e gravação

```bash
source /home/fernando/.espressif/v5.5.7/esp-idf/export.sh
cd hardware-tests/esp32s3-encoder
idf.py set-target esp32s3
idf.py build
idf.py -p <PORTA> flash monitor
```

## Resultado funcional

Validação inicial confirmada pelo usuário:

- rotação nos dois sentidos;
- contador incrementando e decrementando;
- botão funcional no GPIO6;
- reset do contador por clique;
- feedback visual de rotação e botão.

O reset após soltar o botão é esperado: o pressionamento mostra
`BOTÃO: PRESSIONADO`, e o reset ocorre no `BUTTON_CLICK`, após a liberação
debounced. Pressionamento prolongado não produz resets repetidos.

A validação funcional inicial da Issue #9 foi registrada. Testes prolongados
de estabilidade e captura formal de logs permanecem como melhoria futura.
