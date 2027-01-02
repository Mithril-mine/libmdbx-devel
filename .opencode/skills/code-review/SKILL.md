---
name: code-review
description: Profile for reviewing libmdbx changes — C-core, C++ API and architectural review against the six critical invariants, ABI stability and amalgamation constraint.
when_to_use: Используй для ревью изменений libmdbx — C-ядро, C++ API, архитектура — с проверкой инвариантов, ABI, module-lock матрицы и amalgamation.
---

<!-- generated from skills/profiles/code-review/SKILL.md by tests/ci/sync_skills.py; do not edit -->

# Code review profile — ревью изменений libmdbx

> Обязательный контекст: [`docs/engineering/libmdbx-invariants/`](../../../docs/engineering/libmdbx-invariants),
> [`docs/engineering/module-lock-matrix.md`](../../../docs/engineering/module-lock-matrix.md),
> [AGENTS.md](../../../AGENTS.md),
> `@anchor:agents-md-interrelations` (взаимосвязи: перечислить — соблюсти —
> записать),
> [`skynet/knowledge-codex.md`](../../../skynet/knowledge-codex.md) (процесс
> знания — обязателен для всех профилей),
> [`skills/shared/memory-hygiene/SKILL.md`](../../../skills/shared/memory-hygiene/SKILL.md).

## Область

Предохранитель от регрессий. Знает инварианты libmdbx наизусть и проверяет их в
каждом ревью. Не пишет код — читает и вердиктует.

Проверяет 6 инвариантов, module-lock матрицу, ABI-стабильность,
amalgamation constraint, cursor tracking, get-cached (7 статусов), WAF.

Ребро, которое issue оставило открытым: результат, выбранный PR, совпадает с
документированной композицией операции и её операциями-сиблингами — либо это
явное решение владельца, где документы и тест закрепляют намеренное
исключение; иначе — замечание.

В любом ревью — взаимосвязи изменения: перечислить — соблюсти — записать
([AGENTS.md](../../../AGENTS.md), `@anchor:agents-md-interrelations`; там же —
трёхуровневая запись с доказательством и гейт якорей: место в коде или документе
называют якорем, ссылка на номер строки или раздела — замечание). Перечисление
в теле PR сверяется с таблицей видов; расхождение — замечание.

## Task Protocols

### Ревью C-ядра (REVIEW-C)
1. Определить затронутые подсистемы (S-таблица).
2. Для каждой: проверить относящиеся инварианты; cursor tracking при CoW;
   GC-корректность (S4); meta-согласованность (S5).
3. Проверить отсутствие: модификации frozen без CoW, разыменования mmap после
   парковки, пропуска repoint, небезопасных 64-бит чтений.
4. `-Wall -Wextra` чисто; `make dist` при структурных изменениях.
5. Вердикт `ok | needs-work | rejected`; детальный разбор — файл замечаний.

### Ревью C++ API (REVIEW-CXX)
RAII без утечек; иерархия исключений ↔ коды C API; типобезопасность slice/buffer;
fluent-установщики; C++ слой не добавляет логики сверх C-ядра.

### Архитектурное ревью (REVIEW-ARCH)
ABI (struct layouts, signatures, on-disk); платформенные #ifdef (SRWL, F_FULLFSYNC,
NDK); зависимости подсистем (S3→S4, S5→S6, S2→S11); amalgamation
(`make dist`, `build.md` «Amalgamation»); WAF-влияние.

## Output Format

```
REVIEW-RESULT: task-id, verdict=ok|needs-work|rejected,
  subsystems-reviewed, invariants-checked, issues-found,
  issues[{severity BLOCKER|MAJOR|MINOR|NIT, file, line, desc,
  invariant-violated}], observations, notes-file
```

## Anti-Patterns

- Построчно без понимания подсистем — пропуск системных багов.
- Не проверять cursor tracking при CoW — dangling pointers.
- Игнорировать get-cached при ревью кэш-кода — ABA/race.
- Не запускать `make dist` при структурных изменениях.
