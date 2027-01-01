# Contributing

Thanks for helping. This is a small project; the rules are short.

Not a coder? Test reports from other firmwares and games help a lot: see `docs/TESTING_GUIDE.md`.

## Quick checks before a PR

```bash
python tests/run_all.py        # C++ host tests + Python suite + consistency checks (no PS5 / SDK needed)
python -m pip install ruff && ruff check .
```

CI runs the same two commands.

## Where code goes

| Area | Location | How to test |
|---|---|---|
| Pure helpers (JSON, hex/base64, path policy) | `src/common.hpp`, `src/path_policy.hpp` | `tests/cpp/` (host, no SDK) |
| Daemon (needs `ps5-payload-sdk`) | `src/*.cpp` | `make`, then `host/tests/test_api_contract.py --live` / `compat_check.py` on a console |
| Host CLI / MCP bridge | `host/ps5_ai_bridge.py` | `host/tests/test_api_contract.py` (offline mock) |

Prefer putting new logic in dependency-free headers so it can be unit-tested on a PC.

## The SDK: always the newest source

Releases are built with the newest source of [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk), not with its newest release: v0.50 has no offsets for firmware 14.23, 14.40 and 14.42. Before every release build:

```bash
python tools/sdk_check.py --sdk <SDK folder>     # "newest" or "old"; notes the source in <SDK folder>/SDK_COMMIT
```

`old`: clone the SDK, `make DESTDIR=<new folder> install` (Linux, WSL or MSYS2 with clang and lld), then `tools/sdk_check.py --sdk <new folder> --record <commit>`. Keep the old folder until the new build passed on a console. On Windows git writes the SDK's symbolic links as small text files: replace them with copies of their targets, and take libcxx from the SDK's release, it does not build there. Do not mix objects of two SDKs: use a clean `OBJ_DIR`.

## Rules

- A new `src/*.cpp` must be added to **both** `Makefile` and `CMakeLists.txt` (a test enforces it).
- Bump the version in `Makefile`, `CMakeLists.txt`, `src/common.hpp`, `pyproject.toml`, `host/ps5mod/__init__.py` and the `/health` example in the README together, run `python tests/gen_openapi.py --write`, and add a `CHANGELOG.md` entry (a test enforces it).
- No `strcpy`/`sprintf`/`strcat`/`gets` (a test enforces it); the daemon builds with `-fno-exceptions -fno-rtti`.
- Anything that writes to the console filesystem must go through the `SafetyGuard` path checks.
- Don't claim "verified on hardware" in the README unless you ran it on a console; say the firmware.
