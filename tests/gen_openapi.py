#!/usr/bin/env python3
"""Generates docs/openapi.json from the daemon sources (route table + the fields each handler reads).

    python tests/gen_openapi.py            # print
    python tests/gen_openapi.py --write    # update docs/openapi.json

The field lists are extracted from jbody.str/i64/u64/f64/boolean/text("name") and req.params.at/count("name") calls
inside each route's block, so they show what a handler READS; types follow the accessor used. Descriptions are
not invented: see docs/API_REFERENCE.md for semantics. tests/test_openapi.py fails when this file and the sources drift.
"""
import json
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import gen_routes  # noqa: E402

ROOT = gen_routes.ROOT
OUT = ROOT / "docs" / "openapi.json"
PUBLIC = {"/health", "/"}
TYPES = {"str": "string", "i64": "integer", "u64": "integer", "f64": "number", "boolean": "boolean", "text": ["string", "number"]}


def route_blocks(text):
    """Yield (method, path, block) where block runs from the route test to the next route test."""
    pat = re.compile(r'if \((?:req\.method == "([A-Z]+)"\s*&&\s*)?\(?\s*req\.path == "([^"]+)"')
    ms = list(pat.finditer(text))
    for i, m in enumerate(ms):
        end = ms[i + 1].start() if i + 1 < len(ms) else len(text)
        head = text[m.start():m.start() + 400]
        paths = re.findall(r'req\.path == "([^"]+)"', head.split("{")[0])
        for p in paths or [m.group(2)]:
            yield (m.group(1) or "*", p, text[m.start():end])


def fields(block):
    body = {}
    for t, name in re.findall(r'jbody\.(str|i64|u64|f64|boolean|text)\("([A-Za-z0-9_]+)"', block):
        body.setdefault(name, TYPES[t])
    query = set(re.findall(r'req\.params\.(?:at|count|find)\("([A-Za-z0-9_]+)"', block))
    return body, sorted(query)


def build():
    text = gen_routes.sources()
    blocks = {}
    for method, path, block in route_blocks(text):
        blocks.setdefault((method, path), block)
    paths = {}
    for method, path in (r for r in gen_routes.routes(text) if r[0] != "PREFIX"):
        block = blocks.get((method, path)) or blocks.get(("*", path)) or ""
        body, query = fields(block)
        methods = ["get", "post"] if method == "*" else [method.lower()]
        for mt in methods:
            op = {"operationId": (mt + "_" + re.sub(r"[^A-Za-z0-9]+", "_", path).strip("_")) or mt + "_root",
                  "responses": {"200": {"$ref": "#/components/responses/Envelope"},
                                "400": {"$ref": "#/components/responses/Envelope"},
                                "401": {"$ref": "#/components/responses/Envelope"}}}
            if path in PUBLIC:
                op["security"] = []
            params = [{"name": q, "in": "query", "required": False, "schema": {"type": "string"}} for q in query]
            if params:
                op["parameters"] = params
            if body and mt == "post":
                op["requestBody"] = {"required": False, "content": {"application/json": {"schema": {
                    "type": "object", "properties": {k: {"type": v} for k, v in sorted(body.items())}}}}}
            paths.setdefault(path, {})[mt] = op
    prefixes = sorted(p for m, p in gen_routes.routes(text) if m == "PREFIX")
    return {
        "openapi": "3.0.3",
        "info": {
            "title": "ps5_mod_env daemon API",
            "version": re.search(r'#define PS5_MOD_ENV_VERSION "([\d.]+)"', (ROOT / "src/common.hpp").read_text(encoding="utf-8")).group(1),
            "description": "Generated from the daemon sources by tests/gen_openapi.py. Every response is the envelope "
                           "{ok, code, data, hint}; a 200 may also carry backup_warning. Raw endpoints (/fs, /capture) "
                           "return bytes. Prefix routes: " + ", ".join(prefixes) + ".",
        },
        "servers": [{"url": "http://{host}:9500", "variables": {"host": {"default": "<PS5_IP>"}}}],
        "security": [{"ApiKey": []}],
        "paths": dict(sorted(paths.items())),
        "components": {
            "securitySchemes": {"ApiKey": {"type": "apiKey", "in": "header", "name": "X-API-Key",
                                           "description": "6-digit PIN shown on the console at start."}},
            "responses": {"Envelope": {"description": "Standard envelope", "content": {"application/json": {"schema": {
                "type": "object", "properties": {"ok": {"type": "boolean"}, "code": {"type": "string"},
                                                 "data": {"type": "object"}, "hint": {"type": "string"}}}}}}},
        },
    }


def render():
    return json.dumps(build(), indent=2, sort_keys=False) + "\n"


if __name__ == "__main__":
    if "--write" in sys.argv:
        OUT.parent.mkdir(exist_ok=True)
        OUT.write_text(render(), encoding="utf-8", newline="\n")
        print("wrote", OUT)
    else:
        sys.stdout.write(render())
