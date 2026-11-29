# GIGACODE.md — libmdbx

## Что это за проект

**libmdbx** — транзактивное key-value хранилище с Apache 2.0 license, потомок LMDB. C-библиотека, embedded, memory-mapped, cross-platform (Linux, Windows, macOS, FreeBSD, Android, iOS, Harmony OS).

## Структура

```
libmdbx/
├── mdbx.h              # C API
├── mdbx.h++            # C++ API (RAII-обёртка)
├── CMakeLists.txt      # CMake-билд
├── GNUmakefile         # GNU Make (fallback)
├── src/                # Исходники (не-амалгамирование)
│   ├── alloy.c         # Основной engine (single-CU entry)
│   ├── api-*.c         # Lifecycle: env, txn, cursor, copy, dbi, opts, extra…
│   ├── env.c, txn.c    # Environment / Transaction internals
│   ├── node.c, cursor.c, dbi.c   # B+ tree, cursor, DBI
│   ├── gc-*.c          # Garbage collection
│   ├── lck-*.c         # Locking: POSIX / Windows
│   ├── page-*.c        # Page operations
│   ├── tree-*.c        # Tree search & manipulation
│   ├── spill.c         # Spill-over (large values)
│   ├── cogs.c          # Common objects
│   ├── osal.c          # OS abstraction layer
│   ├── utils.c, logging_and_debug.c
│   ├── essentials.h, internals.h, proto.h, options.h
│   └── tools/          # CLI: chk, copy, dump, load, stat, drop
├── test/               # C++ тест-фреймворк
│   ├── main.c++        # Тестовый harness
│   ├── test.c++        # Основные кейсы
│   ├── cases.c++       # Сценарии
│   ├── chrono.c++      # Тайминги
│   ├── keygen.c++      # Генерация ключей
│   ├── utils.c++       # Утилиты
│   ├── osal-*.c++      # OS-специфичные обёртки
│   ├── stochastic.sh   # Long-running randomized тесты
│   └── CMakeLists.txt
├── ut_and_examples/    # Standalone unit tests и примеры
├── cmake/              # CMake helpers
│   ├── compiler.cmake  # Compiler feature detection
│   ├── profile.cmake   # Build profiles
│   └── utils.cmake     # Semver, versioning
├── docs/               # Документация
└── dist/               # Distribution artifacts
```

## Стек

| Компонент | Детали |
|-----------|--------|
| Язык ядра | C11 (C99 как fallback) |
| API-обёртки | C++11–23 (автоопределение) |
| Сборка | CMake ≥ 3.0.2 (≥ 3.12 рекомендовано) |
| Make | GNU Make ≥ 3.81 |
| Compilers | GCC ≥ 4.8, Clang ≥ 3.9, MSVC ≥ 19.0 (VS 2015), Elbrus LCC ≥ 1.23 |
| Тесты | C++ (Catch2-like harness), `ctest` |
| Sanitizers | ASAN, UBSAN, LSAN, Valgrind |
| Форматирование | LLVM, 120 cols (`.clang-format`) |

## Сборка

### CMake
```bash
cmake -B build -S . -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
cmake --install build --prefix /usr/local
```

Ключевые опции:
- `MDBX_ENABLE_TESTS` — включать тесты (ON)
- `MDBX_BUILD_CXX` — C++ API (ON)
- `MDBX_MANAGE_BUILD_FLAGS` — управлять флагами компиляции (ON)
- `BUILD_SHARED_LIBS` — shared library (ON / OFF для subproject)
- `INTERPROCEDURAL_OPTIMIZATION` — LTO (ON в Release)
- `MDBX_BUILD_TIMESTAMP=unknown` — reproducible build

### GNU Make
```bash
make all          # библиотека + CLI-тулзы
make check        # базовые тесты
make test-asan    # AddressSanitizer
make test-ubsan   # UBSAN
make test-leak    # LeakSanitizer
make test-memcheck# Valgrind
make reformat     # clang-format
```

### Windows
```bash
cmake -B build -G "Visual Studio 16" -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```
Для CRT-free: `-DMDBX_WITHOUT_MSVC_CRT:BOOL=ON`

## Тестирование

- Тесты компилируют **реальный код библиотеки** — симулякры запрещены
- Кроссплатформенность: не сравнивать page-size/derived values с константами, использовать значения из окружения/библиотеки
- Stochastic-тесты (`test/stochastic.sh`) — требуют bash, рекомендуется RAM-disk

```bash
ctest -R smoke           # smoke
ctest                    # полный набор
./test/stochastic.sh     # randomized
./test/stochastic.sh --with-valgrind --loops 2 --db-upto-mb 256
```

## Платформенные нюансы

- **WSL**: только WSL2 (WSL1 возвращает `ENOLCK`)
- **Контейнеры**: `--pid=host` или shared PID namespace
- **macOS**: universal binaries (arm64 + x86_64), мин. target 13.0
- **Docker/cross-container**: `mdbx_chk -V` должен совпадать

## Ссылки

- **AGENTS.md** — основной документ по workflow, git-процессу, PR, ChangeLog, coding conventions
- https://libmdbx.dqdkfa.ru — документация, FAQ, API reference
- https://sourcecraft.dev/dqdkfa/libmdbx — основной репозиторий (amalgamated release)
- https://github.com/Mithril-mine/libmdbx — зеркало
