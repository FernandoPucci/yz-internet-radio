# ESP32-S3 ConfigManager capacity test

Este projeto é um teste controlado do backend NVS no ESP32-S3. Ele utiliza
somente SSIDs e senhas sintéticos gerados localmente e nunca deve ser usado
como firmware de produção.

O teste:

1. inicializa o ConfigManager;
2. cria oito perfis no limite do modelo;
3. fecha e reabre o ConfigManager sem apagar a NVS;
4. confirma a recuperação dos oito perfis;
5. atualiza snapshots alternadamente por 1000 iterações;
6. consulta estatísticas da partição `config`;
7. valida geração, contagem de perfis e estado do storage.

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
