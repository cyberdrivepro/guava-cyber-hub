const TOTAL_SEC = 2400;
let remainingSec = TOTAL_SEC;
let currentVideo = null;

(function playPortalArrival() {
  try {
    if (sessionStorage.getItem('portal_entry') !== '1') return;
    sessionStorage.removeItem('portal_entry');
    const ov = document.createElement('div');
    ov.style.cssText = 'position:fixed;inset:0;z-index:999999;pointer-events:none;background:radial-gradient(circle at center,rgba(255,210,120,0.95),rgba(255,115,20,0.85) 35%,rgba(5,5,7,0.95) 75%);opacity:1;transition:opacity 0.65s ease-out,transform 0.65s ease-out;transform:scale(1);';
    document.body.appendChild(ov);
    requestAnimationFrame(() => {
      ov.style.opacity = '0';
      ov.style.transform = 'scale(1.35)';
    });
    setTimeout(() => ov.remove(), 700);
  } catch (_) {}
})();
let cachedVideos = [];
let cachedFiles = [];
let cachedMessages = [];
let cachedInbox = [];
let autoNext = true;

function fmtTimer(sec) {
  const s = Math.max(0, Math.floor(sec));
  const m = Math.floor(s / 60);
  const r = s % 60;
  return `${String(m).padStart(2, '0')}:${String(r).padStart(2, '0')}`;
}

function fmtSize(bytes) {
  if (bytes < 1024 * 1024) return `${(bytes / 1024).toFixed(1)} KB`;
  if (bytes < 1024 * 1024 * 1024) return `${(bytes / (1024 * 1024)).toFixed(2)} MB`;
  return `${(bytes / (1024 * 1024 * 1024)).toFixed(2)} GB`;
}

function fmtTs(epochSec) {
  return new Date(epochSec * 1000).toLocaleString();
}

