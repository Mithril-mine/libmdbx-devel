"""Тесты MCP-сервера (JSON-RPC stdio, прямое обращение к handle)."""


import pytest

from mcp import Store
from mcp.errors import MemoryError
from mcp.mcp_server import McpServer
from tests.conftest import seed_vocab


@pytest.fixture
def server(store):
    seed_vocab(store, [("crypto", "alignment"), ("platform", "android"),
                       ("platform", "android-abi")])
    return McpServer(store)


def call(server, method, params=None, mid=1):
    msg = {"jsonrpc": "2.0", "id": mid, "method": method}
    if params is not None:
        msg["params"] = params
    return server.handle(msg)


def test_initialize(server):
    r = call(server, "initialize")
    assert r["result"]["serverInfo"]["name"] == "shared-graph-memory.mdbx"
    assert r["result"]["protocolVersion"]


def test_ping(server):
    assert call(server, "ping")["result"] == {}


def test_notifications_ignored(server):
    assert call(server, "notifications/initialized") is None


def test_tools_list(server):
    r = call(server, "tools/list")
    names = {t["name"] for t in r["result"]["tools"]}
    for expected in ("safe_store", "recall", "search", "lookup", "link",
                     "unlink", "graph", "vocab_add", "vocab_find", "vocab_list",
                     "keys_list", "exists",
                     "dump_context", "restore_context", "gc", "purge", "stats",
                     "normalize_key"):
        assert expected in names


def test_unknown_method(server):
    r = call(server, "no/such")
    assert r["error"]["code"] == -32601


def test_unknown_tool(server):
    r = call(server, "tools/call", {"name": "nope", "arguments": {}})
    assert r["error"]["code"] == -32602


def test_safe_store_tool(server):
    r = call(server, "tools/call", {"name": "safe_store", "arguments": {
        "key": "bug:crypto:alignment-arm64", "type": "bug",
        "summary": "Segfault misaligned.", "importance": 0.7}})
    assert "error" not in r
    res = r["result"]["structuredContent"]
    assert res["result"] == "created"


def test_safe_store_contract_error(server):
    """Ошибка контракта должна уйти как JSON-RPC protocol error (-32000)."""
    r = call(server, "tools/call", {"name": "safe_store", "arguments": {
        "key": "bug:nosuchmod:theme", "type": "bogus",
        "summary": "text", "importance": 0.5}})
    assert r["error"]["code"] == -32000
    msg = r["error"]["message"]
    assert msg.startswith("error$")
    assert "CLASS=" in msg and "ACTION=" in msg and "RETRY=" in msg


def test_safe_store_non_numeric_importance(server):
    """Нечисловая важность — контрактная ошибка invalid, а не ValueError."""
    r = call(server, "tools/call", {"name": "safe_store", "arguments": {
        "key": "bug:crypto:alignment", "type": "bug",
        "summary": "text", "importance": "abc"}})
    assert r["error"]["code"] == -32000
    msg = r["error"]["message"]
    assert "CLASS=invalid" in msg and "RETRY=none" in msg


def test_recall_tool(server):
    call(server, "tools/call", {"name": "safe_store", "arguments": {
        "key": "bug:crypto:alignment", "type": "bug",
        "summary": "Some bug.", "importance": 0.7}})
    r = call(server, "tools/call", {"name": "recall", "arguments": {"pattern": "bug:"}})
    records = r["result"]["structuredContent"]["records"]
    assert len(records) == 1


def test_stats_tool(server):
    r = call(server, "tools/call", {"name": "stats", "arguments": {}})
    assert "records" in r["result"]["structuredContent"]


def test_gc_tool(server):
    r = call(server, "tools/call", {"name": "gc", "arguments": {}})
    assert r["result"]["structuredContent"]["dry_run"] is True


def _seed(server):
    call(server, "tools/call", {"name": "safe_store", "arguments": {
        "key": "bug:crypto:alignment-arm64", "type": "bug",
        "summary": "Segfault misaligned.", "importance": 0.7}})
    call(server, "tools/call", {"name": "safe_store", "arguments": {
        "key": "fact:platform:android-abi", "type": "fact",
        "summary": "Android ABIs.", "importance": 0.9}})
    call(server, "tools/call", {"name": "link", "arguments": {
        "subject_key": "bug:crypto:alignment", "predicate": "related-to",
        "object_key": "fact:platform:android-abi"}})


