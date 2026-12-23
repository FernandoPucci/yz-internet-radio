# ESP32-S3 ConfigManager capacity test

[← Inventário central de Hardware Tests](../README.md)

Este projeto é um teste controlado do backend NVS no ESP32-S3. Ele utiliza
somente SSIDs e senhas sintéticos gerados localmente e nunca deve ser usado
como firmware de produção.

O teste:

1. inicializa o ConfigManager e confirma defaults com NVS vazia;
2. executa inclusão e consulta de perfil;
3. fecha/reabre o ConfigManager e confirma a consulta persistida;
4. atualiza o perfil, fecha/reabre e confirma os novos dados;
5. remove um perfil, fecha/reabre e confirma que ele não reaparece;
6. reinsere o perfil para restaurar oito perfis no limite do modelo;
7. grava uma fase de teste na NVS padrão e interrompe o programa;
8. aguarda o operador desligar e religar fisicamente a placa;
9. confirma a recuperação dos oito perfis após o power cycle;
10. fecha e reabre o ConfigManager sem apagar a NVS;
11. substitui o snapshot mais recente por um registro inválido e confirma o
   fallback para o snapshot anterior;
12. atualiza snapshots alternadamente por 1000 iterações;
13. consulta estatísticas da partição `config` e valida geração, contagem e
   estado do storage.

O fault injection substitui deliberadamente o blob mais recente depois de um
commit, simulando um slot que ficou ilegível durante uma interrupção. Ele não
habilita Flash Encryption, Secure Boot nem qualquer provisionamento de eFuse.

Na primeira execução, aguarde a mensagem `turn board power OFF`. Remova a
alimentação física, aguarde alguns segundos, religue a placa e abra novamente o
monitor. Em algumas placas ESP32-S3 o reset após reconectar USB aparece como
`ESP_RST_USB`; nesse caso o harness aceita o motivo, mas a remoção física deve
ser confirmada pelo operador. Não use apenas reset por software entre as duas
fases.

Para iniciar uma rodada limpa após recompilar o harness, use `erase-flash`
antes da primeira fase. Não apague a Flash entre a mensagem de desligamento e
o religamento.

Executar a partir deste diretório:

```bash
source /home/fernando/.espressif/v5.5.7/esp-idf/export.sh
idf.py set-target esp32s3
idf.py build
idf.py -p <PORTA> flash monitor
```

O teste deve ser executado em uma placa de bancada dedicada. Se for necessário
recomeçar com NVS vazia, apagar explicitamente a partição `config` usando o
procedimento de manutenção documentado; não transformar esse apagamento em
comportamento normal do ConfigManager.

## Referências do projeto

- [SDD do ConfigManager](../../docs/subsystems/config-manager/SDD.md) — contrato, formato persistido, recuperação e limites.
- [Issue #2 — ConfigManager](https://github.com/FernandoPucci/yz-internet-radio/issues/2).
- [Mapa de GPIOs](../../docs/GPIO_MAP.md) — referência central de atribuições de hardware (este teste não atribui GPIOs).
- [ESP-IDF v5.5.7 — NVS](https://docs.espressif.com/projects/esp-idf/en/v5.5.7/esp32s3/api-reference/storage/nvs_flash.html).
