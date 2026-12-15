# ADR 0001 — Framework do firmware

- Status: Proposto / decisão pendente
- Data: 14/12/2026
- Decisores: mantenedor do projeto
- Issue: [#1](https://github.com/FernandoPucci/yz-internet-radio/issues/1)

## Contexto

O YZ INTERNET RÁDIO utiliza ESP32-S3-WROOM-1 N16R8, PCM5102A por I²S, reprodução de streams de Internet, display TFT, encoder, BME280 e painel Web. Continuidade do áudio, uso controlado de RAM/PSRAM, observabilidade e manutenção são requisitos importantes.

## Alternativas

1. Arduino-ESP32 como framework principal.
2. ESP-IDF nativo.
3. ESP-IDF com Arduino-ESP32 como componente.

## Decisão

**Ainda não tomada.** Não iniciar implementação definitiva dos subsistemas dependentes do framework antes da conclusão da pesquisa, comparação e PoC descritas em:
- [FRAMEWORK_EVALUATION.md](../FRAMEWORK_EVALUATION.md)
- [FRAMEWORK_COMPARISON_MATRIX.md](../FRAMEWORK_COMPARISON_MATRIX.md)
- [FRAMEWORK_POC_PLAN.md](../FRAMEWORK_POC_PLAN.md)

## Consequências esperadas

A escolha afetará estrutura do repositório, sistema de build, dependências, drivers, APIs de rede, estratégia de áudio, testes e manutenção. A decisão final deverá registrar benefícios, custos, riscos aceitos e plano de migração, se aplicável.

## Evidências necessárias para aprovar

- Pesquisa documental com fontes primárias e versões fixadas.
- Matriz comparativa revisada.
- PoCs reproduzíveis nas alternativas tecnicamente viáveis.
- Resultados dos testes de I²S, decoder, streaming, rede, memória e estabilidade.
- Verificação de licenças e manutenção das bibliotecas selecionadas.

## Histórico

| Data | Alteração |
|---|---|
| 14/12/2026 | ADR criado como pendente; sem escolha prematura de framework. |
