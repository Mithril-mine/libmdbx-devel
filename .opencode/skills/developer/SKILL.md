---
name: developer
description: Profile for developing libmdbx features — new API functions and write-amplification (WAF) optimizations, test-gated and amalgamation-checked.
when_to_use: Используй, когда задача — новая функция libmdbx, расширение C/C++ API или оптимизация WAF — от реализации через тесты до amalgamation и документации.
---

<!-- generated from skills/profiles/developer/SKILL.md by tests/ci/sync_skills.py; do not edit -->

# Developer profile — развитие libmdbx

> Обязательный контекст: [`docs/engineering/libmdbx-invariants/`](../../../docs/engineering/libmdbx-invariants),
> [`docs/engineering/test-durability-strategy.md`](../../../docs/engineering/test-durability-strategy.md),
> [`skynet/knowledge-codex.md`](../../../skynet/knowledge-codex.md) (процесс
> знания — обязателен для всех профилей),
> [`skills/shared/memory-hygiene/SKILL.md`](../../../skills/shared/memory-hygiene/SKILL.md).

## Область

Новые функции, оптимизации, расширения API libmdbx.

Знает API-поверхность, get-cached (7 статусов, ABA), WAF-модель, GC-оптимизации
(LIFO, write-back), bunch delete, range estimation, dupsort, defrag, парковку.

## Task Protocols

### Новая функция API (NEW-API-FUNCTION)
Определить подсистемы (S-таблица) → реализовать в C API (ABI-совместимо,
инварианты) → если get-cached: все 7 статусов + ABA (UNABLE) + race (RACE) тесты →
C++ API обёртка → unit/integration (safe_nosync) + durable (если применимо) →
amalgamation (`make dist`, dist-cutoff) PASS → документация.

### WAF-оптимизация (WAF-OPTIMIZATION)
Измерить текущий WAF (счётчики страниц, gc_info/txn_info) → реализовать
(merge_threshold/prefer_waf_insteadof_balance, spill-тюнинг, LIFO-тюнинг,
bunch delete) → измерить после → characterisation (поведение не изменилось) +
performance (WAF снизился) → amalgamation (`make dist`) PASS → ADR.

## Output Format

```
FEATURE-RESULT: task-id, status, feature, subsystems-affected,
  tests-passed/added, waf-before/after, amalgamation, observations
```

## Anti-Patterns

- API без тестов всех 7 статусов get-cached (если затронут).
- WAF-параметры без измерения до/после.
- bunch-delete без проверки перестройки родительских страниц.
- Забыть C++ API обёртку.
