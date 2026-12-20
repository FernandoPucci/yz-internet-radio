# ESP32-S3 ConfigManager capacity test

Este projeto é um teste controlado do backend NVS no ESP32-S3. Ele utiliza
somente SSIDs e senhas sintéticos gerados localmente e nunca deve ser usado
como firmware de produção.

O teste:

1. inicializa o ConfigManager e cria oito perfis no limite do modelo;
2. grava uma fase de teste na NVS padrão e interrompe o programa;
3. aguarda o operador desligar e religar fisicamente a placa;
4. confirma a recuperação dos oito perfis após o power cycle;
5. fecha e reabre o ConfigManager sem apagar a NVS;
6. substitui o snapshot mais recente por um registro inválido e confirma o
   fallback para o snapshot anterior;
7. atualiza snapshots alternadamente por 1000 iterações;
8. consulta estatísticas da partição `config` e valida geração, contagem e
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
