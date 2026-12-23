# Matriz comparativa — plataforma de firmware

- Data: 14/12/2026
- Estado: preliminar; depende de revisão documental e PoC
- Relacionado: [Issue #1](https://github.com/FernandoPucci/yz-internet-radio/issues/1)
- Documento-base: [FRAMEWORK_EVALUATION.md](FRAMEWORK_EVALUATION.md)

## 1. Alternativas

| ID | Alternativa | Descrição |
|---|---|---|
| A | Arduino principal | Arduino-ESP32 como framework principal e fluxo de build compatível |
| B | ESP-IDF nativo | Aplicação e componentes diretamente sobre ESP-IDF |
| C | Híbrido | Projeto ESP-IDF com Arduino-ESP32 integrado como componente |

## 2. Matriz de avaliação

Legenda: F = forte pela documentação/ecossistema; A = adequado, com ressalvas; C = condicional; ? = exige investigação ou teste. Não é pontuação final.

| Dimensão | A — Arduino | B — ESP-IDF | C — Híbrido | Evidência / pergunta para PoC |
|---|---:|---:|---:|---|
| Começar rapidamente | F | C | A | Tempo até primeiro protótipo |
| Build reproduzível e Kconfig | A | F | F | Rebuild limpo documentado |
| Controle de componentes | A | F | F | Isolamento e fixação de versões |
| I²S TX e DMA | A | F | F | PCM contínuo, erros e underruns |
| Wi-Fi/HTTP/TLS | A | F | F | Stream HTTP/HTTPS sob carga |
| Buffering e memória | A | F | F | Heap, PSRAM, maior bloco e ocupação |
| Decoders MP3/AAC | F* | ? | A* | Compatibilidade real da biblioteca |
| Streams ICY/playlists | F* | ? | A* | Parsing e streams de teste |
| Instrumentação de áudio | A/? | F | F | Métricas sem bloquear áudio |
| Display/encoder/sensores | F | A | F | Drivers do hardware escolhido |
| Integração de libs Arduino | F | C | F* | Compilar dependência candidata |
| Complexidade de integração | F | A | C | Esforço e falhas encontradas |
| Risco de versão | A | A | C | Build fixado e atualização |
| Manutenção | A | F | A | Cadência, releases e compatibilidade |
| Testes automatizados | A | F | F | Testes host-side e em hardware |

*Favorável apenas porque há bibliotecas candidatas com recursos declarados; precisa ser confirmado para a versão e configuração exatas. Não significa que todo o ecossistema funcione automaticamente.*

## 3. Critérios ponderados propostos

Pontuar somente após coletar evidências:
- 0: não atende ou falha em critério eliminatório.
- 1: atende parcialmente, com risco alto ou workaround importante.
- 2: atende com limitações aceitáveis.
- 3: atende bem, com evidência reproduzível.
- N/A: não aplicável; justificar.

Pesos iniciais (soma 100):

| Critério | Peso |
|---|---:|
| Continuidade/robustez e controle do pipeline de áudio | 25 |
| Compatibilidade de codecs e protocolos | 15 |
| Memória, PSRAM e estabilidade sob carga | 15 |
| Observabilidade, diagnóstico e recuperação | 15 |
| Manutenção, versões e build reproduzível | 10 |
| Integração de periféricos e interface | 10 |
| Custo de implementação e complexidade | 10 |
| **Total** | **100** |

Fórmula: nota ponderada = soma(nota do critério × peso) / 3. Resultado percentual. A nota não substitui critérios eliminatórios.

## 4. Critérios eliminatórios

1. Compilação reproduzível para ESP32-S3 N16R8.
2. Saída estéreo I²S estável para PCM5102A.
3. Reprodução HTTP e HTTPS com recuperação controlada.
4. ICY metadata/framing não pode chegar incorretamente ao decoder.
5. Métricas mínimas de rede, buffer, decoder e I²S observáveis.
6. Sem travamento ou crescimento contínuo de memória durante teste prolongado.
7. Licenças e dependências compatíveis com a distribuição planejada.

## 5. Regras para comparação justa

- Mesma placa, módulo, DAC, alimentação e cabeamento.
- Mesma emissora/arquivo de referência e casos de teste.
- Versões de framework, toolchain, bibliotecas e configurações fixadas.
- Separar teste I²S (PCM local) do teste de streaming (rede + decoder).
- Não comparar biblioteca pronta em uma alternativa com código incompleto em outra sem identificar a assimetria.
- Registrar diferenças inevitáveis e esforço de integração.
- Repetir testes; uma execução isolada não comprova estabilidade.
- Manter logs e métricas fora do caminho crítico de áudio.

## 6. Registro de evidências

| ID | Evidência | A — Arduino | B — IDF | C — Híbrido |
|---|---|---|---|---|
| E01 | Build limpo e tamanho do binário | Pendente | Pendente | Pendente |
| E02 | PCM local → I²S → PCM5102A | Pendente | Pendente | Pendente |
| E03 | HTTP MP3 contínuo | Pendente | Pendente | Pendente |
| E04 | HTTPS MP3 contínuo | Pendente | Pendente | Pendente |
| E05 | ICY metadata removido do payload | Pendente | Pendente | Pendente |
| E06 | Reconexão após perda de Wi-Fi | Pendente | Pendente | Pendente |
| E07 | TFT/encoder/sensores concorrentes | Pendente | Pendente | Pendente |
| E08 | Teste prolongado e estabilidade de memória | Pendente | Pendente | Pendente |
| E09 | Métricas e diagnósticos acessíveis | Pendente | Pendente | Pendente |
| E10 | Licenças, dependências e manutenção | Pendente | Pendente | Pendente |

## 7. Resultado

Nenhuma alternativa foi pontuada ou aprovada ainda. O preenchimento depende dos documentos de referência e dos resultados reais da prova de conceito.
