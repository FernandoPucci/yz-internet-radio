# SDD — ConfigManager

- **Projeto:** YZ INTERNET RÁDIO
- **Estado:** VALIDATED para persistência, capacidade e recuperação; proteção criptográfica de produção pendente
- **Baseline:** ESP-IDF 5.5.7 / ESP32-S3-WROOM-1 N16R8
- **Componente:** `components/config_manager`

## 1. Objetivo

O ConfigManager é o proprietário da configuração persistente do equipamento.
Ele fornece uma API tipada para o firmware e encapsula completamente a NVS.

O componente não conecta ao Wi-Fi, não executa scan, não controla UI/LVGL e
não conhece WebAdmin, AudioEngine ou o Application Controller concreto.

## 2. Modelo atual

O schema persistido atual é a versão `1` e contém metadados do registro e até
oito perfis Wi-Fi. Nenhum campo de configuração geral ainda foi inventado.
Volume, preferências de interface, relógio e reprodução permanecem fora deste
schema até possuírem requisitos e API próprios.

Cada perfil possui `profile_id` (`uint32_t` estável), SSID, senha, prioridade,
tipo de segurança e indicação de SSID oculto. O SSID é uma sequência de 1–32
bytes brutos, não texto UTF-8 obrigatório. A senha é 0 bytes para rede aberta
ou 8–63 bytes para WPA2-PSK. Perfis com o mesmo identificador ou SSID são
rejeitados.

## 3. API

`config_manager.h` fornece inicialização, status, consulta de perfis sem senha,
cadastro, atualização e remoção.

`config_manager_credentials.h` é um contrato separado para o futuro
`WiFiService`. A senha somente é copiada para um buffer fornecido pelo
chamador. A separação reduz exposição acidental, mas não é uma fronteira
criptográfica dentro do firmware.

Nenhuma API retorna ponteiro para estado interno mutável.

## 4. Persistência NVS

A tabela de partições do firmware contém:

```text
nvs       data/nvs    24 KiB
phy_init  data/phy     4 KiB
config    data/nvs    64 KiB
factory   app/factory  1 MiB
```

O ConfigManager possui exclusivamente a partição `config`.

Namespace:

```text
yz_config
```

Chaves:

```text
slot_a
slot_b
```

A NVS padrão continua separada para usos do ESP-IDF, incluindo dados futuros
do Wi-Fi.

## 5. Snapshots e atomicidade

Cada alteração gera um snapshot completo e grava o slot inativo:

1. copiar o modelo atual;
2. validar o candidato;
3. incrementar `generation`;
4. serializar;
5. gravar e executar `nvs_commit`;
6. reler e validar o slot;
7. substituir o modelo em RAM somente após a verificação.

O snapshot anterior não é apagado pelo ConfigManager. Uma falha de gravação
não substitui o modelo em RAM nem destrói deliberadamente o slot anterior.
A NVS fornece recuperação própria para interrupções; os dois slots, CRC e
generation fornecem seleção adicional. Isso não é declarado como atomicidade
absoluta de Flash.

## 6. Formato serializado

Todos os inteiros são little-endian, independentemente do ABI da estrutura C.

Cabeçalho de 32 bytes:

| Offset | Campo | Tamanho |
|---:|---|---:|
| 0 | magic | 4 |
| 4 | formato do registro | 2 |
| 6 | tamanho do cabeçalho | 2 |
| 8 | schema | 2 |
| 10 | flags/reservado | 2 |
| 12 | generation | 8 |
| 20 | tamanho do payload | 4 |
| 24 | tamanho total | 4 |
| 28 | CRC32 | 4 |

O payload contém seções `type:uint16 + size:uint16 + data`. A seção Wi-Fi
contém contagem e registros variáveis. O tamanho de cada SSID e senha é
armazenado explicitamente.

O CRC é CRC-32/ISO-HDLC: polinômio refletido `0xEDB88320`, inicial
`0xFFFFFFFF`, entrada e saída refletidas e `xorout = 0xFFFFFFFF`. Ele cobre os
primeiros 28 bytes do cabeçalho e o payload.

Antes da desserialização são validados magic, formato, tamanhos, limites,
contagem, seções, campos reservados, CRC e regras semânticas.

`generation` começa em 1 e o maior valor `uint64_t` é o mais recente. Geração
zero é inválida. Empates com conteúdo divergente são tratados como estado
ambíguo, sem sobrescrita automática.

## 7. Schema e recuperação

Não existe migração fictícia. A versão 1 é a primeira versão real; o código
de migração valida a versão e está preparado para transformações futuras.

| Condição | Comportamento |
|---|---|
| NVS vazia | Criar e persistir configuração padrão |
| Um slot válido | Carregar o slot válido |
| Um slot inválido e outro válido | Carregar o válido e reportar recuperação |
| Dois slots inválidos | Usar defaults em RAM e reportar corrupção |
| Schema desconhecido | Usar defaults em RAM e reportar incompatibilidade |
| `NO_FREE_PAGES` | Reportar recuperação necessária; não apagar |
| `NEW_VERSION_FOUND` | Reportar incompatibilidade; não apagar |
| Falha de commit | Manter modelo anterior em RAM |

Não há apagamento automático da partição `config`.
`config_manager_reset_persistent_storage()` é uma operação deliberada de
manutenção e apaga exclusivamente essa partição.

## 8. Concorrência

O serviço utiliza um mutex único para serializar leitura, validação,
serialização, gravação e atualização do modelo em RAM. Não existe tarefa de
background nem fila própria: as operações são síncronas e de baixa frequência.

## 9. Segurança

As consultas comuns nunca retornam senha. Senhas não são registradas, incluídas
em mensagens de erro ou expostas em dumps pelo componente.

Na configuração atual do firmware, as credenciais persistidas **não possuem
proteção criptográfica contra leitura física da Flash**. A flag
`credentials_encrypted` permanece falsa.

Flash Encryption, Secure Boot e NVS Encryption não são habilitados nesta fase
de bancada e nenhuma chave é gravada em eFuse. A proteção definitiva de
produção deverá ser uma etapa específica, com provisionamento por dispositivo,
validação de recuperação e documentação do fluxo de atualização.

## 10. Capacidade e testes

O formato de oito perfis no limite máximo permanece abaixo de 4 KiB por
snapshot. O teste host em `test/run_host_tests.sh` valida round-trip,
SSIDs com bytes não UTF-8, oito perfis, CRC inválido, truncamento e limites.

O teste `hardware-tests/esp32s3-config` foi executado no ESP32-S3-WROOM-1 com:

- oito perfis persistidos;
- recuperação após reabertura do ConfigManager sem apagar a NVS;
- 1000 atualizações alternadas entre os snapshots;
- coleta de estatísticas após o ciclo;
- `used=61`, `free=1955`, `available=1829`, `total=2016`;
- `generation=1034` antes e `generation=2034` depois das atualizações;
- zero erros de gravação e nenhum stack overflow.

O harness foi executado no ESP32-S3-WROOM-1 com desligamento/religamento físico,
recuperação de oito perfis, substituição deliberada do snapshot mais recente e
fallback para a geração 9, seguido de 1000 atualizações até a geração 1009.
Como a placa reporta `ESP_RST_USB` ao reconectar, a remoção física da
alimentação foi confirmada pelo operador. A proteção criptográfica contra
leitura física da Flash continua sendo uma etapa de produção separada.
