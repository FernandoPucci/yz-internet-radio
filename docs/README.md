# Documentação — YZ INTERNET RÁDIO

Este diretório reúne a documentação técnica e arquitetural do projeto. O [README principal](../README.md) apresenta o produto, o estado geral, instruções de build e os principais pontos de entrada.

## Documentos de referência

- [Inventário tecnológico](reference/TECHNOLOGY_INVENTORY.md) — hardware, plataforma, bibliotecas, protocolos, técnicas, ferramentas e maturidade de cada tecnologia.
- [SDD — Arquitetura geral](architecture/SDD.md) — camadas, responsabilidades, ownership, requisitos e contratos arquiteturais.
- [Mapa de GPIOs](hardware/GPIO_MAP.md) — atribuições, estados elétricos e histórico de validação.
- [Arquitetura de Web Radio](architecture/WEB_RADIO_ARCHITECTURE.md) — proposta de catálogo, fontes de estações e pipeline de reprodução.
- [ADR 0001 — Framework de firmware](ADR/0001-framework-de-firmware.md) — decisão por ESP-IDF como framework principal.

## SDDs de subsistemas

- [Display TFT](subsystems/display/SDD.md)
- [Encoder HW-040](subsystems/encoder/SDD.md)
- [ConfigManager](subsystems/config-manager/SDD.md)
- [Áudio / I²S / PCM5102A](subsystems/audio/SDD.md)

## Testes de hardware

O inventário dos projetos ESP-IDF independentes, as regras gerais e os links para os READMEs individuais ficam em [hardware-tests/README.md](../hardware-tests/README.md).

## Manutenção

Quando uma decisão, implementação ou validação mudar, atualize o documento específico e os índices que apontam para ele. Diferencie sempre o que está decidido, implementado, validado e ainda pendente.