def test_tool_normalize_key(server):
    r = call(server, "tools/call", {"name": "normalize_key",
                                    "arguments": {"raw": "Bug:Crypto:Alignment-ARM64"}})
    assert r["result"]["structuredContent"]["canonical_key"] == "bug:crypto:alignment"


def test_tool_search(server):
    _seed(server)
    r = call(server, "tools/call", {"name": "search",
                                    "arguments": {"query": "segfault"}})
    records = r["result"]["structuredContent"]["records"]
    assert any(x["key"] == "bug:crypto:alignment" for x in records)


def test_tool_lookup(server):
    _seed(server)
    r = call(server, "tools/call", {"name": "lookup", "arguments": {"term": "segfault"}})
    assert r["result"]["structuredContent"]["record_keys"] == ["bug:crypto:alignment"]


def test_tool_link_unlink_graph(server):
    _seed(server)
    r = call(server, "tools/call", {"name": "graph", "arguments": {
        "key": "bug:crypto:alignment", "depth": 1}})
    g = r["result"]["structuredContent"]
    assert len(g["edges"]) == 1
    r = call(server, "tools/call", {"name": "unlink", "arguments": {
        "subject_key": "bug:crypto:alignment", "predicate": "related-to",
        "object_key": "fact:platform:android-abi"}})
    assert r["result"]["structuredContent"]["result"] == "unlinked"


def test_tool_vocab_add_find(server):
    r = call(server, "tools/call", {"name": "vocab_add",
                                    "arguments": {"module": "custom2"}})
    assert r["result"]["structuredContent"]["result"] == "added"
    r = call(server, "tools/call", {"name": "vocab_find",
                                    "arguments": {"query": "custom"}})
    assert "custom2" in r["result"]["structuredContent"]["modules"]


def test_tool_keys_list_limit_coerced(server):
    """limit приходит строкой («3»): коэрция в _dispatch обязана сработать,
    ответ — форма {"keys": [...]} (см. recall о cap в 10)."""
    _seed(server)
    r = call(server, "tools/call", {"name": "keys_list",
                                    "arguments": {"pattern": "bug:*",
                                                  "limit": "3"}})
    assert "error" not in r
    body = r["result"]["structuredContent"]
    assert set(body) == {"keys"}
    assert body["keys"] == ["bug:crypto:alignment"]


def test_tool_exists(server):
    _seed(server)
    r = call(server, "tools/call", {"name": "exists",
                                    "arguments": {"key": "bug:crypto:alignment"}})
    assert r["result"]["structuredContent"]["exists"] is True


def test_tool_context(server):
    _seed(server)
    r = call(server, "tools/call", {"name": "dump_context", "arguments": {
        "task": "T", "keys": ["bug:crypto:alignment"]}})
    cid = r["result"]["structuredContent"]["context_id"]
    r2 = call(server, "tools/call", {"name": "restore_context",
                                     "arguments": {"context_id": cid}})
    assert r2["result"]["structuredContent"]["records"]


def test_tool_purge(server):
    _seed(server)
    r = call(server, "tools/call", {"name": "purge", "arguments": {
        "keys": ["bug:crypto:alignment"]}})
    assert r["result"]["structuredContent"]["removed"] == ["bug:crypto:alignment"]


def test_resources_list(server):
    r = call(server, "resources/list")
    assert r["result"]["resources"] == []


def test_resources_templates(server):
    r = call(server, "resources/templates/list")
    assert r["result"]["resourceTemplates"] == []


def test_logging_setlevel(server):
    r = call(server, "logging/setLevel")
    assert r["result"] == {}


def test_tools_call_generic_exception(server):
    # limit нечисловой -> int() ValueError -> JSON-RPC error
    r = call(server, "tools/call", {"name": "recall",
                                    "arguments": {"pattern": "bug:", "limit": "abc"}})
    assert r["error"]["code"] == -32000
    assert "recall" in r["error"]["message"]


