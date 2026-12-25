# SDD — Encoder rotativo HW-040

## 1. Identificação

| Campo | Valor |
|---|---|
| Subsistema | Entrada local — encoder rotativo |
| Módulo validado | HW-040 / família KY-040 |
| MCU | ESP32-S3-WROOM-1 N16R8 |
| Framework | ESP-IDF 5.5.7 |
| Hardware test | `hardware-tests/esp32s3-encoder/` |
| Estado | Primeiro encoder validado funcionalmente em bancada |
| Escopo | Somente o primeiro encoder |

Este documento separa as decisões e resultados comprovados no hardware test
das interfaces que ainda são uma proposta para o firmware principal. A
integração com volume, emissoras, favoritos ou navegação da UI não faz parte
desta validação.

## 2. Escopo e não escopo

### Incluído

- leitura do primeiro HW-040;
- detecção de rotação nos dois sentidos;
- contagem de detents mecânicos;
- leitura do botão integrado;
- debounce do botão;
- eventos desacoplados da TFT e da UI;
- tela LVGL de diagnóstico;
- validação funcional em bancada.

### Fora do escopo

- segundo encoder;
- controle de volume;
- StationManager;
- favoritos;
- navegação definitiva;
- escolha dos GPIOs de I²S;
- definição final da UX do produto;
- fechamento automático da Issue #9.

## 3. Características e funcionamento

O HW-040 possui dois sinais digitais defasados em quadratura:

- `CLK` — canal A;
- `DT` — canal B;
- `SW` — botão momentâneo, normalmente ativo em nível baixo.

Uma rotação altera a sequência dos estados lógicos de CLK/DT. A direção é
determinada pela ordem da sequência, e não por uma borda isolada. O botão
fecha o contato com GND quando pressionado.

O módulo é alimentado em 3,3 V. Não deve ser alimentado com 5 V quando ligado
ao ESP32-S3.

## 4. Pinagem efetivamente validada

| Sinal HW-040 | GPIO ESP32-S3 | Estado | Configuração |
|---|---:|---|---|
| CLK | GPIO 4 | validated | Entrada digital, sem pull-up interno |
| DT | GPIO 5 | validated | Entrada digital, sem pull-up interno |
| SW | GPIO 6 | validated | Entrada digital, ativo baixo, pull-up interno |
| + | 3V3 | validated | Alimentação de 3,3 V |
| GND | GND | validated | Referência comum |

Os GPIOs 4, 5 e 6 também estão registrados como `validated` em
`docs/GPIO_MAP.md`. A pinagem do segundo encoder continua indefinida.

## 5. Estratégia de leitura dos sinais A/B

### 5.1 Aquisição

O hardware test usa uma tarefa de polling periódico. A configuração nominal
é:

- período configurado: 1 ms;
- fila de eventos: 16 posições;
- prioridade da tarefa: 5;
- tarefa sem chamadas LVGL;
- nenhum ISR é usado para CLK/DT.

O polling foi escolhido por manter a aquisição simples, previsível e
independente da UI. A tarefa encaminha somente eventos já decodificados para
uma fila FreeRTOS.

### 5.2 Máquina de estados

O driver usa uma tabela de transições que aceita somente mudanças de um bit
por amostra. A sequência elétrica positiva implementada é:

```text
00 -> 01 -> 11 -> 10 -> 00
```

As transições de dois bits, estados inválidos e sequências não compatíveis
são ignoradas. No módulo HW-040 validado, as transições válidas são
acumuladas até completar:

```text
2 transições válidas = 1 detent
```

O contador de aplicação recebe somente um evento por detent, nunca um evento
por transição elétrica.

Não é aplicado um debounce temporal genérico em CLK/DT. Uma filtragem desse
tipo poderia descartar transições válidas em rotações lentas. A proteção
contra ruído usa a tabela de estados, a rejeição de transições inválidas e o
acúmulo até o detent completo. Uma transição válida no sentido oposto
cancela naturalmente o progresso parcial.

### 5.3 Sentido físico

O sentido elétrico inicialmente observado ficou invertido em relação à
convenção física desejada. A aplicação usa:

```c
encoder_config.invert_direction = true;
```

A correção está na configuração do driver, não na UI. Com a configuração
validada:

- rotação física para a direita incrementa;
- rotação física para a esquerda decrementa.

## 6. Tratamento do botão

O SW é lido separadamente da quadratura. O estado ativo validado é nível
baixo:

```text
solto      = 1
pressionado = 0
```

O GPIO6 usa o pull-up interno do ESP32-S3. CLK e DT continuam sem pull-up
interno, considerando os resistores existentes no módulo.

