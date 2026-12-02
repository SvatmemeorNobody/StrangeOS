// ============================================================
// StrangeOS server — polls, posts, comments, messenger, OAuth
// ============================================================
import murmurHtml from './murmur.html';
import pollsHtml from './polls.html';
import loginHtml from './login.html';
import callHtml from './call.html';

const LIMITS = {
  HASH_HEX:      { min: 32, max: 64, re: /^[0-9a-f]+$/i },
  DISPLAY_NAME:  { min: 3,  max: 32 },
  QUESTION:      { min: 10, max: 300 },
  OPTION:        { min: 1,  max: 64  },
  NOTE_CHARS:    8000,
  COMMENT_CHARS: 20000,
  MSG_CHARS:     2000,
  DOC_MAX:       256 * 1024,
  DOC_NAME:      { min: 1, max: 64, re: /^[A-Za-z0-9_.-]+$/ },
  BODY_MAX:      64 * 1024,
  GROUP_MAX:     20,
  OPTIONS_MIN:   2,
  OPTIONS_MAX:   6,
  DEPTH_MAX:     3,
  PENDING_MAX:   3,
  PENDING_TTL:   86400 * 10,
  SESSION_TTL:   86400 * 30,
  SESSION_SLIDE: 86400,
};

const TIER = {
  0: { note_set_max: 100,  comment_set_max: 300,  poll_cd: 21600, comment_cd: 30 },
  1: { note_set_max: 500,  comment_set_max: 1000, poll_cd: 3600,  comment_cd: 5  },
  2: { note_set_max: 1e9,  comment_set_max: 1e9,  poll_cd: 0,     comment_cd: 0  },
  3: { note_set_max: 1e9,  comment_set_max: 1e9,  poll_cd: 0,     comment_cd: 0  },
};

const WORD_MIN   = 5;
const INVITE_CAP = {
  2: { max_uses: 10,  ttl_s: 86400 * 7   },
  3: { max_uses: 500, ttl_s: 86400 * 365 },
};

const CORS = {
  'access-control-allow-origin':  '*',
  'access-control-allow-methods': 'GET, POST, OPTIONS',
  'access-control-allow-headers': 'content-type, authorization',
  'access-control-allow-credentials': 'true',
};

const json = (data, status = 200, extra = {}) =>
  new Response(JSON.stringify(data), {
    status,
    headers: { 'content-type': 'application/json; charset=utf-8', ...CORS, ...extra },
  });

const html = (body, status = 200, extra = {}) => {
  const headers = new Headers({ 'content-type': 'text/html; charset=utf-8' });
  for (const [k, v] of Object.entries(extra)) {
    if (Array.isArray(v)) for (const x of v) headers.append(k, x);
    else headers.set(k, v);
  }
  for (const [k, v] of Object.entries(CORS)) headers.set(k, v);
  return new Response(body, { status, headers });
};

const redirect = (location, extra = {}) =>
  new Response(null, { status: 302, headers: { location, ...CORS, ...extra } });

const err = (msg, status = 400) => json({ error: msg }, status);
const nowS = () => Math.floor(Date.now() / 1000);

const sha256Hex = async (s) => {
  const buf = await crypto.subtle.digest('SHA-256', new TextEncoder().encode(s));
  return Array.from(new Uint8Array(buf)).map(b => b.toString(16).padStart(2, '0')).join('');
};

const randHex = (n) => {
  const b = new Uint8Array(n / 2);
  crypto.getRandomValues(b);
  return Array.from(b).map(x => x.toString(16).padStart(2, '0')).join('');
};

const shortCode = () => {
  const A = 'ABCDEFGHJKLMNPQRSTUVWXYZ23456789';
  let s = '';
  const b = new Uint8Array(8);
  crypto.getRandomValues(b);
  for (let i = 0; i < 8; i++) s += A[b[i] % A.length];
  return s;
};

// ---------- cookie helpers ----------
function getCookie(request, name) {
  const c = request.headers.get('cookie') || '';
  const m = c.match(new RegExp('(?:^|;\\s*)' + name + '=([^;]+)'));
  return m ? m[1] : null;
}

function setCookie(name, value, opts = {}) {
  const parts = [`${name}=${value}`];
  if (opts.maxAge !== undefined) parts.push(`Max-Age=${opts.maxAge}`);
  parts.push('Path=/');
  if (opts.secure !== false) parts.push('Secure');
  if (opts.httpOnly !== false) parts.push('HttpOnly');
  parts.push(`SameSite=${opts.sameSite || 'Lax'}`);
  return parts.join('; ');
}

// ---------- validation ----------
function vStr(v, spec, field) {
  if (typeof v !== 'string') return `${field}: not a string`;
  const s = v.trim();
  if (s.length < (spec.min ?? 0)) return `${field}: too short`;
  if (s.length > (spec.max ?? 1e9)) return `${field}: too long`;
  if (spec.re && !spec.re.test(s)) return `${field}: bad format`;
  return null;
}

function vInt(v, min, max, field) {
  if (typeof v !== 'number' || !Number.isFinite(v) || !Number.isInteger(v))
    return `${field}: not an integer`;
  if (v < min || v > max) return `${field}: out of range`;
  return null;
}

function wordCount(s) {
  return s.trim().split(/\s+/).filter(x => x.length > 0).length;
}

async function readJson(req) {
  const ct = (req.headers.get('content-type') || '').toLowerCase();
  if (!ct.includes('application/json')) return { err: 'content-type must be application/json' };
  const cl = req.headers.get('content-length');
  if (cl && Number(cl) > LIMITS.BODY_MAX) return { err: 'body too large' };
  try { return { body: await req.json() }; }
  catch { return { err: 'malformed json' }; }
}

// ---------- session ----------
async function createSession(env, userId, request) {
  const token = randHex(64);
  const now = nowS();
  await env.DB.prepare(
    `INSERT INTO sessions (token, user_id, created_at, expires_at, last_used, user_agent)
     VALUES (?, ?, ?, ?, ?, ?)`
  ).bind(token, userId, now, now + LIMITS.SESSION_TTL, now,
         (request.headers.get('user-agent') || '').slice(0, 200)).run();
  return token;
}

async function sessionUser(env, request) {
  const token = getCookie(request, 'session');
  if (!token) return null;
  const row = await env.DB.prepare(
    `SELECT u.*, s.token AS _session_token, s.expires_at AS _session_expires,
            s.last_used AS _session_last
       FROM sessions s JOIN users u ON u.id = s.user_id
      WHERE s.token = ? AND s.expires_at > ?`
  ).bind(token, nowS()).first();
  if (!row) return null;
  if (row.state === 'suspended' || (row.flagged & 1)) return null;
  // sliding renewal
  const now = nowS();
  if (now - row._session_last > LIMITS.SESSION_SLIDE) {
    await env.DB.prepare(
      `UPDATE sessions SET last_used = ?, expires_at = ? WHERE token = ?`
    ).bind(now, now + LIMITS.SESSION_TTL, token).run();
  }
  await env.DB.prepare(
    `UPDATE users SET last_seen = ? WHERE id = ?`
  ).bind(now, row.id).run();
  return row;
}

// ---------- WID-based auth (StrangeOS) ----------
async function widUser(env, voter_hash, swid_hash, ip) {
  const e = vStr(voter_hash, LIMITS.HASH_HEX, 'voter_hash');
  if (e) return { err: e };

  const hash_sha = await sha256Hex(voter_hash);
  const ownerHash = env.OWNER_HASH_SHA;

  let user = await env.DB.prepare(
    `SELECT * FROM users WHERE hash_sha = ?`
  ).bind(hash_sha).first();

  if (user) {
    if (user.state === 'suspended' || (user.flagged & 1))
      return { err: 'account suspended', status: 403 };
    await env.DB.prepare(
      `UPDATE users SET last_seen = ? WHERE id = ?`
    ).bind(nowS(), user.id).run();
    return { user };
  }

  // capacity check
  const cfg = await env.DB.prepare(`SELECT value FROM config WHERE key='max_users'`).first();
  const cap = Number(cfg?.value || 100);
  const cnt = await env.DB.prepare(`SELECT COUNT(*) AS n FROM users`).first();
  if (cnt.n >= cap) return { err: 'server at capacity', status: 503 };

  // unique display name
  let display_name = 'stranger-' + hash_sha.slice(0, 4);
  for (let i = 0; i < 5; i++) {
    const taken = await env.DB.prepare(
      `SELECT 1 FROM users WHERE display_name = ?`
    ).bind(display_name).first();
    if (!taken) break;
    display_name = 'stranger-' + hash_sha.slice(0, 4) + '-' + i;
  }

  const isOwner = ownerHash && hash_sha === ownerHash;
  const tier = isOwner ? 3 : 0;

  let flagged = 0;
  if (swid_hash) {
    const same = await env.DB.prepare(
      `SELECT COUNT(*) AS n FROM users WHERE swid_hash = ?`
    ).bind(swid_hash).first();
    if (same.n >= 3) flagged |= 4;
  }

  await env.DB.prepare(
    `INSERT INTO users (hash_sha, display_name, tier, verified, flagged, swid_hash,
                        created_ip, created_at, last_seen, state)
     VALUES (?, ?, ?, 0, ?, ?, ?, ?, ?, 'active')`
  ).bind(hash_sha, display_name, tier, flagged, swid_hash || null,
         ip || null, nowS(), nowS()).run();

  user = await env.DB.prepare(
    `SELECT * FROM users WHERE hash_sha = ?`
  ).bind(hash_sha).first();

  return { user };
}

// ---------- unified auth ----------
async function authenticateAny(env, request, url, body, ip) {
  // 1. bot bearer token
  const authHdr = request.headers.get('authorization') || '';
  if (authHdr.startsWith('Bearer ')) {
    const token = authHdr.slice(7).trim();
    if (token.length >= 16 && token.length <= 128) {
      const bot = await env.DB.prepare(
        `SELECT * FROM users WHERE bot_token = ? AND is_bot = 1`
      ).bind(token).first();
      if (bot) {
        if (bot.state === 'suspended' || (bot.flagged & 1))
          return { err: 'bot suspended', status: 403 };
        return { user: bot, via: 'bot' };
      }
    }
  }

  // 2. session cookie (browser)
  const sess = await sessionUser(env, request);
  if (sess) return { user: sess, via: 'session' };

  // 3. voter_hash (StrangeOS kernel app)
  const voter_hash = body?.voter_hash || url?.searchParams?.get('voter_hash');
  const swid_hash  = body?.swid_hash  || url?.searchParams?.get('swid_hash');
  if (voter_hash) {
    const r = await widUser(env, voter_hash, swid_hash, ip);
    if (r.err) return r;
    return { user: r.user, via: 'wid' };
  }

  return { err: 'not authenticated', status: 401 };
}

// ---------- CSRF check for cookie-auth POSTs ----------
function csrfOk(request) {
  const origin = request.headers.get('origin');
  const host = request.headers.get('host');
  if (!origin) return true; // no Origin header = same-origin nav or non-browser
  try {
    const o = new URL(origin).host;
    return o === host;
  } catch {
    return false;
  }
}

// ---------- cooldowns ----------
async function checkCooldown(env, user, ip, action, window_s) {
  if (window_s <= 0) return null;
  const now = nowS();
  const userKey = `u:${user.id}:${action}`;
  const ipKey   = ip ? `i:${ip}:${action}` : null;
  const keys = ipKey ? [userKey, ipKey] : [userKey];

  const rows = await env.DB.prepare(
    `SELECT key, last_at FROM cooldowns WHERE key IN (${keys.map(() => '?').join(',')})`
  ).bind(...keys).all();

  let worst = 0;
  let scope = null;
  for (const r of rows.results) {
    const elapsed = now - r.last_at;
    if (elapsed < window_s) {
      const remaining = window_s - elapsed;
      if (remaining > worst) {
        worst = remaining;
        scope = r.key.startsWith('i:') ? 'ip' : 'user';
      }
    }
  }
  return worst > 0 ? { scope, remaining: worst } : null;
}

async function stampCooldown(env, user, ip, action) {
  const now = nowS();
  const stmts = [
    env.DB.prepare(
      `INSERT INTO cooldowns (key, last_at, count) VALUES (?, ?, 1)
       ON CONFLICT(key) DO UPDATE SET last_at = excluded.last_at, count = count + 1`
    ).bind(`u:${user.id}:${action}`, now),
  ];
  if (ip) {
    stmts.push(env.DB.prepare(
      `INSERT INTO cooldowns (key, last_at, count) VALUES (?, ?, 1)
       ON CONFLICT(key) DO UPDATE SET last_at = excluded.last_at, count = count + 1`
    ).bind(`i:${ip}:${action}`, now));
  }
  await env.DB.batch(stmts);
}

