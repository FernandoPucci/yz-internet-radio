# Validação — Issue #56 Standby

## Estado atual

**Correção implementada, validação física pendente.**

O defeito registrado foi:

- sobreposição de `Desligando...` com `DATA INDISPONÍVEL` e outros elementos;
- permanência aparente na tela de desligamento;
- necessidade de distinguir falha/espera segura do AudioEngine de deadlock.

A fotografia mencionada no relatório ainda não está disponível como arquivo no
workspace. Quando fornecida, deve ser preservada em
`docs/subsystems/standby/evidence/issue56-visual-defect.jpg` sem edição.

## Correções verificadas por código

- [x] três telas LVGL separadas: normal, shutdown e standby;
- [x] troca de tela sob `lvgl_port_lock()`;
- [x] widgets de relógio ausentes da tela de animação;
- [x] confirmação de apresentação, animação e standby;
- [x] fade de 600 ms entre shutdown e standby;
- [x] cleanup de áudio em task independente;
- [x] timeout/erro de áudio impede standby;
- [x] Boot Splash usa lifecycle atômico de cancelamento;
- [x] relógio normal sem espaços: `HH:MM`;
- [x] relógio standby com espaços: `HH : MM`;
- [x] dois-pontos dos relógios piscando sincronizados a cada 500 ms;
- [x] temperatura e pressão com ícones coloridos na parte inferior do standby;
- [x] labels ambientais do standby sem prefixos `T` e `P`;
- [x] stack da task de cleanup reduzida para 4096 bytes;
- [x] build diagnóstico sem integração funcional de standby.

## Verificações automatizadas

| Verificação | Resultado |
|---|---|
| Firmware normal ESP-IDF 5.5.7 | PASS |
| Firmware diagnóstico `CONFIG_YZ_AUDIO_I2S_DIAGNOSTIC=y` | PASS |
| Contratos host-side do TimeService | PASS |
| Formatação host-side da UI existente | PASS |
| Validação física após a correção | PENDING |

Os resultados físicos não devem ser marcados como PASS sem log serial e
observação direta no TFT.

## Procedimento físico

1. Gravar o firmware normal no ESP32-S3.
2. Capturar o monitor serial desde o boot.
3. Confirmar a tela normal, o relógio `HH:MM` e o pisca-pisca do `:`.
4. Manter o botão pressionado por 6 segundos.
5. Confirmar somente a tela de animação, sem data ou widgets da tela normal.
6. Confirmar `shutdown animation completed`.
7. Confirmar `audio cleanup completed` ou o estado de erro correspondente.
8. Confirmar `standby presentation confirmed`.
9. Verificar relógio `HH : MM`, o pisca-pisca do `:` a cada 500 ms, data e ano.
10. Verificar os ícones e valores de temperatura/pressão na parte inferior.
11. Girar o encoder e confirmar um único reboot.
12. Repetir usando `PRESS + RELEASE` e confirmar um único reboot.
13. Repetir durante a Boot Splash.

## Cenários de falha

- stream sem DNS;
- conexão TLS recusada;
- áudio em reprodução;
- áudio já parado;
- cleanup além do timeout;
- fila de eventos com rotação acumulada;
- release do long press após a entrada em standby;
- horário ainda inválido;
- virada de minuto, dia, mês e ano.

## Evidência a registrar

Para cada teste físico registrar:

- commit/build do firmware;
- versão do ESP-IDF;
- data e hora do teste;
- configuração usada;
- log serial completo do ciclo;
- foto ou vídeo do TFT quando houver defeito;
- heap interno, maior bloco DMA e PSRAM;
- watchdog/reset inesperado;
- resultado observado e limitações.

Até essa repetição, o defeito visual é considerado corrigido por inspeção de
código e build, mas não validado fisicamente.
