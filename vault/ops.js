const TOTAL_SEC = 2400;
let remainingSec = TOTAL_SEC;
let cachedThreats = [];

function fmtTimer(sec) {
  const s = Math.max(0, Math.floor(sec));
  return `${String(Math.floor(s / 60)).padStart(2, '0')}:${String(s % 60).padStart(2, '0')}`;
}
function fmtTs(epochSec) { return new Date(epochSec * 1000).toLocaleString(); }
function esc(str) {
  return String(str).replace(/[&<>"']/g, c => ({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
}

function renderTimer() {
  document.getElementById('timer-display').textContent = fmtTimer(remainingSec);
  document.getElementById('timer-fill').style.width = `${Math.max(0, Math.min(100, (remainingSec / TOTAL_SEC) * 100)).toFixed(1)}%`;
  document.getElementById('timer-box').classList.toggle('warn', remainingSec <= 300);
}

async function syncStatus() {
  try {
    const res = await fetch('/api/vault/status');
    if (!res.ok) { window.location.replace('/'); return; }
    const d = await res.json();
    if (!d.active) { window.location.replace('/'); return; }
    remainingSec = d.remaining_sec;
    renderTimer();
  } catch (_) {}
}

async function destroySession() {
  try { await fetch('/api/vault/lock', { method: 'POST' }); } catch (_) {}
  window.location.replace('/');
}
document.getElementById('btn-vault-exit').addEventListener('click', destroySession);

function renderThreats() {
  const el = document.getElementById('ops-threat-list');
  const q = (document.getElementById('ops-filter').value || '').trim().toLowerCase();
  const rows = q ? cachedThreats.filter(t =>
    (t.ip || '').toLowerCase().includes(q) ||
    (t.path || '').toLowerCase().includes(q) ||
    (t.rule || '').toLowerCase().includes(q) ||
    String(t.code).includes(q)
  ) : cachedThreats;
  document.getElementById('ops-threat-count').textContent = cachedThreats.length;
  if (!rows.length) {
    el.innerHTML = `<div class="muted">${cachedThreats.length ? 'No matching audit rows.' : 'Perimeter clean — zero logged blocks.'}</div>`;
    return;
  }
  el.innerHTML = rows.map(t => `
    <div class="msg-item" style="border-left:3px solid ${t.code === 404 || t.code === 408 ? '#f5b942' : '#ff3b5c'}">
      <div class="msg-top">
        <span><strong>${esc(t.ip)}</strong> &bull; ${esc(t.rule)} (${t.code})</span>
        <span>${fmtTs(t.ts)}</span>
      </div>
      <div class="msg-body">${esc(t.method)} ${esc(t.path)}</div>
    </div>
  `).join('');
}

async function loadThreats() {
  try {
    const res = await fetch('/api/vault/threats');
    if (!res.ok) { window.location.replace('/'); return; }
    cachedThreats = await res.json();
    renderThreats();
  } catch (_) {}
}

function fmtBytes(b) {
  if (b < 1024 * 1024) return `${(b / 1024).toFixed(1)} KB`;
  if (b < 1024 * 1024 * 1024) return `${(b / (1024 * 1024)).toFixed(2)} MB`;
  return `${(b / (1024 * 1024 * 1024)).toFixed(2)} GB`;
}

async function loadNodeStats() {
  const el = document.getElementById('ops-node-stats');
  try {
    const [tRes, sRes] = await Promise.all([fetch('/api/telemetry'), fetch('/api/vault/storage')]);
    const d = await tRes.json();
    const s = sRes.ok ? await sRes.json() : {};
    const tcp = d.tcp || {};
    el.innerHTML = `
      <div class="msg-item">
        <div class="msg-top"><span>HOST: <strong class="gold">${esc(d.host)}</strong></span><span>${esc(d.health)}</span></div>
        <div class="msg-body">CPU: ${d.cpu_pct.toFixed(1)}% (${d.ctxt_per_sec} ctxt/s)
RAM: ${d.used_ram_mb} / ${d.total_ram_mb} MB (${d.ram_pct.toFixed(1)}%)
Disk: ${d.disk_used_gb.toFixed(2)} / ${d.disk_total_gb.toFixed(2)} GB (Free: ${d.disk_free_gb.toFixed(2)} GB)
TCP: ${tcp.estab || 0} estab · ${tcp.seg_per_sec || 0} seg/s · VNC: ${d.vnc_viewers}
Ports: ${(d.ports || []).join(', ')}</div>
      </div>
      <div class="msg-item">
        <div class="msg-top"><span>VAULT STORAGE &amp; SQLITE</span><span>${s.disk_free_gb || '--'} GB free</span></div>
        <div class="msg-body">Videos : ${s.videos_count || 0} (${fmtBytes(s.videos_bytes || 0)})
Files  : ${s.files_count || 0} (${fmtBytes(s.files_bytes || 0)})
DB Rows: ${s.messages_count || 0} notes · ${s.inbox_count || 0} inbox · ${s.burns_count || 0} active burns · ${s.threats_count || 0} threats</div>
      </div>
    `;
  } catch (_) {}
}

document.getElementById('ops-filter').addEventListener('input', renderThreats);
document.getElementById('btn-ops-refresh').addEventListener('click', () => { loadThreats(); loadNodeStats(); });
document.getElementById('btn-ops-clear').addEventListener('click', async () => {
  if (!confirm('Clear entire persistent threat_log table?')) return;
  await fetch('/api/vault/threats-clear', { method: 'POST' });
  loadThreats();
});

// Real AES-256-GCM Encrypt & Decrypt (compatible gAAAA + Base64)
async function deriveAesKey(pass, salt, usage) {
  const enc = new TextEncoder();
  const mat = await crypto.subtle.importKey('raw', enc.encode(pass || 'default'), 'PBKDF2', false, ['deriveKey']);
  return crypto.subtle.deriveKey({ name: 'PBKDF2', salt, iterations: 100000, hash: 'SHA-256' }, mat, { name: 'AES-GCM', length: 256 }, false, [usage]);
}

document.getElementById('btn-ops-enc').addEventListener('click', async () => {
  const pass = document.getElementById('ops-key').value;
  const text = document.getElementById('ops-plain').value;
  const out = document.getElementById('ops-crypto-out');
  if (!pass || !text) { out.textContent = 'Enter both key and text.'; return; }
  try {
    const salt = crypto.getRandomValues(new Uint8Array(16));
    const iv = crypto.getRandomValues(new Uint8Array(12));
    const key = await deriveAesKey(pass, salt, 'encrypt');
    const cbuf = await crypto.subtle.encrypt({ name: 'AES-GCM', iv }, key, new TextEncoder().encode(text));
    const combined = new Uint8Array(28 + cbuf.byteLength);
    combined.set(salt, 0); combined.set(iv, 16); combined.set(new Uint8Array(cbuf), 28);
    let bin = ''; for (let i = 0; i < combined.length; i++) bin += String.fromCharCode(combined[i]);
    out.textContent = 'gAAAA' + btoa(bin);
  } catch (e) { out.textContent = 'Encrypt failed.'; }
});

document.getElementById('btn-ops-dec').addEventListener('click', async () => {
  const pass = document.getElementById('ops-key').value;
  let token = (document.getElementById('ops-plain').value || '').trim();
  const out = document.getElementById('ops-crypto-out');
  if (!pass || !token) { out.textContent = 'Enter key and gAAAA ciphertext.'; return; }
  try {
    if (token.startsWith('gAAAA')) token = token.slice(5);
    const raw = atob(token);
    const bytes = new Uint8Array(raw.length);
    for (let i = 0; i < raw.length; i++) bytes[i] = raw.charCodeAt(i);
    if (bytes.length < 29) { out.textContent = 'Invalid ciphertext.'; return; }
    const salt = bytes.slice(0, 16), iv = bytes.slice(16, 28), data = bytes.slice(28);
    const key = await deriveAesKey(pass, salt, 'decrypt');
    const pbuf = await crypto.subtle.decrypt({ name: 'AES-GCM', iv }, key, data);
    out.textContent = new TextDecoder().decode(pbuf);
  } catch (_) { out.textContent = 'Decryption failed (wrong passphrase or corrupted payload).'; }
});

document.getElementById('btn-ops-copy').addEventListener('click', () => {
  navigator.clipboard.writeText(document.getElementById('ops-crypto-out').textContent || '');
});

syncStatus();
loadThreats();
loadNodeStats();
setInterval(() => { if (remainingSec > 0) { remainingSec--; renderTimer(); if (remainingSec <= 0) destroySession(); } }, 1000);
setInterval(syncStatus, 5000);
setInterval(loadNodeStats, 4000);
