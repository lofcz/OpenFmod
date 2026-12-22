# Contributing

Several games share this library. A change for one of them must keep the
others working.

- Write general code. Do not special-case a game, a bank or an event.
- Add a check to `tests/` that fails without the change. Build the banks it
  needs with `tests/Data/Bank.hpp`. Never commit game data, and copy nothing
  from the FMOD SDK.
- Where a bank layout or a rule differs between format versions, decide by the
  version in the bank header and check both sides.
- Say in the commit message how you know what FMOD does: the version you
  measured, what you played and what you counted. Mark what is assumed.
- Stay within C++17 and include what you use, so that GCC, Clang and MSVC build.

Build and run the checks with

```sh
git submodule update --init
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

`OpenFmodPlayBanks SECONDS BANK...` loads the banks of a game you own, plays
each event for the given time and lists those that fail. Events that ask the
game for a sound fail there with "Programmer sound provider is missing".

Work goes to `main`. Merge or rebase onto it, never force-push it. A game that
pins a commit moves the pin after its own sound tests pass.
