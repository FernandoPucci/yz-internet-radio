# ADR 0001 — Framework do firmware

- Status: **Aceito**
- Data da decisão: 20/12/2026
- Decisores: mantenedor do projeto
- Issue: [#1](https://github.com/FernandoPucci/yz-internet-radio/issues/1)

## Contexto

O YZ INTERNET RÁDIO utiliza ESP32-S3-WROOM-1 N16R8, PCM5102A por I²S, reprodução de streams de Internet, display TFT, encoder, BME280 e painel Web. Continuidade do áudio, uso controlado de RAM/PSRAM, observabilidade e manutenção são requisitos importantes.

## Decisão

Adotar **ESP-IDF como framework principal do firmware**.

A arquitetura deverá permanecer aberta à integração híbrida com Arduino-ESP32 como componente do ESP-IDF, caso uma necessidade técnica concreta — por exemplo, uma biblioteca ou subsistema cuja reutilização seja vantajosa — justifique essa integração.

A opção híbrida é uma possibilidade condicionada a avaliação técnica, não uma dependência nem o padrão inicial do projeto. Qualquer adoção deverá:
- apresentar a necessidade e o benefício esperado;
- verificar compatibilidade entre versões de ESP-IDF e Arduino-ESP32;
- delimitar ownership de periféricos, inicialização e recursos;
- avaliar impacto em build, memória, concorrência, manutenção e testes;
- registrar a decisão e suas consequências em ADR complementar ou revisão deste ADR.

## Baseline e evidências

- ESP-IDF é o framework principal definido para a arquitetura e para o firmware integrado.
- ESP-IDF 5.5.7 foi utilizado nos hardware tests de display e encoder e está comprovado nesses projetos.
- A baseline do firmware integrado foi fixada em **ESP-IDF 5.5.7** na revisão arquitetural de 20/12/2026 e será aplicada pela Issue #22.
- A versão do toolchain e as dependências exatas devem ser registradas no projeto integrado para garantir builds reproduzíveis. Alterar a baseline exige justificativa técnica e revisão documental.
- Os SDDs dos subsistemas display e encoder documentam implementações e validações realizadas com ESP-IDF.
- A avaliação documental e a matriz comparativa permanecem como material de referência para decisões futuras; não constituem um gate para reabrir a escolha já tomada.

## Alternativas consideradas

1. Arduino-ESP32 como framework principal.
2. ESP-IDF nativo.
3. ESP-IDF com Arduino-ESP32 integrado como componente, quando necessário.

A alternativa 1 não será adotada como baseline. A alternativa 3 permanece permitida mediante justificativa e avaliação, conforme os critérios acima.

## Consequências

- A estrutura principal do firmware será organizada como projeto ESP-IDF baseado em componentes.
- APIs nativas ESP-IDF/FreeRTOS serão preferidas quando atenderem aos requisitos.
- Bibliotecas Arduino não estão proibidas, mas sua inclusão deverá ser avaliada individualmente e não poderá introduzir dependência implícita do framework Arduino como arquitetura principal.
- Build, versões, dependências e configuração deverão ser reproduzíveis.
- Os hardware tests existentes permanecem como projetos isolados e evidências dos subsistemas já validados.

## Histórico

| Data | Alteração |
|---|---|
| 14/12/2026 | ADR criado como pendente, mantendo três alternativas em avaliação. |
| 20/12/2026 | Decidido ESP-IDF como framework principal, com abertura condicionada ao uso híbrido ESP-IDF + Arduino como componente quando houver necessidade técnica justificada. |
| 20/12/2026 | Fixada ESP-IDF 5.5.7 como baseline do firmware integrado, por ser a versão comprovada nos hardware tests de display e encoder; mudanças exigem justificativa e validação. |
