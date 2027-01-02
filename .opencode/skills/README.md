# Active skills (.opencode/skills)

Это **активные копии** навыков, обнаруживаемые opencode через `skill` tool.
Копии **генерируются** — редактировать их нельзя; канонические исходники
(для редактирования) — в [`skills/`](../skills/).

Правила синхронизации (механизм — [`tests/ci/sync_skills.py`](../../tests/ci/sync_skills.py),
описание — [`skills/README.md`](../../skills/README.md), раздел «Синхронизация»):

- канонические навыки: `skills/profiles/*/SKILL.md`, `skills/shared/*/SKILL.md`,
  `skills/superpowers/*/SKILL.md`, `skills/cpp/modern-cpp-en/SKILL.md`,
  `skills/refactor/SKILL.md`, `skills/libmdbx-amalgamated/SKILL.md`;
- из каждого генерируется ровно один файл — `.opencode/skills/<name>/SKILL.md`:
  фронтматтер как в источнике, после него маркер
  `<!-- generated from skills/... by tests/ci/sync_skills.py; do not edit -->`,
  относительные ссылки переписаны на те же цели канонического дерева
  (копия навыка `skills/<область>/<имя>/` лежит на той же глубине, копия
  одиночного `skills/<имя>/` — на уровень глубже; из
  `.opencode/skills/<name>/` путь до корня репозитория — `../../../`);
- регенерация после правки канонического источника:
  `python3 tests/ci/sync_skills.py`;
- контроль рассинхрона: `python3 tests/ci/sync_skills.py --check` — CI-гейт
  (`ci-dispatch.yml`, job `validate-config`); правка копии или забытая
  регенерация делают его красным.

То же самое дерево копий генерируется в [`.agents/skills/`](../../.agents/skills/)
для ZCode; содержимое копий идентично.
