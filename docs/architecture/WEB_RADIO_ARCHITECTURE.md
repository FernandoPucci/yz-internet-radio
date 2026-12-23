# Arquitetura de Web Radio — YZ INTERNET RÁDIO

> **Status:** proposta arquitetural para pesquisa e validação.  
> **Escopo:** descoberta, cadastro, seleção, diagnóstico e reprodução de estações de rádio pela Internet.  
> **Princípio:** separar o catálogo de estações do mecanismo de reprodução de áudio.

## 1. Objetivos

O YZ INTERNET RÁDIO deverá oferecer uma biblioteca de estações mais flexível do que depender de um único diretório. O usuário deverá poder descobrir estações por diferentes fontes, cadastrar URLs diretamente e importar listas de reprodução.

A reprodução deverá priorizar:

- áudio contínuo, sem cortes, estalos ou falhas causadas por starvation do buffer;
- tratamento correto dos protocolos e metadados de streaming;
- isolamento entre tarefas de rede, decodificação, saída I²S e interface gráfica;
- diagnóstico que permita distinguir problemas da emissora/rede de problemas do firmware ou do hardware;
- saída digital I²S estável para o DAC PCM5102A.

A qualidade final deverá ser validada em bancada. A presença do PCM5102A, por si só, não garante reprodução sem falhas: buffering, decoder, escalonamento de tarefas, clocks I²S, DMA, alimentação e circuito analógico também precisam ser avaliados.

## 2. Fontes de estações

O sistema deverá adotar uma arquitetura extensível de provedores de catálogo:

| Fonte | Papel previsto | Observações |
|---|---|---|
| Radio Browser | Descoberta de estações por país, nome, idioma, tag/gênero e outros filtros oferecidos pela API | Primeira integração candidata; permite consultar metadados e URLs de streams |
| SHOUTcast | Compatibilidade com streams e servidores SHOUTcast/DNAS | Distinguir diretórios de descoberta de servidores individuais; aceitar URLs diretas e metadados ICY quando disponíveis |
| Icecast | Compatibilidade com streams Icecast e mountpoints | O acesso a páginas/estatísticas de status depende da configuração do servidor; não presumir que endpoints administrativos sejam públicos |
| Listas M3U / PLS / XSPF | Importação de listas de estações | Validar entradas, URLs e formatos suportados |
| URL personalizada | Cadastro manual de um stream | Deve ser possível salvar, editar, testar e remover estações |

A lista acima representa fontes e formatos a investigar, não uma afirmação de que todos já estejam implementados ou de que exista um diretório público universal para cada tecnologia.

### 2.1 Modelo unificado de estação

Todos os provedores deverão converter seus resultados para um modelo interno comum. Campos candidatos:

- identificador interno;
- nome da estação;
- país, idioma, região e tags, quando disponíveis;
- URL original e URL resolvida do stream;
- homepage e logotipo, quando disponíveis;
- codec/formato declarado;
- bitrate declarado;
- fonte de descoberta;
- estado de favorito;
- último resultado de teste e horário da verificação.

Os campos serão opcionais quando a fonte não os fornecer. O firmware não deverá inventar metadados ausentes.

### 2.2 StationManager

O módulo `StationManager` será responsável por:

- integrar provedores de descoberta;
- pesquisar, paginar e normalizar resultados;
- cadastrar estações por URL;
- importar e validar listas de reprodução;
- manter favoritos e estações locais;
- entregar ao player uma descrição normalizada da estação selecionada.

O `StationManager` **não** deverá abrir o stream, decodificar áudio ou controlar o I²S.

## 3. Arquitetura de reprodução

O módulo `AudioEngine` será independente do catálogo e da interface. O fluxo lógico proposto é:

```text
StationManager / URL selecionada
              |
              v
       Network Stream Client
              |
              v
    HTTP / HTTPS / ICY handling
              |
              v
       Network Input Buffer
              |
              v
       Audio Decoder(s)
              |
              v
      PCM / Audio Processing
              |
              v
        I²S Output + DMA
              |
              v
          PCM5102A
              |
              v
       Saída analógica
```