// ---------- cleanup (piggybacks on request) ----------
async function cleanup(env) {
  const now = nowS();
  await env.DB.batch([
    env.DB.prepare(`DELETE FROM polls WHERE status='pending' AND expires_from < ?`).bind(now),
    env.DB.prepare(`DELETE FROM comments WHERE status='pending' AND expires_from < ?`).bind(now),
    env.DB.prepare(`DELETE FROM device_links WHERE status IN ('expired','pending') AND expires_at < ?`).bind(now),
		env.DB.prepare(`DELETE FROM sessions WHERE expires_at < ?`).bind(now),
		env.DB.prepare(`DELETE FROM call_chunks WHERE created_at < ?`).bind(now - 60),
		env.DB.prepare(
  `UPDATE calls SET status='ended', ended_at=?
    WHERE status='active' AND started_at < ?`
		).bind(now, now - 3600),
		env.DB.prepare(
  `DELETE FROM call_participants
    WHERE last_seen < ? AND call_id IN (SELECT id FROM calls WHERE status='ended')`
		).bind(now - 3600),
  ]);
}

// ============================================================
// HTML PAGES
// ============================================================

const HTML_HEAD = `<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1, viewport-fit=cover">
<title>StrangeOS</title>
<style>
  :root {
    --bg-1: #f5f0fb; --bg-2: #ebe4f6;
    --card: #ffffff; --line: #e4dbf1;
    --accent: #8b6ce0; --accent-hi: #a891e8; --accent-wash: #efe9fb;
    --mint: #5cc9b8; --mint-wash: #e0f5f1;
    --text: #2a2242; --text-dim: #6b6086; --text-soft: #9a90b4;
    --shadow: 0 2px 10px rgba(74,47,122,0.07);
  }
  * { box-sizing: border-box; margin: 0; padding: 0; }
  html, body {
    min-height: 100%; background: var(--bg-2);
    color: var(--text);
    font-family: ui-rounded, -apple-system, system-ui, sans-serif;
    font-size: 16px; line-height: 1.45;
    -webkit-font-smoothing: antialiased;
  }
  body {
    background: radial-gradient(120% 80% at 20% 0%, var(--bg-1) 0%, var(--bg-2) 70%);
    min-height: 100vh;
    display: flex; flex-direction: column;
  }
  .wrap { max-width: 560px; width: 100%; margin: 0 auto; padding: 20px; }
  .card {
    background: var(--card); border: 1px solid var(--line);
    border-radius: 20px; padding: 24px; box-shadow: var(--shadow);
  }
  h1 { font-size: 26px; font-weight: 600; letter-spacing: -0.02em; margin-bottom: 6px; }
  h2 { font-size: 17px; font-weight: 600; margin-bottom: 12px; }
  p  { color: var(--text-dim); font-size: 14px; margin: 8px 0; }
  .btn {
    display: inline-flex; align-items: center; justify-content: center; gap: 8px;
    padding: 12px 20px; border-radius: 12px;
    background: var(--accent); color: #fff;
    border: none; font: inherit; font-size: 14px; font-weight: 600;
    cursor: pointer; text-decoration: none;
    transition: background .12s ease, transform .12s ease;
  }
  .btn:hover { background: var(--accent-hi); }
  .btn:active { transform: scale(0.97); }
  .btn.ghost { background: transparent; color: var(--accent); border: 1px solid var(--line); }
  .btn.ghost:hover { background: var(--accent-wash); }
  .center { text-align: center; }
  .stack { display: flex; flex-direction: column; gap: 12px; }
  .row { display: flex; align-items: center; gap: 12px; }
  .dim { color: var(--text-soft); font-size: 12px; }
  code { font-family: ui-monospace, monospace; }
</style>
</head>`;

const PAGE_LANDING = (session) => `${HTML_HEAD}
<body>
<div class="wrap">
  <div class="card">
    <h1>StrangeOS</h1>
    <p>Polls, posts, and messenger for the StrangeOS project.</p>
    <div class="stack" style="margin-top:20px;">
      ${session
        ? `<a class="btn" href="/murmur">Open Murmur</a>
           <a class="btn ghost" href="/polls">Open Polls</a>`
        : `<a class="btn" href="/login">Sign in</a>
           <a class="btn ghost" href="/v1/auth/web/start?provider=github">Continue with GitHub</a>`
      }
    </div>
    <p class="dim" style="margin-top:20px;">
      ${session
        ? ''
        : 'Sign in with a username and password, or use GitHub for a new account.'}
    </p>
  </div>
</div>
</body>
</html>`;

const PAGE_CALLBACK_OK = (login) => `${HTML_HEAD}
<body>
<div class="wrap">
  <div class="card center">
    <h1>Signed in</h1>
    <p>Connected as <strong>@${login}</strong></p>
    <p>Redirecting to the app&hellip;</p>
  </div>
</div>
<script>
  setTimeout(() => { window.location.href = '/app'; }, 800);
</script>
</body>
</html>`;

const PAGE_CALLBACK_ERR = (msg) => `${HTML_HEAD}
<body>
<div class="wrap">
  <div class="card center">
    <h1>Sign-in failed</h1>
    <p>${msg}</p>
    <div class="stack" style="margin-top:20px;">
      <a class="btn ghost" href="/">Back</a>
    </div>
  </div>
</div>
</body>
</html>`;

const PAGE_APP = `${HTML_HEAD}
<style>
  .tabbar { display:flex; gap:6px; margin-bottom:16px; }
  .tab {
    flex:1; padding:10px; border-radius:12px; font-size:14px;
    background: var(--card); border:1px solid var(--line); color: var(--text-dim);
    cursor:pointer; font:inherit;
  }
  .tab.active { background: var(--accent-wash); color: var(--accent); border-color: transparent; }
  .poll { background: var(--card); border:1px solid var(--line);
          border-radius:14px; padding:16px; margin-bottom:10px;
          box-shadow: var(--shadow); }
  .poll .q { font-size:15px; font-weight:600; margin-bottom:4px; }
  .poll .by { font-size:12px; color: var(--text-soft); margin-bottom:12px; }
  .opt { margin-bottom:10px; }
  .opt .row { display:flex; justify-content:space-between; font-size:13px; color: var(--text-dim); margin-bottom:4px; }
  .bar { height:8px; background: var(--accent-wash); border-radius:4px; overflow:hidden; }
  .bar > span { display:block; height:100%; background: linear-gradient(90deg, var(--accent), var(--accent-hi)); }
  .msg { max-width:80%; margin-bottom:8px; padding:10px 14px;
         border-radius:16px; font-size:14px; }
  .msg.them { background: var(--card); border:1px solid var(--line);
              border-bottom-left-radius:4px; align-self:flex-start; }
  .msg.me { background: var(--accent); color:#fff;
            border-bottom-right-radius:4px; align-self:flex-end; }
  .msg .meta { font-size:10px; opacity:0.65; margin-top:3px; }
  #thread { display:flex; flex-direction:column; min-height:200px; padding:12px; }
  #input { width:100%; padding:12px 14px; border-radius:12px;
           border:1px solid var(--line); font:inherit; font-size:14px; }
  .composer { display:flex; gap:8px; margin-top:10px; }
  .composer button { padding:12px 18px; border-radius:12px; border:none;
                     background: var(--accent); color:#fff; font-weight:600; cursor:pointer; }
  .empty { text-align:center; padding:40px 0; color: var(--text-soft); font-size:13px; }
</style>
<body>
<div class="wrap">
  <div class="row" style="justify-content:space-between; margin-bottom:16px;">
    <div>
      <h1 style="margin:0;">StrangeOS</h1>
      <div class="dim" id="who"></div>
    </div>
    <button class="btn ghost" onclick="logout()" style="padding:8px 14px; font-size:12px;">Log out</button>
  </div>

  <div class="tabbar">
    <button class="tab active" data-tab="polls" onclick="switchTab('polls')">Polls</button>
    <a class="tab" href="/murmur" style="text-decoration:none;display:flex;align-items:center;justify-content:center;">Murmur</a>
  </div>

  <div id="view-polls">
    <div id="polls-list"><div class="empty">Loading&hellip;</div></div>
  </div>

  <div id="view-msng" style="display:none;">
    <div id="convs-list"><div class="empty">Loading&hellip;</div></div>
  </div>
</div>

<script>
const api = (path, opts={}) => fetch(path, { credentials: 'include', ...opts })
  .then(async r => {
    const j = await r.json().catch(() => ({}));
    if (!r.ok) throw new Error(j.error || 'request failed');
    return j;
  });

let me = null;

async function boot() {
  try {
    me = await api('/v1/auth/me');
    if (!me.authenticated) { location.href = '/'; return; }
    document.getElementById('who').textContent = me.display_name + (me.verified ? ' ✓' : '');
    await loadPolls();
  } catch (e) {
    location.href = '/';
  }
}

async function loadPolls() {
  const el = document.getElementById('polls-list');
  try {
    const r = await api('/v1/feed?kind=0&limit=20');
    if (!r.items.length) { el.innerHTML = '<div class="empty">No polls yet</div>'; return; }
    el.innerHTML = r.items.map(p => {
      return '<div class="poll"><div class="q">' + esc(p.question) + '</div>' +
             '<div class="by">by ' + esc(p.author) + '</div>' +
             '<a class="btn ghost" style="font-size:12px;padding:8px 14px;" href="/poll/' + p.id + '">Open</a></div>';
    }).join('');
  } catch (e) {
    el.innerHTML = '<div class="empty">Failed to load</div>';
  }
}

async function loadConvs() {
  const el = document.getElementById('convs-list');
  try {
    const r = await api('/v1/msng/convs');
    if (!r.convs.length) { el.innerHTML = '<div class="empty">No conversations</div>'; return; }
    el.innerHTML = r.convs.map(c => {
      const name = c.name || 'direct';
      return '<div class="poll"><div class="q">' + esc(name) + '</div>' +
             '<div class="by">' + (c.last_body ? esc(c.last_body.slice(0,60)) : 'no messages') + '</div>' +
             '<a class="btn ghost" style="font-size:12px;padding:8px 14px;" href="/thread/' + c.id + '">Open</a></div>';
    }).join('');
  } catch (e) {
    el.innerHTML = '<div class="empty">Failed to load</div>';
  }
}

function switchTab(t) {
  document.querySelectorAll('.tab').forEach(b => b.classList.toggle('active', b.dataset.tab === t));
  document.getElementById('view-polls').style.display = t === 'polls' ? '' : 'none';
  document.getElementById('view-msng').style.display  = t === 'msng'  ? '' : 'none';
  if (t === 'polls') loadPolls();
  else loadConvs();
}

async function logout() {
  await fetch('/v1/auth/logout', { method: 'POST', credentials: 'include' });
  location.href = '/';
}

function esc(s) {
  return String(s).replace(/[&<>"']/g, c => ({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
}

boot();
</script>
</body>
</html>`;