def test_dispatch_unknown_tool(server):
    with pytest.raises(MemoryError):
        server._dispatch("no-such-tool", {})


def test_db_tools_readonly_contract(store_path):
    """Read-only дефолт: db_status читается, запись/flush блокируются,
    db_set_mode(readonly=false) открывает rw."""
    s0 = Store(store_path)
    seed_vocab(s0, [("practice", "durability-ro"), ("practice", "durability-rw")])
    s0.close()
    with Store(store_path, readonly=True) as s:
        serv = McpServer(s)
        r = call(serv, "tools/call", {"name": "db_status", "arguments": {}})
        assert "env" in r["result"]["structuredContent"]
        # запись в read-only -> контрактная ошибка
        r = call(serv, "tools/call", {"name": "safe_store", "arguments": {
            "key": "fact:practice:durability-ro", "type": "fact",
            "summary": "ro write attempt", "importance": 0.5}})
        assert r["error"]["code"] == -32000
        assert "READONLY_MODE" in r["error"]["message"], r
        # flush в read-only -> контрактная ошибка
        r = call(serv, "tools/call", {"name": "db_flush", "arguments": {}})
        assert r["error"]["code"] == -32000
        assert "READONLY_MODE" in r["error"]["message"], r
        # переключение в rw -> запись проходит
        r = call(serv, "tools/call", {"name": "db_set_mode", "arguments": {
            "readonly": False}})
        assert r["result"]["structuredContent"]["readonly"] is False
        r = call(serv, "tools/call", {"name": "safe_store", "arguments": {
            "key": "fact:practice:durability-rw", "type": "fact",
            "summary": "rw write ok", "importance": 0.5}})
        assert r["result"]["structuredContent"]["result"] == "created", r
        # db_flush теперь работает
        r = call(serv, "tools/call", {"name": "db_flush", "arguments": {}})
        assert r["result"]["structuredContent"]["flushed"] is True


def test_db_utterly_nosync_only_via_explicit_tool(store):
    """Utterly_nosync недоступен через db_set_mode, но доступен через
    отдельный опасный инструмент."""
    serv = McpServer(store)
    r = call(serv, "tools/call", {"name": "db_set_mode", "arguments": {
        "sync": "utterly_nosync"}})
    assert r["error"]["code"] == -32000
    assert "durable|metasync|safe_nosync" in r["error"]["message"], r
    r = call(serv, "tools/call", {"name": "db_enable_utterly_nosync",
                                  "arguments": {}})
    sc = r["result"]["structuredContent"]
    assert sc["sync_mode"] == "utterly_nosync"
    assert sc.get("danger") is True
    # возврат в безопасную ротацию
    r = call(serv, "tools/call", {"name": "db_set_mode", "arguments": {
        "sync": "safe_nosync"}})
    assert r["result"]["structuredContent"]["sync_mode"] == "safe_nosync"


def test_mcp_map_put_symbol_cpp_status(server):
    """C2/N6: cg_put_symbol через MCP с валидацией cpp_status."""
    # валидный статус → виден в приборной панели портирования
    r = call(server, "tools/call", {"name": "cg_put_symbol", "arguments": {
        "key": "fn:api-env:mdbx_env_open",
        "body": {"module": "api-env", "kind": "function",
                 "cpp_status": "partial", "cpp_eq": ""},
        "layer": "0.15.base"}})
    assert r["result"]["structuredContent"]["result"] == "stored", r
    ps = call(server, "tools/call", {"name": "cg_port_status", "arguments": {
        "layer": "0.15.base"}})
    mods = ps["result"]["structuredContent"]["modules"]
    assert mods["api-env"]["partial"] == 1
    # невалидный статус → контрактная ошибка, запись НЕ появилась
    r = call(server, "tools/call", {"name": "cg_put_symbol", "arguments": {
        "key": "fn:api-env:bogus", "body": {"cpp_status": "bogus"}}})
    assert r.get("error"), r
    assert "none, mapped, partial, done" in r["error"]["message"]
    ps2 = call(server, "tools/call", {"name": "cg_port_status", "arguments": {
        "layer": "0.15.base"}})
    assert ps2["result"]["structuredContent"]["modules"]["api-env"]["total"] \
        == 1


