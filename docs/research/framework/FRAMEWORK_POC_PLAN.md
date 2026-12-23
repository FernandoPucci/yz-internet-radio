# Plano de prova de conceito — Arduino-ESP32 × ESP-IDF

- Status: planejamento; ainda não executado
- Issue: [#1](https://github.com/FernandoPucci/yz-internet-radio/issues/1)

## 1. Objetivo

Comparar as alternativas A (Arduino principal), B (ESP-IDF nativo) e C (ESP-IDF + Arduino componente) no mesmo hardware e sob a mesma carga, reduzindo o risco da escolha da plataforma.

## 2. Hardware de referência

- ESP32-S3-WROOM-1 N16R8: 16 MB Flash e 8 MB PSRAM.
- DAC PCM5102A.
- Alimentação estável e documentada.
- Ligações I²S validadas em bancada; GPIOs serão registrados após confirmação física.
- Rede Wi-Fi e roteador constantes durante a rodada comparativa.
- Saída analógica acessível para avaliação com instrumento ou interface de áudio.

Registrar revisão da placa, módulo, periféricos, tensão, fonte e cabeamento.

## 3. Provas mínimas por alternativa

### PoC-0 — Build e inventário
- Criar projeto mínimo e fixar toolchain/framework.
- Registrar versões, configuração, dependências e comandos de build.
- Fazer build limpo e registrar tamanho de flash, RAM estática e artefatos.
- Confirmar detecção e uso de PSRAM.

### PoC-1 — I²S isolado
- Gerar PCM determinístico (tom de teste e/ou arquivo PCM conhecido).
- Transmitir áudio estéreo via I²S ao PCM5102A.
- Começar com formato e taxa comuns a todas as alternativas.
- Registrar clock, tamanho/quantidade de DMA buffers, erros de escrita e duração.
- Repetir em taxa adicional somente após baseline estável.

### PoC-2 — Decoder sem rede
- Decodificar o mesmo arquivo MP3 e AAC local, se suportado.
- Entregar PCM ao mesmo módulo I²S.
- Medir CPU, heap interno, PSRAM, tempo de decode e continuidade.
- Documentar tarefas e comunicação do PCM.

### PoC-3 — Stream HTTP/HTTPS
- Reproduzir URL de teste controlada e conhecida.
- Registrar DNS, conexão, primeiro byte, status HTTP, redirects, content-type e codec.
- Testar HTTPS com verificação de certificado habilitada.
- Testar chunked quando o servidor de teste oferecer esse modo.
- Testar stream ICY e verificar que metadados não chegam ao decoder.

### PoC-4 — Concorrência e falhas
- Manter TFT/encoder ou carga equivalente ativa durante reprodução.
- Simular perda e retorno de Wi-Fi.
- Observar buffer, reconexão, memória e falhas I²S.
- Confirmar que logging e atualização da interface não bloqueiam áudio.

### PoC-5 — Estabilidade
- Executar teste de pelo menos 8 horas após a fase funcional.
- Registrar métricas em intervalos regulares e eventos de falha.
- Repetir após cold boot para reduzir efeitos de estado residual.
- Documentar limitações e falhas reproduzíveis.

## 4. Métricas obrigatórias

- Framework, versão, commit, toolchain e configurações.
- Tamanho de firmware e uso estático de memória.
- Heap interno livre, menor heap livre e maior bloco livre.
- PSRAM livre e alocações relevantes.
- CPU por tarefa quando mensurável.
- Ocupação mínima/média/máxima dos buffers de rede e PCM.
- Número de underruns/overruns e erros I²S.
- Erros de rede, HTTP/TLS, decoder e reconexões.
- Tempo até primeiro áudio e duração sem interrupção.
- Observações de ruído, clipping, dropout e estabilidade analógica.

Não inferir qualidade de áudio somente por logs ou audição subjetiva. Sempre que possível, registrar saída analógica com sinal de referência e avaliar dropout, clipping, ruído e distorção com procedimento repetível.

## 5. Controle de variáveis

- Fixar versões e dependências.
- Usar o mesmo stream e janela de teste.
- Não alterar fonte, volume, cabos ou roteador entre comparações.
- Documentar diferenças de biblioteca/decoder que tornem a comparação assimétrica.
- Repetir testes e registrar falhas.
- Manter logging fora do caminho crítico do áudio.

## 6. Segurança e licenças

- Identificar licença de cada repositório e dependência.
- Verificar redistribuição e atribuição.
- Não incluir credenciais Wi-Fi, tokens ou certificados privados.
- Usar certificados de teste apropriados; não desabilitar validação TLS para mascarar problemas.

## 7. Critério de conclusão

A PoC termina quando as três alternativas tiverem resultados suficientes para comparação, ou quando uma alternativa for eliminada com evidência documentada. A decisão final será registrada em ADR. Não incorporar código experimental ao firmware principal sem revisão e decisão explícita.

## 8. Template de relatório por execução

| Campo | Resultado |
|---|---|
| Alternativa | |
| Data | |
| Hardware/revisão | |
| Framework/versão | |
| Toolchain | |
| Bibliotecas/versões | |
| Commit | |
| Caso de teste | |
| Configuração | |
| Heap interno inicial/mínimo/final | |
| PSRAM inicial/mínimo/final | |
| Buffer min/médio/max | |
| Underruns/overruns | |
| Erros HTTP/TLS/decoder/I²S | |
| Tempo até primeiro áudio | |
| Duração | |
| Qualidade de saída/instrumento | |
| Falhas e logs | |
| Conclusão | |
