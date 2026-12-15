# AGENTS.md

Before doing anything else, read `libs/sst/sst-basic-blocks/doc/AGENTS-SHARED.md`
(or https://github.com/surge-synthesizer/sst-basic-blocks/blob/main/doc/AGENTS-SHARED.md
if it isn't checked out): the Surge Synth Team rules for agent-assisted contributions.

## This repo: SpectrumWorx

- The README explains that the port to this tree was done mostly by agents. That was
  the port. Contributions now follow the shared rules like any other SST repo.
- Read `doc/tech/threading_model.md` before writing any code. While the plugin is
  activated the audio thread owns the engine (`Program`, the module chain, the modules,
  the LFOs) and nothing else touches it. The main thread keeps its own copy and talks to
  the engine over two SPSC rings plus a mailbox of atomics. The audio thread takes no
  lock, and anything leaving the engine is retired to the main thread to be destroyed.
- Everything is in `LE::`. `src/le` is the 2016 engine (`LE::SW::Engine`,
  `LE::SW::Effects`, `LE::Parameters`, `LE::Math`). With the engine half of `src/core`
  it builds `sw-dsp`, which gets no JUCE include path; a ctest gate fails if it does.
  `src/gui` is the editor (`LE::SW::GUI`), `src/spectrumWorxCLAP.cpp` the CLAP plugin,
  and `src/clap-first` builds the other formats through clap-wrapper.
- There is one fixed parameter skeleton whose slots change meaning when an effect is
  swapped in (`doc/tech/parameter_system.md`). Never change the parameter count, IDs or
  order: it breaks DAW automation in saved sessions.
- Presets and session state are keyed by name (`doc/tech/streaming_format.md`). Display
  names may change; streaming names may not. Renaming a parameter or effect means
  pinning its streaming name to the old string, and the snapshot tests in
  `tests/presets` and `tests/parameters` will tell you if you forgot.
- A new effect follows `doc/tech/effect_contract.md`, which lists the six files that
  register one and the tests it inherits.
- Source-scan gates also run under ctest: colours live only in `src/gui/colourMap.hpp`,
  `juce::File` only at the edge (`src/io/jucePath.hpp`), and `LE_ASSERT` arguments have
  no side effects (they vanish under `NDEBUG`).
- Build: `cmake -S . -B build -GNinja -DCMAKE_BUILD_TYPE=Debug -DSW_BUILD_CLAP_ONLY=ON`,
  then `cmake --build build --target sw-dsp-tests sw-plugin-tests sw-show-ui` and run
  `ctest --test-dir build`. Run ctest, not the test binaries: the build-property gates
  and the editor renders exist only as ctest entries.
- Debug runs the asserts and skips the golden renders; Release runs the goldens. A
  change that can touch audio needs a Release build and ctest too.
- CI also runs clap-validator against the built `.clap`, which fuzzes the port and
  transport contracts. Run it locally before a PR that touches the CLAP layer.
- CI builds with `-DSW_WERROR=ON`. The format check is `scripts/check_format.sh`, which
  covers `src/`, `tests/` and `tools/` and requires clang-format 21.1.5 exactly.
- The shared SIMD rule doesn't map here: the 2016 vector code uses raw SSE and NEON
  behind `src/le/utility/intrinsics.hpp`, and `sst-basic-blocks` is a submodule only
  because `sst-cpputils` probes for it. Ask in an issue before adding vector code.
- Many comments in this tree are long `\note` paragraphs left from the port. Don't
  copy them: the shared comment rule applies.
- `doc/tech/` describes the tree as it is. If you change a mechanism, update its
  document in the same PR. Work to be done lives in GitHub issues, not in docs.
- SpectrumWorx source is GPL-3.0-or-later, with no CLA (see `LICENSING.md`).
- More detail: `doc/tech/README.md` indexes the rest.
