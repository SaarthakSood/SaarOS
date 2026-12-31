// HexoShield ClamAV mirror (Cloudflare Worker + R2).
// Serves the signed ClamAV databases so `freshclam` can use this Worker as a PrivateMirror.
// freshclam needs: GET, HEAD, Range requests (CVD header probe / resume) and If-Modified-Since -> 304. All handled by R2 itself.
// Only ClamAV database file names are served; everything else is 404. ClamAV verifies the database signature, so this
// Worker is NOT a trust anchor: a tampered file is rejected by clamscan.

const ALLOWED = /^(?:(?:main|daily|bytecode)\.c[lv]d|(?:main|daily|bytecode)-\d{1,9}\.(?:cdiff|cvd|cld))(?:\.sign)?$|^status\.json$/;   // db, numbered diff, ClamAV 1.5 detached .sign, status

function cacheControl(key) {
  if (key === "status.json") return "public, max-age=60";
  if (key.endsWith(".cdiff")) return "public, max-age=31536000, immutable"; // a numbered diff never changes
  return "public, max-age=300";                                            // .cvd/.cld change a few times a day
}

export default {
  async fetch(request, env) {
    const m = request.method;
    if (m === "OPTIONS") {
      return new Response(null, { status: 204, headers: { "access-control-allow-origin": "*", "access-control-allow-methods": "GET, HEAD, OPTIONS", "access-control-allow-headers": "range, if-modified-since, if-none-match" } });
    }
    if (m !== "GET" && m !== "HEAD") return new Response("Method Not Allowed", { status: 405, headers: { allow: "GET, HEAD, OPTIONS" } });

    let key;
    try { key = decodeURIComponent(new URL(request.url).pathname.replace(/^\/+/, "")); } catch { return new Response("Bad Request", { status: 400 }); }
    if (key === "") return new Response("HexoShield ClamAV mirror\nUse as freshclam PrivateMirror. Status: /status.json\n", { headers: { "content-type": "text/plain; charset=utf-8" } });
    if (!ALLOWED.test(key)) return new Response("Not Found", { status: 404 });

    const headers = new Headers();
    headers.set("accept-ranges", "bytes");
    headers.set("cache-control", cacheControl(key));
    headers.set("access-control-allow-origin", "*");
    headers.set("x-content-type-options", "nosniff");

    if (m === "HEAD") {
      const h = await env.BUCKET.head(key);
      if (h === null) return new Response(null, { status: 404 });
      h.writeHttpMetadata(headers); headers.set("etag", h.httpEtag); headers.set("last-modified", h.uploaded.toUTCString()); headers.set("content-length", String(h.size));
      if (!headers.has("content-type")) headers.set("content-type", key === "status.json" ? "application/json" : "application/octet-stream");
      return new Response(null, { status: 200, headers });
    }

    let obj;
    try { obj = await env.BUCKET.get(key, { range: request.headers, onlyIf: request.headers }); }
    catch (e) { return new Response(request.headers.has("range") ? "Range Not Satisfiable" : "Storage error", { status: request.headers.has("range") ? 416 : 502 }); }
    if (obj === null) return new Response("Not Found", { status: 404 });

    obj.writeHttpMetadata(headers);
    headers.set("etag", obj.httpEtag);
    headers.set("last-modified", obj.uploaded.toUTCString());
    if (!headers.has("content-type")) headers.set("content-type", key === "status.json" ? "application/json" : "application/octet-stream");

    if (obj.body === undefined) return new Response(null, { status: 304, headers });   // If-Modified-Since / If-None-Match matched

    let status = 200, len = obj.size;
    if (request.headers.has("range") && obj.range) {
      const r = obj.range;
      const off = r.suffix !== undefined ? Math.max(0, obj.size - r.suffix) : (r.offset ?? 0);
      len = r.suffix !== undefined ? obj.size - off : (r.length ?? obj.size - off);
      headers.set("content-range", `bytes ${off}-${off + len - 1}/${obj.size}`);
      status = 206;
    }
    headers.set("content-length", String(len));
    return new Response(obj.body, { status, headers });
  },
};
