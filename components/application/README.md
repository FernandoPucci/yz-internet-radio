# Application Controller

O contrato e as decisões do Discovery do Gate 4B-1 estão documentados em
[`docs/subsystems/application-discovery/SDD.md`](../../docs/subsystems/application-discovery/SDD.md).

O Controller coordena a pesquisa através de `application_discovery_backend_t`;
não conhece HTTP, JSON nem a implementação `radio_browser_t`. Páginas são
temporárias, opacas e liberadas pelo backend que as criou. O firmware compõe o
backend concreto em `firmware/main/app_main.c`.

Os testes host-side específicos estão em
`test/test_application_discovery.c` e usam um backend fake determinístico.
