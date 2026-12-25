# SDD — Standby e desligamento pelo encoder

- **Issue:** #56
- **Estado:** IMPLEMENTADO; validação física da correção visual ainda pendente
- **Hardware-alvo:** ESP32-S3-WROOM-1 N16R8 + TFT ILI9341 320 × 240
- **Firmware:** somente o modo normal; `CONFIG_YZ_AUDIO_I2S_DIAGNOSTIC` permanece
  fora do fluxo de standby

## 1. Objetivo e fronteiras

Um long press de 6 segundos solicita o encerramento seguro do áudio, apresenta
uma animação de aproximadamente 3 segundos e, somente após a animação e o
cleanup do áudio, entra na tela de relógio em standby. Uma nova rotação ou um
novo ciclo `PRESS + RELEASE` provoca um único `esp_restart()`.

O `standby_controller` coordena estados e eventos, mas não acessa LVGL nem
possui recursos do AudioEngine. A UI é proprietária do LVGL; o AudioEngine é
proprietário do pipeline de áudio.

## 2. Telas LVGL e ownership do display

Existem três telas LVGL distintas:

```text
normal_screen
    └─ interface principal

shutdown_screen
    └─ animação + "Desligando..."

standby_screen
    └─ HH : MM + data + ano + temperatura/pressão
```

A troca é feita exclusivamente na `diagnostic_task`, sob
`lvgl_port_lock()`. A entrada em shutdown e a passagem de shutdown para
standby usam `lv_screen_load_anim()` com `LV_SCREEN_LOAD_ANIM_FADE_IN` por
600 ms. Widgets da tela normal não são desenhados enquanto shutdown ou
standby estão ativos. A tela de animação não contém os widgets do relógio,
eliminando a origem da sobreposição observada.

A Boot Splash desenha diretamente em RGB565 somente antes da inicialização da
UI. Seu lifecycle atômico impede que a task da Splash execute a transição
normal depois de cancelada. Após a criação da UI, o único presenter ativo é o
LVGL.

## 3. Estados

```text
ACTIVE
  └─ LONG_PRESS → SHUTDOWN
       ├─ presentation_started
       ├─ audio_cleanup_started
       ├─ animation_done
       └─ audio_cleanup_done
            └─ WAITING → STANDBY_PRESENTING → STANDBY
                                      └─ STANDBY_PRESENTED

SHUTDOWN → ERROR
  └─ cleanup de áudio falhou ou apresentação não pôde ser confirmada

STANDBY → REBOOT_PENDING
  └─ rotação posterior ou novo ciclo de botão
```

`standby_entry_us` só é registrado depois da confirmação
`STANDBY_PRESENTED`. Eventos com timestamp anterior ou igual são descartados.

## 4. Concorrência

- A animação é atualizada pela task da UI a cada 100 ms.
- A transição shutdown → standby usa o fade nativo do LVGL; a confirmação
  `STANDBY_PRESENTED` ocorre no evento `LV_EVENT_SCREEN_LOADED`, após o fade.
- O cleanup de áudio executa em task própria do coordenador.
- A task de cleanup usa stack de 4096 bytes para preservar o heap interno
  disponível durante a transição; falhas de alocação registram heap livre e
  maior bloco interno.
- A task da UI nunca aguarda AudioEngine.
- O coordenador recebe confirmações por sua fila, sem callbacks bloqueantes de
  LVGL ou do transporte.
- `audio_engine_destroy()` é chamado uma única vez e somente após o lifecycle
  confirmar quiescência.
- Timeout ou erro preserva handles e impede standby.

## 5. Entrada durante Boot Splash

Encoder, Input Service e Application Controller já estão ativos durante a
Splash. Um long press iniciado depois da primeira amostragem do encoder pode
solicitar standby. Uma pressão que já existia antes da primeira amostragem não
gera `BUTTON_PRESSED` retroativo; essa limitação é mantida por decisão de
compatibilidade do driver.

## 6. Relógio e data

O TimeService é a única fonte civil. A UI recebe `struct tm` pelo snapshot,
usa o timezone já configurado e não cria data fictícia.

- Tela normal: `HH:MM`
- Tela standby: `HH : MM`
- Os dois-pontos (`:`) dos dois relógios alternam visibilidade a cada 500 ms,
  usando o mesmo estado de fase e sem criar task adicional.
- Horário inválido: `-- : --`, `DATA INDISPONÍVEL`,
  `AGUARDANDO SNTP`
- A parte inferior do standby apresenta um termômetro colorido com
  `<valor>,<décimo>C` e um gauge colorido com `<valor>hPa`. Os ícones substituem
  os prefixos `T` e `P`.

Mudanças de geração, minuto, dia, mês, ano ou sincronização atualizam o
snapshot apresentado.

## 7. Falhas e observabilidade

O log deve permitir reconstruir a sequência:

```text
long press detected
shutdown presentation started
audio cleanup started
shutdown animation completed
audio cleanup completed
standby presentation confirmed
```

Falha de DNS/TLS/stream não é tratada como sucesso de cleanup. O sistema
permanece em `ERROR` se ainda houver recursos potencialmente ativos; não há
reboot automático nem liberação forçada.

## 8. Maturidade

Build normal, build diagnóstico e testes host-side são verificações
automatizadas. A correção visual e a ausência de travamento no TFT físico
continuam **PENDING** até nova gravação e observação no hardware.
