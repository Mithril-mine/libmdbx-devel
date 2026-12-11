"""Тесты выбора генератора CMake в tools/build_libmdbx.py (ветка win32).

Закрепляют выбор генератора без закрепления имени, четыре кейса:
(1) win32 без ninja и cl — хелпер не передаёт -G вовсе (CMake берёт свой
умолчальный генератор — новейший установленный Visual Studio,
мульти-конфигурационный); (2) win32 в developer-shell с обоими
инструментами на PATH — передаётся Ninja, без --config; (3) явный
генератор через CMAKE_GENERATOR (Visual Studio 17 2022) — значение идёт
после -G одним элементом argv, пробелы в имени не разбиваются;
(4) MDBX_MODULE_CMAKE_ARGS (-A x64 -T v143) — доходит до configure
отдельными токенами. Шаг сборки получает --config Release на любом пути
win32, чей генератор не содержит Ninja (генератор Visual Studio
мульти-конфигурационный, без конфигурации сборка попала бы в Debug;
Ninja одно-конфигурационный, ему хватает -DCMAKE_BUILD_TYPE в
configure). Сами команды подменяются на _run, реального cmake нет.
"""

import os
import sys

TOOLS = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                     "tools")
sys.path.insert(0, TOOLS)
import build_libmdbx as bl  # noqa: E402


def _run_build(tmp_path, monkeypatch, have_names, extra_env=None):
    """Прогоняет bl.build() на win32 с подменёнными _have/_run/_find_artifact
    и чистым окружением cmake (extra_env добавляется поверх чистого);
    возвращает пару (configure, build) команд, дошедших до _run (дальше
    проверок по строкам команд)."""
    src = tmp_path / "src"
    src.mkdir()
    (src / "CMakeLists.txt").write_text("cmake_minimum_required(VERSION 3.8)\n")
    artifact = tmp_path / "libmdbx.so"
    artifact.write_text("fake")

    calls = []
    monkeypatch.setattr(sys, "platform", "win32")
    monkeypatch.setattr(bl, "_have", lambda cmd: cmd in have_names)
    monkeypatch.setattr(bl, "_run", lambda cmd, cwd=None: calls.append(list(cmd)))
    monkeypatch.setattr(bl, "_find_artifact", lambda build_dir: str(artifact))
    monkeypatch.setattr(bl, "_git_describe", lambda src: "test")
    monkeypatch.delenv("CMAKE_GENERATOR", raising=False)
    monkeypatch.delenv("MDBX_MODULE_CMAKE_ARGS", raising=False)
    for key, value in (extra_env or {}).items():
        monkeypatch.setenv(key, value)
    bl.build(str(src), str(tmp_path / "build"), str(tmp_path / "out"))
    assert len(calls) == 2, "должны дойти ровно configure и build"
    return calls[0], calls[1]


def test_win32_without_ninja_and_cl_keeps_cmake_default_generator(tmp_path, monkeypatch):
    """win32 без ninja и cl: ни -G, ни Ninja в configure (путь умолчального
    генератора CMake), а в build добавляется --config Release — умолчальный
    генератор Visual Studio мульти-конфигурационный, без конфигурации
    сборка попала бы в Debug."""
    configure, build_cmd = _run_build(tmp_path, monkeypatch, have_names=set())
    assert "-G" not in configure, "имя генератора не должно закрепляться"
    assert "Ninja" not in " ".join(configure)
    assert build_cmd[-2:] == ["--config", "Release"]


def test_win32_with_ninja_and_cl_selects_ninja(tmp_path, monkeypatch):
    """win32 в developer-shell, где на PATH есть и ninja, и cl: передаётся
    -G Ninja, а --config Release не добавляется — Ninja
    одно-конфигурационный, -DCMAKE_BUILD_TYPE уже задан в configure."""
    configure, build_cmd = _run_build(tmp_path, monkeypatch,
                                      have_names={"ninja", "cl"})
    assert configure[configure.index("-G") + 1] == "Ninja"
    assert "--config" not in build_cmd


def test_win32_cmake_generator_env_is_passed_verbatim(tmp_path, monkeypatch):
    """win32 с CMAKE_GENERATOR в окружении: значение идёт после -G одним
    элементом argv (пробелы в имени Visual Studio не разбиваются), а build
    получает --config Release — генератор Visual Studio
    мульти-конфигурационный."""
    configure, build_cmd = _run_build(
        tmp_path, monkeypatch, have_names=set(),
        extra_env={"CMAKE_GENERATOR": "Visual Studio 17 2022"})
    assert configure.count("-G") == 1
    assert configure[configure.index("-G") + 1] == "Visual Studio 17 2022"
    assert build_cmd[-2:] == ["--config", "Release"]


def test_win32_module_cmake_args_pass_as_separate_tokens(tmp_path, monkeypatch):
    """win32 с MDBX_MODULE_CMAKE_ARGS: значение разбивается по пробелам и
    доходит до configure отдельными токенами (-A x64 -T v143 — платформа и
    тулсет, последний элемент списка аргументов)."""
    configure, build_cmd = _run_build(
        tmp_path, monkeypatch, have_names=set(),
        extra_env={"MDBX_MODULE_CMAKE_ARGS": "-A x64 -T v143"})
    assert "-G" not in configure
    assert configure[-4:] == ["-A", "x64", "-T", "v143"]
