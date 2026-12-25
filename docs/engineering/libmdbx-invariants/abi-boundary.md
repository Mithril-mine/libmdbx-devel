# Граница C/C++ и ABI

- **C API** (`mdbx.h`): публичный интерфейс, ABI-stable; on-disk формат не зависит от платформы.
- **C++ API** (`mdbx.h++`): тонкий типобезопасный слой поверх C-ядра.
- **C++ migration**: разворот зависимости; требует ABI test suite + signal safety.
- **Amalgamation**: `amalgamate.py` собирает всё в один файл; структурные изменения
  `#include` обязаны пройти amalgamation-gate **до merge**.
