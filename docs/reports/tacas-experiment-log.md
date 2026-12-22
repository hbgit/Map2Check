# Registro de mini-rodadas — linha TACAS

Uma entrada por mini-rodada de testes, na ordem em que foram feitas. Cada entrada tem
o que mudou, a configuração, os dados brutos, a comparação com a rodada anterior
relevante e a leitura. Os números aqui são **diagnóstico** (amostras pequenas, uma ou
poucas execuções); a avaliação de cada versão é a execução sequencial completa, feita
depois do merge.

Ambiente comum: imagem `map2check-dev:aflpp` (Dockerfile.dev com AFL++ 4.40c), host
WSL2. Build da v15 = `develop` em `415032766`, no mesmo container.

---

## R1 — tacasv1: smoke do AFL++ (2026-09-26)

- **Mudança:** LibFuzzer → AFL++ 4.40c (persistente, PCGUARD), 1 instância.
- **Config:** 4 programas mínimos, `--timeout 30`.
- **Dados:**

| programa | esperado | resultado |
|---|---|---|
| reach `x != 0` (a semente já causa crash) | FAILED | FAILED 3/3 (1 timeout no dry-run por core dump do WSL em outra execução) |
| reach `1000<x<1100` | FAILED | FAILED |
| reach seguro | ≠FAILED | UNKNOWN |
| KLEE-only `x == 123456` | FAILED | FAILED |

- **Leitura:** o pipeline AFL++ funciona de ponta a ponta. Veja R2 para a força de busca.

## R2 — tacasv1: v15 × AFL++ (PCGUARD puro), 11 programas (2026-09-26)

- **Config:** 11 programas mínimos (reach, assert, memtrack, memcleanup, overflow;
  bugs e variantes seguras), `--timeout 30`, 1 execução.
- **Só-fuzzer:** v15 LibFuzzer **7/9** bugs × AFL++ **3/9**.
- **Híbrido:** vereditos idênticos à v15 nos 11 programas, todos corretos.
- **Leitura:** sem CmpLog, o AFL++ não resolve comparações (`x == 123456`) que o
  `-use_value_profile` do LibFuzzer resolve → motivou R3.

## R3 — tacasv1: CmpLog e reset do índice (2026-09-26)

- **Mudança:** binário CmpLog (`-c`) + índice de leitura zerado a cada `__AFL_LOOP` +
  remoção do `-V` (relógio do WSL2 volta até 1,1 s em 20 s e encerrava o AFL++).
- **Config:** 8 programas com bug, 3 execuções cada, só-fuzzer, `--timeout 30`.

| configuração | bugs achados |
|---|---|
| v15 LibFuzzer (value profile, 8 jobs) | 20/24 |
| AFL++ + CmpLog, índice preservado | 8/24 |
| AFL++ + CmpLog, índice zerado | **17/24** |

- **Comparação com R2:** o AFL++ foi de 3/9 (um terço) para 17/24 (~71%); a v15 fez 20/24.
- **Híbrido (11 programas):** idêntico à v15, todos corretos.
- **Leitura:** o reset do índice é o que faz o CmpLog funcionar. O AFL++ ainda perde bugs
  guardados por faixa estreita (`5000<x<5100`): o CmpLog propõe os limites da faixa.

## R4 — tacasv2a: diagnóstico do slicing (2026-09-26)

- **Amostra:** 12 tarefas de Cover-Error que a v15 cobria sem slice e perdia com slice
  (9 ECA, 3 outras). Build tacasv1, 300 s, TestCov 300 s, 1 execução por braço.

| braço | cobertas |
|---|---|
| controle (sem slice) | 11/12 |
| slice como estava | 6/12 |
| slice `-cutoff-diverging=false` | 10/12 |
| slice sem cutoff + nondets como critério | 10/12 (único a cobrir `floppy`) |

- **Achados:** o cutoff insere `exit(0)` sem `!dbg` → o KLEE aborta com "Broken module";
  o slicer remove leituras nondet → a suíte desalinha no programa original.

## R5 — tacasv2a: implementação final (2026-09-27)

- **Mudança:** cutoff desligado + nondets (lista fixa + extraídas do IR) como critério +
  `--slice` em assert.
- **Mesma amostra de R4:** controle **12/12**, slice **12/12**; `floppy` FAILED + COVERED.
- **Comparação com R4:** slice 6/12 → 12/12. O slice terminou antes do controle em 5 das
  9 ECA (ex.: `Problem17_label55` FAILED em 51 s × UNKNOWN em 137 s no controle).
- **Testes:** integração 23/23, ctest 10/10, etapa TestCov da CI 16/16, 5/5, 6/6.

## R6 — tacasv2b: sondagem do slicing após a instrumentação (2026-09-27)

- **Config:** programas de MemSafety do SV-COMP, `--memtrack`, `*-output.bc`
  (instrumentado), critério = todas as `map2check_*` + nondets, entrada
  `__map2check_main__`, `-cutoff-diverging=false --statistics`.

| programa | linhas | instruções antes → depois | observação |
|---|---|---|---|
| busybox `basename-2.i` | 1602 | 2985 → 2373 (−20%), blocos 144 → 90 | < 1 s |
| memsafety-cve `admesh.i` | 159 | 598 → 589 (−1,5%) | < 1 s |
| ldv-memsafety `ArraysOfVariableLength2.c` | 43 | — | slicer falha em `llvm.stacksave` (VLA) → volta ao programa inteiro |

- **Leitura:** a abordagem é viável e barata; a redução é modesta. Decisão: abordagem 1 do
  2b (fatiar após a instrumentação).

## R7 — tacasv2c: sondagem do slicing para overflow (2026-09-27)

- **Achado de código:** o `OverflowPass` também instrumenta com chamadas de runtime
  `map2check_binop_{add,sub,mul,sdiv,srem,…}` (`OperationsFunctions.hpp`). O mecanismo do
  2b (fatiar o `-output.bc` com todo `map2check_*` como critério) cobre overflow sem lógica
  nova — só o gating.
- **Config:** tarefas NoOverflows do SV-COMP, `--check-overflow`, mesmo comando de R6.

| programa | linhas | chamadas `binop` | instruções antes → depois | funções |
|---|---|---|---|---|
| busybox `chgrp-incomplete-2.i` | 2509 | 23 | 927 → 487 (**−47%**) | 18 → 10 |
| bitvector `byte_add-2.i` | 134 | 16 | 452 → 442 (−2%) | 4 → 4 |
| nla-digbench `bresenham-ll_unwindbound20.c` | 52 | 30 | 175 → 150 (−14%) | 4 → 1 |
| goblint `04-mutex_07-ps_nr.c` | 42 | 2 | 46 → 40 (−13%) | 2 → 2 |

- **Comparação com R6 (memória):** a redução em overflow é maior no programa grande
  (−47% × −20% no busybox de memória). Faz sentido: o critério de overflow são só as
  operações aritméticas instrumentadas, enquanto o de memória são todos os acessos.
- **Leitura:** o 2c deve ser uma extensão pequena do 2b (gating + testes + avaliação em
  CASTLE CWE-190, Juliet CWE-190 e NoOverflows do SV-COMP).

## R8 — tacasv2b: CASTLE completo, controle × slice (2026-09-27)

- **Config:** build 2b (`feat/tacas-slicing-mem`, AFL++ + CmpLog), CASTLE-C250 completo
  (119 casos no escopo), 300 s, `EXTRA_FLAGS=""` × `--slice`. O slice só atua em
  memtrack/memcleanup nesta build (overflow e assert-mode seguem as regras anteriores).

| braço | TP | TN | FN | FP | UNKNOWN | TIMEOUT |
|---|---|---|---|---|---|---|
| v15 (referência) | 54 | 44 | 14 | 1 | 2 | 4 |
| tacasv1 controle | 53 | 44 | 14 | 1 | 7 | 0 |
| tacasv2b slice | 54 | 44 | **15** | 1 | 5 | 0 |

- **Mudanças controle → slice:**
  - `125-3` (memtrack): UNKNOWN em 203 s → **TP em 1,5 s**.
  - `787-2` (memtrack): UNKNOWN em 2,4 s → **FN (TRUE errado)** em 58 s. **Defeito:** o
    estouro acontece dentro de `strcpy` (libc). No controle, o AFL++ viu o crash e o KLEE
    acusou "out of bound pointer" (UNKNOWN honesto); no slice, a chamada a `strcpy` foi
    removida — ela não alimenta nenhuma chamada `map2check_*` e o slicer trata funções
    externas como só-leitura dos argumentos — e o programa virou "seguro".
- **Comparação com a v15:** o controle da tacasv1 perde o TP `125-3` (vira UNKNOWN) e
  troca 4 TIMEOUT por UNKNOWN (o `-V` removido na R3 mudou a forma de terminar).
- **Tempo (memtrack+memcleanup):** mediana 58,1 s × 58,3 s; soma 3432 s × 3377 s.
- **Leitura:** o slicing de memória como implementado **introduz TRUE errado** quando o
  bug está dentro de uma função externa. Correção necessária antes de qualquer conclusão
  (ver R8b).

## R9 — tacasv2b: SV-COMP MemSafety + MemCleanup, controle × slice (2026-09-27)

- **Config:** `build_corpus.py --property memsafety --per-category 10` (50 tarefas:
  Arrays, Heap, LinkedLists, Other, Juliet) e `memcleanup` (10), 120 s, mesmo build de R8.

| memsafety | correct-true | correct-false | wrong-true | wrong-false | unknown | error |
|---|---|---|---|---|---|---|
| controle | 18 | 15 | 2 | 5 | 8 | 2 |
| slice | 20 | 16 | **4** | **6** | 3 | 1 |

- **Mudanças controle → slice:**
  - ganhos: `coreutils od_…_1229` TIMEOUT → FALSE-DEREF correto; `memsafety-ext2/
    optional_data_creation_test04-2` e `forester-heap/sll-buckets-1` UNKNOWN → TRUE correto;
  - **erros novos:** `memsafety-cve/frr.i` e `memsafety-cve/pacparser.i` UNKNOWN → **TRUE
    errado**; `busybox sleep-3.i` UNKNOWN → **FALSE-MEMTRACK errado**.
- **MemCleanup:** idêntico nos dois braços (5 correct-false, 2 correct-true, 2 wrong-true,
  1 error); tempo mediano 13 s → 8,5 s.
- **Redução de instruções (memsafety):** mediana 3%, máximo 90% (45 fatias).
- **Erros já presentes no controle:** 2 wrong-true e 5 wrong-false vêm da própria
  tacasv1, não do slicing (a analisar à parte).
- **Leitura:** mesmo padrão de R8 — ganhos reais, mas TRUE errado novo. Hipótese: as
  mesmas chamadas externas removidas. Correção: toda função **externa** (declarada, sem
  corpo) passa a ser critério nos modos pós-instrumentação.

## Dois defeitos de corretude achados por R8/R9 (2026-09-27)

1. **Chamadas externas removidas pela fatia** (slicing, 2b): um erro de memória dentro de
   `strcpy`/`memcpy`/… não alimenta nenhuma chamada `map2check_*`, e o slicer trata funções
   externas como só-leitura → a chamada saía da fatia e o programa virava "seguro".
   **Correção:** toda função declarada sem corpo é critério nos modos pós-instrumentação.
2. **KLEE parado pelo próprio timer virava TRUE** (verdict, pré-existente na tacasv1 e na
   v15): `--max-time` sai com 0, como uma exploração completa; se um caminho curto gravou
   NONE, a resposta era TRUE. Reproduzido **sem slicing** (null deref alcançável → TRUE).
   O slicing só o expôs (fatias menores deixam o KLEE chegar ao próprio timer).
   **Correção:** KLEE com "HaltTimer invoked" conta como timeout; violação registrada é
   mantida, o resto é UNKNOWN.

As rodadas R8–R13 foram medidas **antes** de uma ou das duas correções: valem como
diagnóstico, não como comparação final (ver R14).

## R9b — MemSafety com a correção 1 (2026-09-27)

| memsafety | correct-true | correct-false | wrong-true | wrong-false | unknown | error |
|---|---|---|---|---|---|---|
| controle (R9) | 18 | 15 | 2 | 5 | 8 | 2 |
| slice R9 | 20 | 16 | 4 | 6 | 3 | 1 |
| slice R9b | 21 | 13 | **4** | 5 | 7 | 0 |

- `frr.i` e `pacparser.i` continuaram TRUE errado → investigação levou ao defeito 2
  (KLEE: "HaltTimer invoked", 0 caminhos completos, 2453 parciais, e mesmo assim TRUE).
- `busybox sleep-3.i` segue FALSE-MEMTRACK errado com slice (UNKNOWN no controle) — em aberto.
- MemCleanup: idêntico ao controle.

## R10 — Juliet escopo C, 1 arquivo/família, controle × slice (build 2b sem as correções)

| braço | TP | TN | FN | FP | UNKNOWN | TIMEOUT | ERROR |
|---|---|---|---|---|---|---|---|
| controle | 143 | 341 | 117 | 12 | 98 | 91 | 40 |
| slice | 133 | 343 | **169** | 12 | 72 | 88 | 25 |

- **Regressão:** FN (vulnerável → TRUE) +52, concentrada em CWE-121 (10 → 44) e CWE-122
  (9 → 26); 74 casos mudaram de classe.
- **Confirmação das correções:** 5 casos que viraram FN, rodados de novo com o build
  corrigido: os 5 passam de TRUE (errado) para UNKNOWN.
- Tempo mediano igual (13,3 s × 13,5 s).

## R11 — CASTLE, build 2c (com a correção 1, sem a 2), controle × slice

- Controle e slice **idênticos**: TP 53, TN 44, FN 14, FP 1, UNKNOWN 7 (overflow: TP 10,
  TN 8, FN 2 nos dois braços).
- **Comparação com R8:** o `787-2` saiu do TRUE errado (R8) para UNKNOWN; o ganho `125-3`
  de R8 não se repetiu.

## R13 — SV-COMP NoOverflows, 10 por categoria (Main, BusyBox), controle × slice

- Controle: 4 correct-true, 16 unknown. Slice: 5 correct-true, 15 unknown. **Zero erros.**
- Ganho: `loop-zilu/benchmark18_conjunctive.i` UNKNOWN → TRUE correto.
- Redução de instruções: mediana 10,2%, máximo 36,7%. Tempo mediano 12 s × 29,5 s.
- **Comparação com R7:** confirma que overflow tem redução maior que memória, mas nesta
  amostra quase tudo é UNKNOWN nos dois braços (orçamento de 120 s).

### Nota — `busybox sleep-3.i` (FALSE-MEMTRACK errado só com slice)