O botão possui uma máquina de debounce própria:

1. uma mudança bruta inicia um período candidato;
2. o novo estado precisa permanecer estável por 30 ms;
3. o estado estável é então confirmado;
4. pressionamento e liberação são emitidos separadamente;
5. o clique só é emitido após a sequência completa pressionar/liberar.

Um botão mantido pressionado não gera cliques repetidos. Por isso, o reset
do contador ocorre na liberação estável, quando o `BUTTON_CLICK` é
reconhecido. Esse comportamento é intencional.

## 7. Eventos e interface do driver

O driver não inclui headers de LVGL, TFT, áudio ou regras do rádio. Os
eventos atuais são:

```text
ENCODER_EVENT_ROTATE_CW
ENCODER_EVENT_ROTATE_CCW
ENCODER_EVENT_BUTTON_PRESSED
ENCODER_EVENT_BUTTON_RELEASED
ENCODER_EVENT_BUTTON_CLICK
```

A interface implementada no hardware test inclui:

```c
encoder_driver_config_default()
encoder_driver_init()
encoder_driver_start()
encoder_driver_stop()
encoder_driver_deinit()
encoder_driver_get_event()
```

Cada evento possui tipo e timestamp em microssegundos. A comunicação entre a
tarefa do driver e a aplicação é feita por fila FreeRTOS. Fila cheia é
registrada no log e não bloqueia a tarefa de polling.

Na integração da Issue #56, o Input Service deriva um evento de
`BUTTON_LONG_PRESS` após 6 segundos usando o timestamp monotônico do
pressionamento. O evento é emitido uma vez por ciclo e o clique correspondente
é suprimido. O `BUTTON_RELEASED` do gesto inicial nunca acorda o sistema:
somente rotação posterior ou um novo ciclo `PRESS + RELEASE` é aceito pelo
coordenador de standby. Uma pressão iniciada antes da primeira amostragem do
encoder não gera evento retroativo; essa janela permanece documentada e
intencional.

A interface do hardware test permanece encapsulada no driver. Na integração,
o Input Service consumirá os eventos desta fila privada e os publicará como
eventos tipados na fila central de propriedade do Application Controller,
conforme o SDD geral. O driver não recebe nem cria a fila central da aplicação.

## 8. Bibliotecas e justificativas

| Biblioteca/componente | Uso | Justificativa |
|---|---|---|
| ESP-IDF GPIO | Configuração e leitura dos GPIOs | API nativa, sem dependência externa |
| ESP-IDF FreeRTOS | Tarefa e fila de eventos | Concorrência e comunicação thread-safe |
| ESP-IDF `esp_timer` | Timestamps e debounce do botão | Temporização monotônica |
| `espressif/esp_lcd_ili9341` 2.1.0 | Inicialização da TFT | Caminho já validado no projeto TFT |
| `espressif/esp_lvgl_port` 2.9.3 | Integração LVGL/display | Infraestrutura já validada |
| `lvgl/lvgl` 9.6.1 | Tela de diagnóstico | UI existente no hardware test |

Não foi introduzido Arduino Core nem biblioteca externa de encoder. O driver
é implementado diretamente sobre ESP-IDF.

## 9. Arquitetura do hardware test

O projeto é independente em:

```text
hardware-tests/esp32s3-encoder/
├── CMakeLists.txt
├── README.md
├── dependencies.lock
├── sdkconfig.defaults
└── main/
    ├── CMakeLists.txt
    ├── app_main.c
    ├── encoder_test_ui.c
    ├── encoder_test_ui.h
    └── (shared components consumed from ../../components)
```

O driver do encoder, a configuração de placa, o display e a UI são componentes
compartilhados em `components/`. O hardware test os consome por
`EXTRA_COMPONENT_DIRS`, evitando cópias divergentes. O teste mantém somente o
`app_main` e a UI/adaptação específica de diagnóstico.

Fluxo de execução:

```text
app_main
  -> display_platform_init()
  -> display_platform_set_landscape()
  -> encoder_test_ui_start()
  -> encoder_driver_init()
  -> encoder_driver_start()
  -> fila de eventos
       -> encoder_test_ui_handle_event()
            -> lvgl_port_lock()
            -> atualização dos objetos LVGL
            -> lvgl_port_unlock()
```

A UI nunca é atualizada pela tarefa de aquisição sem passar pelo consumidor
da fila e pelo lock do `esp_lvgl_port`.

## 10. Resultados dos testes físicos

O usuário confirmou em bancada:

- rotação funcional nos dois sentidos;
- contador incrementando para a direita;
- contador decrementando para a esquerda;
- comportamento do contador com valores positivos e negativos;
- botão funcional no GPIO6;
- indicação visual do pressionamento;
- clique zerando o contador;
- comportamento de clique após soltar o botão;
- ausência de resets repetidos durante pressão mantida;
- feedback visual de rotação e botão.

O firmware também foi compilado com sucesso para ESP32-S3 usando ESP-IDF
5.5.7. A aplicação gerada ficou dentro do limite da partição de 1 MiB.

Os resultados físicos acima foram relatados pelo usuário durante a
validação. Os logs seriais completos e uma matriz formal de ensaios de
velocidade ainda não foram arquivados no repositório.

## 11. Limitações e pendências

- A configuração de duas transições por detent foi confirmada pelo teste
  físico: com quatro transições, o contador só mudava no segundo clique.
  Não há captura de osciloscópio ou analisador lógico anexada.
- A rotação rápida e a estabilidade prolongada ainda devem ser repetidas
  com registro de logs.
- Ainda não há teste automatizado do decodificador sem hardware.
- O driver não possui tratamento específico de fila cheia além do log e
  descarte do evento.
- O sentido invertido está configurado na aplicação de teste; uma futura
  integração deve preservar essa decisão ou transformá-la em configuração
  de placa.
- Não foram definidos long-press, double-click ou aceleração de rotação.
- O segundo encoder permanece fora do escopo e não possui GPIO reservado.

## 12. Contrato de integração com o firmware principal

A integração segue o contrato definido no SDD geral:

1. O Encoder Driver permanece independente de UI, LVGL, áudio e domínio.
2. O driver mantém sua fila privada de eventos, atualmente com 16 posições,
   e sua tarefa de polling. Essa fila pertence ao driver e não é a fila da
   aplicação.
3. O Input Service/adapter consome a fila privada por meio de
   encoder_driver_get_event(), converte o evento de hardware para o tipo
   correspondente de evento de aplicação e publica na fila central.
4. A fila central é criada, mantida e consumida sob ownership do Application
   Controller. O encoder não cria, destrói nem controla essa fila.
5. O Application Controller interpreta os eventos e decide a ação de produto
   (volume, navegação, seleção etc.). O driver não contém essas regras.
6. A UI recebe a atualização por estado/evento de aplicação. O driver e o
   Input Service nunca chamam LVGL nem atualizam widgets.
7. O acesso LVGL permanece restrito ao contexto autorizado da UI, usando o
   mecanismo de sincronização do port.

Na integração da Issue #4, o Input Service mantém o estado lógico do botão
para reconhecer o gesto combinado. Se uma rotação válida ocorrer enquanto o
botão estiver pressionado, o `BUTTON_CLICK` emitido na soltura é suprimido.
O Application Controller registra contador e direção do gesto a partir dos
eventos de pressão/rotação, permitindo que a UI alterne a tela mesmo depois da
soltura, sem depender de uma janela de polling coincidente. O áudio não é
interrompido durante a navegação.
Clique simples não é convertido globalmente em comando de áudio: somente a
tela de rádio solicita `AUDIO_PLAY` ou `AUDIO_STOP` por meio do Application
Controller.

O contrato preserva a implementação validada do driver e elimina a decisão
pendente sobre fila de aplicação: existe uma fila central pertencente ao
Application Controller, além da fila privada já existente no driver.

Na Issue #22, o firmware integrado foi gravado e testado pelo usuário. A
rotação nos dois sentidos foi confirmada com `transitions_per_detent=2`;
`1` foi testado e ficou sensível demais, portanto o valor validado permanece
`2`. O botão e a quadratura continuam também cobertos pela validação isolada
do hardware test.

Nenhuma decisão de GPIO para o segundo encoder ou para I²S é antecipada por
este SDD.

## 13. Referências

- [Mapa de GPIOs](../../hardware/GPIO_MAP.md)
- [Padrão de fontes da TFT](../../display/DISPLAY_FONT_STANDARD.md)
- [Especificação da Issue #9](ISSUE_9_IMPLEMENTATION.md)
- [Hardware test do encoder](../../../hardware-tests/esp32s3-encoder/)
- [Projeto TFT reutilizado](../../../hardware-tests/esp32s3-tft/)


## 14. Relação com a arquitetura geral

Este documento especifica o subsistema Encoder e registra a validação isolada do primeiro HW-040. A visão integrada do produto, os contratos com a aplicação e a relação com os demais subsistemas são definidos no [SDD geral](../../architecture/SDD.md). A evidência experimental permanece no projeto [hardware-tests/esp32s3-encoder](../../../hardware-tests/esp32s3-encoder/).