// ============================================================
// MAIN
// ============================================================
export default {
  async fetch(request, env, ctx) {
    if (request.method === 'OPTIONS') {
      return new Response(null, {
        headers: { ...CORS, 'access-control-max-age': '86400' },
      });
    }

    const url    = new URL(request.url);
    const path   = url.pathname;
    const method = request.method;
    const ip     = request.headers.get('CF-Connecting-IP') || null;

    try {
      ctx.waitUntil(cleanup(env));

      // ============================================================
      // HTML PAGES
      // ============================================================
      if ((path === '/' || path === '') && method === 'GET') {
        const sess = await sessionUser(env, request);
        return html(PAGE_LANDING(!!sess));
      }

      if (path === '/app' && method === 'GET') {
        const sess = await sessionUser(env, request);
        if (!sess) return redirect('/');
        return html(PAGE_APP);
			}

      if (path === '/murmur' && method === 'GET') {
        const sess = await sessionUser(env, request);
        if (!sess) return redirect('/');
        return html(murmurHtml);
			}
      if (path === '/login' && method === 'GET') {
        const sess = await sessionUser(env, request);
        if (sess) return redirect('/murmur');
        return html(loginHtml);
      }
      if (path === '/polls' && method === 'GET') {
        const sess = await sessionUser(env, request);
        if (!sess) return redirect('/');
        return html(pollsHtml);
      }
      if (path === '/v1/debug/auth' && method === 'GET') {
        const rawCookie = request.headers.get('cookie') || '';
        const token = getCookie(request, 'session');
        let sess = null;
        let sessionRow = null;
        let userRow = null;

        if (token) {
          sessionRow = await env.DB.prepare(
            `SELECT token, user_id, created_at, expires_at, last_used FROM sessions WHERE token = ?`
          ).bind(token).first();
          if (sessionRow) {
            userRow = await env.DB.prepare(
              `SELECT id, display_name, state, tier FROM users WHERE id = ?`
            ).bind(sessionRow.user_id).first();
          }
          sess = await sessionUser(env, request);
        }

        return json({
          now: nowS(),
          host: url.host,
          protocol: url.protocol,
          cookie_header: rawCookie,
          token_from_cookie: token,
          token_length: token ? token.length : 0,
          session_row: sessionRow,
          session_row_expired: sessionRow ? (sessionRow.expires_at < nowS()) : null,
          user_row: userRow,
          session_lookup_succeeded: !!sess,
          env_has_github_id: !!env.GITHUB_CLIENT_ID,
          env_has_github_secret: !!env.GITHUB_CLIENT_SECRET,
        });
      }
      if (path === '/v1/auth/me' && method === 'GET') {
        const sess = await sessionUser(env, request);
        if (!sess) return json({ authenticated: false });
        return json({
          authenticated: true,
          id: sess.id,
          display_name: sess.display_name,
          tier: sess.tier,
          verified: !!sess.verified,
        });
      }

      // ============================================================
      // OAUTH — BROWSER FLOW
      // ============================================================
      // ---------- password helpers ----------
      const PBKDF2_ITERATIONS = 100_000;

      async function derivePassword(password, saltHex) {
        const enc = new TextEncoder();
        const salt = new Uint8Array(saltHex.match(/.{2}/g).map(h => parseInt(h, 16)));
        const key = await crypto.subtle.importKey(
          'raw', enc.encode(password), { name: 'PBKDF2' }, false, ['deriveBits']
        );
        const bits = await crypto.subtle.deriveBits(
          { name: 'PBKDF2', salt, iterations: PBKDF2_ITERATIONS, hash: 'SHA-256' },
          key,
          256
        );
        return Array.from(new Uint8Array(bits)).map(b => b.toString(16).padStart(2, '0')).join('');
      }

      async function findUserByUsername(env, username) {
        return env.DB.prepare(
          `SELECT * FROM users WHERE LOWER(display_name) = LOWER(?)`
        ).bind(username).first();
			}
			if (path === '/v1/auth/password/set' && method === 'POST') {
  const rj = await readJson(request);
  if (rj.err) return err(rj.err);
  const a = await authenticateAny(env, request, url, rj.body, ip);
  if (a.err) return err(a.err, a.status || 400);
  if (a.via === 'session' && !csrfOk(request)) return err('csrf', 403);
  const user = a.user;

  const { password, current_password, username } = rj.body || {};

  if (typeof password !== 'string' || password.length < 8)
    return err('password must be at least 8 characters');
  if (password.length > 128) return err('password too long');

  if (user.password_hash) {
    if (typeof current_password !== 'string') return err('current_password required');
    const check = await derivePassword(current_password, user.password_salt);
    if (check !== user.password_hash) return err('current password is incorrect', 401);
  }
  let newName = null;
  if (username !== undefined) {
    const e = vStr(username, { min: 3, max: 32, re: /^[A-Za-z0-9_-]+$/ }, 'username');
    if (e) return err(e);
    const taken = await env.DB.prepare(
      `SELECT id FROM users WHERE LOWER(display_name) = LOWER(?) AND id != ?`
    ).bind(username, user.id).first();
    if (taken) return err('username taken', 409);
    newName = username;
  }

  const salt = randHex(32);
  const hash = await derivePassword(password, salt);

  const stmts = [
    env.DB.prepare(
      `UPDATE users SET password_hash = ?, password_salt = ? WHERE id = ?`
    ).bind(hash, salt, user.id),
  ];
  if (newName) {
    stmts.push(
      env.DB.prepare(`UPDATE users SET display_name = ? WHERE id = ?`)
        .bind(newName, user.id)
    );
  }
  await env.DB.batch(stmts);

  return json({ status: 'ok', has_password: true, username: newName || user.display_name });
			}
			if (path === '/v1/auth/password/login' && method === 'POST') {
  const rj = await readJson(request);
  if (rj.err) return err(rj.err);
  const { username, password } = rj.body || {};

  if (typeof username !== 'string' || typeof password !== 'string')
    return err('username and password required');

  const user = await findUserByUsername(env, username);
  if (!user || !user.password_hash) return err('invalid credentials', 401);
  if (user.state === 'suspended' || (user.flagged & 1)) return err('account suspended', 403);

  const check = await derivePassword(password, user.password_salt);
  if (check !== user.password_hash) return err('invalid credentials', 401);

  const token = randHex(64);
  const now = nowS();
  await env.DB.prepare(
    `INSERT INTO sessions (token, user_id, created_at, expires_at, last_used, user_agent)
     VALUES (?, ?, ?, ?, ?, ?)`
  ).bind(token, user.id, now, now + LIMITS.SESSION_TTL, now,
         (request.headers.get('user-agent') || '').slice(0, 200)).run();

  await env.DB.prepare(`UPDATE users SET last_seen = ? WHERE id = ?`).bind(now, user.id).run();

  const res = json({
    status: 'ok',
    id: user.id,
    display_name: user.display_name,
    tier: user.tier,
    verified: !!user.verified,
  });
  res.headers.append('set-cookie',
    setCookie('session', token, { maxAge: LIMITS.SESSION_TTL }));
  return res;
			}
			if (path === '/v1/auth/password/status' && method === 'GET') {
  const a = await authenticateAny(env, request, url, null, ip);
  if (a.err) return err(a.err, a.status || 400);
  return json({
    has_password: !!a.user.password_hash,
    username: a.user.display_name,
	});
			}
      if (path === '/v1/auth/web/start' && method === 'GET') {
        const provider = url.searchParams.get('provider') || 'github';
        if (provider !== 'github') return err('provider not supported');

        const clientId = env.GITHUB_CLIENT_ID;
        if (!clientId) return err('oauth not configured', 503);

        const state = randHex(24);
        const redirectUri = `${url.protocol}//${url.host}/v1/auth/web/callback`;

        const gh = new URL('https://github.com/login/oauth/authorize');
        gh.searchParams.set('client_id', clientId);
        gh.searchParams.set('redirect_uri', redirectUri);
        gh.searchParams.set('scope', 'read:user user:email');
        gh.searchParams.set('state', state);
        gh.searchParams.set('allow_signup', 'true');

        return redirect(gh.toString(), {
          'set-cookie': setCookie('oauth_state', state, { maxAge: 600, secure: true, httpOnly: true, sameSite: 'Lax' }),
        });
      }
      if (path === '/v1/dev/set-password' && method === 'POST') {
        const rj = await readJson(request);
        if (rj.err) return err(rj.err);
        const { admin_hash, username, password } = rj.body || {};
        if (!env.OWNER_HASH_SHA || !admin_hash) return err('unauthorized', 401);

        // accept any of: raw voter_hash whose sha256 matches OWNER_HASH_SHA,
        // or the literal OWNER_HASH_SHA value
        const h = await sha256Hex(admin_hash);
        if (h !== env.OWNER_HASH_SHA && admin_hash !== env.OWNER_HASH_SHA)
          return err('unauthorized', 401);

        if (typeof password !== 'string' || password.length < 8)
          return err('password must be at least 8 characters');

        const user = await findUserByUsername(env, username);
        if (!user) return err('user not found', 404);

        const salt = randHex(32);
        const hash = await derivePassword(password, salt);
        await env.DB.prepare(
          `UPDATE users SET password_hash = ?, password_salt = ? WHERE id = ?`
        ).bind(hash, salt, user.id).run();

        return json({ status: 'ok', username, id: user.id });
      }
      if (path === '/v1/auth/web/callback' && method === 'GET') {
        const code  = url.searchParams.get('code');
        const state = url.searchParams.get('state');
        const stateCookie = getCookie(request, 'oauth_state');

        const clearState = setCookie('oauth_state', '', { maxAge: 0 });

        if (!code || !state) return html(PAGE_CALLBACK_ERR('Missing parameters.'), 400, { 'set-cookie': clearState });
        if (!stateCookie || stateCookie !== state)
          return html(PAGE_CALLBACK_ERR('State mismatch.'), 400, { 'set-cookie': clearState });

        const redirectUri = `${url.protocol}//${url.host}/v1/auth/web/callback`;

        const tokenRes = await fetch('https://github.com/login/oauth/access_token', {
          method: 'POST',
          headers: { 'Accept': 'application/json', 'Content-Type': 'application/json' },
          body: JSON.stringify({
            client_id: env.GITHUB_CLIENT_ID,
            client_secret: env.GITHUB_CLIENT_SECRET,
            code,
            redirect_uri: redirectUri,
          }),
        });
        const tok = await tokenRes.json();
        if (!tok.access_token)
          return html(PAGE_CALLBACK_ERR(tok.error_description || tok.error || 'No token'), 400, { 'set-cookie': clearState });

        const meRes = await fetch('https://api.github.com/user', {
          headers: {
            'Authorization': `Bearer ${tok.access_token}`,
            'User-Agent': 'StrangeOS/1.0',
            'Accept': 'application/vnd.github+json',
          },
        });
        if (!meRes.ok)
          return html(PAGE_CALLBACK_ERR('Failed to fetch profile.'), 500, { 'set-cookie': clearState });
        const me = await meRes.json();

        let email = me.email;
        if (!email) {
          const emRes = await fetch('https://api.github.com/user/emails', {
            headers: {
              'Authorization': `Bearer ${tok.access_token}`,
              'User-Agent': 'StrangeOS/1.0',
              'Accept': 'application/vnd.github+json',
            },
          });
          if (emRes.ok) {
            const emails = await emRes.json();
            const prim = emails.find(e => e.primary) || emails[0];
            email = prim ? prim.email : null;
          }
        }

        // find existing link
        let userId = null;
        const link = await env.DB.prepare(
          `SELECT user_id FROM user_providers WHERE provider = 'github' AND provider_id = ?`
        ).bind(String(me.id)).first();

        if (link) {
          userId = link.user_id;
          await env.DB.prepare(
            `UPDATE user_providers SET username = ?, email = ? WHERE user_id = ? AND provider = 'github'`
          ).bind(me.login, email || null, userId).run();
        } else {
          // create new user
          // capacity
          const cfg = await env.DB.prepare(`SELECT value FROM config WHERE key='max_users'`).first();
          const cap = Number(cfg?.value || 100);
          const cnt = await env.DB.prepare(`SELECT COUNT(*) AS n FROM users`).first();
          if (cnt.n >= cap)
            return html(PAGE_CALLBACK_ERR('Server at capacity.'), 503, { 'set-cookie': clearState });

          const rand = randHex(32);
          const hash_sha = await sha256Hex(rand);

          let display_name = me.login || ('stranger-' + hash_sha.slice(0, 4));
          for (let i = 0; i < 5; i++) {
            const taken = await env.DB.prepare(
              `SELECT 1 FROM users WHERE display_name = ?`
            ).bind(display_name).first();
            if (!taken) break;
            display_name = (me.login || 'stranger') + '-' + (i + 1);
          }

          const ins = await env.DB.prepare(
            `INSERT INTO users (hash_sha, display_name, tier, verified, flagged,
                                created_ip, created_at, last_seen, state)
             VALUES (?, ?, 0, 1, 0, ?, ?, ?, 'active')`
          ).bind(hash_sha, display_name, ip, nowS(), nowS()).run();

          userId = ins.meta.last_row_id;

          await env.DB.prepare(
            `INSERT INTO user_providers (user_id, provider, provider_id, username, email, linked_at)
             VALUES (?, 'github', ?, ?, ?, ?)`
          ).bind(userId, String(me.id), me.login, email || null, nowS()).run();
        }

        const token = await createSession(env, userId, request);

        const res = html(PAGE_CALLBACK_OK(me.login));
        res.headers.append('set-cookie', setCookie('session', token, { maxAge: LIMITS.SESSION_TTL }));
        res.headers.append('set-cookie', setCookie('oauth_state', '', { maxAge: 0 }));
        return res;
      }

      if (path === '/v1/auth/logout' && method === 'POST') {
        const token = getCookie(request, 'session');
        if (token) {
          await env.DB.prepare(`DELETE FROM sessions WHERE token = ?`).bind(token).run();
        }
        return json({ status: 'ok' }, 200, {
          'set-cookie': setCookie('session', '', { maxAge: 0 }),
        });
      }

      // ============================================================
      // STRANGEOS AUTH CHECK
      // ============================================================
      if (path === '/v1/auth/check' && method === 'POST') {
        const rj = await readJson(request);
        if (rj.err) return err(rj.err);
        const { voter_hash, swid_hash } = rj.body || {};
        const r = await widUser(env, voter_hash, swid_hash, ip);
        if (r.err) return err(r.err, r.status || 400);
        return json({
          id: r.user.id,
          display_name: r.user.display_name,
          tier: r.user.tier,
          verified: !!r.user.verified,
          flags: r.user.flagged,
        });
      }

      // ============================================================
      // FEED / READS
      // ============================================================
      if (path === '/v1/feed' && method === 'GET') {
        const kindRaw = url.searchParams.get('kind');
        const limit  = Math.min(Number(url.searchParams.get('limit'))  || 50, 100);
        const offset = Math.max(Number(url.searchParams.get('offset')) || 0, 0);

        let q = `SELECT p.id, p.kind, p.question, p.status, p.created_at, p.expires_at,
                        u.display_name AS author, u.tier AS author_tier, u.verified AS author_verified
                   FROM polls p JOIN users u ON u.id = p.author_id
                  WHERE p.status = 'active'`;
        const params = [];
        if (kindRaw !== null) {
          const k = Number(kindRaw);
          if (![0,1,2,3].includes(k)) return err('kind must be 0..3');
          q += ` AND p.kind = ?`; params.push(k);
        }
        q += ` ORDER BY p.id DESC LIMIT ? OFFSET ?`;
        params.push(limit, offset);

        const { results } = await env.DB.prepare(q).bind(...params).all();
        return json({ count: results.length, items: results });
      }

      const pollMatch = path.match(/^\/v1\/polls\/(\d+)$/);
      if (pollMatch && method === 'GET') {
        const id = Number(pollMatch[1]);
        const p = await env.DB.prepare(
          `SELECT p.id, p.kind, p.question, p.notes_enabled, p.note_limit,
                  p.status, p.created_at, p.expires_at,
                  u.display_name AS author, u.tier AS author_tier, u.verified AS author_verified
             FROM polls p JOIN users u ON u.id = p.author_id
            WHERE p.id = ? AND p.kind IN (0,1) AND p.status = 'active'`
        ).bind(id).first();
        if (!p) return err('not found', 404);

        const { results: opts } = await env.DB.prepare(
          `SELECT id, label, position, vote_count FROM options WHERE poll_id = ? ORDER BY position`
        ).bind(id).all();

        const { results: notes } = await env.DB.prepare(
          `SELECT v.note, v.created_at, v.option_id,
                  u.display_name AS author, u.tier AS author_tier, u.verified AS author_verified
             FROM votes v JOIN users u ON u.id = v.author_id
            WHERE v.poll_id = ? AND v.note IS NOT NULL AND v.note != ''
            ORDER BY v.id DESC LIMIT 100`
        ).bind(id).all();

        return json({ ...p, options: opts, notes });
      }

      const postMatch = path.match(/^\/v1\/posts\/(\d+)$/);
      if (postMatch && method === 'GET') {
        const id = Number(postMatch[1]);
        const p = await env.DB.prepare(
          `SELECT p.id, p.kind, p.question, p.comment_limit, p.status,
                  p.created_at, p.expires_at,
                  u.display_name AS author, u.tier AS author_tier, u.verified AS author_verified
             FROM polls p JOIN users u ON u.id = p.author_id
            WHERE p.id = ? AND p.kind IN (2,3) AND p.status = 'active'`
        ).bind(id).first();
        if (!p) return err('not found', 404);
        return json(p);
      }

      const commentsMatch = path.match(/^\/v1\/posts\/(\d+)\/comments$/);
      if (commentsMatch && method === 'GET') {
        const id = Number(commentsMatch[1]);
        const sort = url.searchParams.get('sort') || 'new';
        const limit = Math.min(Number(url.searchParams.get('limit')) || 200, 500);

        let order = 'c.created_at DESC';
        if (sort === 'top') order = 'c.score DESC, c.created_at DESC';
        if (sort === 'old') order = 'c.created_at ASC';

        const { results } = await env.DB.prepare(
          `SELECT c.id, c.parent_id, c.depth, c.body, c.score, c.created_at,
                  u.display_name AS author, u.tier AS author_tier, u.verified AS author_verified
             FROM comments c JOIN users u ON u.id = c.author_id
            WHERE c.post_id = ? AND c.status = 'active'
            ORDER BY ${order} LIMIT ?`
        ).bind(id, limit).all();

        return json({ count: results.length, comments: results });
      }

      // ============================================================
      // VOTE
      // ============================================================
      if (path === '/v1/vote' && method === 'POST') {
        const rj = await readJson(request);
        if (rj.err) return err(rj.err);
        const body = rj.body || {};
        const a = await authenticateAny(env, request, url, body, ip);
        if (a.err) return err(a.err, a.status || 400);
        const user = a.user;
        if (user.flagged & 2) return err('muted', 403);

        if (a.via === 'session' && !csrfOk(request)) return err('csrf', 403);

        const { poll_id, option_id, note } = body;
        const ep = vInt(poll_id,   1, Number.MAX_SAFE_INTEGER, 'poll_id');   if (ep) return err(ep);
        const eo = vInt(option_id, 1, Number.MAX_SAFE_INTEGER, 'option_id'); if (eo) return err(eo);

        const poll = await env.DB.prepare(
          `SELECT id, kind, status, expires_at, notes_enabled, note_limit FROM polls WHERE id = ?`
        ).bind(poll_id).first();
        if (!poll || ![0,1].includes(poll.kind)) return err('poll not found', 404);
        if (poll.status !== 'active') return err('poll closed', 409);
        if (poll.expires_at && poll.expires_at < nowS()) return err('poll expired', 409);

        const opt = await env.DB.prepare(
          `SELECT id FROM options WHERE id = ? AND poll_id = ?`
        ).bind(option_id, poll_id).first();
        if (!opt) return err('bad option', 400);

        let cleanNote = '';
        let wc = 0;
        if (note !== undefined && note !== null && note !== '') {
          if (typeof note !== 'string') return err('note must be a string');
          if (!poll.notes_enabled) return err('notes disabled on this poll', 400);
          const t = note.trim();
          if (t.length > LIMITS.NOTE_CHARS) return err('note too long', 413);
          wc = wordCount(t);
          if (wc < WORD_MIN) return err(`note needs at least ${WORD_MIN} words`, 400);
          if (wc > poll.note_limit) return err(`note exceeds ${poll.note_limit} words`, 413);
          cleanNote = t;
        }

        try {
          await env.DB.batch([
            env.DB.prepare(
              `INSERT INTO votes (poll_id, option_id, author_id, note, note_words, created_at)
               VALUES (?, ?, ?, ?, ?, ?)`
            ).bind(poll_id, option_id, user.id, cleanNote || null, wc, nowS()),
            env.DB.prepare(
              `UPDATE options SET vote_count = vote_count + 1 WHERE id = ?`
            ).bind(option_id),
          ]);
        } catch (e) {
          const m = String(e);
          if (m.includes('UNIQUE') || m.includes('constraint')) return err('already voted', 409);
          return err('vote failed', 500);
        }

        return json({ status: 'ok' });
      }

      // ============================================================
      // COMMENT
      // ============================================================
      if (path === '/v1/comment' && method === 'POST') {
        const rj = await readJson(request);
        if (rj.err) return err(rj.err);
        const body = rj.body || {};
        const a = await authenticateAny(env, request, url, body, ip);
        if (a.err) return err(a.err, a.status || 400);
        const user = a.user;
        if (user.flagged & 2) return err('muted', 403);
        if (a.via === 'session' && !csrfOk(request)) return err('csrf', 403);

        const { post_id, parent_id, body: cbody } = body;
        const ep = vInt(post_id, 1, Number.MAX_SAFE_INTEGER, 'post_id'); if (ep) return err(ep);

        const post = await env.DB.prepare(
          `SELECT id, kind, status, comment_limit FROM polls WHERE id = ?`
        ).bind(post_id).first();
        if (!post || ![2,3].includes(post.kind)) return err('post not found', 404);
        if (post.status !== 'active') return err('post closed', 409);

        if (typeof cbody !== 'string') return err('body: not a string');
        const t = cbody.trim();
        if (t.length > LIMITS.COMMENT_CHARS) return err('comment too long', 413);
        const wc = wordCount(t);
        if (wc < WORD_MIN) return err(`comment needs at least ${WORD_MIN} words`, 400);
        if (wc > post.comment_limit) return err(`comment exceeds ${post.comment_limit} words`, 413);

        let depth = 0;
        if (parent_id !== undefined && parent_id !== null) {
          const epar = vInt(parent_id, 1, Number.MAX_SAFE_INTEGER, 'parent_id');
          if (epar) return err(epar);
          const parent = await env.DB.prepare(
            `SELECT id, post_id, depth FROM comments WHERE id = ?`
          ).bind(parent_id).first();
          if (!parent) return err('parent not found', 404);
          if (parent.post_id !== post_id) return err('parent on different post', 400);
          depth = Math.min(parent.depth + 1, LIMITS.DEPTH_MAX);
        }

        const tierCfg = TIER[user.tier] || TIER[0];
        const cd = await checkCooldown(env, user, ip, 'comment', tierCfg.comment_cd);
        if (cd) return json({ error: 'cooldown', scope: cd.scope, seconds_remaining: cd.remaining },
                            429, { 'retry-after': String(cd.remaining) });

        const pending = user.tier === 0 && user.reply_count < LIMITS.PENDING_MAX;
        const status = pending ? 'pending' : 'active';
        const expires_from = pending ? nowS() + LIMITS.PENDING_TTL : null;

        const ins = await env.DB.prepare(
          `INSERT INTO comments (post_id, parent_id, depth, author_id, body, word_count,
                                 status, expires_from, created_at)
           VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)`
        ).bind(post_id, parent_id || null, depth, user.id, t, wc,
               status, expires_from, nowS()).run();

        await env.DB.prepare(`UPDATE users SET reply_count = reply_count + 1 WHERE id = ?`).bind(user.id).run();
        await stampCooldown(env, user, ip, 'comment');

        return json({ status: 'ok', id: ins.meta.last_row_id, pending, expires_from });
      }

      if (path === '/v1/comment/vote' && method === 'POST') {
        const rj = await readJson(request);
        if (rj.err) return err(rj.err);
        const body = rj.body || {};
        const a = await authenticateAny(env, request, url, body, ip);
        if (a.err) return err(a.err, a.status || 400);
        const user = a.user;
        if (a.via === 'session' && !csrfOk(request)) return err('csrf', 403);

        const { comment_id, value } = body;
        const ec = vInt(comment_id, 1, Number.MAX_SAFE_INTEGER, 'comment_id'); if (ec) return err(ec);
        if (value !== 1 && value !== -1) return err('value must be +1 or -1');

        const cm = await env.DB.prepare(
          `SELECT id, author_id, status FROM comments WHERE id = ?`
        ).bind(comment_id).first();
        if (!cm || cm.status !== 'active') return err('comment not found', 404);
        if (cm.author_id === user.id) return err('cannot vote own comment', 400);

        try {
          await env.DB.batch([
            env.DB.prepare(
              `INSERT INTO comment_votes (comment_id, author_id, value) VALUES (?, ?, ?)`
            ).bind(comment_id, user.id, value),
            env.DB.prepare(
              `UPDATE comments SET score = score + ? WHERE id = ?`
            ).bind(value, comment_id),
          ]);
        } catch (e) {
          const m = String(e);
          if (m.includes('UNIQUE') || m.includes('constraint')) return err('already voted', 409);
          return err('vote failed', 500);
        }

        return json({ status: 'ok' });
      }

      // ============================================================
      // CREATE COMMUNITY POLL / POST
      // ============================================================
      if (path === '/v1/community/poll' && method === 'POST') {
        const rj = await readJson(request);
        if (rj.err) return err(rj.err);
        const body = rj.body || {};
        const a = await authenticateAny(env, request, url, body, ip);
        if (a.err) return err(a.err, a.status || 400);
        const user = a.user;
        if (user.flagged & 2) return err('muted', 403);
        if (a.via === 'session' && !csrfOk(request)) return err('csrf', 403);

        const { question, options, notes_enabled, note_limit } = body;
        const eq = vStr(question, LIMITS.QUESTION, 'question'); if (eq) return err(eq);
        if (!Array.isArray(options)) return err('options must be an array');
        if (options.length < LIMITS.OPTIONS_MIN) return err('need at least 2 options');
        if (options.length > LIMITS.OPTIONS_MAX) return err('max 6 options');

        const cleanOpts = [];
        for (let i = 0; i < options.length; i++) {
          const e = vStr(options[i], LIMITS.OPTION, `options[${i}]`);
          if (e) return err(e);
          cleanOpts.push(options[i].trim());
        }

        const ne = notes_enabled === undefined ? 1 : (notes_enabled ? 1 : 0);
        const tierCfg = TIER[user.tier] || TIER[0];

        let nl = 30;
        if (ne) {
          nl = note_limit === undefined ? Math.min(30, tierCfg.note_set_max) : note_limit;
          const enl = vInt(nl, 15, tierCfg.note_set_max, 'note_limit');
          if (enl) return err(enl);
        }

        const cd = await checkCooldown(env, user, ip, 'poll', tierCfg.poll_cd);
        if (cd) return json({ error: 'cooldown', scope: cd.scope, seconds_remaining: cd.remaining },
                            429, { 'retry-after': String(cd.remaining) });

        const pending = user.tier === 0 && user.post_count < LIMITS.PENDING_MAX;
        const status = pending ? 'pending' : 'active';
        const exp = pending ? null : nowS() + 86400 * 7;
        const expires_from = pending ? nowS() + LIMITS.PENDING_TTL : null;

        const ins = await env.DB.prepare(
          `INSERT INTO polls (author_id, kind, question, notes_enabled, note_limit,
                              comment_limit, status, created_at, expires_at,
                              expires_from, created_ip)
           VALUES (?, 1, ?, ?, ?, 0, ?, ?, ?, ?, ?)`
        ).bind(user.id, question.trim(), ne, nl, status, nowS(), exp,
               expires_from, ip).run();

        const pollId = ins.meta.last_row_id;

        const stmts = cleanOpts.map((label, i) =>
          env.DB.prepare(
            `INSERT INTO options (poll_id, label, position, vote_count) VALUES (?, ?, ?, 0)`
          ).bind(pollId, label, i)
        );
        stmts.push(env.DB.prepare(`UPDATE users SET post_count = post_count + 1 WHERE id = ?`).bind(user.id));
        await env.DB.batch(stmts);
        await stampCooldown(env, user, ip, 'poll');

        return json({ status: 'created', id: pollId, pending, expires_from });
      }

      if (path === '/v1/community/post' && method === 'POST') {
        const rj = await readJson(request);
        if (rj.err) return err(rj.err);
        const body = rj.body || {};
        const a = await authenticateAny(env, request, url, body, ip);
        if (a.err) return err(a.err, a.status || 400);
        const user = a.user;
        if (user.flagged & 2) return err('muted', 403);
        if (a.via === 'session' && !csrfOk(request)) return err('csrf', 403);

        const { question, comment_limit } = body;
        const eq = vStr(question, LIMITS.QUESTION, 'question'); if (eq) return err(eq);
        const tierCfg = TIER[user.tier] || TIER[0];
        const cl = comment_limit === undefined ? Math.min(100, tierCfg.comment_set_max) : comment_limit;
        const ecl = vInt(cl, 50, tierCfg.comment_set_max, 'comment_limit');
        if (ecl) return err(ecl);

        const cd = await checkCooldown(env, user, ip, 'post', tierCfg.poll_cd);
        if (cd) return json({ error: 'cooldown', scope: cd.scope, seconds_remaining: cd.remaining },
                            429, { 'retry-after': String(cd.remaining) });

        const pending = user.tier === 0 && user.post_count < LIMITS.PENDING_MAX;
        const status = pending ? 'pending' : 'active';
        const exp = pending ? null : nowS() + 86400 * 14;
        const expires_from = pending ? nowS() + LIMITS.PENDING_TTL : null;

        const ins = await env.DB.prepare(
          `INSERT INTO polls (author_id, kind, question, notes_enabled, note_limit,
                              comment_limit, status, created_at, expires_at,
                              expires_from, created_ip)
           VALUES (?, 3, ?, 0, 0, ?, ?, ?, ?, ?, ?)`
        ).bind(user.id, question.trim(), cl, status, nowS(), exp, expires_from, ip).run();

        await env.DB.prepare(`UPDATE users SET post_count = post_count + 1 WHERE id = ?`).bind(user.id).run();
        await stampCooldown(env, user, ip, 'post');

        return json({ status: 'created', id: ins.meta.last_row_id, pending, expires_from });
      }

      // ============================================================
      // MESSENGER
      // ============================================================
      if (path === '/v1/msng/convs' && method === 'GET') {
        const a = await authenticateAny(env, request, url, null, ip);
        if (a.err) return err(a.err, a.status || 400);
        const user = a.user;

        const { results } = await env.DB.prepare(
          `SELECT c.id, c.kind, c.name, c.description, c.is_public, c.created_at,
                  (SELECT display_name FROM users u
                     JOIN conv_members m ON m.user_id = u.id
                    WHERE m.conv_id = c.id AND u.id != ? AND u.is_bot = 0
                    LIMIT 1) AS other_name,
                  (SELECT COUNT(*) FROM conv_members WHERE conv_id = c.id) AS members,
                  (SELECT MAX(id) FROM messages WHERE conv_id = c.id) AS last_id,
                  (SELECT body FROM messages WHERE conv_id = c.id
                    ORDER BY id DESC LIMIT 1) AS last_body,
                  (SELECT created_at FROM messages WHERE conv_id = c.id
                    ORDER BY id DESC LIMIT 1) AS last_at,
                  (SELECT COUNT(*) FROM messages m
                    WHERE m.conv_id = c.id AND m.id > COALESCE(cm.last_read, 0)
                      AND m.from_id != ?) AS unread
             FROM conversations c
             JOIN conv_members cm ON cm.conv_id = c.id AND cm.user_id = ?
            ORDER BY last_id DESC LIMIT 50`
        ).bind(user.id, user.id, user.id).all();

        return json({ count: results.length, convs: results });
      }

      if (path === '/v1/msng/conv' && method === 'POST') {
        const rj = await readJson(request);
        if (rj.err) return err(rj.err);
        const body = rj.body || {};
        const a = await authenticateAny(env, request, url, body, ip);
        if (a.err) return err(a.err, a.status || 400);
        const user = a.user;
        if (user.is_bot) return err('bots cannot create conversations', 403);
        if (a.via === 'session' && !csrfOk(request)) return err('csrf', 403);

        const { name, description, members, kind: kindIn, is_public, bots } = body;

        const kind = kindIn === 2 ? 2 : (Array.isArray(members) && members.length > 1 ? 1 : 0);
        const isChannel = kind === 2;

        if (isChannel) {
          const en = vStr(name, { min: 2, max: 64 }, 'name');
          if (en) return err(en);
          let desc = '';
          if (typeof description === 'string') desc = description.trim().slice(0, 300);

          const ins = await env.DB.prepare(
            `INSERT INTO conversations (kind, name, description, is_public, created_by, created_at)
             VALUES (2, ?, ?, ?, ?, ?)`
          ).bind(name.trim(), desc, is_public ? 1 : 0, user.id, nowS()).run();

          const convId = ins.meta.last_row_id;

          const stmts = [
            env.DB.prepare(
              `INSERT INTO conv_members (conv_id, user_id, joined_at, last_read)
               VALUES (?, ?, ?, 0)`
            ).bind(convId, user.id, nowS()),
          ];

          // add owned bots
          if (Array.isArray(bots) && bots.length) {
            const owned = await env.DB.prepare(
              `SELECT id FROM users WHERE is_bot = 1 AND bot_owner_id = ?
                 AND id IN (${bots.map(() => '?').join(',')})`
            ).bind(user.id, ...bots.map(Number)).all();
            for (const b of owned.results) {
              stmts.push(env.DB.prepare(
                `INSERT OR IGNORE INTO conv_members (conv_id, user_id, joined_at, last_read)
                 VALUES (?, ?, ?, 0)`
              ).bind(convId, b.id, nowS()));
            }
          }

          await env.DB.batch(stmts);
          return json({ status: 'created', id: convId, kind: 2 });
        }

        // existing direct/group logic
        if (!Array.isArray(members) || members.length === 0) return err('members required');
        if (members.length > LIMITS.GROUP_MAX - 1) return err(`max ${LIMITS.GROUP_MAX - 1} other members`);

        const ids = [...new Set(
          members.map(m => Number(m))
            .filter(n => Number.isInteger(n) && n > 0 && n !== user.id)
        )];
        if (!ids.length) return err('no valid members');

        const isGroup = ids.length > 1;
        let nameTrim = '';
        if (typeof name === 'string') nameTrim = name.trim();
        if (isGroup && !nameTrim) return err('name required for groups');
        if (nameTrim.length > 64) return err('name too long');

        const placeholders = ids.map(() => '?').join(',');
        const { results: users } = await env.DB.prepare(
          `SELECT id, display_name FROM users WHERE id IN (${placeholders})`
        ).bind(...ids).all();
        if (users.length !== ids.length) {
          const found = new Set(users.map(u => u.id));
          const missing = ids.filter(i => !found.has(i));
          return err(`users not found: ${missing.join(', ')}`, 404);
        }

        if (!isGroup) {
          const target = ids[0];
          const existing = await env.DB.prepare(
            `SELECT c.id FROM conversations c
              JOIN conv_members m1 ON m1.conv_id = c.id AND m1.user_id = ?
              JOIN conv_members m2 ON m2.conv_id = c.id AND m2.user_id = ?
             WHERE c.kind = 0 LIMIT 1`
          ).bind(user.id, target).first();
          if (existing) return json({ id: existing.id, existed: true });
        }

        const kindOut = isGroup ? 1 : 0;
        const ins = await env.DB.prepare(
          `INSERT INTO conversations (kind, name, created_by, created_at)
           VALUES (?, ?, ?, ?)`
        ).bind(kindOut, isGroup ? nameTrim : null, user.id, nowS()).run();
        const convId = ins.meta.last_row_id;

        const stmts = users.map(u =>
          env.DB.prepare(
            `INSERT INTO conv_members (conv_id, user_id, joined_at, last_read)
             VALUES (?, ?, ?, 0)`
          ).bind(convId, u.id, nowS())
        );
        stmts.push(env.DB.prepare(
          `INSERT INTO conv_members (conv_id, user_id, joined_at, last_read)
           VALUES (?, ?, ?, 0)`
        ).bind(convId, user.id, nowS()));

        await env.DB.batch(stmts);
        return json({ status: 'created', id: convId });
      }
      const addBotMatch = path.match(/^\/v1\/msng\/conv\/(\d+)\/bots$/);
      if (addBotMatch && method === 'POST') {
        const convId = Number(addBotMatch[1]);
        const rj = await readJson(request);
        if (rj.err) return err(rj.err);
        const a = await authenticateAny(env, request, url, rj.body, ip);
        if (a.err) return err(a.err, a.status || 400);
        if (a.user.is_bot) return err('bots cannot do this', 403);
        if (a.via === 'session' && !csrfOk(request)) return err('csrf', 403);

        const { bot_id } = rj.body || {};
        const eb = vInt(bot_id, 1, Number.MAX_SAFE_INTEGER, 'bot_id');
        if (eb) return err(eb);

        const conv = await env.DB.prepare(
          `SELECT id, kind, created_by FROM conversations WHERE id = ?`
        ).bind(convId).first();
        if (!conv || conv.kind !== 2) return err('not a channel', 404);
        if (conv.created_by !== a.user.id) return err('not your channel', 403);

        const bot = await env.DB.prepare(
          `SELECT id FROM users WHERE id = ? AND is_bot = 1 AND bot_owner_id = ?`
        ).bind(bot_id, a.user.id).first();
        if (!bot) return err('bot not found or not yours', 404);

        await env.DB.prepare(
          `INSERT OR IGNORE INTO conv_members (conv_id, user_id, joined_at, last_read)
           VALUES (?, ?, ?, 0)`
        ).bind(convId, bot.id, nowS()).run();

        return json({ status: 'ok' });
      }

      const msgMatch = path.match(/^\/v1\/msng\/conv\/(\d+)\/messages$/);
      if (msgMatch && method === 'GET') {
        const convId = Number(msgMatch[1]);
        const since = Number(url.searchParams.get('since')) || 0;
        const limit = Math.min(Number(url.searchParams.get('limit')) || 100, 200);

        const a = await authenticateAny(env, request, url, null, ip);
        if (a.err) return err(a.err, a.status || 400);
        const user = a.user;

        const member = await env.DB.prepare(
          `SELECT 1 FROM conv_members WHERE conv_id = ? AND user_id = ?`
        ).bind(convId, user.id).first();
        if (!member) return err('not a member', 403);

        const { results } = await env.DB.prepare(
          `SELECT m.id, m.from_id, m.uuid, m.body, m.box, m.doc_id, m.created_at,
                  (SELECT name FROM docs WHERE id = m.doc_id) AS doc_name,
                  (SELECT mime FROM docs WHERE id = m.doc_id) AS doc_mime,
                  (SELECT size FROM docs WHERE id = m.doc_id) AS doc_size,
                  u.display_name AS from_name, u.tier AS from_tier, u.verified AS from_verified
             FROM messages m JOIN users u ON u.id = m.from_id
            WHERE m.conv_id = ? AND m.id > ?
            ORDER BY m.id ASC LIMIT ?`
        ).bind(convId, since, limit).all();

        const ru = await env.DB.prepare(
          `SELECT MAX(last_read) AS read_up_to
             FROM conv_members WHERE conv_id = ? AND user_id != ?`
        ).bind(convId, user.id).first();

        const { results: typing } = await env.DB.prepare(
          `SELECT u.display_name FROM conv_members cm
             JOIN users u ON u.id = cm.user_id
            WHERE cm.conv_id = ? AND cm.user_id != ? AND cm.typing_until > ?`
        ).bind(convId, user.id, nowS()).all();

        return json({
          messages: results,
          read_up_to: ru?.read_up_to || 0,
          typing: typing.map(t => t.display_name),
        });
      }

      if (path === '/v1/msng/send' && method === 'POST') {
        const rj = await readJson(request);
        if (rj.err) return err(rj.err);
        const body = rj.body || {};
        const a = await authenticateAny(env, request, url, body, ip);
        if (a.err) return err(a.err, a.status || 400);
        const user = a.user;
        if (user.flagged & 2) return err('muted', 403);
        if (a.via === 'session' && !csrfOk(request)) return err('csrf', 403);

        const { conv_id, uuid, body: msgBody, box, doc_name, doc_data_b64 } = body;
        const ec = vInt(conv_id, 1, Number.MAX_SAFE_INTEGER, 'conv_id'); if (ec) return err(ec);
        if (!uuid || typeof uuid !== 'string' || uuid.length > 32) return err('bad uuid');

        const member = await env.DB.prepare(
          `SELECT 1 FROM conv_members WHERE conv_id = ? AND user_id = ?`
        ).bind(conv_id, user.id).first();
        if (!member) return err('not a member', 403);

        const existing = await env.DB.prepare(
          `SELECT id, created_at FROM messages WHERE uuid = ?`
        ).bind(uuid).first();
        if (existing) return json({ status: 'ok', id: existing.id, dedup: true });

        if (msgBody !== undefined && (typeof msgBody !== 'string' || msgBody.length > LIMITS.MSG_CHARS))
          return err('body invalid');

        let doc_id = null;
        if (doc_name && doc_data_b64) {
          const edn = vStr(doc_name, LIMITS.DOC_NAME, 'doc_name');
          if (edn) return err(edn);

          if (typeof doc_data_b64 !== 'string') return err('doc_data_b64 must be string');
          if (doc_data_b64.length > Math.ceil(LIMITS.DOC_MAX * 4 / 3) + 16)
            return err('doc too large', 413);

          let bin;
          try {
            const raw = atob(doc_data_b64);
            bin = new Uint8Array(raw.length);
            for (let i = 0; i < raw.length; i++) bin[i] = raw.charCodeAt(i);
          } catch { return err('invalid base64'); }
          if (bin.length > LIMITS.DOC_MAX) return err('doc too large', 413);

          const rawMime = typeof body.doc_mime === 'string' ? body.doc_mime : '';
          const docMime = rawMime && rawMime.length < 64
            ? rawMime
            : 'application/octet-stream';

          const d = await env.DB.prepare(
            `INSERT INTO docs (name, size, data, uploaded_by, uploaded_at, mime)
             VALUES (?, ?, ?, ?, ?, ?)`
          ).bind(doc_name.trim(), bin.length, bin.buffer, user.id, nowS(), docMime).run();

          doc_id = d.meta.last_row_id;
        }

        const ins = await env.DB.prepare(
          `INSERT INTO messages (conv_id, from_id, uuid, body, box, doc_id, created_at)
           VALUES (?, ?, ?, ?, ?, ?, ?)`
        ).bind(conv_id, user.id, uuid, msgBody || null, box || null, doc_id, nowS()).run();

        await env.DB.prepare(
          `UPDATE conv_members SET last_read = ? WHERE conv_id = ? AND user_id = ?`
        ).bind(ins.meta.last_row_id, conv_id, user.id).run();

        return json({ status: 'ok', id: ins.meta.last_row_id, doc_id, server_ts: nowS() });
      }

      if (path === '/v1/msng/read' && method === 'POST') {
        const rj = await readJson(request);
        if (rj.err) return err(rj.err);
        const body = rj.body || {};
        const a = await authenticateAny(env, request, url, body, ip);
        if (a.err) return err(a.err, a.status || 400);
        const user = a.user;
        if (a.via === 'session' && !csrfOk(request)) return err('csrf', 403);

        const { conv_id, last_message_id } = body;
        const ec = vInt(conv_id, 1, Number.MAX_SAFE_INTEGER, 'conv_id'); if (ec) return err(ec);
        const el = vInt(last_message_id, 0, Number.MAX_SAFE_INTEGER, 'last_message_id'); if (el) return err(el);

        await env.DB.prepare(
          `UPDATE conv_members SET last_read = MAX(last_read, ?)
            WHERE conv_id = ? AND user_id = ?`
        ).bind(last_message_id, conv_id, user.id).run();

        return json({ status: 'ok' });
      }

      if (path === '/v1/msng/typing' && method === 'POST') {
        const rj = await readJson(request);
        if (rj.err) return err(rj.err);
        const body = rj.body || {};
        const a = await authenticateAny(env, request, url, body, ip);
        if (a.err) return err(a.err, a.status || 400);
        const user = a.user;
        if (a.via === 'session' && !csrfOk(request)) return err('csrf', 403);

        const { conv_id } = body;
        await env.DB.prepare(
          `UPDATE conv_members SET typing_until = ? WHERE conv_id = ? AND user_id = ?`
        ).bind(nowS() + 5, conv_id, user.id).run();

        return json({ status: 'ok' });
      }

      const docMatch = path.match(/^\/v1\/msng\/doc\/(\d+)$/);
      if (docMatch && method === 'GET') {
        const id = Number(docMatch[1]);
        const row = await env.DB.prepare(
          `SELECT name, data FROM docs WHERE id = ?`
        ).bind(id).first();
        if (!row) return err('not found', 404);

        const buf = row.data instanceof ArrayBuffer ? row.data : new Uint8Array(row.data).buffer;

        return new Response(buf, { headers: {
          'content-type': 'application/octet-stream',
          'content-disposition': `attachment; filename="${row.name}"`,
          ...CORS,
        }});
			}
      if (path === '/call' && method === 'GET') {
        const sess = await sessionUser(env, request);
        if (!sess) return redirect('/');
        if (sess.tier < 1) return redirect('/murmur');
        return html(callHtml);
      }
      // ============================================================
      // BOTS
      // ============================================================
      if (path === '/v1/bots/list' && method === 'GET') {
        const a = await authenticateAny(env, request, url, null, ip);
        if (a.err) return err(a.err, a.status || 400);
        const { results } = await env.DB.prepare(
          `SELECT id, display_name, created_at
             FROM users WHERE is_bot = 1 AND bot_owner_id = ?
            ORDER BY id ASC`
        ).bind(a.user.id).all();
        return json({ count: results.length, max: 3, bots: results });
      }

      if (path === '/v1/bots/create' && method === 'POST') {
        const rj = await readJson(request);
        if (rj.err) return err(rj.err);
        const a = await authenticateAny(env, request, url, rj.body, ip);
        if (a.err) return err(a.err, a.status || 400);
        if (a.via === 'bot') return err('bots cannot create bots', 403);
        if (a.via === 'session' && !csrfOk(request)) return err('csrf', 403);

        const { name } = rj.body || {};
        const en = vStr(name, { min: 2, max: 32, re: /^[A-Za-z0-9_-]+$/ }, 'name');
        if (en) return err(en);

        const cnt = await env.DB.prepare(
          `SELECT COUNT(*) AS n FROM users WHERE is_bot = 1 AND bot_owner_id = ?`
        ).bind(a.user.id).first();
        if (cnt.n >= 3) return err('max 3 bots per account', 403);

        const taken = await env.DB.prepare(
          `SELECT 1 FROM users WHERE LOWER(display_name) = LOWER(?)`
        ).bind(name).first();
        if (taken) return err('name taken', 409);

        const rand = randHex(32);
        const hash_sha = await sha256Hex(rand);
        const token = randHex(32);

        const ins = await env.DB.prepare(
          `INSERT INTO users (hash_sha, display_name, tier, verified, flagged,
                              is_bot, bot_owner_id, bot_token, created_at, last_seen, state)
           VALUES (?, ?, 0, 0, 0, 1, ?, ?, ?, ?, 'active')`
        ).bind(hash_sha, name, a.user.id, token, nowS(), nowS()).run();

        return json({
          status: 'created',
          id: ins.meta.last_row_id,
          name,
          token,
          note: 'save this token — it is shown only once',
        });
      }

      if (path === '/v1/bots/revoke' && method === 'POST') {
        const rj = await readJson(request);
        if (rj.err) return err(rj.err);
        const a = await authenticateAny(env, request, url, rj.body, ip);
        if (a.err) return err(a.err, a.status || 400);
        if (a.via === 'bot') return err('bots cannot do this', 403);
        if (a.via === 'session' && !csrfOk(request)) return err('csrf', 403);

        const { bot_id } = rj.body || {};
        const eb = vInt(bot_id, 1, Number.MAX_SAFE_INTEGER, 'bot_id');
        if (eb) return err(eb);

        const bot = await env.DB.prepare(
          `SELECT id FROM users WHERE id = ? AND is_bot = 1 AND bot_owner_id = ?`
        ).bind(bot_id, a.user.id).first();
        if (!bot) return err('bot not found or not yours', 404);

        await env.DB.prepare(
          `UPDATE users SET bot_token = NULL, state = 'deleted' WHERE id = ?`
        ).bind(bot_id).run();

        return json({ status: 'revoked' });
      }
      // ============================================================
      // INVITES
      // ============================================================
      if (path === '/v1/invite/create' && method === 'POST') {
        const rj = await readJson(request);
        if (rj.err) return err(rj.err);
        const body = rj.body || {};
        const a = await authenticateAny(env, request, url, body, ip);
        if (a.err) return err(a.err, a.status || 400);
        const user = a.user;
        if (a.via === 'session' && !csrfOk(request)) return err('csrf', 403);
        if (user.tier < 2) return err('requires tier 2+', 403);

        const { max_uses, ttl_hours, note } = body;
        const caps = INVITE_CAP[user.tier] || INVITE_CAP[2];
        const eu = vInt(max_uses, 1, caps.max_uses, 'max_uses'); if (eu) return err(eu);
        const et = vInt(ttl_hours, 1, Math.floor(caps.ttl_s / 3600), 'ttl_hours'); if (et) return err(et);

        let nte = null;
        if (note !== undefined) {
          const en = vStr(note, { min: 0, max: 200 }, 'note'); if (en) return err(en);
          nte = note;
        }

        const token = randHex(16);
        const code  = shortCode();
        const exp   = nowS() + ttl_hours * 3600;

        await env.DB.prepare(
          `INSERT INTO invite_links (token, short_code, created_by, created_at,
                                     expires_at, max_uses, used_count, note)
           VALUES (?, ?, ?, ?, ?, ?, 0, ?)`
        ).bind(token, code, user.id, nowS(), exp, max_uses, nte).run();

        return json({
          status: 'created',
          token,
          short_code: code,
          url: `${url.protocol}//${url.host}/i/${token}`,
          expires_at: exp,
          max_uses,
        });
      }

      if (path === '/v1/invite/list' && method === 'GET') {
        const a = await authenticateAny(env, request, url, null, ip);
        if (a.err) return err(a.err, a.status || 400);
        if (a.user.tier < 2) return err('requires tier 2+', 403);

        const { results } = await env.DB.prepare(
          `SELECT token, short_code, created_at, expires_at, max_uses,
                  used_count, note, revoked FROM invite_links
            WHERE created_by = ? OR ? >= 3
            ORDER BY created_at DESC LIMIT 200`
        ).bind(a.user.id, a.user.tier).all();

        return json({ count: results.length, invites: results });
      }

      if (path === '/v1/invite/revoke' && method === 'POST') {
        const rj = await readJson(request);
        if (rj.err) return err(rj.err);
        const body = rj.body || {};
        const a = await authenticateAny(env, request, url, body, ip);
        if (a.err) return err(a.err, a.status || 400);
        if (a.via === 'session' && !csrfOk(request)) return err('csrf', 403);
        if (a.user.tier < 2) return err('requires tier 2+', 403);

        const { token } = body;
        const inv = await env.DB.prepare(
          `SELECT created_by FROM invite_links WHERE token = ?`
        ).bind(token).first();
        if (!inv) return err('not found', 404);
        if (inv.created_by !== a.user.id && a.user.tier < 3) return err('not yours', 403);

        await env.DB.prepare(`UPDATE invite_links SET revoked = 1 WHERE token = ?`).bind(token).run();
        return json({ status: 'revoked' });
      }

      const inviteLanding = path.match(/^\/i\/([a-f0-9]{16})$/);
      if (inviteLanding && method === 'GET') {
        const token = inviteLanding[1];
        const inv = await env.DB.prepare(
          `SELECT * FROM invite_links WHERE token = ?`
        ).bind(token).first();
        if (!inv || inv.revoked || (inv.expires_at && inv.expires_at < nowS()) || inv.used_count >= inv.max_uses) {
          return html(`${HTML_HEAD}<body><div class="wrap"><div class="card center"><h1>Invite not available</h1><p>This invite is invalid, expired, or exhausted.</p></div></div></body></html>`, 410);
        }
        return html(`${HTML_HEAD}
<body>
<div class="wrap">
  <div class="card center">
    <h1>You're invited</h1>
    <p>Join StrangeOS — polls, posts, and messenger.</p>
    <div class="stack" style="margin-top:20px;">
      <a class="btn" href="/v1/auth/web/start?provider=github&invite=${token}">Sign in with GitHub</a>
    </div>
  </div>
</div>
</body>
</html>`);
      }

      if (path === '/v1/register/invite' && method === 'POST') {
        const rj = await readJson(request);
        if (rj.err) return err(rj.err);
        const body = rj.body || {};
        const { token, short_code } = body;

        if (!token && !short_code) return err('token or short_code required');

        let inv;
        if (token) {
          inv = await env.DB.prepare(`SELECT * FROM invite_links WHERE token = ?`).bind(token).first();
        } else {
          inv = await env.DB.prepare(`SELECT * FROM invite_links WHERE short_code = ?`)
            .bind(short_code.toUpperCase()).first();
        }
        if (!inv) return err('invite not found', 404);
        if (inv.revoked) return err('invite revoked', 410);
        if (inv.expires_at && inv.expires_at < nowS()) return err('invite expired', 410);
        if (inv.used_count >= inv.max_uses) return err('invite exhausted', 410);

        const a = await authenticateAny(env, request, url, body, ip);
        if (a.err) return err(a.err, a.status || 400);

        await env.DB.batch([
          env.DB.prepare(
            `INSERT OR IGNORE INTO invite_uses (token, user_id, used_at) VALUES (?, ?, ?)`
          ).bind(inv.token, a.user.id, nowS()),
          env.DB.prepare(
            `UPDATE invite_links SET used_count = used_count + 1 WHERE token = ?`
          ).bind(inv.token),
        ]);

        return json({
          status: 'ok',
          id: a.user.id,
          display_name: a.user.display_name,
          tier: a.user.tier,
        });
      }

      // ============================================================
      // DEVICE FLOW (StrangeOS optional)
      // ============================================================
      if (path === '/v1/auth/device/start' && method === 'POST') {
        const rj = await readJson(request);
        if (rj.err) return err(rj.err);
        const { provider } = rj.body || {};
        if (provider !== 'github') return err('only github supported');

        const clientId = env.GITHUB_CLIENT_ID;
        if (!clientId) return err('github oauth not configured', 503);

        const ghRes = await fetch('https://github.com/login/device/code', {
          method: 'POST',
          headers: { 'Accept': 'application/json', 'Content-Type': 'application/json' },
          body: JSON.stringify({ client_id: clientId, scope: 'read:user user:email' }),
        });
        if (!ghRes.ok) return err('github device code failed', 502);
        const gh = await ghRes.json();

        const exp = nowS() + (gh.expires_in || 900);
        await env.DB.prepare(
          `INSERT INTO device_links (device_code, user_code, provider, status,
                                     created_at, expires_at)
           VALUES (?, ?, 'github', 'pending', ?, ?)`
        ).bind(gh.device_code, gh.user_code, nowS(), exp).run();

        return json({
          device_code: gh.device_code,
          user_code: gh.user_code,
          verification_uri: 'https://github.com/login/device',
          expires_in: gh.expires_in || 900,
          interval: gh.interval || 5,
        });
      }

      if (path === '/v1/auth/device/poll' && method === 'POST') {
        const rj = await readJson(request);
        if (rj.err) return err(rj.err);
        const { device_code } = rj.body || {};

        const dl = await env.DB.prepare(
          `SELECT * FROM device_links WHERE device_code = ?`
        ).bind(device_code).first();
        if (!dl) return err('not found', 404);
        if (dl.expires_at < nowS()) {
          await env.DB.prepare(`UPDATE device_links SET status = 'expired' WHERE device_code = ?`)
            .bind(device_code).run();
          return json({ status: 'expired' });
        }
        if (dl.status === 'approved' || dl.status === 'linked') return json({ status: dl.status });

        const body = new URLSearchParams({
          client_id: env.GITHUB_CLIENT_ID,
          device_code,
          grant_type: 'urn:ietf:params:oauth:grant-type:device_code',
        });
        if (env.GITHUB_CLIENT_SECRET) body.append('client_secret', env.GITHUB_CLIENT_SECRET);

        const ghRes = await fetch('https://github.com/login/oauth/access_token', {
          method: 'POST',
          headers: { 'Accept': 'application/json' },
          body,
        });
        const gh = await ghRes.json();

        if (gh.error === 'authorization_pending') return json({ status: 'pending' });
        if (gh.error === 'slow_down') return json({ status: 'pending', slow_down: true });
        if (gh.error || !gh.access_token) return json({ status: 'pending', error: gh.error || 'no_token' });

        const meRes = await fetch('https://api.github.com/user', {
          headers: {
            'Authorization': `Bearer ${gh.access_token}`,
            'User-Agent': 'StrangeOS/1.0',
            'Accept': 'application/vnd.github+json',
          },
        });
        if (!meRes.ok) return json({ status: 'pending', error: 'user_fetch' });
        const me = await meRes.json();

        let email = me.email;
        if (!email) {
          const emRes = await fetch('https://api.github.com/user/emails', {
            headers: {
              'Authorization': `Bearer ${gh.access_token}`,
              'User-Agent': 'StrangeOS/1.0',
              'Accept': 'application/vnd.github+json',
            },
          });
          if (emRes.ok) {
            const emails = await emRes.json();
            const prim = emails.find(e => e.primary);
            email = prim ? prim.email : null;
          }
        }

        await env.DB.prepare(
          `UPDATE device_links
              SET status = 'approved', provider_id = ?, provider_name = ?, provider_email = ?
            WHERE device_code = ?`
        ).bind(String(me.id), me.login, email || null, device_code).run();

        return json({ status: 'approved' });
      }

      if (path === '/v1/auth/link' && method === 'POST') {
        const rj = await readJson(request);
        if (rj.err) return err(rj.err);
        const body = rj.body || {};
        const a = await authenticateAny(env, request, url, body, ip);
        if (a.err) return err(a.err, a.status || 400);

        const { device_code } = body;
        const dl = await env.DB.prepare(
          `SELECT * FROM device_links WHERE device_code = ?`
        ).bind(device_code).first();
        if (!dl) return err('not found', 404);
        if (dl.status !== 'approved') return err('not approved yet', 400);

        try {
          await env.DB.prepare(
            `INSERT INTO user_providers (user_id, provider, provider_id, username, email, linked_at)
             VALUES (?, ?, ?, ?, ?, ?)`
          ).bind(a.user.id, dl.provider, dl.provider_id, dl.provider_name,
                 dl.provider_email, nowS()).run();
        } catch {
          return err('provider already linked', 409);
        }

        await env.DB.batch([
          env.DB.prepare(`UPDATE users SET verified = 1 WHERE id = ?`).bind(a.user.id),
          env.DB.prepare(`UPDATE device_links SET status = 'linked' WHERE device_code = ?`).bind(device_code),
        ]);

        return json({ status: 'linked', verified: true });
      }

      // ============================================================
      // ADMIN
      // ============================================================
      if (path === '/v1/admin/poll' && method === 'POST') {
        const rj = await readJson(request);
        if (rj.err) return err(rj.err);
        const body = rj.body || {};
        const a = await authenticateAny(env, request, url, body, ip);
        if (a.err) return err(a.err, a.status || 400);
        if (a.via === 'session' && !csrfOk(request)) return err('csrf', 403);
        if (a.user.tier < 2) return err('requires tier 2+', 403);

        const { question, options, notes_enabled, note_limit } = body;
        const eq = vStr(question, LIMITS.QUESTION, 'question'); if (eq) return err(eq);
        if (!Array.isArray(options) || options.length < 2 || options.length > LIMITS.OPTIONS_MAX)
          return err('options must be 2..6');
        const cleanOpts = [];
        for (let i = 0; i < options.length; i++) {
          const e = vStr(options[i], LIMITS.OPTION, `options[${i}]`);
          if (e) return err(e);
          cleanOpts.push(options[i].trim());
        }

        const ne = notes_enabled === undefined ? 1 : (notes_enabled ? 1 : 0);
        const nl = ne ? (note_limit === undefined ? 100 : note_limit) : 0;

        const ins = await env.DB.prepare(
          `INSERT INTO polls (author_id, kind, question, notes_enabled, note_limit,
                              comment_limit, status, created_at, expires_at)
           VALUES (?, 0, ?, ?, ?, 0, 'active', ?, NULL)`
        ).bind(a.user.id, question.trim(), ne, nl, nowS()).run();

        const pid = ins.meta.last_row_id;
        const stmts = cleanOpts.map((label, i) =>
          env.DB.prepare(
            `INSERT INTO options (poll_id, label, position, vote_count) VALUES (?, ?, ?, 0)`
          ).bind(pid, label, i)
        );
        await env.DB.batch(stmts);

        return json({ status: 'created', id: pid });
      }

      if (path === '/v1/admin/post' && method === 'POST') {
        const rj = await readJson(request);
        if (rj.err) return err(rj.err);
        const body = rj.body || {};
        const a = await authenticateAny(env, request, url, body, ip);
        if (a.err) return err(a.err, a.status || 400);
        if (a.via === 'session' && !csrfOk(request)) return err('csrf', 403);
        if (a.user.tier < 2) return err('requires tier 2+', 403);

        const { question, comment_limit } = body;
        const eq = vStr(question, LIMITS.QUESTION, 'question'); if (eq) return err(eq);
        const cl = comment_limit === undefined ? 500 : comment_limit;

        const ins = await env.DB.prepare(
          `INSERT INTO polls (author_id, kind, question, notes_enabled, note_limit,
                              comment_limit, status, created_at, expires_at)
           VALUES (?, 2, ?, 0, 0, ?, 'active', ?, NULL)`
        ).bind(a.user.id, question.trim(), cl, nowS()).run();

        return json({ status: 'created', id: ins.meta.last_row_id });
      }

      if (path === '/v1/admin/promote' && method === 'POST') {
        const rj = await readJson(request);
        if (rj.err) return err(rj.err);
        const body = rj.body || {};
        const a = await authenticateAny(env, request, url, body, ip);
        if (a.err) return err(a.err, a.status || 400);
        if (a.via === 'session' && !csrfOk(request)) return err('csrf', 403);
        if (a.user.tier < 2) return err('requires tier 2+', 403);

        const { target, tier } = body;
        const et = vInt(tier, 1, 3, 'tier'); if (et) return err(et);
        if (tier >= a.user.tier) return err('cannot promote to your tier or higher', 403);

        const t = await env.DB.prepare(
          `SELECT id FROM users WHERE display_name = ?`
        ).bind(target).first();
        if (!t) return err('user not found', 404);

        await env.DB.prepare(`UPDATE users SET tier = ? WHERE id = ?`).bind(tier, t.id).run();
        return json({ status: 'promoted', target, tier });
      }

      if (path === '/v1/admin/flag' && method === 'POST') {
        const rj = await readJson(request);
        if (rj.err) return err(rj.err);
        const body = rj.body || {};
        const a = await authenticateAny(env, request, url, body, ip);
        if (a.err) return err(a.err, a.status || 400);
        if (a.via === 'session' && !csrfOk(request)) return err('csrf', 403);
        if (a.user.tier < 2) return err('requires tier 2+', 403);

        const { target, flags } = body;
        const ef = vInt(flags, 0, 7, 'flags'); if (ef) return err(ef);

        const t = await env.DB.prepare(
          `SELECT id, tier FROM users WHERE display_name = ?`
        ).bind(target).first();
        if (!t) return err('user not found', 404);
        if (t.tier >= a.user.tier) return err('cannot modify equal or higher tier', 403);

        await env.DB.prepare(`UPDATE users SET flagged = ? WHERE id = ?`).bind(flags, t.id).run();
        return json({ status: 'flagged', target, flags });
      }
      // ============================================================
      // CALLS — tier 1+, chunked VP9 streaming
      // ============================================================

      const CALL = {
        CHUNK_MAX:     16 * 1024,     // 16 KB per chunk (b64-decoded)
        CHUNKS_PER_PUSH: 64,          // max chunks per push call
        PULL_LIMIT:    256,           // max chunks returned per pull
        PARTICIPANT_TIMEOUT: 15,      // seconds — considered gone after this
        CHUNK_TTL:     30,            // seconds — chunks older than this get purged
        MAX_PARTICIPANTS: 6,
        MAX_CALL_DURATION: 3600,      // 1 hour hard cap
      };

      // helper: require tier >= N
      async function requireTier(env, request, url, body, ip, minTier) {
        const a = await authenticateAny(env, request, url, body, ip);
        if (a.err) return a;
        if (a.user.tier < minTier) {
          return { err: `requires tier ${minTier}+`, status: 403 };
        }
        return a;
      }

      // helper: check call is active and user is a participant
      async function callMembership(env, callId, userId) {
        const call = await env.DB.prepare(
          `SELECT id, status, started_at, started_by FROM calls WHERE id = ?`
        ).bind(callId).first();
        if (!call) return { err: 'call not found', status: 404 };
        if (call.status !== 'active') return { err: 'call ended', status: 409 };

        const part = await env.DB.prepare(
          `SELECT 1 FROM call_participants WHERE call_id = ? AND user_id = ?`
        ).bind(callId, userId).first();
        if (!part) return { err: 'not a participant', status: 403 };

        return { call };
      }

      // --- START a call ---
      if (path === '/v1/calls/start' && method === 'POST') {
        const rj = await readJson(request);
        if (rj.err) return err(rj.err);
        const body = rj.body || {};
        const a = await requireTier(env, request, url, body, ip, 1);
        if (a.err) return err(a.err, a.status || 400);
        const user = a.user;
        if (a.via === 'session' && !csrfOk(request)) return err('csrf', 403);

        const { conv_id } = body;
        let convId = null;
        if (conv_id !== undefined && conv_id !== null) {
          const ec = vInt(conv_id, 1, Number.MAX_SAFE_INTEGER, 'conv_id');
          if (ec) return err(ec);
          // must be a member of that conversation
          const member = await env.DB.prepare(
            `SELECT 1 FROM conv_members WHERE conv_id = ? AND user_id = ?`
          ).bind(conv_id, user.id).first();
          if (!member) return err('not a member of that conversation', 403);
          convId = conv_id;
        }

        const now = nowS();
        const ins = await env.DB.prepare(
          `INSERT INTO calls (conv_id, started_by, started_at, status)
           VALUES (?, ?, ?, 'active')`
        ).bind(convId, user.id, now).run();
        const callId = ins.meta.last_row_id;

        await env.DB.prepare(
          `INSERT INTO call_participants (call_id, user_id, joined_at, last_seen, muted, video_on)
           VALUES (?, ?, ?, ?, 0, 1)`
        ).bind(callId, user.id, now, now).run();

        return json({
          status: 'ok',
          call_id: callId,
          started_at: now,
          ice: null, // no ICE — this isn't WebRTC
          codec: 'vp09.00.10.08',
          chunk_max: CALL.CHUNK_MAX,
        });
      }

      // --- JOIN a call ---
      const callJoinMatch = path.match(/^\/v1\/calls\/(\d+)\/join$/);
      if (callJoinMatch && method === 'POST') {
        const callId = Number(callJoinMatch[1]);
        const rj = await readJson(request);
        if (rj.err) return err(rj.err);
        const body = rj.body || {};
        const a = await requireTier(env, request, url, body, ip, 1);
        if (a.err) return err(a.err, a.status || 400);
        const user = a.user;
        if (a.via === 'session' && !csrfOk(request)) return err('csrf', 403);

        const call = await env.DB.prepare(
          `SELECT id, status FROM calls WHERE id = ?`
        ).bind(callId).first();
        if (!call) return err('call not found', 404);
        if (call.status !== 'active') return err('call ended', 409);

        const cnt = await env.DB.prepare(
          `SELECT COUNT(*) AS n FROM call_participants
            WHERE call_id = ? AND last_seen > ?`
        ).bind(callId, nowS() - CALL.PARTICIPANT_TIMEOUT).first();
        if (cnt.n >= CALL.MAX_PARTICIPANTS) return err('call full', 409);

        const now = nowS();
        await env.DB.prepare(
          `INSERT INTO call_participants (call_id, user_id, joined_at, last_seen, muted, video_on)
           VALUES (?, ?, ?, ?, 0, 1)
           ON CONFLICT(call_id, user_id) DO UPDATE SET last_seen = excluded.last_seen`
        ).bind(callId, user.id, now, now).run();

        return json({
          status: 'ok',
          call_id: callId,
          codec: 'vp09.00.10.08',
          chunk_max: CALL.CHUNK_MAX,
        });
      }

      // --- PUSH chunks (client -> server) ---
      const callPushMatch = path.match(/^\/v1\/calls\/(\d+)\/push$/);
      if (callPushMatch && method === 'POST') {
        const callId = Number(callPushMatch[1]);
        const rj = await readJson(request);
        if (rj.err) return err(rj.err);
        const body = rj.body || {};
        const a = await requireTier(env, request, url, body, ip, 1);
        if (a.err) return err(a.err, a.status || 400);
        const user = a.user;
        if (user.flagged & 2) return err('muted', 403);
        if (a.via === 'session' && !csrfOk(request)) return err('csrf', 403);

        const m = await callMembership(env, callId, user.id);
        if (m.err) return err(m.err, m.status || 400);
        if (m.call.started_at && nowS() - m.call.started_at > CALL.MAX_CALL_DURATION) {
          await env.DB.prepare(`UPDATE calls SET status='ended', ended_at=? WHERE id=?`)
            .bind(nowS(), callId).run();
          return err('call exceeded max duration', 409);
        }

        const { chunks } = body;
        if (!Array.isArray(chunks)) return err('chunks must be array');
        if (chunks.length === 0) return err('no chunks');
        if (chunks.length > CALL.CHUNKS_PER_PUSH) return err('too many chunks per push');

        const now = nowS();
        const stmts = [];
        const seenSeqs = new Set();

        for (let i = 0; i < chunks.length; i++) {
          const c = chunks[i];
          if (!c || typeof c !== 'object') return err(`chunks[${i}] invalid`);

          const es = vInt(c.seq, 0, Number.MAX_SAFE_INTEGER, `chunks[${i}].seq`);
          if (es) return err(es);
          if (seenSeqs.has(c.seq)) return err(`duplicate seq ${c.seq}`);
          seenSeqs.add(c.seq);

          if (c.kind !== 'v' && c.kind !== 'a' && c.kind !== 'k')
            return err(`chunks[${i}].kind must be v, a, or k`);

          if (typeof c.data !== 'string') return err(`chunks[${i}].data must be string`);
          if (c.data.length > Math.ceil(CALL.CHUNK_MAX * 4 / 3) + 16)
            return err(`chunks[${i}] too large`);

          let bin;
          try {
            const raw = atob(c.data);
            bin = new Uint8Array(raw.length);
            for (let j = 0; j < raw.length; j++) bin[j] = raw.charCodeAt(j);
          } catch { return err(`chunks[${i}] invalid base64`); }

          if (bin.length === 0) return err(`chunks[${i}] empty`);
          if (bin.length > CALL.CHUNK_MAX) return err(`chunks[${i}] exceeds chunk_max`);

          stmts.push(
            env.DB.prepare(
              `INSERT INTO call_chunks (call_id, from_id, seq, kind, data, created_at)
               VALUES (?, ?, ?, ?, ?, ?)`
            ).bind(callId, user.id, c.seq, c.kind, bin.buffer, now)
          );
        }

        stmts.push(
          env.DB.prepare(
            `UPDATE call_participants SET last_seen = ? WHERE call_id = ? AND user_id = ?`
          ).bind(now, callId, user.id)
        );

        await env.DB.batch(stmts);

        return json({ status: 'ok', count: chunks.length });
      }

      // --- PULL chunks (server -> client, everything except own) ---
      const callPullMatch = path.match(/^\/v1\/calls\/(\d+)\/pull$/);
      if (callPullMatch && method === 'GET') {
        const callId = Number(callPullMatch[1]);
        const a = await requireTier(env, request, url, null, ip, 1);
        if (a.err) return err(a.err, a.status || 400);
        const user = a.user;

        const m = await callMembership(env, callId, user.id);
        if (m.err) return err(m.err, m.status || 400);

        const since = Math.max(Number(url.searchParams.get('since')) || 0, 0);
        const now = nowS();

        const { results: chunks } = await env.DB.prepare(
          `SELECT id, from_id, seq, kind, data, created_at
             FROM call_chunks
            WHERE call_id = ? AND from_id != ? AND id > ?
            ORDER BY id ASC LIMIT ?`
        ).bind(callId, user.id, since, CALL.PULL_LIMIT).all();

        // base64-encode each chunk for JSON transport
        const out = [];
        let maxId = since;
        for (const c of chunks) {
          const buf = c.data instanceof ArrayBuffer
            ? new Uint8Array(c.data)
            : new Uint8Array(c.data);
          let bin = '';
          for (let i = 0; i < buf.length; i++) bin += String.fromCharCode(buf[i]);
          out.push({
            id: c.id,
            from_id: c.from_id,
            seq: c.seq,
            kind: c.kind,
            data: btoa(bin),
            created_at: c.created_at,
          });
          if (c.id > maxId) maxId = c.id;
        }

        // participants list
        const { results: parts } = await env.DB.prepare(
          `SELECT cp.user_id, u.display_name, cp.muted, cp.video_on, cp.last_seen
             FROM call_participants cp
             JOIN users u ON u.id = cp.user_id
            WHERE cp.call_id = ? AND cp.last_seen > ?`
        ).bind(callId, now - CALL.PARTICIPANT_TIMEOUT).all();

        await env.DB.prepare(
          `UPDATE call_participants SET last_seen = ? WHERE call_id = ? AND user_id = ?`
        ).bind(now, callId, user.id).run();

        // opportunistic cleanup: purge old chunks (cheap, one statement)
        await env.DB.prepare(
          `DELETE FROM call_chunks WHERE call_id = ? AND created_at < ?`
        ).bind(callId, now - CALL.CHUNK_TTL).run();

        return json({
          status: 'ok',
          chunks: out,
          max_id: maxId,
          participants: parts,
          server_ts: now,
        });
      }

      // --- LEAVE ---
      const callLeaveMatch = path.match(/^\/v1\/calls\/(\d+)\/leave$/);
      if (callLeaveMatch && method === 'POST') {
        const callId = Number(callLeaveMatch[1]);
        const rj = await readJson(request);
        if (rj.err) return err(rj.err);
        const a = await requireTier(env, request, url, rj.body, ip, 1);
        if (a.err) return err(a.err, a.status || 400);
        if (a.via === 'session' && !csrfOk(request)) return err('csrf', 403);

        await env.DB.prepare(
          `DELETE FROM call_participants WHERE call_id = ? AND user_id = ?`
        ).bind(callId, a.user.id).run();

        const remaining = await env.DB.prepare(
          `SELECT COUNT(*) AS n FROM call_participants
            WHERE call_id = ? AND last_seen > ?`
        ).bind(callId, nowS() - CALL.PARTICIPANT_TIMEOUT).first();

        if (remaining.n === 0) {
          await env.DB.prepare(
            `UPDATE calls SET status='ended', ended_at=? WHERE id=? AND status='active'`
          ).bind(nowS(), callId).run();
        }

        return json({ status: 'ok', ended: remaining.n === 0 });
      }

      // --- STATE (who's in, mute toggles) ---
      const callStateMatch = path.match(/^\/v1\/calls\/(\d+)\/state$/);
      if (callStateMatch && method === 'POST') {
        const callId = Number(callStateMatch[1]);
        const rj = await readJson(request);
        if (rj.err) return err(rj.err);
        const body = rj.body || {};
        const a = await requireTier(env, request, url, body, ip, 1);
        if (a.err) return err(a.err, a.status || 400);
        if (a.via === 'session' && !csrfOk(request)) return err('csrf', 403);

        const m = await callMembership(env, callId, a.user.id);
        if (m.err) return err(m.err, m.status || 400);

        const { muted, video_on } = body;
        const sets = [];
        const binds = [];
        if (muted !== undefined)     { sets.push('muted = ?');    binds.push(muted ? 1 : 0); }
        if (video_on !== undefined)  { sets.push('video_on = ?'); binds.push(video_on ? 1 : 0); }
        if (!sets.length) return err('nothing to update');

        binds.push(callId, a.user.id);
        await env.DB.prepare(
          `UPDATE call_participants SET ${sets.join(', ')} WHERE call_id = ? AND user_id = ?`
        ).bind(...binds).run();

        return json({ status: 'ok' });
      }
      return err('not found', 404);
    } catch (e) {
      return json({ error: 'internal', message: String(e) }, 500);
    }
  },
};