def test_mcp_map_alias_and_refresh_stale(server):
    """C2/N6: cg_alias + cg_refresh_stale через MCP."""
    call(server, "tools/call", {"name": "cg_put_symbol", "arguments": {
        "key": "fn:m:old_name", "body": {"module": "m"},
        "layer": "0.15.base"}})
    call(server, "tools/call", {"name": "cg_put_symbol", "arguments": {
        "key": "fn:m:new_name", "body": {"module": "m"},
        "layer": "0.15.base"}})
    r = call(server, "tools/call", {"name": "cg_alias", "arguments": {
        "old_key": "fn:m:old_name", "new_key": "fn:m:new_name"}})
    assert r["result"]["structuredContent"]["result"] == "aliased"
    r = call(server, "tools/call", {"name": "cg_refresh_stale",
                                    "arguments": {}})
    sc = r["result"]["structuredContent"]
    assert "removed_links" in sc and "redirected_links" in sc


def test_mcp_branch_purge_contract(server):
    """C1/N5: branch_purge через MCP — контракт ответа на JSON-RPC уровне.

    Seed — coverage_insert (MCP-инструмент, доступный и в C1); cg_put_symbol
    появляется только в C2, поэтому здесь его не используем (порядок коммитов).
    """
    call(server, "tools/call", {"name": "coverage_insert", "arguments": {
        "test": "ut/dead", "symbols": ["fn:m:dead"], "pct": 10.0,
        "layer": "0.15.dead.9"}})
    call(server, "tools/call", {"name": "branch_register", "arguments": {
        "ver_slug": "0.15", "feature_slug": "dead", "n_commits": 9}})
    r = call(server, "tools/call", {"name": "branch_purge", "arguments": {
        "layer": "0.15.dead.9"}})
    sc = r["result"]["structuredContent"]
    assert sc["result"] == "purged", sc
    assert sc["removed"]["coverage"] >= 1
    # повторный purge — notfound (данных нет)
    r2 = call(server, "tools/call", {"name": "branch_purge", "arguments": {
        "layer": "0.15.dead.9"}})
    assert r2["result"]["structuredContent"]["result"] == "notfound"
    # базовый слой purge запрещён → контрактная ошибка
    r3 = call(server, "tools/call", {"name": "branch_purge", "arguments": {
        "layer": "0.15.base"}})
    assert r3.get("error") and "базовый" in r3["error"]["message"]


def test_mcp_coverage_migrate_contract(server):
    """C3/N5: coverage_migrate через MCP — контракт ответа."""
    call(server, "tools/call", {"name": "coverage_insert", "arguments": {
        "test": "ut/m1", "symbols": ["fn:m:a"], "pct": 20.0,
        "layer": "0.15.mig.1"}})
    r = call(server, "tools/call", {"name": "coverage_migrate", "arguments": {
        "from_layer": "0.15.mig.1", "to_layer": "0.15.base"}})
    sc = r["result"]["structuredContent"]
    assert sc["tests"] == 1 and sc["from"] == "0.15.mig.1", sc
    assert sc["to"] == "0.15.base"
    # данные переехали
    g = call(server, "tools/call", {"name": "coverage_get", "arguments": {
        "test": "ut/m1", "layer": "0.15.base"}})
    assert g["result"]["structuredContent"]["symbols"] == ["fn:m:a"]
    # совпадающие префиксы → контрактная ошибка
    r2 = call(server, "tools/call", {"name": "coverage_migrate", "arguments": {
        "from_layer": "0.15.mig.1", "to_layer": "0.15.mig.1"}})
    assert r2.get("error")
    assert "один префикс" in r2["error"]["message"], r2
    # разные имена, ОДИН префикс ("0.15" и "0.15.base" оба → "") — тоже
    r3 = call(server, "tools/call", {"name": "coverage_migrate", "arguments": {
        "from_layer": "0.15", "to_layer": "0.15.base"}})
    assert r3.get("error")
    assert "один префикс" in r3["error"]["message"], r3
