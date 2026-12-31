# HexoShield ClamAV mirror on Cloudflare

```
ClamAV official mirror -> sync.py (cvdupdate) -> R2 bucket -> Worker -> freshclam (PrivateMirror) -> ~/.hexoshield-db
```
Why: one polite client talks to ClamAV instead of every user, R2 has no egress fees, and the app gets a status page (`/status.json`).
Safety: ClamAV databases are signed. clamscan rejects a database that fails verification, so the Worker cannot inject signatures.
Not "live per-file lookup": ClamAV signatures are downloaded and matched locally. This keeps them fresh.

## Deploy (about 10 minutes)
```
cd cloudflare
npm i -g wrangler@3 && wrangler login
wrangler r2 bucket create hexoshield-clamav
wrangler deploy                      # prints https://hexoshield-clamav.<you>.workers.dev
pip install cvdupdate
python3 sync.py --mirror-url https://hexoshield-clamav.<you>.workers.dev   # first run uploads a few hundred MB
```
Then point the app at it (either one):
```
echo https://hexoshield-clamav.<you>.workers.dev > ~/.hexoshield-mirror
# or: SAAROS_HEXO_MIRROR=https://... 
```
Open **Protection > Update now**. The status line shows `Database vNNNNN - N signatures - via <your worker host>`.
Check the mirror in a browser: `https://<worker>/status.json`.

## Keep it fresh
`.github/workflows/clamav-sync.yml` runs `sync.py` every 6 hours. Add secrets `CLOUDFLARE_API_TOKEN`, `CLOUDFLARE_ACCOUNT_ID` and variable `MIRROR_URL`.
GitHub's shared IPs can be rate-limited by ClamAV. If a run fails, run `sync.py` from your own machine instead (it only uploads what changed).

## What was tested (local, no real Cloudflare account)
Worker under `wrangler dev --local`: 200, 206 (`Range`, suffix range), 304 (`If-Modified-Since`), HEAD, 404, 405, 400; real `freshclam 1.5.5`
against it (`daily.cld` 404, `daily.cvd` header probe 206, full GET, `.cvd.sign` lookup); `sync.py` upload + skip-unchanged.
NOT tested: real Cloudflare deploy, and a download of real signed ClamAV databases (the sandbox had no access to ClamAV servers).