### 3.1 Separação de tarefas

A implementação deverá avaliar uma arquitetura producer/consumer com responsabilidades separadas:

1. **Network task:** recebe dados do stream e lida com reconexões e timeouts.
2. **Buffer de entrada:** desacopla a variação da rede da velocidade de consumo do decoder.
3. **Decoder task:** consome bytes do buffer e produz amostras PCM.
4. **I²S output:** entrega PCM ao periférico I²S por DMA, sem depender de operações de rede.
5. **UI/control task:** atualiza display e recebe comandos sem bloquear o caminho crítico do áudio.

A distribuição em tarefas, prioridades, tamanhos de stack e afinidade de core deverá ser medida e validada no ESP32-S3. Não definir valores definitivos de buffer ou prioridade sem testes com streams reais.

### 3.2 Buffers e continuidade

Investigar e comparar:

- buffer de rede (jitter/input buffer);
- buffer PCM entre decoder e I²S, se necessário;
- ring buffers e filas com política explícita de overflow/underflow;
- uso de PSRAM para buffers maiores, considerando latência e concorrência;
- tamanho dos blocos DMA do I²S;
- comportamento em reconexões, mudanças de bitrate e streams com taxa variável.

A reprodução não deverá executar operações bloqueantes de Wi-Fi/HTTP, escrita de arquivos, atualização gráfica pesada ou logs excessivos na tarefa responsável pelo I²S.

## 4. Tratamento de HTTP, ICY e metadados

O cliente de stream deverá tratar corretamente:

- redirecionamentos HTTP;
- respostas e cabeçalhos HTTP;
- streams com transferência chunked;
- conexões HTTPS quando suportadas pela configuração de certificados e memória;
- desconexões, timeouts e reconexões;
- identificação do tipo de conteúdo e do codec;
- metadados ICY, quando enviados pelo servidor.

### 4.1 ICY metadata

Alguns streams compatíveis com ICY enviam metadados intercalados aos dados de áudio. O cabeçalho `icy-metaint` informa o intervalo, em bytes de áudio, entre blocos de metadados.

O parser deverá remover os blocos de metadados do fluxo antes de entregar os bytes ao decoder. Os metadados extraídos (por exemplo, título/faixa) poderão ser enviados à interface por um canal separado.

**Critério de correção:** nenhum byte de framing/metadados ICY pode chegar indevidamente ao decoder como se fosse payload de áudio.

## 5. Codecs e compatibilidade

MP3 e AAC são candidatos iniciais para a implementação. A seleção de decoders e bibliotecas deverá considerar licenças, consumo de CPU/RAM, suporte a mudanças de formato e compatibilidade com streams reais.

Para o YZ, MP3 e AAC são candidatos iniciais. Outros codecs deverão ser priorizados conforme demanda, licenças, consumo de CPU/RAM e compatibilidade com streams reais. O decoder deverá informar ao subsistema I²S mudanças de sample rate, número de canais e formato PCM.

## 6. Diagnóstico por estação

Antes ou durante a reprodução, o sistema deverá coletar, quando possível:

- tempo de resolução DNS e conexão;
- tempo até o primeiro byte de áudio;
- status HTTP e redirecionamentos;
- tipo de conteúdo e codec detectado;
- bitrate e sample rate, quando disponíveis ou mensuráveis;
- estado e ocupação do buffer;
- contagem de underflows/overflows;
- reconexões e interrupções;
- erros do decoder;
- parâmetros efetivos de saída I²S.

A interface de diagnóstico deverá ajudar a separar quatro classes de problema:

1. origem/servidor do stream;
2. rede Wi-Fi e transporte;
3. buffering/decoder/firmware;
4. I²S, DAC, alimentação e cadeia analógica.

Não apresentar bitrate, latência ou qualidade como valores confirmados quando forem apenas estimativas ou metadados declarados pelo servidor.

## 7. Diretrizes de implementação

