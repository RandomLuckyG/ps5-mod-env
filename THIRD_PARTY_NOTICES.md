# Third-party notices

The **source code in this repository** is released under the [MIT License](LICENSE).

The **ready-made ELF files on the Releases page** (`ps5_mod_env.elf`, `ps5_mod_env_tester.elf`) are built with the ps5-payload-sdk and contain parts of it. They are therefore distributed under the **GNU General Public License, version 3 or later** ([full text](LICENSES/GPL-3.0.txt)). They come without any warranty.

| Component in the ELF | Copyright | License |
|---|---|---|
| [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk): startup code and C library | John Törnblom and contributors | GPL-3.0-or-later; files under `include/freebsd` are BSD-licensed. Some files carry their own notice |
| [LLVM](https://github.com/llvm/llvm-project) runtime libraries (libc++, libc++abi, libunwind), as built by the SDK | LLVM contributors | Apache-2.0 with LLVM Exceptions |

**Source code of the ELF files:** this repository at the tag of the release, and the ps5-payload-sdk at the address above. Building: [README, Building from Source](README.md#building-from-source-msys2--ps5-payload-sdk). If something is missing for rebuilding a release, ask in [GitHub Issues](https://github.com/RandomLuckyG/ps5-mod-env/issues).

A plugin or payload that you build with the SDK follows the same rule: check the SDK's license before you publish it.

The names PlayStation and PS5 and the names of games belong to their owners. They are used here only to say what the tool works with.
