const TOTAL_SEC = 2400;
let remainingSec = TOTAL_SEC;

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

async function loadBurns() {
  const el = document.getElementById('burns-list');
  try {
    const res = await fetch('/api/vault/burns');
    if (!res.ok) { window.location.replace('/'); return; }
    const rows = await res.json();
    document.getElementById('burns-count').textContent = rows.length;
    if (!rows.length) {
      el.innerHTML = '<div class="muted">No active unburned links.</div>';
      return;
    }
    el.innerHTML = rows.map(r => {
      const fullUrl = `${window.location.origin}${r.url}`;
      return `
        <div class="msg-item">
          <div class="msg-top">
            <span><strong class="gold">${esc(r.token.slice(0, 12))}...</strong> (${r.len} chars)</span>
            <span>Expires: ${fmtTs(r.expires_at)}</span>
          </div>
          <div style="display:flex;gap:0.5rem;flex-wrap:wrap;align-items:center;justify-content:space-between;">
            <code style="font-size:0.78rem;color:#f5b942;word-break:break-all;">${esc(fullUrl)}</code>
            <div style="display:flex;gap:0.4rem;">
              <button class="vbtn vbtn-gold vbtn-xs" data-bcopy="${esc(fullUrl)}" type="button">Copy</button>
              <button class="vbtn vbtn-danger vbtn-xs" data-bdel="${esc(r.token)}" type="button">Revoke</button>
            </div>
          </div>
        </div>
      `;
    }).join('');
    el.querySelectorAll('[data-bcopy]').forEach(b => b.addEventListener('click', () => {
      navigator.clipboard.writeText(b.getAttribute('data-bcopy'));
      b.textContent = 'Copied!';
      setTimeout(() => { b.textContent = 'Copy'; }, 1500);
    }));
    el.querySelectorAll('[data-bdel]').forEach(b => b.addEventListener('click', async () => {
      await fetch(`/api/vault/burn-delete?token=${encodeURIComponent(b.getAttribute('data-bdel'))}`, { method: 'POST' });
      loadBurns();
    }));
  } catch (_) {}
}

document.getElementById('btn-ghost-create').addEventListener('click', async () => {
  const inp = document.getElementById('ghost-body');
  const txt = inp.value.trim();
  const st = document.getElementById('ghost-status');
  if (!txt) return;
  st.textContent = 'Generating...';
  const res = await fetch('/api/vault/burn', {
    method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ body: txt })
  });
  const d = await res.json();
  if (res.ok && d.ok) {
    inp.value = '';
    st.textContent = 'Created!';
    const fullUrl = `${window.location.origin}${d.url}`;
    const box = document.getElementById('ghost-out');
    box.style.display = 'flex';
    box.innerHTML = `<span>1-Time Link: <a href="${esc(d.url)}" target="_blank" style="color:#f5b942">${esc(fullUrl)}</a></span><button class="vbtn vbtn-gold vbtn-xs" id="btn-copy-new-burn" type="button">Copy</button>`;
    document.getElementById('btn-copy-new-burn').addEventListener('click', () => navigator.clipboard.writeText(fullUrl));
    loadBurns();
  } else {
    st.textContent = 'Failed';
  }
});

document.getElementById('btn-burns-refresh').addEventListener('click', loadBurns);
syncStatus();
loadBurns();
setInterval(() => { if (remainingSec > 0) { remainingSec--; renderTimer(); if (remainingSec <= 0) destroySession(); } }, 1000);
setInterval(syncStatus, 5000);
