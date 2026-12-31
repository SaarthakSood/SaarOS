# SaarOS agent instructions

## Architecture-first workflow

- For architecture, dependency, data-flow, or file-relationship questions, read `graphify-out/GRAPH_REPORT.md` first.
- Use `graphify query "..."`, `graphify path "A" "B"`, and `graphify explain "Name"` when the official Graphify CLI is installed and an official graph exists.
- Until then, use `graphify-out/graph.json` and open `graphify-out/graph.html` for the offline structural map. It is explicitly marked as a fallback, not official Graphify output.
- Treat `EXTRACTED` edges as source-backed. Treat `INFERRED` edges as hypotheses that must be checked against source code before changing anything.
- Do not infer that a feature works merely because a node or edge exists. Check implementation and tests.

## After changing code

- Rebuild the offline map from the project root with `python3 tools/build_arch_graph.py` (requires Clang and Python 3).
- If the official Graphify CLI is installed, rebuild its graph after source changes with the appropriate official command (`graphify . --update`; use a full rebuild when files were deleted).
- Keep changes minimal and unrelated code untouched. Keep the kernel build warning-free where possible and run `make TESTDISK=1 test` when QEMU is available (QEMU tests need the test-disk build; see src/ata.c).
- Never claim runtime tests passed unless QEMU actually ran them.

## Dual-project rule
Keep both projects in ONE zip (kernel-track-A + linux-track-B). Run ../make_readme.sh after each pass; update status there. Work split 60% Track B / 40% Track A. Never write to a real disk on bare metal.
