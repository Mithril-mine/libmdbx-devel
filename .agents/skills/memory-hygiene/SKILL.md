---
name: memory-hygiene
description: Principles for using the shared graph memory — store pointers not content, keep documentation in the repo as the source of truth, write observations only through the MCP server.
when_to_use: Используй при любой работе с общей памятью агентов — хранить указатели, а не содержание; документация в репозитории остаётся источником истины.
---

<!-- generated from skills/shared/memory-hygiene/SKILL.md by tests/ci/sync_skills.py; do not edit -->

# memory-hygiene — гигиена общей памяти

> Общий принцип: **память — шпаргалка, документация в репозитории — источник истины.**
> Модуль памяти: [`skynet/MCP-shared-graph-memory`](../../../skynet/MCP-shared-graph-memory).
> Канон процесса управления знаниями — что есть знание, жизненный цикл,
> доставка, две петли — [`skynet/knowledge-codex.md`](../../../skynet/knowledge-codex.md);
> здесь только оперативные правила гигиены памяти.

## Правила

1. **Память хранит указатели, не содержание.** ADR/регламенты/архитектура —
   в origin-tree (`docs/engineering/*.md`), в памяти — ссылка.
2. **Что хранить и что не хранить** — определяет кодекс знания
   ([`skynet/knowledge-codex.md`](../../../skynet/knowledge-codex.md),
   «Что есть знание и что им не является»): устойчивый результат с
   доказательством; рабочее состояние (цели, статусы, WIP), ход рассуждений
   и пересказ кода — не знание и в память не попадает.
3. **Единственный писатель памяти — MCP-сервер.** Скрипты/агенты пишут
   наблюдения через MCP-вызовы, не правят файл БД напрямую
   ([`AGENTS-swarm.md`](../../../skynet/AGENTS-swarm.md), «The MCP servers» →
   `shared-graph-memory.mdbx`, пункт «Writes»).
4. **Гигиена:** очистка памяти (`purge`/`unlink`, `gc`) — только явное решение
   владельца, плановой автопочистки нет; знание уходит в git экспортом
   (`skynet/knowledge-records.yaml`, `skynet/knowledge-map.md` — раздел
   «The store's export into git» в
   [`AGENTS-swarm.md`](../../../skynet/AGENTS-swarm.md)). Правило:
   **нет в git — нет в проекте** (незафиксированное решение не принято);
   память — указатель на записанное.

## Knowledge-harvest (сбор знаний)

Найденное в работе знание фиксируется по жизненному циклу кодекса
([`skynet/knowledge-codex.md`](../../../skynet/knowledge-codex.md),
«Жизненный цикл единицы знания»): доказательство от кода, теста или лога,
затем три уровня записи — якорь у места, лемма/документ, запись store со
связями ([AGENTS.md](../../../AGENTS.md), `@anchor:agents-md-interrelations`).
Инварианты и ловушки именования — кандидатами в
[`docs/engineering/libmdbx-invariants/`](../../../docs/engineering/libmdbx-invariants).
