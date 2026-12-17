# Agent Guidance for Rogue

Before changing code or documentation, read [DEVELOPMENT.md](DEVELOPMENT.md).
Read [tests/METHODOLOGY.md](tests/METHODOLOGY.md) before adding or changing
tests. Follow these project guides over tool-specific defaults.

For substantial feature work, keep planning, progress, and handoff Markdown
under [docs/plans/](docs/plans/README.md) in a `<task-name>/` directory.

## Branch Names

Use short, descriptive, lowercase kebab-case branch names that identify the
change or affected subsystem. Avoid personal names, tool-specific prefixes,
and generic names such as `fix` or `updates`.

Examples include `poll-with-read-blocks`, `fix-memory-timeout`, and
`rssi-retry-handling`.

## Commit Messages and PR Titles

Use a short, plain-language subject that names the change and, when useful,
the subsystem, such as `Stop polling disabled PyRogue devices`. Do not use
Conventional Commits prefixes such as `fix(core):`, `feat:`, or `docs:`.
Use the commit body for context about why the change was needed.

## Pull Requests

Target `pre-release` unless the user explicitly specifies another base. Review
the full branch diff against that base before writing the title and body.
Follow the [PR template](.github/pull_request_template.md).

- **Description** is required and feeds the release notes. Start with the
  problem or need, then explain what changes for users. Use plain language
  that makes sense without the issue or development discussion. One or two
  sentences usually suffice. Use a short list for distinct changes.
- For a bug fix, describe when the problem occurred, what went wrong, and
  what happens now.
- Call out changes to public Python or C++ APIs, defaults, protocol behavior,
  or dependencies. Explain any action downstream users must take.
- Use **Details** for context reviewers need, such as a design tradeoff,
  compatibility concern, or known limitation. Omit work logs, file-by-file
  summaries, and command output.
- Run the relevant checks before opening the PR. Mention verification only
  if a relevant check was skipped. In **Details**, name the skipped check
  and explain why it was skipped. Omit verification discussion entirely
  for documentation-only PRs.
- Use **JIRA** for ticket links and **Related** for GitHub issues and PRs.
  Use `Closes #NNN` only for a complete fix and `Related to #NNN` for partial
  work or context. Flag any issue that still needs manual closure after a
  `pre-release` merge. Remove unused optional sections and template comments.

## Coding Style

Read neighboring code and tests first. Make the smallest coherent change in
the layer that owns the behavior. Follow the
[coding conventions](DEVELOPMENT.md#coding-style) and keep unrelated cleanup
and whole-file formatting out of the diff.

- Match the SLAC/Rogue license banner of nearby files when adding source
  files. Edit source inputs and templates. Leave generated outputs and
  vendored code alone unless the task specifically covers them.
- Use spaces for indentation in Python and C++. CI rejects tabs and trailing
  whitespace in maintained `.py`, `.h`, and `.cpp` files. Preserve intentional
  alignment. Comment on constraints, ownership, and surprising behavior.
- Preserve public names, signatures, keyword defaults, and return behavior
  unless the task calls for an API change. Update documentation, examples,
  and tests together. Document migration steps for breaking changes.

### C++ and Boost.Python

- Use C++14 and follow [.clang-format](.clang-format) for new code, including
  four-space indentation, a 120-column target, and left-aligned pointers
  (`Type* ptr`). Match local include guards, `rogue/Directives.h` placement,
  namespace aliases, and `create()` factories. Document public APIs with Doxygen.
- Keep headers under `include/rogue/` in sync with implementations under
  `src/rogue/`. For Python-facing changes, update `setup_python()` and register
  new classes or modules in the nearest `module.cpp`. Guard Python, NumPy,
  and Boost.Python dependencies with `#ifndef NO_PYTHON` so the small static
  build still works.
- Use `rogue::GeneralError` for Rogue runtime errors and `rogue::Logging` for
  diagnostics. Synchronize shared state, make shutdown safe to repeat, and
  join workers before destroying their resources. Release the GIL around
  blocking waits that depend on Python workers.

### Python and PyRogue

- Follow [.flake8](.flake8) and local naming patterns such as `_Device.py`,
  `Device`, and `readBlocks()`. Use explicit imports in implementation files
  and preserve package re-exports in `__init__.py`. Keep aligned keyword
  arguments in device and variable definitions.
- Prefer type hints for new or substantially changed public functions. Use
  NumPy-style docstrings for public APIs and the existing logger for
  diagnostics. Reserve `@pr.expose` for methods and properties intended for
  external interfaces.
- Register nodes and interfaces with `add()` and `addInterface()`. Use update
  groups for related variable updates and keep listener and polling paths
  thread-safe. Use `Root` as a context manager in tests and examples.

## Verification

- Start with the narrowest deterministic test of the behavior. Use pytest for
  PyRogue and doctest through CTest for native C++. Cover both sides of a
  binding change and check the no-Python build when shared C++ changes.
- For regressions, demonstrate failure before the fix when practical. Avoid
  tests that read production source and assert on its text.
- See [CI expectations](DEVELOPMENT.md#ci-expectations) for broader checks.
  For Markdown-only changes, check links and headings. For Sphinx or API
  documentation changes, run `make clean html` from `docs/`.

## Build Environment

Use a Miniforge-managed conda environment for local builds and tests. Before
creating anything new, look for an existing usable environment:

- For fuller setup instructions, see
  `docs/src/installing/miniforge_build.rst`.
- Find the conda installation instead of assuming a fixed path. First try
  `command -v conda`; if it exists, use `conda info --base` to find the base
  install and source `etc/profile.d/conda.sh` from that directory.
- If `conda` is not on `PATH`, check likely site-specific locations such as
  `$MINIFORGE_HOME`, `$CONDA_HOME`, `$HOME/miniforge3`, `$HOME/mambaforge`,
  `$HOME/miniconda3`, and `/opt/conda`. Source the first existing
  `etc/profile.d/conda.sh` found there.
- If no conda installation can be found, do not hard-code a new path. Ask the
  user where Miniforge is installed, or install Miniforge only when the user has
  approved that setup work.
- Check existing environments with `conda env list`.
- Prefer an existing `rogue_build` environment. If another conda environment is
  already active and appears to contain the required build dependencies, reuse
  it rather than creating a duplicate.
- Use the same conda environment for configure, build, install, pytest, and
  ctest commands.
- Do not create, update, remove, or otherwise mutate conda environments unless
  the user explicitly asks for that setup work or approves it after being told
  why it is needed.

If no suitable environment exists, ask the user before creating one. With
explicit approval, create one from the repository environment file:

```sh
# After conda has been located and initialized:
conda env create -n rogue_build -f conda.yml
conda activate rogue_build
```

If `rogue_build` already exists but may be stale, do not refresh it
automatically. Explain why an update appears necessary, such as missing
packages, solver conflicts, changed `conda.yml` requirements, or build failures
caused by environment drift. With explicit approval, refresh it with:

```sh
# After conda has been located and initialized:
conda env update -n rogue_build -f conda.yml
conda activate rogue_build
```

`mamba env update` is also acceptable when `mamba` is already available, but
prefer `conda env update` for the default agent workflow.

If the shell is not activated, use `conda run -n rogue_build <command>`.
Follow the build modes and CMake options in `DEVELOPMENT.md`; for ordinary
local validation, prefer the repo-local `build/` tree and source
`build/setup_rogue.sh` before running tests.