function esc(str) {
  return String(str).replace(/[&<>"']/g, c => ({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
}

function renderTimer() {
  document.getElementById('timer-display').textContent = fmtTimer(remainingSec);
  document.getElementById('timer-fill').style.width = `${Math.max(0, Math.min(100, (remainingSec / TOTAL_SEC) * 100)).toFixed(1)}%`;
  document.getElementById('timer-box').classList.toggle('warn', remainingSec <= 300);
}

async function syncVaultStatus() {
  try {
    const res = await fetch('/api/vault/status');
    if (!res.ok) { window.location.replace('/'); return; }
    const d = await res.json();
    if (!d.active) { window.location.replace('/'); return; }
    remainingSec = d.remaining_sec;
    renderTimer();
  } catch (_) {}
}

async function destroyVaultSession() {
  try { await fetch('/api/vault/lock', { method: 'POST' }); } catch (_) {}
  window.location.replace('/');
}

window.exitVault = destroyVaultSession;
document.getElementById('btn-vault-exit').addEventListener('click', destroyVaultSession);
const extBtn = document.getElementById('btn-vault-extend');
if (extBtn) {
  extBtn.addEventListener('click', async () => {
    const res = await fetch('/api/vault/extend', { method: 'POST' });
    if (res.ok) {
      remainingSec = TOTAL_SEC;
      renderTimer();
      extBtn.textContent = 'Reset!';
      setTimeout(() => { extBtn.textContent = '+40m'; }, 1400);
    }
  });
}

// --- Pro Video Player ---
const videoEl = document.getElementById('vault-video');

document.querySelectorAll('.speed-btn').forEach(btn => {
  btn.addEventListener('click', () => {
    const spd = parseFloat(btn.getAttribute('data-speed')) || 1;
    videoEl.playbackRate = spd;
    document.querySelectorAll('.speed-btn').forEach(b => {
      b.classList.remove('vbtn-gold', 'active');
      b.classList.add('vbtn-ghost');
    });
    btn.classList.remove('vbtn-ghost');
    btn.classList.add('vbtn-gold', 'active');
  });
});

document.addEventListener('keydown', e => {
  const tag = (document.activeElement && document.activeElement.tagName) || '';
  if (tag === 'TEXTAREA' || tag === 'INPUT' || !currentVideo) return;
  if (e.code === 'Space') { e.preventDefault(); videoEl.paused ? videoEl.play() : videoEl.pause(); }
  else if (e.code === 'ArrowRight') { videoEl.currentTime += 10; }
  else if (e.code === 'ArrowLeft') { videoEl.currentTime = Math.max(0, videoEl.currentTime - 10); }
  else if (e.key === 'f' || e.key === 'F') { if (videoEl.requestFullscreen) videoEl.requestFullscreen(); }
});

const autoNextBtn = document.getElementById('btn-autonext');
if (autoNextBtn) {
  autoNextBtn.addEventListener('click', () => {
    autoNext = !autoNext;
    autoNextBtn.textContent = `Auto-Next: ${autoNext ? 'ON' : 'OFF'}`;
    autoNextBtn.classList.toggle('vbtn-gold', autoNext);
    autoNextBtn.classList.toggle('vbtn-ghost', !autoNext);
  });
}

const pipBtn = document.getElementById('btn-pip');
if (pipBtn) {
  pipBtn.addEventListener('click', async () => {
    try {
      if (document.pictureInPictureElement) await document.exitPictureInPicture();
      else if (videoEl.requestPictureInPicture && currentVideo) await videoEl.requestPictureInPicture();
    } catch (_) {}
  });
}

videoEl.addEventListener('ended', () => {
  if (!autoNext || !cachedVideos.length || !currentVideo) return;
  const idx = cachedVideos.findIndex(v => v.name === currentVideo);
  if (idx >= 0 && idx + 1 < cachedVideos.length) {
    playVideo(cachedVideos[idx + 1].name);
  }
});

videoEl.addEventListener('error', () => {
  if (!currentVideo) return;
  document.getElementById('now-playing').textContent = `Playback error: ${currentVideo} (missing or unsupported codec)`;
});

function playVideo(name) {
  currentVideo = name;
  const empty = document.getElementById('player-empty');
  const dl = document.getElementById('btn-dl-current');
  document.getElementById('now-playing').textContent = name;
  const url = `/api/vault/video/${encodeURIComponent(name)}`;
  videoEl.src = url;
  videoEl.classList.add('active');
  empty.style.display = 'none';
  dl.href = url;
  dl.setAttribute('download', name);
  dl.style.display = 'inline-flex';
  videoEl.play().catch(() => {});
  loadVideos();
}

async function deleteVideo(name) {
  if (!confirm(`Delete video "${name}"?`)) return;
  await fetch(`/api/vault/video-delete?name=${encodeURIComponent(name)}`, { method: 'POST' });
  if (currentVideo === name) {
    currentVideo = null;
    videoEl.pause();
    videoEl.removeAttribute('src');
    videoEl.load();
    videoEl.classList.remove('active');
    document.getElementById('player-empty').style.display = 'block';
    document.getElementById('now-playing').textContent = 'Select a video';
    document.getElementById('btn-dl-current').style.display = 'none';
  }
  loadVideos();
}

function renderVideos() {
  const listEl = document.getElementById('video-list');
  const q = ((document.getElementById('video-filter') || {}).value || '').trim().toLowerCase();
  const vids = q ? cachedVideos.filter(v => (v.name || '').toLowerCase().includes(q)) : cachedVideos;
  document.getElementById('video-count').textContent = cachedVideos.length;
  if (!vids.length) {
    listEl.innerHTML = `<div class="muted">${cachedVideos.length ? 'No matching videos.' : 'No videos uploaded yet.'}</div>`;
    return;
  }
  listEl.innerHTML = vids.map(v => `
    <div class="video-row ${currentVideo === v.name ? 'playing' : ''}">
      <div class="video-info">
        <span class="video-name">${esc(v.name)}</span>
        <span class="video-size">${fmtSize(v.size_bytes)}</span>
      </div>
      <div class="video-btns">
        <button class="vbtn vbtn-gold vbtn-sm" data-play="${esc(v.name)}" type="button">Play</button>
        <button class="vbtn vbtn-danger vbtn-sm" data-vdel="${esc(v.name)}" type="button">Del</button>
      </div>
    </div>
  `).join('');
  listEl.querySelectorAll('[data-play]').forEach(b => b.addEventListener('click', () => playVideo(b.getAttribute('data-play'))));
  listEl.querySelectorAll('[data-vdel]').forEach(b => b.addEventListener('click', () => deleteVideo(b.getAttribute('data-vdel'))));
}

async function loadVideos() {
  try {
    const res = await fetch('/api/vault/videos');
    if (!res.ok) { window.location.replace('/'); return; }
    const vids = await res.json();
    cachedVideos = Array.isArray(vids) ? vids : [];
    renderVideos();
  } catch (_) {}
}
const videoFilterEl = document.getElementById('video-filter');
if (videoFilterEl) videoFilterEl.addEventListener('input', renderVideos);
document.getElementById('btn-refresh-videos').addEventListener('click', loadVideos);

// --- Private Files Vault ---
function renderFiles() {
  const listEl = document.getElementById('file-list');
  const q = ((document.getElementById('file-filter') || {}).value || '').trim().toLowerCase();
  const files = q ? cachedFiles.filter(f => (f.name || '').toLowerCase().includes(q)) : cachedFiles;
  document.getElementById('file-count').textContent = cachedFiles.length;
  if (!files.length) {
    listEl.innerHTML = `<div class="muted">${cachedFiles.length ? 'No matching files.' : 'No files uploaded yet.'}</div>`;
    return;
  }
  const textExts = ['.txt', '.md', '.json', '.csv', '.py', '.sh', '.cpp', '.h', '.js', '.html', '.css'];
  listEl.innerHTML = files.map(f => {
    const lower = f.name.toLowerCase();
    const isText = textExts.some(e => lower.endsWith(e));
    const isPdf = lower.endsWith('.pdf');
    const canView = f.is_image || isText || isPdf;
    const kind = f.is_image ? 'img' : (isPdf ? 'pdf' : 'txt');
    return `
    <div class="video-row">
      <div class="video-info">
        <span class="video-name">${esc(f.name)}</span>
        <span class="video-size">${fmtSize(f.size_bytes)}</span>
      </div>
      <div class="video-btns">
        ${canView ? `<button class="vbtn vbtn-ghost vbtn-sm" data-view="${esc(f.name)}" data-vkind="${kind}" type="button">View</button>` : ''}
        <a class="vbtn vbtn-gold vbtn-sm" href="/api/vault/file/${encodeURIComponent(f.name)}" download="${esc(f.name)}">Get</a>
        <button class="vbtn vbtn-danger vbtn-sm" data-fdel="${esc(f.name)}" type="button">Del</button>
      </div>
    </div>
  `;
  }).join('');
  listEl.querySelectorAll('[data-view]').forEach(b => b.addEventListener('click', async () => {
    const name = b.getAttribute('data-view');
    const kind = b.getAttribute('data-vkind');
    const url = `/api/vault/file/${encodeURIComponent(name)}`;
    const imgEl = document.getElementById('img-preview');
    const txtEl = document.getElementById('text-preview');
    const pdfEl = document.getElementById('pdf-preview');
    imgEl.style.display = 'none'; txtEl.style.display = 'none'; pdfEl.style.display = 'none';
    document.getElementById('img-preview-name').textContent = name;
    document.getElementById('img-preview-box').style.display = 'block';
    if (kind === 'img') {
      imgEl.src = url;
      imgEl.style.display = 'block';
    } else if (kind === 'pdf') {
      pdfEl.src = url;
      pdfEl.style.display = 'block';
    } else {
      txtEl.textContent = 'Loading preview...';
      txtEl.style.display = 'block';
      try {
        const r = await fetch(url);
        const t = await r.text();
        txtEl.textContent = t.length > 150000 ? (t.slice(0, 150000) + '\n... [truncated]') : t;
      } catch (_) { txtEl.textContent = 'Failed to load preview.'; }
    }
  }));
  listEl.querySelectorAll('[data-fdel]').forEach(b => b.addEventListener('click', async () => {
    const name = b.getAttribute('data-fdel');
    if (!confirm(`Delete file "${name}"?`)) return;
    await fetch(`/api/vault/file-delete?name=${encodeURIComponent(name)}`, { method: 'POST' });
    loadFiles();
  }));
}

async function loadFiles() {
  try {
    const res = await fetch('/api/vault/files');
    if (!res.ok) return;
    const files = await res.json();
    cachedFiles = Array.isArray(files) ? files : [];
    renderFiles();
  } catch (_) {}
}
const fileFilterEl = document.getElementById('file-filter');
if (fileFilterEl) fileFilterEl.addEventListener('input', renderFiles);
document.getElementById('btn-refresh-files').addEventListener('click', loadFiles);
document.getElementById('btn-close-preview').addEventListener('click', () => {
  document.getElementById('img-preview-box').style.display = 'none';
  document.getElementById('img-preview').removeAttribute('src');
  document.getElementById('text-preview').textContent = '';
  document.getElementById('pdf-preview').src = 'about:blank';
});

// --- Timestamped Messages & 1-Time Burn Notes ---
function renderMessages() {
  const el = document.getElementById('messages-list');
  const q = ((document.getElementById('msg-filter') || {}).value || '').trim().toLowerCase();
  const rows = q ? cachedMessages.filter(r => (r.body || '').toLowerCase().includes(q)) : cachedMessages;
  if (!rows.length) {
    el.innerHTML = `<div class="muted">${cachedMessages.length ? 'No matching notes.' : 'No private notes yet.'}</div>`;
    return;
  }
  el.innerHTML = rows.map(r => `
    <div class="msg-item">
      <div class="msg-top">
        <span>#${r.id} &bull; ${fmtTs(r.created_at)}</span>
        <div style="display:flex;gap:0.35rem;">
          <button class="vbtn vbtn-ghost vbtn-xs" data-mcopy="${r.id}" type="button">Copy</button>
          <button class="vbtn vbtn-danger vbtn-xs" data-mdel="${r.id}" type="button">Del</button>
        </div>
      </div>
      <div class="msg-body">${esc(r.body)}</div>
    </div>
  `).join('');
  el.querySelectorAll('[data-mcopy]').forEach(b => b.addEventListener('click', () => {
    const row = cachedMessages.find(x => String(x.id) === b.getAttribute('data-mcopy'));
    if (row) { navigator.clipboard.writeText(row.body || ''); b.textContent = 'Copied!'; setTimeout(() => { b.textContent = 'Copy'; }, 1200); }
  }));
  el.querySelectorAll('[data-mdel]').forEach(b => b.addEventListener('click', async () => {
    await fetch(`/api/vault/message-delete?id=${b.getAttribute('data-mdel')}`, { method: 'POST' });
    loadMessages();
  }));
}

async function loadMessages() {
  try {
    const res = await fetch('/api/vault/messages');
    if (!res.ok) return;
    const rows = await res.json();
    cachedMessages = Array.isArray(rows) ? rows : [];
    renderMessages();
  } catch (_) {}
}
const msgFilterEl = document.getElementById('msg-filter');
if (msgFilterEl) msgFilterEl.addEventListener('input', renderMessages);

const msgInputEl = document.getElementById('msg-input');
if (msgInputEl) {
  try { const draft = localStorage.getItem('bv_msg_draft'); if (draft) msgInputEl.value = draft; } catch (_) {}
  msgInputEl.addEventListener('input', () => { try { localStorage.setItem('bv_msg_draft', msgInputEl.value); } catch (_) {} });
}

document.getElementById('btn-post-msg').addEventListener('click', async () => {
  const inp = document.getElementById('msg-input');
  const txt = inp.value.trim();
  if (!txt) return;
  const st = document.getElementById('msg-status');
  st.textContent = 'Saving...';
  const res = await fetch('/api/vault/messages', {
    method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ body: txt })
  });
  if (res.ok) { inp.value = ''; try { localStorage.removeItem('bv_msg_draft'); } catch (_) {} st.textContent = 'Saved'; loadMessages(); }
  else st.textContent = 'Error';
});

