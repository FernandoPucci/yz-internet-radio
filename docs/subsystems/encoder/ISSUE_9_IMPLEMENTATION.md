# Implementação da Issue #9 — Encoder HW-040

> Documento de implementação destinado ao OpenCode.  
> Issue de referência: [#9 — Implementar driver e validar encoder físico](https://github.com/FernandoPucci/yz-internet-radio/issues/9)  
> Projeto: YZ INTERNET RÁDIO  
> Hardware: ESP32-S3-WROOM-1 N16R8 + TFT ILI9341 320×240 + encoder HW-040  
> Status: implementação concluída e validação funcional inicial realizada; estabilidade prolongada permanece dependente de novos testes de bancada.

## 1. Objetivo

Implementar e validar o primeiro encoder rotativo HW-040 conectado ao ESP32-S3. O trabalho deve entregar:

1. Um driver de encoder independente das funcionalidades do rádio.
2. Um aplicativo de hardware test isolado, com seu próprio `app_main()`.
3. Uma tela na TFT que demonstre sentido de rotação, contador e acionamento do botão.
4. Testes funcionais e documentação dos resultados.

**Não integrar ainda o encoder ao controle de volume, StationManager ou navegação definitiva da UI.** Esta entrega valida o hardware, o driver e a interface de eventos.

## 2. Estado do hardware — informado e confirmado pelo usuário

O usuário informou que já realizou as ligações e verificou os resistores do módulo.

| HW-040 | ESP32-S3 | Estado |
|---|---:|---|
| CLK | GPIO 4 | Conectado |
| DT | GPIO 5 | Conectado |
| SW | GPIO 6 | Conectado |
| + | 3V3 | Conectado |
| GND | GND | Conectado |

- Alimentação utilizada: **3,3 V**.
- Resistores do módulo: já verificados pelo usuário.
- Não adicionar resistores externos sem evidência obtida durante os testes.
- Não alimentar o módulo com 5 V.
- A pinagem foi montada fisicamente, mas a validação funcional por firmware ainda precisa ser executada.

Após a implementação e a confirmação funcional em bancada, os GPIOs 4, 5 e 6 devem ser promovidos para `validated` no mapa global.

## 3. Contexto do repositório e estratégia de teste

Já existe um projeto independente de TFT em:

`hardware-tests/esp32s3-tft/`

Ele contém o bring-up validado do ILI9341, a configuração SPI e a integração LVGL 9. O display trabalha em landscape, resolução lógica de 320×240, usando ESP-IDF 5.5.7.

### Diretriz

Criar um segundo projeto de teste independente:

`hardware-tests/esp32s3-encoder/`

Esse projeto deverá possuir seu próprio `main/`, `app_main()`, `CMakeLists.txt` e configuração de build, sem alterar o comportamento do projeto `esp32s3-tft` existente.

Reutilizar o caminho já validado de inicialização do display e a configuração LVGL/fontes do projeto TFT. Evitar mudanças no projeto de TFT que não sejam necessárias para esta issue. Se for necessário compartilhar arquivos, escolher uma solução simples e explícita, sem refatorar toda a estrutura de hardware tests nesta entrega. Não manter cópias divergentes de drivers sem documentar a origem e a estratégia de sincronização.

O teste deve ser compilável e gravável independentemente do firmware de produto.

### Framework e dependências

- Seguir o ambiente já validado no projeto TFT: ESP-IDF 5.5.7.
- Manter compatibilidade com LVGL 9 e `esp_lvgl_port` já usados no repositório.
- Respeitar a configuração da placa ESP32-S3 N16R8 (16 MB Flash, 8 MB PSRAM OPI).
- Não introduzir Arduino Core nem outra biblioteca de encoder sem justificativa técnica.
- Antes de implementar, inspecionar o código atual e preservar as convenções já estabelecidas.

## 4. Tela de diagnóstico na TFT

A tela é parte obrigatória desta issue. Ela deverá mostrar, em tempo real, o comportamento do encoder.

### 4.1 Layout e conteúdo

Resolução lógica: 320×240, landscape.

Elementos:

1. Cabeçalho: `YZ INTERNET RÁDIO — ENCODER TEST`.
2. Rótulo `CONTADOR DE ROTAÇÃO`.
3. Contador numérico grande, inicialmente `0`.
4. Indicadores de direção `ESQUERDA ←` e `DIREITA →`.
5. Identificação do último evento de rotação.
6. Estado do botão: `AGUARDANDO`, `PRESSIONADO` e confirmação de reset.
7. Rodapé com pinagem: `CLK GPIO 4 | DT GPIO 5 | SW GPIO 6`.

Seguir o padrão visual já validado na TFT e o documento `docs/display/DISPLAY_FONT_STANDARD.md`. Priorizar legibilidade e contraste. Não criar uma UI definitiva do produto: esta é somente uma tela de diagnóstico.

### 4.2 Comportamento do contador

- Inicialização: contador = 0.
- Uma posição/detent válido para a direita: contador += 1.
- Uma posição/detent válido para a esquerda: contador -= 1.
- O contador deve ser assinado e permitir valores positivos e negativos.
- Um clique válido no botão: contador = 0.
- Não incrementar/decrementar por cada transição elétrica individual. A contagem deve representar posições mecânicas completas (detents), após decodificação correta da quadratura.

### 4.3 Feedback visual de direção

- Ao detectar rotação para a direita, destacar visualmente o indicador direito e mostrar `ROTAÇÃO DIREITA`.
- Ao detectar rotação para a esquerda, destacar o indicador esquerdo e mostrar `ROTAÇÃO ESQUERDA`.
- O indicador do sentido oposto deve permanecer visualmente neutro.
- Manter o último sentido/evento visível até ocorrer novo evento.
- A atualização do contador e dos indicadores deve ocorrer sem flicker perceptível.

### 4.4 Feedback do botão

- Ao pressionar: apresentar `BOTÃO PRESSIONADO` com destaque visual.
- Ao reconhecer o clique completo (pressionar e liberar, após debounce): zerar o contador e mostrar `CONTADOR ZERADO`.
- Após a confirmação visual, voltar ao estado `AGUARDANDO`.
- Um pressionamento mantido não deve gerar múltiplos resets.
- Não confundir bounce elétrico com vários cliques.

## 5. Driver do encoder

Criar uma camada independente de hardware/UI. O driver deve ler os três sinais e emitir eventos sem conhecer LVGL, display, áudio ou emissoras.

### 5.1 Interface conceitual

A interface final pode seguir o padrão do projeto, mas deverá oferecer operações equivalentes a:

- inicializar o encoder com configuração de GPIO;
- iniciar/parar a aquisição;
- obter eventos de forma thread-safe;
- liberar recursos quando aplicável.

Eventos mínimos:

- `ENCODER_EVENT_ROTATE_CW`
- `ENCODER_EVENT_ROTATE_CCW`
- `ENCODER_EVENT_BUTTON_PRESSED`
- `ENCODER_EVENT_BUTTON_RELEASED`
- `ENCODER_EVENT_BUTTON_CLICK` (opcional, se a abstração optar por evento de clique completo)

Os nomes podem ser ajustados às convenções do firmware, mas o significado deve permanecer explícito.

### 5.2 Decodificação em quadratura

- CLK e DT formam um encoder incremental em quadratura.
- Implementar uma máquina de estados/tabela de transições que considere o estado anterior e o atual dos dois canais.
- Emitir um evento de rotação somente quando uma sequência válida completar um detent mecânico.
- Ignorar transições inválidas ou incompletas.
- Determinar o sentido real por teste físico. Se a convenção CW/CCW ficar invertida em relação ao sentido observado, corrigir a interpretação ou oferecer configuração explícita; não mascarar o problema na UI.
- Evitar contar várias vezes por bounce mecânico.

Não assumir que cada borda de CLK corresponde a um passo completo. Validar quantas transições compõem um detent no módulo real.

### 5.3 Aquisição e concorrência

Escolher a solução mais simples e robusta para o ESP-IDF usado no repositório.

Preferência: tarefa de leitura periódica com intervalo curto e documentado, ou GPIO ISR mínima que apenas registre/encaminhe mudanças. A lógica de decodificação, debounce e geração de eventos não deve executar trabalho pesado em ISR.

Se usar ISR:
- ISR curta, sem chamadas LVGL, logs bloqueantes ou alocação dinâmica.
- Encaminhar dados para fila/tarefa de processamento.
- Usar APIs compatíveis com contexto ISR.

Se usar polling:
- Não bloquear o loop principal nem a tarefa de UI.
- Definir e documentar o intervalo de amostragem.
- Evitar consumo excessivo de CPU.

A comunicação entre driver e UI deve usar fila/event queue ou mecanismo thread-safe equivalente. **Nunca atualizar objetos LVGL diretamente de uma ISR ou de uma tarefa sem adquirir o lock exigido pela integração LVGL existente.**

### 5.4 Debounce

- Tratar bounce dos canais A/B sem perder sequências válidas.
- Tratar debounce do botão separadamente.
- Um clique corresponde a uma sequência estável de pressionamento e liberação.
- O debounce deve ser configurável por constante/parâmetro e documentado.
- Não escolher valores arbitrários sem validar o comportamento físico; começar com valores conservadores e ajustar durante os testes.
- Registrar no log apenas eventos úteis de diagnóstico, sem logs excessivos em cada amostra.

### 5.5 Configuração elétrica

- Configurar CLK, DT e SW como entradas.
- Considerar que o módulo HW-040 já possui resistores verificados pelo usuário.
- Não habilitar pull-up interno automaticamente sem avaliar a presença e ligação dos pull-ups externos. Documentar a configuração escolhida.
- O botão do KY-040 normalmente é ativo em nível baixo; confirmar por leitura/medição.
- Não assumir níveis lógicos sem verificar no hardware.
- Não aplicar 5 V aos GPIOs.

## 6. Arquitetura sugerida para o projeto de teste

Estrutura conceitual, adaptável às convenções existentes:

```text
hardware-tests/
└── esp32s3-encoder/
    ├── CMakeLists.txt
    ├── sdkconfig.defaults
    └── main/
        ├── CMakeLists.txt
        ├── app_main.c
        ├── encoder_driver.c
        ├── encoder_driver.h
        ├── encoder_test_ui.c
        └── encoder_test_ui.h
```

O driver não deve depender de LVGL. A UI recebe eventos e atualiza a tela. A inicialização do display deve reutilizar a implementação validada do projeto `esp32s3-tft`.

Se a organização final exigir componentes separados, isso é aceitável desde que a separação driver/UI seja mantida e a solução não crie uma refatoração ampla fora do escopo.

## 7. Logs de diagnóstico

Usar ESP-IDF logging com tag específica, por exemplo `encoder`.

Registrar:
- configuração dos GPIOs na inicialização;
- modo de aquisição escolhido;
- configuração de debounce;
- eventos de rotação já decodificados;
- eventos de botão;
- erros de inicialização/fila.

Evitar logar cada leitura de GPIO ou cada transição bruta em operação normal. Se necessário, oferecer modo de diagnóstico detalhado controlado por configuração.

## 8. Plano de implementação

1. Inspecionar o projeto TFT atual, versão de ESP-IDF, dependências e configuração de display/LVGL.
2. Criar o projeto independente `hardware-tests/esp32s3-encoder`.
3. Reutilizar a inicialização validada da TFT e exibir uma tela estática de encoder test.
4. Implementar o driver independente com decodificação de quadratura e debounce.
5. Integrar driver e UI por fila/eventos thread-safe.
6. Implementar contador incremental/decremental e indicadores visuais de direção.
7. Implementar botão, debounce e reset visual do contador.
8. Compilar, gravar e validar no hardware real.
9. Atualizar documentação e mapa global de GPIOs com os resultados medidos.

Não implementar todas as etapas de uma vez sem builds intermediários. Compilar após criar o projeto de teste, após o driver e após a integração com a UI.

## 9. Testes de bancada obrigatórios

### Rotação
- [ ] Inicializa com contador em zero.
- [ ] Uma posição para a direita incrementa exatamente uma unidade.
- [ ] Uma posição para a esquerda decrementa exatamente uma unidade.
- [ ] Várias posições para a direita produzem contagem positiva correta.
- [ ] Várias posições para a esquerda produzem contagem negativa correta.
- [ ] Rotação lenta não perde passos.
- [ ] Rotação rápida não gera contagens duplicadas relevantes.
- [ ] Sentido exibido na tela corresponde ao movimento físico.
- [ ] Soltar o encoder entre movimentos não gera eventos.

### Botão
- [ ] Pressionamento é mostrado visualmente.
- [ ] Liberação é reconhecida.
- [ ] Um clique zera o contador.
- [ ] Manter o botão pressionado não gera resets repetidos.
- [ ] Bounce não gera múltiplos cliques.
- [ ] Rotação e clique próximos não travam a UI nem corrompem a contagem.

### Estabilidade
- [ ] Display continua atualizando sem flicker ou travamentos.
- [ ] Não há deadlock de LVGL.
- [ ] Não há watchdog reset.
- [ ] Não há uso de API LVGL fora do contexto/lock apropriado.
- [ ] Logs confirmam eventos coerentes com os movimentos.
- [ ] Build completo sem erros.

Registrar os resultados reais, inclusive limitações e ajustes necessários. Não marcar critérios como concluídos apenas porque o código compila.

## 10. Critérios de conclusão da Issue #9

A issue somente poderá ser considerada concluída quando:
- driver e aplicação de teste compilarem;
- encoder físico funcionar nos dois sentidos;
- contador refletir corretamente os detents;
- botão zerar o contador com debounce;
- feedback visual estiver correto na TFT;
- testes de estabilidade forem executados;
- documentação e `docs/hardware/GPIO_MAP.md` forem atualizados com o resultado real.

Não fechar a Issue #9 automaticamente ao terminar a implementação. Apresentar evidências/resultados e aguardar validação do usuário em bancada.

## 13. Resultado da implementação e validação inicial

O projeto independente foi implementado em:

`hardware-tests/esp32s3-encoder/`

Características confirmadas no firmware:

- polling periódico dos GPIOs;
- tabela de transições válidas para CLK/DT;
- transições válidas por detent configuráveis, ajustadas para duas após a
  validação do módulo real;
- nenhum debounce temporal genérico aplicado à quadratura;
- debounce independente do SW de 30 ms;
- pull-up interno habilitado somente no SW GPIO6;
- fila FreeRTOS entre o driver e a UI;
- atualização LVGL protegida por `lvgl_port_lock()`;
- correção de sentido aplicada no driver por `invert_direction = true`.

O build foi concluído com ESP-IDF 5.5.7 para ESP32-S3. O usuário confirmou em bancada:

- rotação para os dois sentidos;
- incremento e decremento do contador;
- funcionamento do botão em GPIO6;
- indicação visual dos eventos;
- reset do contador após clique.

O reset ocorrer na liberação é o comportamento esperado: `BUTTON_PRESSED` é emitido após o pressionamento estável, enquanto `BUTTON_CLICK` só é emitido após pressionamento e liberação estáveis. Assim, manter o botão pressionado não gera múltiplos resets.

O encerramento formal da Issue #9 ainda deve aguardar a revisão dos logs e, se necessário, testes prolongados de rotação rápida, watchdog e estabilidade.

## 11. Limites de escopo e decisões preservadas

- Implementar somente o primeiro HW-040 atualmente conectado.
- O segundo encoder idêntico é uma possibilidade futura. Não implementar suporte físico ao segundo nesta issue.
- Manter o driver desacoplado para permitir futura expansão.
- Não integrar volume, seleção de estações, favoritos ou navegação definitiva.
- Não alterar a arquitetura geral do firmware nem antecipar a decisão pendente de framework do produto.
- O ESP32-S3 permite roteamento de sinais I²S pela GPIO Matrix; os GPIOs 4, 5 e 6 já estão destinados ao primeiro encoder na montagem atual. Não reservar nem escolher pinos I²S nesta issue.
- Preservar a pinagem TFT validada: SCLK=12, MOSI=11, CS=10, DC=9, RST=8.

## 12. Referências do projeto

- [Issue #9 — Encoder](https://github.com/FernandoPucci/yz-internet-radio/issues/9)
- [Mapa centralizado de GPIOs](../../hardware/GPIO_MAP.md)
- [Bring-up e implementação TFT](../../../hardware-tests/esp32s3-tft)
- [Padrão de fontes do display](../../display/DISPLAY_FONT_STANDARD.md)
- [ESP-IDF GPIO documentation](https://docs.espressif.com/projects/esp-idf/en/v5.5.7/esp32s3/api-reference/peripherals/gpio.html)
- [ESP-IDF FreeRTOS documentation](https://docs.espressif.com/projects/esp-idf/en/v5.5.7/esp32s3/api-reference/system/freertos_idf.html)
- [LVGL 9 documentation](https://docs.lvgl.io/9.0/)
- [ESP LVGL Port](https://components.espressif.com/components/espressif/esp_lvgl_port)

---
**Instrução ao OpenCode:** implemente o escopo acima dentro dos limites definidos, inspecionando o estado atual do repositório antes de alterar arquivos. Se encontrar divergência entre este documento e o código/documentação existente, não faça mudanças arquiteturais silenciosas: relate a divergência e proponha a correção.
