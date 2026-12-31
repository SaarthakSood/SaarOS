# Instructions for Gemini
Read and follow AGENTS.md. Task: publish this folder to GitHub.
1. Check `git status` and .gitignore: no binaries, ISO, passwords or keys. Keep kernel-track-A/lx/prebuilt/.
2. `git init -b main`, `git add .`, commit "SaarOS 0.15.3".
3. Ask the owner for the empty GitHub repo URL, add it as origin, `git push -u origin main`.
4. Release: tag v0.15.3 and publish a GitHub release (notes from BUILD_STATUS.md). Mark it pre-release: no ISO has been built or booted.
Rules: ask before every push; never force push; never write "tested" for something not tested; before later commits run `make -C linux-track-B/hosted && make -C linux-track-B/hosted saaros-romount saaros-pkg saaros-theme-policy`, then tools/ci_check.sh.