document.getElementById('btn-make-burn').addEventListener('click', async () => {
  const inp = document.getElementById('msg-input');
  const txt = inp.value.trim();
  if (!txt) return;
  const res = await fetch('/api/vault/burn', {
    method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ body: txt })
  });
  const d = await res.json();
  if (res.ok && d.ok) {
    inp.value = '';
    try { localStorage.removeItem('bv_msg_draft'); } catch (_) {}
    const fullUrl = `${window.location.origin}${d.url}`;
    const box = document.getElementById('burn-out');
    box.style.display = 'flex';
    box.innerHTML = `<span>1-Time Burn Link: <a href="${esc(d.url)}" target="_blank" style="color:#f5b942">${esc(fullUrl)}</a></span><button class="vbtn vbtn-gold vbtn-xs" id="btn-copy-burn" type="button">Copy</button>`;
    document.getElementById('btn-copy-burn').addEventListener('click', () => navigator.clipboard.writeText(fullUrl));
  }
});

// --- Public Dispatch Inbox ---
function renderInbox() {
  const el = document.getElementById('inbox-list');
  const q = ((document.getElementById('inbox-filter') || {}).value || '').trim().toLowerCase();
  const rows = q ? cachedInbox.filter(r =>
    (r.sender || '').toLowerCase().includes(q) ||
    (r.contact || '').toLowerCase().includes(q) ||
    (r.message || '').toLowerCase().includes(q)
  ) : cachedInbox;
  if (!rows.length) {
    el.innerHTML = `<div class="muted">${cachedInbox.length ? 'No matching messages.' : 'No visitor messages yet.'}</div>`;
    return;
  }
  el.innerHTML = rows.map(r => `
    <div class="msg-item">
      <div class="msg-top">
        <span><strong class="gold">${esc(r.sender)}</strong> (${esc(r.contact || 'no reply')}) &bull; ${fmtTs(r.created_at)}</span>
        <div style="display:flex;gap:0.35rem;">
          <button class="vbtn vbtn-ghost vbtn-xs" data-icopy="${r.id}" type="button">Copy</button>
          <button class="vbtn vbtn-danger vbtn-xs" data-idel="${r.id}" type="button">Del</button>
        </div>
      </div>
      <div class="msg-body">${esc(r.message)}</div>
    </div>
  `).join('');
  el.querySelectorAll('[data-icopy]').forEach(b => b.addEventListener('click', () => {
    const row = cachedInbox.find(x => String(x.id) === b.getAttribute('data-icopy'));
    if (row) { navigator.clipboard.writeText(`${row.sender} (${row.contact || ''}): ${row.message}`); b.textContent = 'Copied!'; setTimeout(() => { b.textContent = 'Copy'; }, 1200); }
  }));
  el.querySelectorAll('[data-idel]').forEach(b => b.addEventListener('click', async () => {
    await fetch(`/api/vault/inbox-delete?id=${b.getAttribute('data-idel')}`, { method: 'POST' });
    loadInbox();
  }));
}

async function loadInbox() {
  try {
    const res = await fetch('/api/vault/inbox');
    if (!res.ok) return;
    const rows = await res.json();
    cachedInbox = Array.isArray(rows) ? rows : [];
    document.getElementById('inbox-count').textContent = cachedInbox.length;
    renderInbox();
  } catch (_) {}
}
const inboxFilterEl = document.getElementById('inbox-filter');
if (inboxFilterEl) inboxFilterEl.addEventListener('input', renderInbox);
document.getElementById('btn-refresh-inbox').addEventListener('click', loadInbox);

const params = new URLSearchParams(window.location.search);
syncVaultStatus();
loadMessages();
loadInbox();
loadFiles();
loadVideos().then(() => {
  const auto = params.get('play');
  if (auto) playVideo(auto);
});

setInterval(() => {
  if (remainingSec > 0) {
    remainingSec--;
    renderTimer();
    if (remainingSec <= 0) destroyVaultSession();
  }
}, 1000);
setInterval(syncVaultStatus, 5000);