Não é defeito do slicing. Sem slice, o KLEE nem linka ("Linking globals named 'getopt':
symbol multiply defined" — o programa e a uClibc definem `getopt`/`getopt_long`) → UNKNOWN.
A fatia remove essas definições não usadas, o KLEE roda e acusa vazamento. Renomeando os
símbolos em conflito e rodando **sem slice**, o resultado também é FALSE-MEMTRACK: é um
falso positivo pré-existente do memtrack, que o controle escondia por não conseguir rodar.
Em aberto como defeito do memtrack (fora do escopo do slicing).

## R14 — rodada consolidada, controle × slice, com as duas correções (2026-09-27)

- **Build:** `feat/tacas-slicing-overflow` (2b + 2c + correções 1 e 2), os dois braços no
  mesmo build. Slicing ativo para reach, assert, memtrack, memcleanup e overflow.
- **Posterior à R14 (revisão final):** os intrínsecos de memória (`llvm.memcpy/memset/
  memmove`) passaram a ser critério e a fatia é recusada se o IR instrumentado não puder
  ser lido. Isso só acrescenta critério; o braço slice de MemSafety foi refeito em R14b.

| corpus | controle | slice | mudanças |
|---|---|---|---|
| CASTLE (119) | TP 53, TN 44, FN 14, FP 1, UNK 6, ERR 1 | **idêntico** | nenhuma; tempo mediano 56,8 × 57,0 s |
| MemSafety SV-COMP (50)* | 33 corretos, wrong-true 2, wrong-false 3 | 33 corretos, **wrong-true 1**, wrong-false 4 | 4 casos (abaixo) |
| MemCleanup (10) | 6 corretos | **idêntico** | tempo mediano 14 × 8 s |
| NoOverflows (20) | 4 corretos, 16 unknown | **idêntico** | — |
| Juliet escopo C (842) | TP 141, FN 117, TN 342, FP 12, UNK 100, TO 93, ERR 37 | TP 141, **FN 117**, TN 342, FP 12, UNK 90, TO 93, ERR 47 | 12 casos, todos CWE-121 |

\* reclassificado: as tarefas `Juliet_Test` do SV-COMP não declaram subpropriedade e o
classificador contava todo FALSE nelas como errado (corrigido: "any").

- **MemSafety, as 4 mudanças:** `csplit` FALSE-DEREF correto → TIMEOUT (perda);
  `CWE122 …rand_18_bad` **TRUE errado → FALSE-DEREF correto** (ganho); `CWE127 memmove`
  ERROR → UNKNOWN; `busybox sleep-3` UNKNOWN → FALSE-MEMTRACK (falso positivo pré-existente
  do memtrack, exposto porque a fatia deixa o KLEE linkar — ver nota acima).
- **Juliet, as 12 mudanças (CWE-121):** 2 UNKNOWN → TP (ganho); 2 TP → ERROR e 8 UNKNOWN
  → ERROR. Os TP perdidos eram detecções **acidentais**: o `memcpy` estoura a pilha e
  sobrescreve um ponteiro vizinho ("Reference to pointer was lost"); a fatia muda o
  layout da pilha e o acidente some — o memtrack não confere limites dentro da libc.
  Resultado honesto (UNKNOWN), classificado ERROR pelo runner do Juliet por causa do
  `KLEE: ERROR` do `memcpy`.
- **Comparação com R8–R13:** o TRUE errado que o slicing introduzia sumiu (Juliet FN 169
  na R10 → 117 = controle; CASTLE 787-2 e memsafety-cve frr/pacparser resolvidos). O
  controle também mudou por causa da correção 2: MemSafety correct-true 18 (R9) → 15,
  porque três TRUE "de sorte" (KLEE parado pelo timer) agora saem UNKNOWN.
- **Leitura:** nos corpora atuais o slicing é **neutro** em acertos, com trocas pontuais
  (ganhos e perdas em números iguais) e **sem TRUE errado novo**; fica mais rápido em
  MemCleanup. Os programas são pequenos e a fatia tem pouco a cortar (MemSafety: redução
  mediana 3%). O ganho medido de verdade desta linha está nas correções de corretude que o
  slicing expôs.

## R14b — MemSafety/MemCleanup, braço slice com o build final (2026-09-27)

- **Mudança desde R14:** intrínsecos de memória (`llvm.memcpy/memset/memmove`) como
  critério e recusa da fatia quando o IR instrumentado não pode ser lido (revisão final).
  Mesmas tarefas e controle de R14; classificação com a regra "any" do Juliet.

| memsafety (50) | correct-true | correct-false | wrong-true | wrong-false | unknown | error |
|---|---|---|---|---|---|---|
| controle (R14) | 15 | 18 | 2 | 3 | 9 | 3 |
| slice (R14) | 15 | 18 | 1 | 4 | 10 | 2 |
| **slice (R14b)** | 15 | **19** | **1** | 4 | 9 | 2 |

- **Controle → R14b:** `CWE122 …rand_18_bad` TRUE errado → FALSE-DEREF correto (ganho);
  `CWE127 memmove` ERROR → UNKNOWN; `busybox sleep-3` UNKNOWN → FALSE-MEMTRACK (falso
  positivo pré-existente do memtrack). A perda do `csplit` de R14 não se repetiu.
- **MemCleanup:** idêntico ao controle; tempo mediano 14 s → 7 s.
- **Leitura:** com o build final, o slicing de memória fica **34 × 33 corretos** e
  **1 × 2 TRUE errados** contra o controle nesta amostra — ligeiramente melhor, e sem
  nenhum erro novo atribuível à fatia.

## R15 — amostra Test-Comp: tacasv2 (develop) × v15, Cover-Error (2026-09-28)

- **Config:** build da `develop` depois do merge de #69/#68/#70/#71; `build_corpus.py
  --property cover-error --per-category 20` (213 tarefas, **todas pareadas** com a
  campanha v15 — amostragem aninhada), 300 s, TestCov 300 s, 3 shards por braço.
  Controle = híbrido sem slice (tacasv1 + correções); slice = `--slice`.

| braço | cobertas | TRUE errado | FALSE errado | tempo mediano |
|---|---|---|---|---|
| v15 controle | 111 | **27** | 0 | 43 s |
| v15 slice | 108 | 15 | 0 | — |
| **R15 controle** | **129** | **5** | 0 | **5 s** |
| R15 slice | 126 | 4 | 0 | 7 s |

- **Controle × v15:** +18 cobertas (+16%); pares discordantes 20 × 2 (só R15 × só v15).
  Por categoria (v15 → R15): ProductLines 14 → 20, Loops 13 → 16, Arrays 15 → 18,
  ECA 2 → 5, Sequentialized 0 → 2; Heap 19 → 18 (única perda).
- **TRUE errado 27 → 5:** a correção "KLEE parado pelo timer não é prova" confirmada em
  escala — a v15 respondia TRUE em 27 de 212 tarefas com bug.
- **Slice × controle:** 126 × 129 (pares discordantes 3 × 6) — empate técnico, leve
  desvantagem. TRUE errado 4 × 5: o slice elimina 2 (`pals_lcr…`) e introduz 2
  (`float-benchs/cast_union_tight.c`, `loops/insertion_sort-1-2.c`); 4 ERROR (ECA,
  ~330 s, sem suíte) só no slice.
- **Em aberto:** os 4–5 TRUE errados restantes (`seq-mthreaded/pals_*`,
  `float-benchs/sin_interpolated_index-1.c`, e os 2 do slice) e os 4 ERROR do slice.

### R15 — Cover-Branches, controle × v15 (mesma rodada)

- 120 tarefas (10 por categoria), todas pareadas com a v15; só o braço controle (o
  slicing não atua em Cover-Branches).
- **Cobertura média: v15 48,0% × R15 47,7%** — neutra. Melhor em 6 tarefas, pior em 3,
  igual em 111. Recursive 51,9 → 45,0% (a única queda relevante); XCSP 74,2 → 77,7%.
- Validação do TestCov mais limpa: VALIDATED 116 (v15: 107), VALIDATED_ABORTS 3 (v15: 10),
  TESTCOV_ERROR 1 (v15: 3). Tempo mediano 183 × 195 s.
- **Leitura:** o AFL++ não muda a cobertura de ramos nesta amostra; o ganho da tacasv2
  está no Cover-Error.

## R18 — validação da correção do abort() nos TRUE errados da R15 (2026-09-29)

- **Config:** `build_abort` (commit 1eb8a30b9), 300 s, as tarefas com TRUE errado da R15:
  6 no braço controle (sem slice), 2 no braço slice (`--slice`). Manifests
  `tacas-results/r18-{ctrl,slice}.tsv`.

| tarefa | braço | R15 | R18 |
|---|---|---|---|
| pals_lcr.4.1 | controle | TRUE errado | FAILED/COVERED (83 s) |
| pals_lcr-var-start-time.4.2 | controle | TRUE errado | FAILED/COVERED (175 s) |
| pals_STARTPALS_Triplicated.1 | controle | TRUE errado | FAILED/COVERED (9 s) |
| pals_floodmax.3.1 | controle | TRUE errado (R16) | FAILED/COVERED (24 s) |
| pals_floodmax.3.4 | controle | TRUE errado | UNKNOWN (256 s) |
| sin_interpolated_index-1 | controle | TRUE errado | **TRUE errado** (59 s) |
| cast_union_tight | slice | TRUE errado | FAILED/COVERED (1 s) |
| insertion_sort-1-2 | slice | TRUE errado | **TRUE errado** (3 s) |

- **Leitura:** 6 de 8 TRUE errados eliminados (5 viraram FAILED coberto, 1 UNKNOWN).
  `cast_union_tight` também era abort inline, não defeito do slice. Restam 2 com causa
  diferente: `sin_interpolated_index-1` (controle) e `insertion_sort-1-2` (slice) — investigar.

### R18 — causa dos 2 TRUE errados restantes (2026-09-29)

Reproduzidos à mão (`build_abort`, 300 s). **Causa comum:** o KLEE sai com 0 quando a fila
esvazia, e o frontend lia isso como exploração completa — mas nos dois casos ele tinha
**descartado caminhos**:

- `sin_interpolated_index-1` (controle): `silently concretizing (reason: floating point)
  expression (ReadLSB w64 0 non_det_double) to value 0` — o KLEE 3.1 não tem double
  simbólico; 1 caminho, "completo", TRUE.
- `insertion_sort-1-2` (slice): o VLA `int v[SIZE]` gerou `concretized symbolic size` e
  `null page access` — 2 estados mortos por erros do próprio KLEE (`partially completed
  paths = 2` no `info`), TRUE.

**Correção:** `kleeDroppedPaths()` generaliza o `kleeHaltedOnTimer`: HaltTimer, qualquer
"silently concretizing" em `warnings.txt`, ou `partially completed paths > 0` → a execução
é tratada como timeout (violação registrada vale; senão UNKNOWN). Revalidação: `sin` → **FAILED** numa execução e UNKNOWN noutra (o AFL++ da fase 1 acha ou
não o 180.0; sem `--seed-exchange` não há fase 3 — a frase anterior dizia o contrário e
estava errada), `insertion_sort` --slice → **UNKNOWN**. Nunca TRUE. Integração 40/40 (§30 nova: double concretizado; vermelha no
`build_seeds`, verde no novo). Uma §31 (abort dentro do `assert` da libc) foi descartada:
passava também no binário antigo — esse caminho não gera TRUE errado.

**Custo esperado:** programas com float/VLA que o KLEE "provava" passam a UNKNOWN. Medir
TRUE corretos no SV-COMP (R17) — é o preço da solidez.

## R16 — `--seed-exchange` (3a) × controle R15, Cover-Error (2026-09-29)

- **Config:** `build_seeds` (3a + revisão, **sem** as correções do abort e dos caminhos
  descartados — mesma base de veredito que o controle R15), `--seed-exchange`, amostra
  `r15-ce.tsv` (213, todas pareadas), 300 s, 3 shards.

| braço | cobertas | TRUE errado | ERROR | tempo mediano |
|---|---|---|---|---|
| R15 controle | 129 | 5 | 0 | 5 s |
| **R16 seeds** | **148** | 7 | 0 | 6 s |

- **+19 cobertas (+15%)**, pares discordantes **21 × 2**. Por categoria (controle → seeds):
  Sequentialized 2 → 8, XCSP 7 → 13, ECA 5 → 8, Recursive 7 → 9, ControlFlow 3 → 4,
  BitVectors 7 → 8; as demais iguais. Perdas: 2 ECA (`Problem13_label54`,
  `Problem10_label12`).
- **TRUE errado 7:** todos da família `pals_*` (abort inline) e `sin_interpolated_index-1`
  (double concretizado) — os dois defeitos que esta branch já corrige (1eb8a30b9,
  4c16013bc). O braço seeds expõe mais deles porque a fase 3 do AFL++ não roda depois de
  uma "prova" do KLEE.
- **Leitura:** a troca de sementes é o maior ganho medido na linha TACAS até aqui. A
  rodada limpa (R19, build final nos dois braços) confirma sem os TRUE errados.
- Cover-Branches do R16 ainda rodando.

### Correção da correção — poda por assunção não é caminho descartado (2026-09-29)

A primeira versão do `kleeDroppedPaths` lia `partially completed paths > 0` no `info`. Esse
contador inclui os caminhos **podados por assunção**: `klee_assume(0)` num caminho já falso
é um erro do KLEE (`user.err`, "invalid klee_assume call (provably false)"), e até
`klee_silent_exit` conta como parcial (medido num programa mínimo: os dois dão
`partially completed paths = 1`). Resultado: **nenhum programa com `assume_abort_if_not`
ou abort inline podia mais ser provado** — o §29 `safe.c` ia de TRUE para UNKNOWN.

Correção: `nondet_assume` (KLEE) poda com `klee_silent_exit(0)`, que não deixa arquivo; e
os caminhos descartados passam a ser lidos pelo que cada estado morto deixa no disco —
qualquer `*.err` ou `*.early` —, além do HaltTimer e do "silently concretizing". O §29
agora exige TRUE. `sin` e `insertion_sort` seguem sem TRUE errado (UNKNOWN; o segundo por
`ptr.err`).

**Efeito na R19:** o `install_r19` tem a versão com o contador. Em Test-Comp isso não muda
a cobertura (o veredito não pontua), só impede o `provedSafe` de encerrar a execução mais
cedo em programas com assunções. A R17 (SV-COMP, onde TRUE pontua) precisa do build
corrigido.

### R16 — Cover-Branches, `--seed-exchange` × controle R15 (2026-09-29)

- Mesma config da R16 Cover-Error (`build_seeds`), amostra `r15-cb.tsv` (120, pareadas).
- **Cobertura média: controle 47,7% × seeds 49,7%** (+2,0 p.p.); melhor em 26 tarefas, pior
  em 9. Tempo mediano 195 → 160 s.
- Por categoria (controle → seeds): ControlFlow 41,3 → 57,9, BitVectors 65,7 → 73,7,
  Recursive 45,0 → 53,0; **Loops 67,1 → 60,8** (uma tarefa: `geo2-ll_unwindbound50`
  −62,5 p.p.), XCSP 77,7 → 75,0 (`AllInterval-011` −27 p.p.).
- TestCov: VALIDATED 118 (R15: 116), VALIDATED_ABORTS 1 (3).
- **Leitura:** diferente da tacasv2 (neutra em CB), a troca de sementes melhora a cobertura
  de ramos, apesar de a suíte de CB sair só do KLEE — o KLEE semeado explora ramos que o
  controle não alcançava. As duas quedas grandes ficam para a R19 confirmar (ruído do
  fuzzer × efeito real).

## R17 — SV-COMP MemSafety/MemCleanup/NoOverflows, control × seeds × alternate (2026-09-29)

- **Config:** `install_r19` (commit 8c70e5a73), manifests regenerados com `build_corpus.py`
  (memsafety 10/categoria = 50, memcleanup 10, overflow 10/categoria = 20), 120 s.

| memsafety (50) | correct-true | correct-false | wrong-true | wrong-false | unknown | error |
|---|---|---|---|---|---|---|
| control | 10 | 19 | 2 | 3 | 10 | 6 |
| seeds | 10 | 20 | 1 | 3 | 10 | 6 |
| alternate | 9 | 20 | 1 | 3 | 10 | 7 |

- MemCleanup (10): control 6 corretos, seeds 6, alternate 6. NoOverflows (20): control e
  seeds 2 correct-true + 17 unknown; alternate idem (2 + 17 + 1 error) — os três iguais.
- **wrong-true comum aos três:** `CWE121…CWE193_char_declare_cpy_07_bad`. Causa: o modelo
  `ldv_strcpy` copia `strlen` bytes (sem o terminador) e o estouro real é a **leitura** em
  `printf("%s")` — que o KLEE executa como **chamada externa** (a uClibc do KLEE declara
  `printf` sem defini-lo: `calling external: printf(...)`), fora de qualquer checagem, e o
  memtrack não confere argumentos `%s`. Lacuna de solidez pré-existente; correção em
  aberto: checar a string de cada `%s` (e `puts`/`str*`) antes da chamada.
- **wrong-true só no control:** `CWE122…CWE129_rand_18_bad` — os braços com sementes o
  acham (FALSE correto).
- **Os 6 `error` são do classificador, não da ferramenta:** as tarefas
  `array-memsafety/*-alloca` têm `alloca` de tamanho não determinístico; o AFL++ acha um
  crash (pilha estourada), o replay imprime "Segmentation fault", e
  `verdict_classifier.sh` conta isso como falha — embora o Map2Check termine com UNKNOWN
  (o KLEE concretiza o tamanho → `model.err` → caminho descartado).
- **Leitura:** as sementes não pioram nada em SV-COMP e ganham 1 FALSE e eliminam 1 TRUE
  errado; a alternância perde 1 TRUE correto frente ao control (a estagnação corta o KLEE
  — o preço previsto na revisão).

## R19 — Test-Comp, parcial (2026-09-29)

- **Cover-Error, 171 tarefas pareadas nos 4 braços principais** (o shard 0 do braço seeds
  perdeu 42 tarefas por um incidente de escrita e está sendo completado):

| braço | cobertas | TRUE errado | ERROR | tempo mediano |
|---|---|---|---|---|
| R15 control (referência) | 101 | 5 | 0 | 6 s |
| control | 101 | **0** | 0 | 3 s |
| **seeds** | **120** | 0 | 0 | 5 s |
| alternate | 118 | 0 | 0 | 14 s |
| slice | 102 | 0 | 2 | 4 s |

- seeds × control: **+20 −1**; alternate × control: +17 −0; alternate × seeds: +4 −6;
  slice × control: +3 −2.
- **TRUE errado zerado em todos os braços** (eram 5 no control R15): as correções do abort e
  dos caminhos descartados confirmadas em escala.
- Braços slice-light/o2/ntscd/ptafs e Cover-Branches ainda rodando.

### R19 — diagnóstico das perdas de `--alternate-engines` (2026-09-29)

Contra o braço seeds, a alternância perde 6 e ganha 2; 5 das perdas são eca-*. Reproduzido
em `eca-rers2012/Problem06_label05.c` (300 s):

- **A troca KLEE → AFL++ estava limitada** aos 64 vetores mais recentes do KLEE. No braço
  seeds, a fase 3 do AFL++ recebe todos (4676), e o dry run dela encontra vetores que,
  completados com zeros depois do fim, chegam ao `reach_error` (`sig:06`, crashes com
  `op:dry_run`). É isso que cobre essas tarefas eca-* que o KLEE sozinho deixa UNKNOWN.
  O limite descartava justamente esses vetores. Ele tinha vindo de um laço cuja calibração
  nunca terminava, problema já resolvido com a leitura de zeros.
- **Cada fase do AFL++ recompilava os 3 binários:** ~24 s por fase em eca-*.
- **A estagnação fixa de 15 s cortava o AFL++ em ~17 s**, onde o híbrido fixo dava 60 s.

**Correção** (`fix(hybrid): the fuzzer gets all of KLEE's vectors, built once, with growing
patience`): sem limite na troca, cache dos binários por execução (`<hash>.build/`, também
beneficia a fase 3 do braço seeds) e paciência do AFL++ dobrando por rodada.
`Problem06_label05`: UNKNOWN → **FAILED em 157 s** (seeds: 281 s). Remedição na R23.

## R19 — resultado (2026-09-29)

**Cover-Error, 213 tarefas** (linhas filtradas pelo shard; os shards afetados pelo incidente
do descritor 3 foram completados com `-resume`):

| braço | cobertas | % | TRUE errado | ERROR | vs control | tempo mediano |
|---|---|---|---|---|---|---|
| control | 128 | 60,1 | 0 | 0 | — | 3 s |
| **seeds** | **151** | **70,9** | 0 | 0 | **+23 −0** | 5 s |
| alternate | 148 | 69,5 | 0 | 0 | +20 −0 | 9 s |
| slice | 128 | 60,1 | 0 | 4 | +3 −3 | 4 s |
| slice-light | 127 | 59,6 | 0 | 4 | +3 −4 | 4 s |
| slice-o2 (207) | 128 | 61,8 | 0 | 4 | +5 −3 | 4 s |
| slice-ntscd (181, parcial) | 113 | 62,4 | 0 | 4 | +2 −1 | 5 s |
| slice-ptafs (155, parcial) | 90 | 58,1 | 0 | 4 | +1 −3 | 5 s |

- **TRUE errado 0 em todos os braços** (R15 control: 5). As correções de veredito se
  confirmam em escala.
- **Sementes: +23 −0** contra o control, o melhor resultado da linha TACAS. Alternância:
  +20 −0. As 5 perdas eca-* dela frente ao seeds têm causa achada e corrigida (ver o
  diagnóstico acima); a remedição fica para a R23.
- **Slicing:** as variantes não mudam o quadro (±3). Nenhuma supera o slice simples com
  margem, e nenhum knob é promovido por enquanto. Os 4 ERROR de ECA continuam: o cache do
  2d eliminou o refatiamento, mas o passo do slice ainda levava 105 s (regex sobre o IR,
  ~45 s fora de qualquer orçamento) e as 3 compilações do AFL++ somavam até 0,75T.
  Correções: varredura sem regex e um orçamento único para as compilações.
  `Problem102_label34` com `--slice`: ERROR → UNKNOWN em 307 s.

**Cover-Branches, 120 tarefas:**

| braço | cobertura média | melhor / pior que o control |
|---|---|---|
| control | 44,7% | — |
| seeds | 46,1% | 31 / 13 |
| **alternate** | **50,3%** (119) | **43 / 5** |

- **A alternância é o melhor braço em Cover-Branches** (+5,6 p.p.), o que se explica pelas
  várias fases do KLEE, cada uma alimentada pelo corpus do fuzzer. O control da R19 (44,7%)
  ficou abaixo do da R15 (47,7%) na mesma amostra. A carga da máquina foi maior (11
  contêineres e falta de memória no fim), e isso pesa em Cover-Branches, que usa o
  orçamento inteiro.

## R21 — checagem de `%s` e correção do classificador, SV-COMP (2026-09-29)

- `install_r21`, control, contra a R17 control.
  - **MemSafety:** o CWE193 cpy bad foi de TRUE errado para **FALSE correto**. Os 6
    `error` das tarefas alloca viraram `unknown` (classificador corrigido).
  - **Falso positivo novo:** `CWE121…dest_char_declare_cpy_01_good` foi de TRUE correto
    para FALSE-DEREF errado. O `ldv_strcpy` do SV-COMP copia `strlen` bytes sem o
    terminador, e o terminador do buffer da versão good é um byte **não inicializado**:
    para o gabarito do SV-COMP ele é zero; numa execução nativa ou no KLEE (que preenche
    `alloca` com um padrão diferente de zero) não é.
  - **MemCleanup:** os 2 `error` viraram `unknown`.
- **Decisão:** a checagem de `%s` fica atrás de `MAP2CHECK_CHECK_CSTRINGS=1`, desligada
  por padrão, até ser medida numa amostra maior do Juliet (1 acerto × 1 erro em 50 não
  basta; pelos pesos do SV-COMP compensaria, mas não com essa amostra).
- **Incidente de harness (descritor 3):** o laço do harness lê o manifest pelo fd 3, e os
  filhos o herdavam, inclusive o programa analisado via chamadas externas do KLEE. O offset
  andou sob o laço: o shard 0 da R24 parou em 29 de 71, e o shard 0 do seeds da R19 recebeu
  linhas do shard 1. Os filhos agora rodam com o fd 3 fechado.

## INV-1 — `--add-invariants`: crab-llvm antigo × Clam (2026-09-30)

**Pergunta:** o `--add-invariants` do crab-llvm "funcionava", e o do Clam "não é a mesma
coisa"?

**O que se descobriu sobre o motor antigo** (release v7.3.1 do SV-COMP 2020, que roda em
`python:2.7-slim` com o clang do LLVM 6 embutido):
- Houve **duas configurações**.
  - Até 18/10/2018: `--crab-track=arr --crab-add-invariants=after-load`. Os invariantes
    saíam como `verifier.assume`, o NonDetPass os mapeava para `map2check_crab_assume`, e
    eles chegavam ao KLEE como `klee_assume`.
  - A partir da v7.3 (SV-COMP 2019 e 2020): `--crab-track=num
    --crab-add-invariants=block-entry --crab-promote-assume`. O `promote` emite
    `llvm.assume`, que o NonDetPass não mapeia e que o KLEE ignora (testado no KLEE 2.1 do
    release e no 3.1, com e sem `--optimize`). **Os invariantes das versões de competição
    não chegavam a lugar nenhum.**

**Geração, 90 programas** (40 de alcançabilidade da amostra Cover-Error e 50 de MemSafety),
timeout de 60 s:

| config | rodou | com invariante | total |
|---|---|---|---|
| OLD-A (antigo, até 2018) | 76 | 14 | 155 |
| OLD-B (antigo, v7.3; `llvm.assume`, inerte) | 35 | 33 | 224 698 |
| NEW-cur (Clam, `num` + `block-entry`) | 79 | 68 | 72 452 |
| NEW-A (Clam, `mem` + `after-load`) | 70 | 19 | 702 |

- A configuração que "funcionava" insere **poucos** invariantes, depois de leituras de
  memória. A atual do Clam insere **muitos**, na entrada de cada bloco. O perfil
  `memory` do Clam reproduz a ordem de grandeza da antiga.

**Efeito na análise, sonda num laço** (`n ≤ 1000`, versões segura e com bug em `n == 777`,
symex, 60 s):

| braço | seguro | com bug |
|---|---|---|
| sem `--add-invariants` | UNKNOWN (HaltTimer) | UNKNOWN |
| Clam padrão (18 invariantes) | UNKNOWN | UNKNOWN |
| Clam `memory` (0 invariantes) | **TRUE** | **FAILED** |
| Clam `none` (pipeline do Clam, 0 invariantes) | **TRUE** | **FAILED** |
| **sem Clam, `MAP2CHECK_PREOPT=ssa`** | **TRUE** | **FAILED** |

- **O ganho vem do pré-processamento, não dos invariantes.** O Clam compila com
  `-disable-O0-optnone` e deixa o módulo em SSA (`mem2reg`, `simplifycfg`). O Map2Check
  compila em `-O0` com `optnone`, cada variável local vira um objeto de memória no KLEE, e
  o laço não fecha no orçamento.
- Os 18 invariantes do perfil padrão não bastaram: o KLEE completou mais caminhos com eles
  (261 contra 184 sem), mas também parou no HaltTimer.
- **Hipótese a medir em escala (R25):** `MAP2CHECK_PREOPT=ssa` (sem Clam) é um ganho
  geral, e os invariantes só se pagam somados ao SSA, se se pagarem.
- Implementado nesta frente (`feat/tacas-invariants`):
  - `MAP2CHECK_CLAM_PROFILE=default|memory|none`;
  - log com a contagem de invariantes inseridos;
  - recuo para a compilação normal quando o Clam falha (antes, o pipeline ficava sem
    bitcode);
  - `MAP2CHECK_PREOPT=ssa`.

## R20, R22, R23, R24 — primeiros resultados (2026-09-30, madrugada)

Todos contra o braço equivalente da R19, nas tarefas em comum (linhas filtradas por shard).

| rodada | mudança medida | tarefas | cobertas (nova × R19) | +/− | TRUE errado |
|---|---|---|---|---|---|
| **R24 control** (completa) | replay dos vetores do KLEE, híbrido **sem** sementes | 213 | **146 × 128** | **+20 −2** | 0 |
| R24 seeds (parcial) | replay + sementes | 59 | 47 × 46 | +1 −0 | 0 |
| R20 seeds (parcial) | ranking `+cov` (3c) | 178 | 128 × 128 | +2 −2 | 0 |
| R23 seeds (parcial) | build final (cache do AFL++, orçamento, fd 3) | 177 | 132 × 128 | +5 −1 | 0 |

- **O replay dos vetores do KLEE traz o híbrido simples para perto do braço com sementes**
  (146 contra 151 da R19 seeds). As mudanças concentram-se em `pals_*`, eca-*, XCSP (`aim-*`,
  `CostasArray`, `AllInterval`) e `fuzzle`, justamente as tarefas em que o seeds ganhava
  com o dry run do AFL++. O mecanismo diagnosticado se confirma.
- **3c v1 (ranking):** neutro nesta amostra (+2 −2). O ranking só pesa quando a fila passa
  de 64 entradas.
- **Cover-Branches, R22** (corpus do AFL++ na suíte, `MAP2CHECK_FUZZER_SUITE=1`):
  - control, 99 tarefas: **49,2% × 44,8%**, 33 melhores e 2 piores; TestCov VALIDATED
    97/99;
  - seeds, 22 tarefas: 48,5% × 44,8%, 4 melhores e 3 piores.

## R21 CASTLE e dois incidentes (2026-09-30, madrugada)

- **CASTLE com `install_r21`** (checagem de `%s` ainda **ligada** nesse build): TP 54, TN 44,
  FN 12, UNKNOWN 5, **FP 4** (R14: TP 53, TN 44, FN 14, FP 1). Os 4 FP (787-1, 787-2,
  787-4, 822-3) são todos um `printf("%s")` de memória que o runtime não rastreia: buffer
  preenchido por `scanf` e `argv[0]`. É uma confirmação independente de que
  `MAP2CHECK_CHECK_CSTRINGS` deve continuar **desligado** (como está no branch da PR); os
  FN caíram de 14 para 12.
- **Incidente do escalonador** (corrige uma conclusão anterior): os escalonadores leem os
  jobs com `IFS=$'\t' read`, e o bash junta tabs consecutivos. Com a coluna de flags vazia,
  o conteúdo da coluna de ambiente escorregava para a de flags. Com isso:
  - o braço `ssa` da R25 passou `MAP2CHECK_PREOPT=ssa` ao Map2Check como **nome de
    arquivo** (71/71 ERROR). Relançado com `-e`;
  - **a primeira R22 control (120 ERROR) teve a mesma causa, e não falta de memória**,
    como registrado antes. O relançamento dela usou `-e` e é válido;
  - os outros braços têm flags não vazias ou nenhuma variável, e não foram afetados.

### R20 e R23 seeds, completas (2026-09-30, 01h)

| rodada | o que muda | cobertas (213) | vs R19 seeds (151) | vs R19 control (128) | TRUE errado |
|---|---|---|---|---|---|
| R20 seeds | + ranking `+cov` (3c v1) | 150 | +2 −3 | +22 | 0 |
| **R23 seeds** | build final (cache do AFL++, fd 3, hash, orçamento) | **154** | **+5 −2** | **+26** | 0 |

- **3c v1 é neutro** também na amostra completa: fica disponível, sem ganho medido.
- **O build final com sementes é o melhor resultado de Cover-Error da linha: 154/213
  (72,3%)**, contra 111 da v15 na mesma amostra.
- As perdas recorrentes (`Problem10_label12`, `Problem13_label54`) aparecem também no
  R20. São tarefas eca-* no limite do orçamento.

## Madrugada de 2026-09-30 — R22, R23, R24 e R25 completas

**Cover-Error, 213 tarefas** (referência: R19 control, 128):

| braço | cobertas | % | vs R19 control | TRUE errado | tempo mediano |
|---|---|---|---|---|---|
| R24 control (replay dos vetores do KLEE) | 146 | 68,5 | +20 −2 | 0 | 4 s |
| R23 seeds (build final) | 154 | 72,3 | +26 −0 | 0 | 4 s |
| **R24 seeds (build final + replay)** | **155** | **72,8** | **+27 −0** | 0 | 5 s |
| R23 alternate (build final) | 153 | 71,8 | +26 −1 | 0 | 12 s |

- R23 alternate × R19 alternate: +7 −2. A correção das perdas eca-* funcionou.
  R23 alternate × R23 seeds: +4 −5, um empate.
- **v15 → build final na mesma amostra: 111 → 155 cobertas, TRUE errado 27 → 0.**

**Cover-Branches, 120 tarefas** (R19 control 44,7%):

| braço | cobertura média | melhor / pior |
|---|---|---|
| R19 seeds | 46,1% | 31 / 13 |
| **R19 alternate** | **50,6%** | 44 / 5 |
| R22 control + corpus do AFL++ | 49,7% | 40 / 3 |
| R22 seeds + corpus do AFL++ | 49,4% | 36 / 8 |

**R25 (`--add-invariants` e SSA), shard 0 de Cover-Error (71 tarefas) e MemSafety (50):**

| braço | Cover-Error cobertas | ERROR | MemSafety (corretas / wrong-true / wrong-false) |
|---|---|---|---|
| off | 51 | 0 | 28 / 2 / 2 |
| ssa | 50 (+2 −3) | 0 | — |
| clam-none | 50 (+1 −2) | 2 | 25 / 1 / 4 |
| clam-default | 49 (+1 −3) | 4 | 27 / 1 / 4 |
| clam-memory | 44 (+2 −9) | 7 | 25 / 2 / 4 |

- **No híbrido, nem o SSA nem os invariantes ajudam.** O ganho que a sonda viu era do KLEE
  sozinho; no híbrido, o AFL++ e o replay dos vetores já decidem essas tarefas. Os braços
  com Clam **pioram**: mais FALSE errados em MemSafety (4 contra 2), e ERROR por o Clam
  estourar o orçamento, já corrigido com um limite de 0,2T.
- **Decisão:** `--add-invariants` continua opcional e desligado por padrão; o SSA não é
  promovido.
- **Incidente:** a mudança de versão no `CMakeLists.txt` fez o cache do `build_inv` ser
  regenerado, com o prefixo voltando para `release/` e o `ENABLE_CLAM` para OFF. O
  `release/` foi sobrescrito de novo e restaurado a partir do `install_v15` (idêntico,
  conferido com `diff`). As rodadas usaram installs congelados antes disso.

## R26 completa (2026-09-30) e primeiros lotes da campanha da 9.0

**R26, SV-COMP (120 s):** a alternância **não perde nenhum TRUE correto**.

| | control (fixo) | seeds | alternate |
|---|---|---|---|
| MemSafety (50): correct-true / correct-false | 10 / 19 | 10 / 20 | **10 / 20** |
| MemSafety: wrong-true / wrong-false | 2 / 3 | 1 / 3 | **1 / 3** |
| MemCleanup (10): corretos | 6 | 6 | 6 |
| NoOverflows (20): corretos | 2 | 2 | 2 |

As sementes e a alternância corrigem o TRUE errado do `CWE122…rand_18`. O seeds teve 1
ERROR (`tricky_address2`).

**CASTLE:** R26 e a campanha da 9.0 dão TP 54, TN 44, FN 14, FP 1, **igual à v15**; os 4
TIMEOUT da v15 viraram UNKNOWN.

**Campanha da 9.0, parcial** (`install_v9` = `3476ff769`; condições da v15: 4 GB, 300 s):

| corpus | pareado com a v15 | v15 | 9.0 |
|---|---|---|---|
| Cover-Error (q400) | 532 de 1087 | 288 cobertas, **57 TRUE errados** | **394 cobertas (+112 −6), 0 TRUE errado**; mediana 59 → 19 s |
| Juliet, grupos a e b | 2 271 | TP 340, FN 118, FP 20, TN 1074, ERROR 114 | **TP 776**, FN 90, FP 20, TN 1058, ERROR 0 |

- Juliet: 294 UNKNOWN e 102 ERROR da v15 viraram TP; 16 TN viraram UNKNOWN.

## Campanha da 9.0: dois defeitos achados no Juliet c, e a troca de build (2026-10-02)

- **Achado:** o grupo c do Juliet (CWE190 e 191, overflow) teve **55 ERROR** que a v15 não
  tinha, e 207 das 272 paradas por estagnação terminaram em SIGKILL.
  1. **Link do fuzzer sem `-lm`.** Um programa com `sqrt` ou `pow` não linkava ("undefined
     reference to `sqrt`"), perdia a fase do AFL++ e o harness contava ERROR.
  2. **KLEE preso numa chamada externa nativa.** As variantes `fscanf` passam um `FILE*`
     da uClibc ao `__isoc99_fscanf` nativo. Preso ali, o KLEE não olha o sinal de
     interrupção nem o próprio `--max-time`, e só saía no SIGKILL do fim da janela,
     desperdiçando o resto dela. Testado à parte: o KLEE isolado responde ao SIGINT
     normalmente; nesse módulo não reage nem em 60 s.
- **Correção** (`76eedfc75`): os links nativos levam `-lm`; um KLEE que não para em 10 s
  depois do SIGINT é morto e o tempo vai para a próxima fase. No caso reproduzido:
  5 fases em vez de 4 no mesmo orçamento e o fuzzer linkando.
- **Troca de build na campanha** (decisão do usuário: corrigir, refazer o que deu erro e
  seguir com a versão corrigida como a 9.0):
  - `install_v9` passa a ser o build de `76eedfc75`; o anterior fica em
    `install_v9-3476ff7`;
  - **refeitos com o build novo:** o grupo c inteiro do Juliet, as 2 tarefas de
    Cover-Error que chamam a libm (`loop-floats-scientific-comp/loop2-1.c` e `loop4.i`) e o
    Cover-Branches (que mal tinha começado);
  - **mantidos do build anterior:** CASTLE, Cover-Error (exceto essas 2) e os grupos a, b e
    d do Juliet, sem erro de libm. Os dois defeitos não mudam veredito; o segundo só
    devolvia tempo nas paradas por estagnação.
- **Fora da campanha:** o `--debug` dá segfault com a alternância (no fim da execução).
  Só afeta a depuração e ficou registrado para corrigir.

## Campanha da 9.0 — Cover-Error, CASTLE e Juliet a, b, d completos (2026-10-02, 23h)

**Cover-Error, 1 087 tarefas** (recorte da v15, pareado):

| | v15 | 9.0 |
|---|---|---|
| cobertas | 470 | **722 (+265 −13, +54%)** |
| TRUE errado | **175** | **0** |
| ERROR | 9 | 0 |
| tempo mediano | 176 s | 72 s |

- Por categoria (v15 → 9.0): ECA 58 → 146, ProductLines 111 → 169, Sequentialized
  9 → 78, XCSP 22 → 38, Arrays 84 → 92, Loops 102 → 109; nenhuma categoria cai.

**Juliet** (pareado; a, b e d completos, c refeito com o build corrigido e em curso):

| grupo | TP (v15 → 9.0) | FN | FP | TN | ERROR |
|---|---|---|---|---|---|
| a (2 320) | 214 → **611** | 127 → 100 | 0 → 0 | 1 140 → 1 131 | 269 → 0 |
| b (1 600) | 216 → **473** | 202 → 170 | 30 → 30 | 729 → 722 | 111 → 0 |
| d (960) | 364 → 364 | 116 → 114 | 80 → 80 | 380 → 369 | 0 → 0 |

- O grupo d não ganhou TP, perdeu 11 TN para UNKNOWN e teve mais UNKNOWN + TIMEOUT
  (20 → 33). É a única queda; investigar quando a campanha fechar.

**CASTLE:** igual à v15 (TP 54, FN 14, FP 1).

**Cover-Branches, parcial (111 de 2 765):** 48,3% contra 42,1% da v15, 47 melhores e 19
piores. TestCov: VALIDATED 84, VALIDATED_ABORTS 23, TESTCOV_ERROR 4 (v15: 93, 15 e 3). O
aumento de VALIDATED_ABORTS vem dos casos do corpus do fuzzer que violam uma assunção
(o teste termina num `abort()`). A suíte continua válida e a cobertura conta.

## Campanha da 9.0 — Cover-Branches completo (2026-10-05)

O shard 4 fechou às 4h48 e, com ele, a campanha inteira. O build é o `76eedfc75`
(`install_v9`) e as condições são as da v15: 300 s por tarefa, `--memory=4g`, TestCov
com 300 s.

**Cover-Branches, 2 765 tarefas** (recorte da v15, pareado):

| | v15 | 9.0 |
|---|---|---|
| cobertura média | 41,4% | **45,1% (+3,7 p.p.)** |
| cobertura mediana | 38,5% | **47,6%** |
| melhores / piores / iguais | — | 932 / 381 / 1 452 |
| VALIDATED / VALIDATED_ABORTS | 2 325 / 329 | 2 416 / 209 |
| TESTCOV_ERROR | 110 | 140 (139 ECA) |
| tempo mediano | 114 s | 274 s |

- **Por categoria** (cobertura média, v15 → 9.0):
  - Arrays: 60,7 → 76,2;
  - BitVectors: 60,6 → 70,0;
  - ControlFlow: 44,9 → 53,1;
  - Recursive: 57,8 → 65,3;
  - Heap: 40,6 → 47,3;
  - Loops: 70,5 → 73,8;
  - LinkedLists: 75,8 → 78,5;
  - Sequentialized: 56,0 → 58,7;
  - Floats: 5,4 → 6,7;
  - ProductLines: 20,3 → 20,7;
  - ECA: 10,5 → 10,6.
  - **A única queda é o XCSP: 77,6 → 54,6.**
- **Tarefas com zero testes.** 50 tarefas (43 XCSP, 7 Floats) geram testes na v15 e
  nenhum na 9.0. Elas somam 1,6 p.p. da média geral; sem elas, a comparação fica em
  40,5% → 45,9%.
  - A causa é a poda de assunção com `klee_silent_exit` (ver o backlog).
  - Na direção contrária, 51 tarefas sem teste na v15 passam a ter testes na 9.0.
- **TESTCOV_ERROR.** Dos 140, 109 já davam erro na v15. Quase todos são do ECA: o
  TestCov passa do limite de 300 s do harness. Falta revalidar com um limite maior.
- **Tempo.** A 9.0 gasta o orçamento inteiro, porque a alternância só para por
  estagnação e a suíte continua crescendo. Na v15 o híbrido fixo terminava antes.
- O campo de veredito (SUCCEEDED 1 655 → 296) não pesa em Cover-Branches. Só a cobertura
  validada pelo TestCov conta.

## Correção dos caminhos podados pelo assume, e rerrodada (2026-10-05/06)

- **Defeito:** sob o KLEE, o `nondet_assume` podava com `klee_silent_exit`, que não grava
  `.ktest`. Na campanha da 9.0, 50 tarefas de Cover-Branches (43 XCSP, 7 Floats) tinham
  testes na v15 e nenhum na 9.0.
- **Correção 1** (`e4e0b74c7`): a poda passa a usar `_exit(0)`. O caminho termina
  normalmente e o KLEE grava o teste.
- **Correção 2** (`6848d2395`): o caminho podado leva um objeto marcador
  (`map2check_pruned`).
  - O leitor remove o marcador e põe esses vetores depois dos outros.
  - A suíte marca o caso com um comentário XML e o troca por um caminho mais profundo
    quando atinge o limite de 50, inclusive em fases seguintes.
  - Motivo: só com a correção 1, a primeira fase do KLEE no AllInterval achava apenas
    caminhos podados e enchia a suíte. A cobertura caía de 95% para 9%.
- **Rerrodada** (300 s por tarefa, mesmas condições), com a cobertura média em %:

| lote | tarefas | v15 | 9.0 | só a correção 1 | correções 1 e 2 |
|---|---|---|---|---|---|
| tarefas sem teste na 9.0 | 50 | 88,8 | 0,0 | 88,8 | **88,8** |
| XCSP que já tinham testes | 76 | 64,9 | 85,5 | 78,5 | **94,7** (+20 −6 contra a 9.0) |
| controle sorteado | 100 | 46,9 | 54,4 | 55,9 | **55,0** (+19 −7) |
| Cover-Error sorteado | 100 | — | 63 cobertas | 66 | **63** (+3 −3, ECA), TRUE errado 0 |

- **Projeção no Cover-Branches completo** (as 226 tarefas trocadas pelas da rerrodada):
  - média: v15 41,4% → 9.0 45,1% → **47,0%**;
  - XCSP: 77,6% → 54,6% → **96,6%**.
- **Ainda abaixo da 9.0 original:** AllInterval-035 (38,6 → 2,9), -025 e -017. As oscilações
  de mais e de menos no controle e no Cover-Error ficam dentro da variação entre
  execuções vista nas rodadas anteriores.

## Ambiente oficial da Test-Comp e revalidação das suítes ECA (2026-10-06/07)

- **Motivo:** o teto de 50 casos por suíte (`kMaxBranchTestCases`) foi calibrado no **nosso**
  ambiente (TestCov 3.7, 300 s, sem BenchExec). A competição não limita o tamanho da suíte,
  então os testes precisam rodar como ela roda.
- **Ambiente construído:** branch `feat/testcomp-official-env`. Imagem oficial (Ubuntu
  24.04, digest fixo) + BenchExec 3.34 + TestCov 3.11.post3 + TestCoCa, as cinco definições
  oficiais de validação e um `map2check.xml` (não oficial) para gerar. Pontuação como a
  competição funde: Cover-Branches = melhor cobertura entre os validadores; Cover-Error =
  um TRUE basta. Detalhes em `docs/reports/2026-10-06-ambiente-testcomp-oficial.md`.
- **Verificação (smoke2, 3 tarefas):** os cinco validadores **concordam**. `s52iff_overflow`
  81,25%; `AllInterval-011` 90,91% (gcc) / 86,36% (clang); `Problem10_label28` 37,81%. Uma
  suíte ECA de 50 casos validou em ~40 s no TestCov 3.11, contra o estouro de 300 s do 3.7.
- **Achado e correção (2026-10-07).** Ao revalidar as **140 suítes** de Cover-Branches que
  deram `TESTCOV_ERROR` (TestCov 3.7, 300 s) na campanha da 9.0, todas saíram `MISSING`.
  Causa: `testcomp.py:stage_tasks()` não copiava os arquivos de propriedade **locais da
  tarefa**; o `eca-rers2018/Problem14.yml` referencia ~100 `properties/unreach-call-*.prp`
  relativos à tarefa, e o BenchExec **aborta o task set inteiro** quando um não resolve.
  Correção `44d2160ab`; com ela, `Problem14` valida (`done`, ~2,4% nos cinco validadores).
- **Ressalva da rodada completa:** o host de 25 GB ficou **sob swap** (`7 GB × 3 threads`) e
  o BenchExec avisou `System has swapped during benchmarking. Benchmark results are
  unreliable!`; as variantes `formatted` saíram quase todas `TIMEOUT`. Os números do tcerr
  desta rodada **não** são conclusivos — repetir com `--numOfThreads 1`–`2`.
- **Leitura:** o ambiente oficial funciona ponta a ponta. Falta (1) recalibrar o teto de 50
  com o validador oficial e (2) implementar a seleção da suíte por cobertura. O CI que
  reproduz este ambiente ficou **adiado** (custo ~20–35 min/run; ver o handoff de 07/10).

## Issue #74 — tipos nondet não modelados (2026-10-12)

- **Correção:** `05a157371` (branch `feat/nondet-missing-types`, sobre `feat/testcomp-official-env`).
  O `NonDetPass` passa a modelar `float`, `longlong`, `ulonglong`, `u8/u16/u32` e
  `__VERIFIER_nondet_memory(p, n)`. Cada tipo tem gerador KLEE e AFL++ da largura certa,
  linha de log com o valor inteiro (64 bits e float não passam mais pelo logger de `int`) e
  nome decodificado pelo leitor de ktest; float sai em `%.9g` (ida e volta exata).
  `nondet_memory` segue o harness dos validadores: **n entradas `uchar`, uma por byte**
  (o KLEE cria um objeto de n bytes, o leitor o expande). `_Bool`, `charp` e `uint128`
  continuam fora: o harness oficial não tem os dois primeiros e o corpus não usa nenhum.
- **Build:** `install_v99b` (`build_v99b`, prefixo próprio; o `install_v99` da campanha
  ficou intocado). 12/12 testes unitários; 8 testes novos (decodificação, expansão de
  memória, log → semente).
- **Integração (programas sintéticos, 120 s):** ulonglong, longlong, u8/u16/u32, memory e
  float — `install_v99` 5× `UNKNOWN`; `install_v99b` 5× `FAILED` em 0–17 s, e as 5 suítes
  dão `Result: TRUE` no TestCov 3.11 oficial.
- **Sonda em tarefas reais (300 s, `install_v99b`):**
  - **Floats 5/5 `FAILED` em 1–6 s** (na v99: `UNKNOWN` em ~830 s cada) e **TRUE nos 3
    validadores oficiais** (gcc-unformatted, clang-unformatted, testcoca). Dados em
    `tacas-results/V99b-probe74/`.
  - **Intel-TDX 0/8.** O `failed external call` sumiu, mas não basta: cada execução lê
    **~31 500 valores nondet** (os *havoc* de structs/arrays inteiros), o AFL++ roda a ~97
    exec/s e o KLEE executa 39 M instruções em 150 s sem completar **nenhum** caminho.
    Além disso, 44/658 tarefas exigem `rcx == (uint64_t)<ponteiro de malloc>`, que nenhum
    vetor reproduz fora do alocador do KLEE. É um problema de escala, separado do #74.
- **Campanha V99:** as 256 Intel-TDX que faltavam no CE foram marcadas `SKIPPED` (todas
  chamam um nondet não modelado → `UNKNOWN` por construção no `install_v99`; já eram 0/399).
  Backup dos CSVs em `results.csv.bak-before-tdx-skip`. Libera ~28 h de vaga para o CB.
- **Re-rodada `v99-b74-ce` (900 s/8 GB/4 núcleos, `install_v99b`):** as 33
  Floats, 12 Intel-TDX (amostra, semente 7499) e 15 tarefas `FAILED` de outras categorias como
  guarda de regressão. Ocupa uma das 2 vagas do launcher. Resultados em
  `tacas-results/V99b-ce-affected/`, suítes em `tacas-results/V99b-suites/`.
- **Resultado da re-rodada (concluída às 18h37):**
  - **Floats: 11/33 → 33/33 `FAILED`.** As 22 recuperadas levavam ~810–865 s na v99 e
    agora levam 0–92 s.
  - **Guarda de regressão: 15/15 continuam `FAILED`.**
  - **Intel-TDX: 0/12.**
  - **Validação oficial:** 48/48 suítes `true` em cada um dos 3 validadores (score 48,0).
  - Relatório completo em `docs/reports/2026-10-12-issue74-rerodada.md`.
- **Issue #75 — explosão de estados do KLEE ao gravar o log nondet.**
  - **Sintético:** N leituras `int` e alvo no fim. N = 5 já dá 861 caminhos parciais e
    28 s; N = 10 dá `UNKNOWN`.
  - **Causa:** 1 549 das 1 551 bifurcações estão em `nondet_log_to_file → vfprintf`,
    porque o log grava valores ainda simbólicos.
  - **Alcance:** é o que segura a Intel-TDX, e vale para qualquer tarefa com muitas
    leituras nondet.
  - **Hipótese descartada:** a B-tree em disco; o build liga o `ContainerRealloc`.

## Issue #75 — correção do log nondet do KLEE, sondas e amostra (2026-10-12/13)

- **Correção (`8da579488`, `b4bda9011`, na `feat/map2check-9.0`):**
  - o log nondet é **concretizado** (`klee_get_value_i64` + `klee_assume`) antes de ser
    gravado;
  - o `fprintf` foi trocado por formatação manual (custava ~7 000 instruções KLEE por
    chamada);
  - o `ContainerRealloc` cresce geometricamente;
  - logs com mais de 1 024 linhas não são gravados, e o vetor sai do `.ktest`;
  - knob `MAP2CHECK_KLEE_MAX_MEMORY`.
  - Build `install_v99c`. Teste unitário `NonDetLogTest` (CSV byte a byte igual ao do
    `fprintf`) e regressão de integração §38.
- **Sintético (N leituras `int`, alvo no fim, KLEE puro):**

  | N | v99b | v99c |
  |---|---|---|
  | 5 | 28 s | 1 s |
  | 10 | `UNKNOWN` | 1 s |
  | 100 | `UNKNOWN` | 1 s |
  | 1 000 | `UNKNOWN` | 6 s |
  | 10 000 | `UNKNOWN` | 31 s (vetor do ktest) |

- **Sonda em tarefas reais (300 s):**
  - Floats 5/5 continuam `FAILED`.
  - **Intel-TDX 0/8**, com a memória padrão e também com `MAP2CHECK_KLEE_MAX_MEMORY=6000`.
  - A `t1` no KLEE puro (240 s) completa 852 caminhos (antes: 0), deixa 557 parciais e
    perde estados pelo teto de memória.
  - Conclusão: o que resta é a **explosão genuína** do programa (havoc de milhares de
    leituras e pré-condição longa), não mais o log. É uma frente separada.
- **Amostra `m2c-sample75` (40 tarefas de CE, semente 7575, 900 s/8 GB/4 núcleos):**
  20 `FAILED` e 20 `UNKNOWN` da v99, comparadas 1 a 1. Dados em
  `tacas-results/V99c-sample/`.
  - **20/20 `FAILED` mantidas**, e as 20 suítes dão `true` nos 3 validadores oficiais.
    Isso é idêntico à v99, inclusive o `ERROR (1)` do TestCov em
    `seq_cmp_antisymmetry_cover_target`, que só o TestCoCa valida.
  - **Tempo das 20 `FAILED`: 1 584 s → 1 364 s (−14 %).** O ganho vem de duas tarefas:
    - `Problem11_label00`: 249 → 89 s;
    - `id_o100`: 76 → 1 s.

    Nas demais, a variação ficou dentro do ruído (`aim-100-3-4-sat-1`: 78 → 115 s).
  - **0/20 ganhos nas `UNKNOWN`**: 19 Hardware (btor2c) e `Problem101_label00`. Agora usam
    quase todo o orçamento (~830–900 s, contra ~710–890 s na v99), sem vetor.
  - **Leitura:** a #75 não introduz regressão e acelera alguns casos. Na Hardware o
    gargalo não é o log.
- **Campanha:** em 13/10 às 00h43, o `v99c-campaign.sh` iniciou as 256 Intel-TDX `SKIPPED`
  no `install_v99c` (`v99c-ce-tdx-s0/1`). O Cover-Branches (4 shards, 3 500 tarefas,
  `install_v99c`) começa sozinho quando todo o CE terminar.

## Encerramento da campanha V99/V99c (2026-10-21)

- **Parada:** os contêineres `v99c-cb-s0/1` foram parados com `docker stop`. A restart
  policy é `unless-stopped`, então eles não voltam no boot. Os dois tinham reiniciado com o
  boot em 22/10 00h33.
- **Cover-Error (900 s/8 GB/4 núcleos, corpus oficial de 1 902 tarefas).** Na fusão,
  V99 + re-rodada das Floats (`install_v99b`) + Intel-TDX (`install_v99c`):
  - **730 `FAILED`** (erro alcançado), 1 010 `UNKNOWN` e 162 TDX não rodadas;
  - **sem a Intel-TDX** (658 tarefas, 0 alcançadas): **730/1 244 (58,7 %)**;
  - tempo mediano das alcançadas: 3 s;
  - categorias em 100 %: ProductLines 169/169, coreutils 29/29, BitVectors 9/9 e
    ControlFlow 5/5; Floats chega a 33/33;
  - fraca: Hardware 51/497.
- **Cover-Branches (`install_v99c`, 900 s, `TESTCOV_S=0`):** **818 de 3 500** tarefas
  geradas (shards 0 e 1). As suítes estão em `tacas-results/V99c-suites/`, ainda **sem
  validação**, portanto ainda sem cobertura medida. Os shards 2 e 3 não rodaram. A
  referência de cobertura segue sendo a da 9.0 a 300 s: 41,4 % (v15) → 47,0 % (projeção).

### Validação oficial do Cover-Error da V99 (2026-10-21)

Validei as 682 suítes `FAILED` do V99 que ainda não tinham validação, nos 3 validadores
oficiais: TestCov 3.11 com gcc e com clang (unformatted) e TestCoCa, sob BenchExec, na
imagem oficial. Os dados estão em `tacas-results/V99-val/ce/scores.csv`.

- **Resultado:** 673/682 suítes deram `true` em pelo menos um validador.
- **Total:** com as 48 suítes já validadas da re-rodada das Floats, são **721 de 730
  (98,8 %) confirmadas**. Isso dá **721/1 244 (58,0 %) sem a Intel-TDX**.
- **Rejeitadas (9):**
  - 7 da família `freire2_valuebound*` (nla-digbench-scaling), `unknown` nos 3 validadores;
  - `cdaudio.i.cil-1` e `parport.i.cil-1` (ntdrivers), `unknown` no gcc e no TestCoCa e
    `ERROR (1)` no clang.
  - Nessas 9, o Map2Check alcançou o erro, mas o teste não o reproduz fora da ferramenta.
    Falta investigar.

## Portes da 9.0 para o runtime Rust: medição contra a v99c (2026-10-21/22)

**Contexto.** A `develop` passou a linkar só o runtime Rust (`map2check-library`
v1.1.0-rc1), inclusive sob o KLEE. Com isso, as correções que a 9.0 fez no runtime C deixam
de valer depois do merge com o #73. Três builds comparados, nas mesmas sondas e condições
(300 s por tarefa, TestCov 3.7 com 300 s, 2 CPUs, 4 GB, imagem `map2check-dev-rust:eval`):

- `install_v99c`: a 9.0 com o runtime C;
- `install_m73`: o merge sem nenhum porte;
- `install_p*`: o merge com os portes. O p2 tem float, assume e `abort()`; o p5 tem todos.

**Ressalva.** O host ficou com mais carga do que núcleos (validação oficial + 3 a 5
contêineres de sonda). Os veredictos são comparáveis; os tempos, não.

**Cover-Error, 30 sondas** (contagem de suítes confirmadas pelo TestCov):

| | v99c | m73 | p2 |
|---|---|---|---|
| confirmadas | 24 | 19 | **25** |

- **m73 perde as 5 Floats.** O `NonDetPass` da develop não registra `float`, então a suíte
  sai com `<input>` vazio: o FAILED é anunciado, mas a cobertura é 0 %.
- **m73 perde também `Problem06_label00` e `Problem11_label00` (ECA).**
- **p2 recupera as 7** e ganha `standard_copy7_ground-1`. Perde
  `pals_opt-floodmax.4.2`, que o m73 tinha achado; é uma execução só, então pode ser ruído.

**Floats, 33 tarefas de CE** (p1, só o porte do float): 17 FAILED e confirmadas, 5 UNKNOWN,
nas 22 que terminaram.

**Portes:**

| Porte | Branches | PR na library | PR no Map2Check |
|---|---|---|---|
| float | `port/nondet-float` + `port/nondet-float-pass` | hbgit/map2check-library#47 | #79 |
| assume e `abort()` | `port/assume-prune` + `port/abort-prune` | #48 | #80 |
| tipos do #74 | `port/nondet-types` + `port/nondet-types-pass` | #49 | #81 |
| AFL++ lê zeros após o fim | `port/afl-zero-tail` | #50 | — |
| limite de 1024 linhas | `port/klee-log-cap` | #51 | — |
| `SEED_REPLAY` | `port/seed-replay-log` | #52 | — |
| memset/memcpy | — | — | `port/memtrack-intrinsics`, #82 |
| `check_cstring` | `port/check-cstring` | #53 | `port/check-cstring-pass`, #83 |

- O merge é o #78 (`feat/9.0-merge-develop`).
- Todos os PRs estão em draft. Os commits da library ainda não estão assinados, e o repositório
  exige assinatura.

**Pendente:**
- Cover-Branches das sondas (v99c, m73, p2, p5);
- p5 nas 30 de CE e nas 60 do #74;
- regressão de integração da 9.0 (`test_testcomp_regressions.sh`) contra v99c e p5.

### Regressão de integração da 9.0 (`test_testcomp_regressions.sh`, 51 seções) (2026-10-22)

| build | PASS | FAIL |
|---|---|---|
| v99c (runtime C) | 50 | 1 (fuzzer on a nondet loop) |
| p5 (todos os portes) | 48 | 3 |
| p6 (p5 + regravação antes do abort) | 49 | 2 |
| **p7** (p6 + `map2check_property_target`) | **51** | **0** |

**Defeito novo do runtime Rust sob o KLEE (seção 13).**
- **Sintoma:** os estados que terminam normalmente renomeavam o seu `NONE` por cima do
  `TARGET-REACHED`. Isso acontecia enquanto o estado da violação ainda gravava os arquivos
  auxiliares, antes de o abort encerrar a busca. O resultado era UNKNOWN num alvo alcançável;
  o rastreamento foi feito com strace.
- **Por que a regravação não bastou:** a regravação imediatamente antes do abort (p6) não
  resolve, porque ainda há janela.
- **Correção:** o `TARGET-REACHED` passa a ter arquivo próprio, como as outras violações já
  tinham. São os PRs library#54 e Map2Check#84.

**As outras falhas eram carga do host.** "Fuzzer on a nondet loop" e "alternation" passam no p7.

### Sondas completas e repetições: v99c × portes (2026-10-22, madrugada)

**Cover-Branches, 20 sondas:**

| | v99c (C) | m73 | p2 | p7 |
|---|---|---|---|---|
| cobertura média | 64,6 % | 64,8 % | 64,8 % | 64,8 % |
| testes nas suítes | 803 | 343 | 786 | 787 |

O porte da poda devolve à suíte os vetores dos caminhos podados.

**#74, 60 tarefas, p7 a 300 s** (v99b a 900 s):
- Floats: 31/33 confirmadas, contra 33/33;
- guarda: 15/15;
- Intel-TDX: 0/12 nos dois.
- As 2 Floats perdidas (`sine_1`, `sin_interpolated_index-1`) eram carga do host: isolada, a
  `sine_1` sai FAILED em 3 s.

**Repetições, 3 × 3 tarefas divergentes** (`array_3-2`, `insertion_sort-1-2`,
`Problem11_label00`), 300 s, confirmadas pelo TestCov:

| v99c | p2 | p7 | p8 |
|---|---|---|---|
| 9/9 | 8/9 | 3/9 | 6/9 |

- **p2.** Ganha `array_3-2` em 2 s por acaso: a releitura da entrada faz a semente `A…`
  disparar o erro já no dry-run do AFL++ (sai com 256). Com o porte dos zeros (p4+), esse
  atalho some, como na 9.0.
- **p7 → p8.** O runtime Rust concretizava o log nondet em todo fim de caminho, enquanto a 9.0
  concretiza só no da violação. Com 1 024 leituras, o KLEE completava 1 caminho na fase 1,
  contra 263 da v99c. A correção é a library#55.
- **Diferença restante: 1,5 a 2× mais lento no KLEE e `insertion_sort` 0/3.**
  - A alocação por leitura não foi portada (#51).
  - O AFL++ do runtime Rust entrega 1 vetor ao KLEE, contra 9 a 16 do runtime C. O leitor
    Rust não é instrumentado (decisão D1 da develop), então entradas de tamanhos diferentes
    não geram arestas novas e o corpus não cresce.
  - Esta última é uma frente de arquitetura, não um porte.

### Validação oficial do Cover-Branches da V99c (818 tarefas, 2026-10-22)

**Condições.**
- Geração: `install_v99c`, 900 s, corpus `cover-branches-3500`, shards 0 e 1.
- Validação: 3 validadores oficiais (TestCov 3.11 gcc e clang unformatted, TestCoCa), com 4
  shards e `MAP2CHECK_KEEP_RESULTS=1`.
- Pontuação como na competição: a melhor cobertura entre os validadores.

**Resultado.**
- Cobertura média de **46,5 %**; mediana de **50,1 %**.
- No TestCov gcc: 772 `done`, 27 `ERROR (1)` e 19 `TIMEOUT`.
- O melhor validador foi o TestCov gcc em 655 tarefas, o TestCoCa em 77 e o TestCov clang em
  23. Em 63 tarefas nenhum validador mediu cobertura.

**Por categoria** (média):

| Categoria | n | Cobertura |
|---|---|---|
| XCSP | 10 | 99,0 % |
| Termination-MainControlFlow | 50 | 96,3 % |
| Termination-MainHeap | 26 | 88,1 % |
| Arrays | 58 | 76,9 % |
| Loops | 71 | 75,5 % |
| Hardware | 68 | 72,4 % |
| BitVectors | 11 | 72,1 % |
| Recursive | 18 | 66,4 % |
| Sequentialized | 17 | 63,4 % |
| Heap | 49 | 56,7 % |
| ControlFlow | 15 | 53,1 % |
| Floats | 76 | 44,6 % |
| Combinations | 72 | 23,3 % |
| ProductLines | 29 | 22,1 % |
| DeviceDriversLinux64 | 29 | 19,9 % |
| coreutils | 15 | 15,4 % |
| Hardness | 63 | 11,2 % |
| AWS-C-Common | 49 | 9,7 % |
| Intel-TDX | 68 | 5,4 % |
| BusyBox | 13 | 0,0 % |

**Comparação.** Não é diretamente comparável aos 47,0 % da 9.0 (projeção a 300 s com TestCov
3.7 sobre o recorte da v15 de 2 765 tarefas): o corpus, o orçamento e o validador são outros.

### Fechamento da madrugada: p8 (todos os portes + library#54/#55) × v99c

| | v99c | m73 | p8 |
|---|---|---|---|
| CE 30 sondas (confirmadas) | 25 | 20 | **25** |
| CB 20 sondas (cobertura média) | 64,6 % | 64,8 % | **64,8 %** |
| CB (testes nas suítes) | 803 | 343 | 770 |
| repetições (3 tarefas × 3) | 9/9 | — | 6/9 |

O resumo completo e a ordem de merge estão no comentário do Map2Check#78.

## Rodada controlada de desempenho: v99c × p8, com validação oficial (2026-10-22)

**Condições.**
- Máquina dedicada: 4 execuções simultâneas, cada uma presa a 2 núcleos (`--cpuset-cpus`, núcleos
  0 a 7). A validação rodou nos núcleos 8 a 15.
- 3 repetições por build, com v99c e p8 intercalados.
- 30 sondas de CE e 20 de CB, 300 s por tarefa.
- Pontuação pelos 3 validadores oficiais (TestCov 3.11 gcc e clang, TestCoCa), como na
  competição. Dados em `tacas-results/PERF/`.

**Cover-Error:**

| | v99c | p8 |
|---|---|---|
| confirmadas (por repetição) | 26 / 27 / 28 | 25 / 26 / 26 |
| soma das medianas de tempo (24 tarefas confirmadas nas 6 execuções) | 454 s | 612 s (1,35×) |

- **Por tarefa:** o p8 é mais rápido em 4, parecido em 5 e mais lento em 15.
  - Nas triviais, +~1 s fixo.
  - Nas pesadas, ~1,5× (`Problem06` 148 → 241 s, `array_3-2` 94 → 141 s).
  - Um ganho grande: `dll-rb-cnstr_1-2`, de 62 s para 2 s.
- **Confirmações que diferem:**
  - o p8 não confirma `pals_floodmax.4.2.BOUNDED-8` em nenhuma repetição (a v99c, em 2/3);
  - o p8 confirma `Problem11` em 3/3 (a v99c, em 2/3).

**Cover-Branches** (melhor cobertura entre os validadores oficiais):

| | v99c | p8 |
|---|---|---|
| cobertura média (por repetição) | 70,3 / 70,7 / 71,1 % | 65,2 / 65,2 / 65,2 % |
| testes nas suítes | 828 / 829 / 811 | 770 / 770 / 770 |

- **Onde o p8 perde:** `sum_multi_array` 70 → 11, `relax-2-2` 83 → 36, `zstd` 43 → 32,
  `memleaks_test9` 17 → 8, `Problem15_label52` 21 → 18.
- **Onde o p8 ganha:** `openSCFixed` 49 → 63.
- **O TestCov 3.7 interno dizia empate** (64,6 × 64,8). Os validadores oficiais separam os
  dois builds.
- **O p8 é idêntico nas 3 repetições:** a parte aleatória, o AFL++, quase não contribui. Isso
  bate com o achado do corpus pobre (leitor Rust não instrumentado).

**Conclusão:** o runtime Rust com os portes **não é mais rápido**. Ele é ~35 % mais lento no CE
e perde ~5,5 p.p. de cobertura no CB na métrica oficial. A causa provável principal é o AFL++
sem feedback do leitor de entrada; depois vem a alocação por leitura não portada.

## Pacote da Test-Comp num Ubuntu limpo: o AFL++ não rodava (2026-10-24)

Pergunta do orientador: os testes do pacote exercitam de fato o Map2Check, e o README explica
direito como rodá-lo? O pacote foi executado seguindo o README, num `ubuntu:24.04` limpo, só
com `python3` (o que o `map2check.yml` pedia).

**Achado:** o binário AFL++ do programa não linkava, e o fuzzer nunca rodava. O clang empacotado
não acha `ld`, `crt1.o`/`crti.o`, `libc`/`libm` nem `libgcc`. O Map2Check não para por isso: pula
a fase do fuzzer, entrega o budget inteiro ao KLEE e escreve a suíte. O smoke test passava, e na
competição todas as execuções seriam só KLEE.

**Conjunto mínimo de pacotes** (sem *recommends*, LP64 e ILP32):

| pacotes no host | AFL++ |
|---|---|
| `python3` | falha (sem `ld`) |
| `python3 binutils` | falha (sem `-lc`, `-lgcc`) |
| `python3 gcc` | falha (sem `Scrt1.o`, `crti.o`) |
| `python3 gcc-multilib` | roda, em 64 e 32 bits |

**Segundo achado:** o exemplo `cover_error.c` declarava `reach_error` só como `extern`. O KLEE
aceita; o link nativo do AFL++ não. No sv-benchmarks, `reach_error` é sempre definida.

**Correções** (branch `fix/testcomp27-archive-toolchain`, `7609c3bf2`):
- `gcc-multilib` em `required_ubuntu_packages` no `map2check.yml`;
- README do pacote com os dois pacotes e com como os motores alternam;
- o smoke test exige no log que o AFL++ rodou (nos dois exemplos) e que o KLEE rodou
  (Cover-Branches); o budget do Cover-Branches sobe de 30 para 60 s, porque com 30 o KLEE não
  ganha janela;
- `reach_error` definida no exemplo.

**Verificação no pacote regenerado** (`map2check-v2.zip`, md5 `a01c28c5…`):
- o smoke test falha no `ubuntu:24.04` só com `python3`;
- passa com `python3 gcc-multilib` no `ubuntu:24.04` e no `ubuntu:26.04` (imagem do CI do
  FM-Tools), em 6–8 s;
- TestCov 3.11 (o pacote oficial do Zenodo) nas suítes dos exemplos:

| exemplo | LP64 | ILP32 |
|---|---|---|
| Cover-Error | TRUE, 1 caso | TRUE, 1 caso |
| Cover-Branches | 100 % de branches, 14 casos | 100 % de branches, 12 casos |

**Consequência para os números já medidos:** as validações oficiais anteriores (V99, V99c)
rodaram em imagens com `gcc`, então refletem o AFL++ ativo. Sem a correção, a submissão teria
rodado só com o KLEE.

## Um módulo tool-info só: o Test-Comp dentro do `map2check.py` (2026-10-26)

**Motivação:** a revisão do benchexec#1352 (Philipp Wendler) e do fm-tools!1245 (Dirk Beyer)
pediu que o suporte ao Test-Comp entrasse no módulo `benchexec/tools/map2check.py` que já
existe, em vez de um `map2check-testcomp.py` à parte.

**Mudança:**
- `utils/map2check-wrapper.py` passa a ser o único wrapper. Ele despacha pela propriedade:
  `COVER(...)` gera testes e termina com a linha `DONE`; `CHECK(...)` segue o caminho
  SV-COMP de antes.
- O wrapper agora usa o caminho absoluto do binário e repassa o `--data-model` também no
  modo SV-COMP.
- O `utils/map2check-testcomp-wrapper.py` e o `utils/moduleBenchExec/map2check_testcomp.py`
  saem.
- O módulo (cópia do upstream editado) faz quatro coisas novas:
  - reconhece `DONE` como `RESULT_DONE`;
  - troca o `assert` por `UnsupportedFeatureException`;
  - passa `--data-model` e `--budget` só se `--version` do wrapper indicar v9 ou mais,
    porque os wrappers v7 do SV-COMP 2018–2020 rejeitam essas flags;
  - mantém o `working_directory` do upstream (diretório da ferramenta). Os `resultfiles`
    são resolvidos relativos a ele, então a `test-suite/` é coletada.

**Verificação:**
- `tests/integration/test_benchexec_toolinfo.py`: 24/24. O teste cobre as versões v9, v7 e
  sem versão, os veredictos do SV-COMP e DONE/ERROR/TIMEOUT.
- Pacote regenerado do `install_v99c` (99 MB, 641 arquivos) e execução real do BenchExec
  (`tests/testcomp/official/run.sh`), 120 s e 4 GB, em `simple_2-2` e `gcd_1` (ILP32):

| propriedade | tarefa | status | casos | arquitetura no metadata |
|---|---|---|---|---|
| Cover-Error | simple_2-2 | done | 2 | 32bit |
| Cover-Branches | simple_2-2 | done | 50 | 32bit |
| Cover-Branches | gcd_1 | done | 7 | 32bit |

- `32bit` mostra que o `--data-model ILP32` chegou ao wrapper (o padrão dele é LP64).
- TestCov (gcc, formatado e não formatado) na suíte do Cover-Error de `simple_2-2`: `true`
  nos dois, ou seja, a suíte pontua.

## OOM na pré-rodada da Test-Comp 2027: disco do KLEE e core dumps (2026-11-05)

- **Motivo:** o Dirk Beyer relatou no Zulip (31/10) execuções do Map2Check mortas pelo OOM
  killer do sistema. A análise do Philipp Wendler foi que a ferramenta enche o disco de
  arquivos e esgota a memória. Não temos a lista das tarefas afetadas.
- **Mecanismo, confirmado no código do BenchExec 3.34:** o que a ferramenta escreve fica em
  um tmpfs, "a RAM disk that is included in the memory limit" (`containerexecutor.py`).
  Encher o disco e esgotar a memória são o mesmo sintoma. O BenchExec não mexe em
  `RLIMIT_CORE`; dentro do contêiner, `ulimit -c` é `unlimited`.
- **Sonda:** o archive exato do Zenodo (23672409, md5 conferido) no
  `map2check-testcomp-env`, com contêiner de 7 GB e 900 s. A cada 5 s, amostra do diretório
  de trabalho, de `/tmp` e do `memory.current` do cgroup. Ressalva: a sonda grava em bind
  mount, não em tmpfs.
- **Causa:** cada `.ktest` carrega todos os objetos simbólicos inteiros. No Intel-TDX
  (havoc), isso dá ~770 KB por teste, e o KLEE despeja no fim de cada fase todos os estados
  vivos. Em cover-branches, a TDX gerou 2 651 testes (2,0 GB em `klee-out-0`) para uma suíte
  que aproveitou 36, e depois mais 2 470, dos quais nenhum entrou. Os vetores ainda são
  copiados para `seeds/afl` e `seeds/kleeprev`. O Intel-TDX tem 658 das 1 902 tarefas do
  Cover-Error oficial e também entra no Cover-Branches.
- **Correção** (branch `fix/testcomp-klee-disk`, a partir do `develop` `0bca42eb8`):
  - `--only-output-states-covering-new` no KLEE, **só** em cover-branches. O filtro também
    vale para o despejo no fim da fase. Cover-error, SV-COMP, alternância e exportação de
    sementes não mudam.
  - O wrapper zera o `RLIMIT_CORE` (soft) antes de iniciar o `map2check`, nos dois modos.
  - Ficaram de fora, por risco de desempenho: `--dump-states-on-halt` só na última fase,
    teto em bytes na exportação de sementes, guarda de disco e `--max-memory`.
- **Testes:**
  - novo teste 40 em `test_testcomp_regressions.sh`: RED com 64 testes para 64 caminhos
    sobre o mesmo código, GREEN com 5;
  - o programa do teste 5 (teto de 50) foi reescrito com 64 caminhos de código próprio,
    porque o antigo passou a gerar 5;
  - novo `test_wrapper_core_dumps.sh`: RED `unlimited`, GREEN `0`;
  - todas as suítes de integração do CI passam no `install_kd`, inclusive o
    `test_cover_branches.sh` (TestCov 100,0 %).
- **A/B de consumo:** o archive do Zenodo contra um archive gerado pelo `make-archive.sh` a
  partir do `install_kd`. Pelo CRC, só `map2check` e `map2check-wrapper.py` diferem.
  Uma execução por tarefa, 900 s:

| tarefa | disco (base → correção) | memória do cgroup | testes do KLEE por fase | suíte |
|---|---|---|---|---|
| TDX `tdh_sys_config…havoc_object`, cb | 2,31 → **0,20 GB** | 5,08 → **1,64 GB** | 2 651 / 2 470 → 116 / 134 | 50 → 50 |
| TDX (mesma), ce — não alterado | 0,98 → 1,16 GB | 3,83 → 4,66 GB | 772 / 1 085 / 1 → 1 009 / 1 304 | 0 → 0 |
| seq `pals_lcr.6…BOUNDED-12`, cb | ~0 → ~0 | 0,39 → 0,38 GB | 292 → 51 | 50 → 50 |
| ECA `Problem10_label22`, cb | 0,06 → 0,01 GB | 2,24 → 2,29 GB | 854 / 1 009 / 1 080 → 14 / 43 / 86 | 50 → 50 |
| Loops `fermat1-ll_valuebound2`, cb | ~0 → ~0 | 0,36 → 0,36 GB | 7 → 5 | 7 → 5 |

- **A/B de cobertura** (novas execuções de 900 s com as suítes guardadas, TestCov 3.11 em
  `--no-isolation`, 50 s por teste):

| tarefa | base | correção |
|---|---|---|
| Loops `fermat1-ll_valuebound2` | 7 casos, 37,5 % | 5 casos, **37,5 %** |
| ECA `Problem10_label22` | 50 casos, 37,81 % | 50 casos, **51,24 %** |
| ECA `Problem05_label57` | 50 casos, 2,57 % | 50 casos, **3,85 %** |

- **Leitura:**
  - O consumo da TDX em cover-branches cai uma ordem de grandeza, sem mudar a suíte.
  - Nenhuma tarefa perdeu cobertura. As ECA ganham porque a suíte é preenchida por ordem
    de chegada: sem os caminhos redundantes, a fase 4 passa a ter vaga (na ECA 10, 25
    casos novos).
  - Ressalvas: uma execução por braço, com a variância do fuzzer; nenhuma sonda local
    chegou aos 15 GB; não sabemos quais tarefas foram mortas. A seleção da suíte por
    ordem de chegada e o teto de 50 ficaram na issue #92.

## Pré-rodada da Test-Comp 2027: memória contra o limite do cgroup (2026-11-07)

- **Motivo:** os resultados da pré-rodada `map2check.2026-10-29_21-07-49` (BenchExec
  3.35-331, 900 s, **3 GB, 1 núcleo**, VerifierCloud) e os 16 288 logs, todos públicos em
  `test-comp.sosy-lab.org/2027/results/results-verified/`:
  - 14 507 `ERROR`, 1 747 `OUT OF MEMORY` e 34 `FAILED (KILLED BY SIGNAL 1)`, sem nenhum
    `DONE`;
  - **os 14 507 `ERROR` terminam com a linha `DONE`.** O módulo tool-info usado era anterior
    ao benchexec#1352, mergeado em 02/11.
- **Onde morreram os 1 747 OOM** (última linha e última fase de cada log):
  - 1 386 em Cover-Branches e 361 em Cover-Error, espalhados por 22 conjuntos, não só no
    TDX (Hardware 671, Combinations 225, Arrays 173, DeviceDrivers 129…);
  - **821 no seeding do KLEE.** No KLEE 3.1, o laço de seeding (`Executor::run`) não chama
    `checkMemoryUsage()`, então o `--max-memory` não vale ali;
  - cerca de 200 com o KLEE no teto de 2 000 MB, o que, somado ao tmpfs, passa de 3 GB;
  - **239 na fase 1 do AFL++.** O afl-fuzz roda o alvo sem limite de memória.
- **Os 34 SIGHUP:** todos `*_havoc_memory` do TDX em Cover-Error, em 31 máquinas, com cerca
  de 889 s. Os logs param na fase 8 (KLEE), no despejo dos estados após o `HaltTimer`. Sem
  medições, o que é compatível com o OOM killer do sistema derrubando o BenchExec (leitura
  do Dirk).
- **Sonda de cgroup:** dentro do `runexec` 3.34, `/proc/self/cgroup` mostra `0::/`, e
  `/sys/fs/cgroup/memory.max` = 2 999 996 416 (o limite), além de `memory.current`.
- **Correção** (branch `fix/testcomp-memory-governor`, a partir do `develop` `d4f465b47`):
  - `utils/memory_budget.hpp` lê o limite do cgroup (`MAP2CHECK_MEMORY_LIMIT_MB` sobrepõe);
  - `--max-memory` do KLEE = 40 % do limite, no máximo 2 000 MB (com 3 GB, 1 144 MB; com
    15 GB, igual a antes);
  - o vigia do KLEE lê `memory.current` a cada 0,5 s: SIGINT a 80 %, SIGKILL a 92 %. A fase
    conta como incompleta;
  - o alvo do afl-fuzz (`-m`) e os replays nativos (`ulimit -v`) ficam com um terço do
    limite;
  - depois de cada fase do AFL++, mata os alvos que sobraram. O afl-fuzz faz `setsid()` no
    forkserver (`afl-forkserver.c:1066`), então os alvos ficam fora do grupo do `timeout`.
- **A/B no BenchExec 3.34** (`run.sh generate`, 900 s / 3 GB / 1 núcleo, uma execução por
  braço; base = archive do Zenodo 23672409, md5 conferido; correção = `make-archive.sh` do
  `install_mg`; pelo CRC, só `map2check` e o wrapper diferem). Cobertura pelo TestCov
  (gcc, sem formatação):

| tarefa | prop. | base | correção (mg) |
|---|---|---|---|
| `data_structures_set_multi_proc_ground-2` | cb | OOM (6 s), suíte inválida | done (328 s), **65,22 %** |
| `btor2c-lazyMod.h_segments` | cb | OOM (79 s), 57,89 % | done (820 s), **84,21 %** |
| `partial_mod_count_limited_1` | cb | OOM (61 s), 85,71 % | TIMEOUT (CPU 909 s, parede 871 s), **92,86 %** |
| `Problem05_label40+token_ring.01.cil-1` | cb | done (612 s), 3,68 % | done (797 s), 3,81 % |
| TDX `tdg_servtd_wr__expected__cover_exit_havoc_object` | ce | OOM (182 s), 0 testes | done (260 s), 0 testes |
| TDX `tdg_mr_report__unconstrained__cover_exit_success_havoc_memory` | ce | done (423 s), 0 testes | done (500 s), 0 testes |

- **O TIMEOUT:** CPU acima do tempo de parede, com 1 núcleo, indica um processo vivo depois
  do wrapper. Numa sonda `runexec` da mesma tarefa, com amostras do `ps` a cada 5 s:
  - os forkservers do AFL++ aparecem como líderes de sessão (`Ss`), e os alvos persistentes
    ficam parados (`T`);
  - nessa execução: `DONE`, 875 s de parede, 558 s de CPU, pico de **2,42 GB**;
  - o vigia parou o KLEE nas fases 2, 4 e 6 ("80% of its memory limit"), sempre no seeding.
  - Daí o `killLeftoverTargets` e o teste `test_fuzzer_leftovers.sh` (afl-fuzz falso que
    deixa um alvo numa sessão nova). RED: o processo sobrevive ao map2check. GREEN: some.
- **Leitura:**
  - nas 3 tarefas em que o base dá OOM em Cover-Branches, a correção termina e cobre mais;
  - o OOM do TDX havoc_object em Cover-Error desaparece. Nenhum braço acha a violação nessas
    duas tarefas, como na rodada de 05/11;
  - nada piora.
  - Ressalvas:
    - uma execução por braço, e a máquina estava em swap ("System has swapped");
    - nesta tarefa, o seeding do KLEE enche a memória em toda fase. O KLEE sobrevive, mas
      quase não explora. Um teto no número ou no tamanho das sementes fica como próximo
      passo;
    - o SIGHUP não foi reproduzido localmente.
- **Braço mg2** (com `killLeftoverTargets`, mesmas tarefas e limites): as 6 tarefas `done`.

| tarefa | CPU / parede (s) | cobertura |
|---|---|---|
| `data_structures_set_multi_proc_ground-2` | 465 / 865 | 65,22 % |
| `btor2c-lazyMod.h_segments` | 436 / 839 | 84,21 % |
| `partial_mod_count_limited_1` | 863 / 860 (era TIMEOUT) | 92,86 % |
| `Problem05_label40+token_ring.01.cil-1` | 888 / 866 | 3,90 % |
| TDX havoc_object (ce) | 436 / 833 | 0 testes |
| TDX havoc_memory (ce) | 470 / 886 | 0 testes |

- **CPU acima da parede:**
  - nenhuma das 14 507 execuções oficiais do binário antigo tem isso;
  - numa sonda `runexec` do Problem05 sozinho, com amostras do `ps` a cada 1 s: 844,5 s de
    CPU para 838,6 s de parede, e só o `map2check` vivo no fim. O excesso grande vinha dos
    alvos que sobravam;
  - o que resta (até 22 s com a máquina carregada) levou a `SHUTDOWN_MARGIN` do wrapper de
    20 para 30 s: o Map2Check recebe 870 s de parede.
- **Pacote final** (`map2check-mg3.zip`, md5 `c53d5053072baf2461e132ad1a0944ee`):
  - em relação ao mg2, pelo CRC, só o wrapper muda;
  - smoke test num `ubuntu:24.04` limpo, com `python3` e `gcc-multilib`: passou;
  - BenchExec com 120 s: `done`.

## Rodada CP-corpus (2026-11-08): corpus do fuzzer em caminhos podados (mg4 → mg5 → mg6)

24 tarefas de Cover-Branches (`tacas-results/MEM/cp.tsv`: 14 Hardness, 6 Floats, 2 Loops,
2 Arrays), 900 s / 3 GB / 1 núcleo, TestCov gcc. Base: Zenodo 24031752. Uma execução por
braço, com a máquina disputada (o BenchExec avisou de swap).

| Braço | Mudança | Soma | Pior que a base |
|---|---|---|---|
| base | — | 7,81 | — |
| mg4 | o replay grava o log em caminho podado | 13,71 | kloop_100-32: 62,7 → 2,4 |
| mg5 | + tira o valor rejeitado do vetor | 13,14 | kloop_100-32: 2,4 |
| mg6 | + prefixos podados do fuzzer cedem lugar (`189de2c6a`) | 13,56 | nenhuma |

- **Causa da regressão do mg4:** os prefixos curtos do fuzzer ocupavam as 50 vagas da suíte e
  as entradas completas (17 leituras) ficavam de fora. No mg6 eles entram como casos podados,
  depois das entradas completas: kloop_100-32 volta a 62,7.
- **A hipótese do mg5** (o `abort()` no fim do teste) estava errada; o mg6 mantém o corte
  do valor rejeitado.
- **mg6 em relação ao mg4:** steplocals (74,7 → 4,0) e filler_pr_ci-166 (41,6 → 2,0) caíram
  até o nível da base; softmax e cartpole ficaram abaixo do mg4. Com uma execução só, não
  dá para separar o efeito do ruído.

### Juliet WASM da campanha JBCS: o `OVERFLOW` não discrimina (2026-11-27)

- **Resultado** (`tacas-results/JBCS/wasm-juliet/results.csv`, 290 s):
  - bad: 15/15 `FALSE`;
  - good: 15/15 `FALSE`, quando o esperado é `TRUE`.
  - As 30 execuções reportam a mesma violação, `OVERFLOW` em `map2check_property line 0`.
- **Teste mínimo:** um `int main(void){return 0;}`, compilado com wasi-sdk 33 e rodado com
  `--wasm --memtrack`, também dá `FALSE`/`OVERFLOW`. O mesmo código lifted, compilado nativo
  com os `WasmRuntimeStubs` e sem instrumentação, termina sem trap. O falso alarme vem da
  instrumentação, não do runtime.
- **Causa:** `MemoryTrackPass::instrumentWasmBoundsCheck`, inalterada desde `524463b05`
  (2026-07-04).
  - Ela trata o último índice de qualquer GEP com 3 ou mais operandos como offset na memória
    linear.
  - Na prática, isso pega acessos a campos de struct do wasm2c: `w2c_<mod>` campos 1 e 2,
    `wasm_rt_memory_t` campos 0 e 5, `__va_list_tag`. Vira
    `map2check_wasm_check_access(<índice do campo>, n)`, que não está no `allocation_log` e
    dispara `FALSE_OVERFLOW` já em `init_globals`.
  - No `trivial`, os 14 pontos checados são todos campos de struct. Nenhum acesso real à
    memória linear é checado: `i32_load_default32` e afins leem por `memcpy` a partir de
    `mem->data + addr`, não por GEP + load.
- **Consequência:**
  - No modo WASM, todo programa sai `FALSE`.
  - O 15/15 da v15 no artigo (`docs/reports/wasm-juliet-validation.csv`) é deste mesmo código
    e não mede detecção.
- **O que uma correção precisa:**
  - checar só endereços derivados de `wasm_rt_memory_t.data`, inclusive os que passam por
    `memcpy` nas funções `*_load_*`/`*_store_*`;
  - tratar como válidas a pilha sombra e os segmentos de dados, não só os blocos do
    `dlmalloc`.

### Modo WASM refeito: checagens da memória linear, runtime e módulos-biblioteca (2026-11-28)

- **Branch:** `fix/wasm-memory-checks`, a partir de `develop` `99ad840f1`. Build em
  `build_wasm` / `install_wasm`.
- **O conserto, em seis partes:**
  1. **Checagem.** `MemoryTrackPass` em `-wasm-mode` já não instrumenta loads e stores.
     Instrumenta as chamadas aos helpers do wasm2c:
     - `*_load*`/`*_store*` (com o offset e a largura);
     - `memory_copy`/`memory_fill`;
     - as chamadas ao alocador (`malloc`/`dlmalloc`, `calloc`, `realloc`, `aligned_alloc`,
       `free`), envolvidas por `map2check_wasm_alloc_enter`/`_leave`.

     O runtime (`WasmRuntimeStubs.c`) faz o resto:
     - guarda a tabela de blocos vivos;
     - trata como heap tudo dali para cima;
     - acesso no heap fora de um bloco vivo vira `valid-deref`;
     - `free` de algo que não é início de bloco vivo vira `valid-free`;
     - acessos na página nula (os primeiros 1024 bytes, ou 1/16 da pilha) viram
       `valid-deref`;
     - durante o próprio alocador, a checagem fica desligada.
  2. **Instrumentação nativa desligada em `--wasm`.** Ela marcava todo acesso a
     `mem->data` como deref de bloco não rastreado. É o segundo `FALSE` falso: depois do
     `OVERFLOW` vinha `FALSE-DEREF` em `load_data`.
  3. **Runtime:**
     - **Tabela de funções:** a tabela `funcref` tinha 8 bytes por elemento, mas cada
       elemento ocupa 32. O `funcref_table_init` estourava em todo módulo com chamada
       indireta (todo stdio), e o KLEE parava no `instantiate` com "out of bound pointer".
     - **Reset por execução (`map2check_wasm_reset`):** o modo persistente do AFL++ herdava
       blocos, a profundidade do alocador e o stdin já consumido da execução anterior. A
       estabilidade era de 49%, e o `stdin_bad` nunca era achado.
     - **WASI preview 1 completo.** `fd_read` no fd 0 entrega até 8 bytes não
       determinísticos ao todo. `proc_exit` chama `map2check_success` e `exit`; antes ele
       retornava e caía no `unreachable`.
     - **Traps:**
       - `OOB` vira `valid-deref`;
       - `UNREACHABLE` (o `abort()`) poda o caminho, como no nativo;
       - os demais viram `abort`, uma execução que não prova nada.
  4. **`-DWASM_RT_USE_MMAP=0`** no código lifted, no wrapper e nos stubs. O padrão do WABT
     em 64 bits usa guard pages e desliga a checagem de limites; com o `calloc` do runtime,
     acesso fora da memória virava crash nativo. `WASM_RT_NONCONFORMING_UNCHECKED_STACK_EXHAUSTION=1`,
     porque o contador de profundidade é thread-local e o KLEE 3.1 não implementa
     `llvm.threadlocal.address` (todo caminho terminava em `.exec.err`). O preço: recursão
     sem limite não vira trap.
  5. **Issue #72:**
     - Módulo sem `_start` (reactor ou `--no-entry`):
       - roda com `--entry-function f[,g]`, que chama `_initialize` e depois cada
         exportação, com argumentos não determinísticos;
       - sem a flag, recusa listando as exportações (exit 1).
     - `--wasm` com `--check-overflow`, alvo, asserts, memcleanup ou Cover-Branches é
       recusado (exit 3). Antes, `--wasm` trocava o modo para memtrack em silêncio.
     - No nativo:
       - `--entry-function` só era lido dentro do bloco `--wasm`;
       - agora vale para C, e o `NonDetPass` gera `__map2check_entry_harness__`, que dá a
         escalares valores não determinísticos e a cada ponteiro um `alloca` do tamanho do
         tipo apontado (pelo DWARF), com conteúdo não determinístico;
       - programa sem `main` e sem `--entry-function` é recusado (exit 1), em vez de gastar
         o orçamento até um `UNKNOWN` por erro de link.
  6. **Limpeza:** wrapper, `.c`/`.h`/`.ll` do wasm2c e o `.bc` lifted não ficam mais em
     `/tmp`; antes eram 4 a 5 arquivos por fase.
- **Testes pontuais** (300 s, `map2check-v9-eval` com 3 GB, todos no `install_wasm`):
  - `TRUE`: trivial, heap seguro, `calloc`/`realloc`/`strdup`, divisão protegida,
    `abort()`, `exit(3)`, biblioteca `soma` e biblioteca `init_buf,put`;
  - `FALSE` (`valid-deref`): heap overflow, overflow guiado por stdin, use-after-free,
    overflow de `realloc`, NULL, fora da memória e biblioteca `put_bad`;
  - `FALSE` (`valid-free`): double free;
  - `UNKNOWN`: o seguro guiado por stdin. O KLEE não esgota um índice simbólico sobre a
    memória linear de 128 KB, que é um único objeto.
  - Limitação documentada: overflow que fica dentro da pilha dá `TRUE` (o binário não
    carrega limites de objetos da pilha ou globais).
  - Nativo `--entry-function`:
    - `soma` e `soma_segura` dão `FALSE` com `OVERFLOW` (1 a 2 s);
    - `mul_segura` com `--memtrack` dá `TRUE`;
    - sem `main`, recusa com exit 1 em 0 s.
- **Também corrigido:** `--debug` num `UNKNOWN` sem fonte C (`.bc` ou `--wasm`) dava
  SIGSEGV depois do veredito. O `generateTestCase` lia o `SourceCodeHelper`, que não
  existe nesse caso.
- **Testes:**
  - `tests/integration/test_wasm_pipeline.sh` reescrito como tabela estrita: 23 casos
    passam e 1 é limitação documentada (overflow na pilha dá `TRUE`);
  - novo `tests/integration/test_entry_function.sh` (7/7), incluído no CI;
  - `test_wasm_entrypoint.sh` passa (3/3);
  - a lista de regressão do CI inteira passa no `install_wasm` (14 scripts, 155
    checagens, 0 falhas);
  - cppcheck C/C++ com as flags do CI: 0 achados;
  - 15/15 testes unitários.
- **Corpus Juliet WASM ampliado** (`tests/juliet/wasm/`):
  - 50 casos, bad e good, ou seja, 100 execuções: os 15 da validação v15 mais 35 sorteados
    por ordem de sha1 do nome, com cota por CWE (`select_corpus.py`);
  - entram double free, use-after-free, NULL, free fora do heap e free fora do início
    (415, 416, 476, 590, 761);
  - os 100 compilam com wasi-sdk 33;
  - harness: `run_wasm_juliet.sh` (290 s, como no artigo);
  - a rodada roda no `install_wasm_j100`, cópia congelada do build sem o harness da #72 nem
    o conserto do `--debug`, que não afetam programas com `_start`. O diff-fonte fica em
    `tacas-results/JBCS/wasm-juliet-100.source.diff`.

### Juliet WASM, 100 execuções: primeira rodada e um falso positivo (2026-11-28)

- **Rodada:** `install_wasm_j100` (commit `7af44b3f1` sem o harness da #72), 290 s,
  `tests/juliet/wasm/corpus-50.csv`. Os resultados estão em
  `tacas-results/JBCS/wasm-juliet-100/`.
- **Bad:** 41/50 `FALSE` (28 `valid-deref`, 14 `valid-free` no total das 100) e 9 `TRUE`.
  Os 9 são todos de pilha (`alloca`, arrays declarados ou índice negativo/grande em array
  local): CWE121 ×3, 124 ×2, 126 ×2, 127 ×2.
- **Good:** 42/50 `TRUE`, 7 `TIMEOUT` e 1 `FALSE`.
  - Os 7 são os 5 `fgets` e os 2 `CWE761 console`, todos com stdin simbólico.
  - O `FALSE` é o `CWE416_Use_After_Free__return_freed_ptr_01`.
- **O falso positivo:** o `printLine` de uma string de 9 bytes faz o `strlen` do musl ler
  a palavra alinhada que começa no offset 8 e passa 3 bytes do fim do bloco. O nativo faz o
  mesmo sem problema, porque a leitura não sai do chunk.
  - Correção: um load de 4 ou 8 bytes, alinhado, cujo primeiro byte está no bloco e que não
    passa da próxima fronteira de alinhamento é tolerado.
  - Stores e `memory_copy` continuam estritos.
  - Novo caso `strlen_tail_ok` no `test_wasm_pipeline.sh`.
  - Os três casos reconferidos (CWE416 `return_freed_ptr`, CWE122 `c_CWE129_large`, CWE126
    `malloc_char_memcpy`) dão bad `FALSE`, good `TRUE`.
- **Consequência:** como a semântica da checagem mudou, a rodada do artigo é refeita
  inteira no build do commit do PR.

### Juliet WASM, 100 execuções: rodadas finais e localização (2026-11-28)

- **Rodada no `d38ff5a43`** (`tacas-results/JBCS/wasm-juliet-100-final/`):
  - bad: 41/50 `FALSE` e 9 `TRUE`, sem `UNKNOWN`;
  - good: 43/50 `TRUE`, **0 `FALSE`** e 7 `UNKNOWN`;
  - o falso positivo do CWE416 `return_freed_ptr` sumiu;
  - mediana do `FALSE`: 4 s.
- **`0cfc68063`:** a violação passa a informar a pilha de funções do módulo, os 10
  frames mais internos, com nomes da name section. Antes saía `line 0`, função vazia.
- **Rodada no `0cfc68063`** (`tacas-results/JBCS/wasm-juliet-100-site/`, copiada para
  `tests/juliet/wasm/results-0cfc68063/`):
  - os 100 vereditos são idênticos aos do `d38ff5a43`;
  - **localização:** nas 41 violações de bad, a pilha contém a função `_bad` do caso. Em 32
    ela é o frame mais interno. Nas outras 9, o frame mais interno é uma rotina chamada a
    partir dela: `memchr` ×4, `wcscpy` ×2, `wmemchr`, `wcsncpy` e `printStructLine`
    (`tests/juliet/wasm/sites.py`).
- **Os 9 `TRUE` de bad:** overflows de pilha (CWE121 `large`/`alloca_memcpy`/
  `declare_loop`, CWE124 `negative`/`alloca_cpy`, CWE126 `large`/`alloca_memmove`, CWE127
  `negative`/`declare_ncpy`).
  - Os 3 CWE121 detectados (`fgets`, `CWE805_int_declare_memmove`, `CWE806_char_alloca_ncat`)
    saem da pilha: um índice lido de stdin e duas cópias de 100 elementos num buffer de 50.
- **Os 7 `UNKNOWN` de good:** os 5 `fgets` e os 2 `CWE761 console`. O stdin é simbólico,
  e um índice simbólico sobre a memória linear de 128 KB (um único objeto para o KLEE)
  não se esgota em 290 s.
- **Artigo:** usa estes números (JBCS `feat/campanha-9.0`).
