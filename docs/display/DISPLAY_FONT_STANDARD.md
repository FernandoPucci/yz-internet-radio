# Padrão de fontes do display TFT

- **Status:** definido após validação visual no ILI9341 e integrado à prova LVGL
- **Escopo:** firmware isolado do display e tela principal
- **Orientação:** landscape, 320 × 240
- **Framework:** ESP-IDF 5.5.7, sem LVGL nesta etapa

## Padrão aprovado

| Uso | Família | Estilo | Tamanho inicial |
|---|---|---|---:|
| Texto normal | Liberation Sans | Regular | 16 px |
| Informação destacada | Liberation Sans | Bold | 20 px |
| Emissora e placeholder principal | Liberation Sans | Bold | 28 px |
| Ênfase | Liberation Sans | Bold Italic | 18 px |
| Cabeçalhos e destaques maiores | DejaVu Sans | Bold | 11–20 px |

O cabeçalho `FONT GALLERY` foi aprovado como referência visual para títulos e
destaques. A fonte usada nele é **DejaVu Sans Bold**.

## Regras de uso

- `Liberation Sans` é a família padrão da interface.
- `Bold` deve ser reservado para emissora, estado de reprodução e valores
  prioritários.
- `Bold Italic` deve ser usado com moderação para assinatura ou ênfase.
- `DejaVu Sans Bold` fica reservado para cabeçalhos e elementos de identidade.
- O cabeçalho compacto de uma linha usa DejaVu Sans Bold 11 px para acomodar
  relógio, título e leituras ambientais em 320 px.
- Os glifos devem ser rasterizados fora do firmware e convertidos para bitmap.
- A cobertura deve incluir caracteres portugueses, por exemplo:
  `Á À Ã Â É Ê Í Ó Ô Õ Ú Ü Ç ç`.
- A integração LVGL das fontes foi realizada separadamente na branch
  `feature/issue-7-main-ui`.

## Validação

O projeto isolado mantém uma galeria RGB565 temporária com as quatro amostras
aprovadas. Ela é exibida após a splash para permitir nova conferência visual no
display físico.

Na UI LVGL, os glifos são gerados fora do firmware com `lv_font_conv`, em 4 bpp,
mantendo ASCII e os caracteres portugueses aprovados. A galeria permanece
disponível para o bring-up, mas não é embutida no firmware da UI.
