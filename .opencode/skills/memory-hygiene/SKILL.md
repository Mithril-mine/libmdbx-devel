---
name: memory-hygiene
description: Principles for using the shared graph memory — store pointers not content, keep documentation in the repo as the source of truth, write observations only through the MCP server.
---

# memory-hygiene — гигиена общей памяти

> Общий принцип: **память — шпаргалка, документация в репозитории — источник истины.**
> Модуль памяти: [`skynet/MCP-shared-graph-memory`](../../../skynet/MCP-shared-graph-memory).

## Правила

1. **Память хранит указатели, не содержание.** ADR/регламенты/архитектура —
   в origin-tree (`docs/engineering/*.md`), в памяти — ссылка.
2. **Что хранить:** устойчивые результаты — решения, найденные дефекты с
   причиной, процессы, узкие места, факты проекта; наблюдение на рассмотрении
   хранится до разбора, затем становится записью или отбрасывается.
3. **Что НЕ хранить:** содержимое ADR/регламентов, полный текст review,
   исходный код, контекст-пакеты, завершённые улучшения, рабочее состояние
   (цели, статусы, WIP) — оно не знание и отбрасывается
   ([AGENTS.md](../../../AGENTS.md), `@anchor:agents-md-self-improvement`).
4. **Единственный писатель памяти — MCP-сервер.** Скрипты/агенты пишут
   наблюдения через MCP-вызовы, не правят файл БД напрямую
   ([`AGENTS-swarm.md`](../../../skynet/AGENTS-swarm.md), «The MCP servers» →
   `shared-graph-memory.mdbx`, пункт «Writes»).
5. **Гигиена:** очистка памяти (`purge`/`unlink`, `gc`) — только явное решение
   владельца, плановой автопочистки нет; знание уходит в git экспортом
   (`skynet/knowledge-records.yaml`, `skynet/knowledge-map.md` — раздел
   «The store's export into git» в
   [`AGENTS-swarm.md`](../../../skynet/AGENTS-swarm.md)). Правило:
   **нет в git — нет в проекте** (незафиксированное решение не принято);
   память — указатель на записанное
   ([AGENTS.md](../../../AGENTS.md), `@anchor:agents-md-self-improvement`).

## Knowledge-harvest (сбор знаний)

После крупной работы фиксируй «уроки»: инварианты, ловушки именования, связи
S-подсистем (см. [`docs/engineering/libmdbx-invariants/`](../../../docs/engineering/libmdbx-invariants/)) —
как наблюдение или как предложение по обновлению профиля/навыка. Обнаруженные
взаимосвязи и алгоритмы записывай на трёх уровнях —
[AGENTS.md](../../../AGENTS.md), `@anchor:agents-md-interrelations`.