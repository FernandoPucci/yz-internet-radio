# Mapa de GPIOs — YZ INTERNET RÁDIO

> **Status:** documento vivo de planejamento e validação elétrica.  
> **Regra:** nenhum GPIO é considerado definitivo apenas por estar livre no código. Toda atribuição deve ser compatibilizada com o módulo ESP32-S3 real, os periféricos já conectados e validada em bancada.

## 1. Regra de gerenciamento de GPIOs

Toda utilização de GPIO deve ser registrada neste documento antes da implementação ou ligação física.

Cada sinal deve receber exatamente um dos seguintes estados:

- **reserved** — pino reservado para um subsistema ou restrição de hardware; não pode ser atribuído a outro uso.
- **candidate** — pino candidato, ainda sujeito à conferência do módulo/placa, conflitos e validação elétrica.
- **validated** — ligação física e funcionamento verificados em bancada; pode ser tratado como atribuição confirmada.
- **available** — sem atribuição conhecida no mapa atual, mas não automaticamente aprovado para qualquer função.

### Procedimento obrigatório para novas atribuições

1. Identificar o sinal e os requisitos elétricos do periférico.
2. Consultar este mapa e o datasheet/pinout exato do módulo ESP32-S3 utilizado.
3. Verificar conflitos com periféricos, funções de boot/strapping, USB/JTAG, Flash/PSRAM e limitações da placa.
4. Registrar o GPIO como `candidate`, com justificativa.
5. Validar continuidade, tensão e comportamento em bancada.
6. Alterar para `validated` somente após teste físico bem-sucedido.
7. Atualizar este documento e as Issues afetadas no mesmo conjunto de trabalho.

Não reutilizar GPIOs `reserved`, `candidate` ou `validated` sem revisar explicitamente o impacto e registrar a decisão. Mudanças em atribuições validadas exigem justificativa e nova validação.

## 2. Mapa atual

| GPIO | Sinal / subsistema | Estado | Observações |
|---:|---|---|---|
| 8 | TFT RST | validated | Bring-up TFT documentado; pinagem usada no firmware de teste. |
| 9 | TFT DC | validated | Bring-up TFT documentado. |
| 10 | TFT CS | validated | Bring-up TFT documentado. |
| 11 | TFT MOSI | validated | Bring-up TFT documentado. |
| 12 | TFT SCLK | validated | Bring-up TFT documentado. |
| 4 | Encoder 1 CLK | validated | HW-040 validado em bancada no projeto `esp32s3-encoder`; leitura de quadratura funcional. |
| 5 | Encoder 1 DT | validated | HW-040 validado em bancada no projeto `esp32s3-encoder`; leitura de quadratura funcional. |
| 6 | Encoder 1 SW | validated | HW-040 validado em bancada no projeto `esp32s3-encoder`; botão funcional com pull-up interno e debounce. |
| 38 | PCM5102A BCLK | validated | Validação física concluída no caminho I²S → PCM5102A. |
| 2 | PCM5102A LRCK/WS | validated | Validação física concluída no caminho I²S → PCM5102A. |
| 1 | PCM5102A DOUT | validated | Validação física concluída no caminho I²S → PCM5102A. |
| TBD | Encoder 2 | available | Segundo HW-040 planejado; não reservar GPIOs específicos ainda. |
| 21 | BMP280 SDA | candidate | Gate 1 respondeu; validar disponibilidade na placa exata e níveis I²C antes de promover. |
| 47 | BMP280 SCL | candidate | Gate 1 respondeu; validar disponibilidade na placa exata e níveis I²C antes de promover. |

**Atenção:** o status `validated` da TFT registra o uso funcional desses sinais no bring-up documentado. Antes de consolidar a PCB, conferir também o pinout do módulo e o esquemático da placa de desenvolvimento.

## 3. Diretrizes específicas do ESP32-S3

- Os sinais I²S podem ser encaminhados pela GPIO Matrix; não há um conjunto único de GPIOs de saída obrigatório para BCLK, WS/LRCK e DOUT.
- A flexibilidade da GPIO Matrix não significa que todos os GPIOs sejam intercambiáveis: considerar pinos associados à Flash/PSRAM, strapping, USB, JTAG e limitações do módulo/placa.
- Para o PCM5102A, a configuração validada usa BCLK, LRCK/WS e dados (DOUT do ESP32 para DIN do DAC). MCLK não é utilizado; o SCK do DAC foi conectado ao GND e o caminho funcionou com a referência de BCK e o PLL interno.
- Não aplicar 5 V a GPIOs do ESP32-S3. Os níveis lógicos devem ser compatíveis com 3,3 V.
- A disponibilidade deve ser conferida para a variante exata ESP32-S3-WROOM-1 N16R8 e para a placa de desenvolvimento efetivamente utilizada.

## 4. Histórico de decisões

- **2026-12-19:** GPIOs 4, 5 e 6 indicados como candidatos para CLK, DT e SW do primeiro encoder HW-040.
- **2026-12-20:** usuário confirmou a ligação física do HW-040 (GPIOs 4/5/6, 3V3 e GND) e a verificação dos resistores do módulo. A validação funcional ainda está pendente.
- **2026-12-20:** usuário confirmou a validação funcional do HW-040 nos dois sentidos e do botão. GPIOs 4, 5 e 6 promovidos para `validated`.
- **2026-12-19:** definido que a pinagem I²S permanece em aberto; a GPIO Matrix permite selecionar GPIOs compatíveis após o levantamento global.
- **2026-12-22:** validação física do caminho I²S → PCM5102A concluída na configuração testada; GPIO38/2/1 promovidos de `candidate` para `validated`.
- **2026-12-25:** GPIO21 (SDA) e GPIO47 (SCL) registrados como candidatos para o Gate 1 do BMP280; o módulo respondeu em `0x77` com `CHIP_ID=0x58`, mas a atribuição permanece não validada na placa exata.
- **2026-12-19:** estabelecida a regra de manter este mapa centralizado e atualizá-lo a cada nova atribuição ou validação.

## 5. Referências

- [ESP32-S3 Datasheet — Espressif](https://www.espressif.com/sites/default/files/documentation/esp32-s3_datasheet_en.pdf)
- [ESP32-S3 Technical Reference Manual — Espressif](https://www.espressif.com/sites/default/files/documentation/esp32-s3_technical_reference_manual_en.pdf)
- [PCM5102A — Texas Instruments](https://www.ti.com/product/PCM5102A)
- [Issue #5 — saída I²S / PCM5102A](https://github.com/FernandoPucci/yz-internet-radio/issues/5)
- [Issue #9 — encoder físico](https://github.com/FernandoPucci/yz-internet-radio/issues/9)
