# Versionamento do firmware

## Identificador

O firmware recebe durante o build um identificador no formato:

```text
<HASH7>-<YYYYMMDD-HHmmssSSS>
```

O hash identifica os sete primeiros caracteres do commit efetivamente usado na
compilação. O timestamp é UTC e possui precisão de milissegundos.

O identificador fica incorporado ao binário e pode ser consultado por:

```c
firmware_version_get();
```

Também estão disponíveis o modo de geração, o commit completo e o timestamp
UTC por meio das funções declaradas em
`components/firmware_version/include/firmware_version.h`.

## Modos de geração

### GitHub Actions

O workflow fornece ao container de build o SHA imutável do merge em
`YZ_FIRMWARE_VERSION_COMMIT_SHA` e o instante `merged_at` do evento de Pull
Request em `YZ_FIRMWARE_VERSION_MERGED_AT`. O SHA é comparado com
`git rev-parse HEAD`; uma divergência interrompe o build.

Builds oficiais usam o modo `github-actions-official`. O timestamp do
identificador é derivado exclusivamente de `merged_at`, convertido para UTC e
truncado para milissegundos. Portanto, repetir o build do mesmo merge produz
o mesmo identificador, independentemente do relógio ou do runner.

Builds de Pull Request usam `github-actions-validation`; eles compilam o
firmware, mas não atualizam a versão oficial.

### Desenvolvimento local

Quando o build não está no GitHub Actions, o modo é
`local-development`. O hash vem do repositório local e o timestamp é gerado
em UTC no momento do build. O modo local não consome `merged_at`.

Builds locais não alteram o README oficial. O modo aparece nos logs e no
manifesto gerado.

## README e artefatos

Após um build oficial bem-sucedido, o workflow lê o manifesto produzido pelo
mesmo build e atualiza somente a seção marcada no `README.md`. O firmware e o
README, portanto, usam o mesmo identificador.

O commit automático de documentação contém `[skip firmware-version]`, evitando
um novo build/publicação recursivo. Esse commit pode ser diferente do commit
de origem identificado pelo firmware; isso é esperado.

## Boot Splash

A Boot Splash continua usando `boot_splash_rgb565.bin` como fundo. O texto
`Versão.: <identificador>` é desenhado sobre a imagem pelo caminho `esp_lcd`,
antes da inicialização da Main UI LVGL. Não há dependência de Git ou Internet
durante a execução do dispositivo.