A arquitetura deverá ser desenvolvida e validada de forma independente, com base em documentação pública dos protocolos, bibliotecas selecionadas e testes reproduzíveis no hardware do YZ INTERNET RÁDIO.

As decisões de implementação deverão registrar:

- biblioteca e versão utilizadas para transporte HTTP/HTTPS;
- estratégia e dimensões dos buffers;
- decoder e formatos efetivamente suportados;
- configuração do periférico I²S e DMA;
- política de reconexão e recuperação de erros;
- métricas coletadas durante os testes de estabilidade.

Nenhuma escolha de biblioteca, tamanho de buffer, prioridade de tarefa ou configuração elétrica deverá ser considerada definitiva antes de testes no ESP32-S3 com o PCM5102A.

### 3.3 HTTPS antes do pipeline de áudio

Para o endpoint HTTPS atualmente utilizado, a conexão é dividida em duas
fases dentro da sessão:

1. `StreamTransport` cria o cliente, realiza DNS/TCP/TLS, valida a cadeia
   usando o certificate bundle e busca os headers HTTP;
2. somente após o handshake concluído o `AudioEngine` cria decoder, I²S/DMA e
   buffers; então o transporte é autorizado a ler o corpo do stream.

Essa ordem reduz as alocações concorrentes durante a verificação RSA/MPI sem
desabilitar a validação de certificados, trocar HTTPS por HTTP ou alterar os
alocadores do Mbed TLS. O cliente e a conexão continuam sob ownership
exclusivo do `StreamTransport`.

O firmware registra snapshots de heap antes/depois do cliente HTTP, após o
handshake, após decoder/I²S/buffers, em PLAYING e após cleanup. A confirmação
quantitativa no ESP32-S3 ainda requer execução física; builds não substituem
essa medição.

## 8. Plano de validação

A validação deverá ocorrer por etapas, com logs e métricas reproduzíveis:

1. Reproduzir um stream HTTP MP3 conhecido e estável.
2. Medir conexão, tempo até primeiro áudio e ocupação do buffer.
3. Executar teste prolongado e registrar underflows, reconexões e erros.
4. Repetir com AAC e streams de diferentes bitrates/sample rates.
5. Testar redirecionamentos, HTTPS e transferência chunked.
6. Testar parsing ICY e confirmar que metadados não contaminam o áudio.
7. Introduzir degradação controlada de Wi-Fi para avaliar tolerância do buffer.
8. Atualizar display e painel Web durante reprodução contínua, verificando que não causam interrupções.
9. Comparar saída I²S/PCM5102A com uma referência de áudio e inspecionar ruído, clipping, dropout e estabilidade.

### Critérios de aceitação

- Reprodução prolongada sem underflows audíveis em condições de rede definidas e reproduzíveis.
- Nenhuma corrupção de áudio causada por metadados ICY.
- Reconexão previsível após falha de rede ou servidor.
- Interface e painel Web não bloqueiam a reprodução.
- Diagnóstico identifica a etapa em que ocorreu uma falha.
- Saída I²S permanece estável durante mudanças suportadas de stream.

Os limites numéricos de duração, latência, ocupação mínima do buffer e taxa aceitável de falhas serão definidos após a primeira medição em hardware.

## 9. Referências para estudo

- [Radio Browser API](https://api.radio-browser.info/)
- [Radio Browser — documentação e projeto](https://www.radio-browser.info/)
- [Icecast — documentação oficial](https://icecast.org/docs/)
- [SHOUTcast — documentação](https://www.shoutcast.com/)
- [Arduino Audio Tools](https://github.com/pschatzmann/arduino-audio-tools)
- [ESP32-MiniWebRadio](https://github.com/schreibfaul1/ESP32-MiniWebRadio)
- [PCM5102A — Texas Instruments](https://www.ti.com/product/PCM5102A)

---

**Nota de status:** este documento registra a arquitetura proposta e os critérios de validação. Não representa funcionalidades já implementadas nem decisões de hardware/firmware definitivamente congeladas.
