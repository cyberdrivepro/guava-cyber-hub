const TOTAL_SEC = 2400;
let remainingSec = TOTAL_SEC;

function fmtTimer(sec) {
  const s = Math.max(0, Math.floor(sec));
  const m = Math.floor(s / 60);
  const r = s % 60;
  return `${String(m).padStart(2, '0')}:${String(r).padStart(2, '0')}`;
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

document.getElementById('btn-vault-exit').addEventListener('click', destroyVaultSession);

const dropzone = document.getElementById('dropzone');
const fileInput = document.getElementById('file-input');

dropzone.addEventListener('click', () => fileInput.click());
dropzone.addEventListener('dragover', e => { e.preventDefault(); dropzone.classList.add('dragover'); });
dropzone.addEventListener('dragleave', () => dropzone.classList.remove('dragover'));
dropzone.addEventListener('drop', e => {
  e.preventDefault();
  dropzone.classList.remove('dragover');
  if (e.dataTransfer.files.length) uploadQueue(Array.from(e.dataTransfer.files));
});
fileInput.addEventListener('change', () => {
  if (fileInput.files.length) uploadQueue(Array.from(fileInput.files));
});

function uploadSingle(file, idx, total) {
  return new Promise(resolve => {
    const msg = document.getElementById('upload-msg');
    const pbox = document.getElementById('progress-box');
    const pfill = document.getElementById('progress-fill');
    const ppct = document.getElementById('upload-pct');
    const pbytes = document.getElementById('upload-bytes');

    document.getElementById('upload-filename').textContent = `[${idx + 1}/${total}] ${file.name}`;
    pbox.classList.add('show');
    pfill.style.width = '0%';
    ppct.textContent = '0%';

    const xhr = new XMLHttpRequest();
    const startMs = performance.now();
    xhr.open('POST', `/api/vault/upload?name=${encodeURIComponent(file.name)}`);
    xhr.setRequestHeader('Content-Type', 'application/octet-stream');

    xhr.upload.onprogress = e => {
      if (!e.lengthComputable) return;
      const pct = (e.loaded / e.total) * 100;
      const elapsedSec = Math.max(0.1, (performance.now() - startMs) / 1000);
      const speedMbps = (e.loaded / (1024 * 1024)) / elapsedSec;
      const etaSec = speedMbps > 0 ? Math.round(((e.total - e.loaded) / (1024 * 1024)) / speedMbps) : 0;
      pfill.style.width = `${pct.toFixed(1)}%`;
      ppct.textContent = `${pct.toFixed(1)}%`;
      pbytes.textContent = `${(e.loaded / (1024 * 1024)).toFixed(2)} / ${(e.total / (1024 * 1024)).toFixed(2)} MB · ${speedMbps.toFixed(2)} MB/s · ETA ${etaSec}s`;
    };

    xhr.onload = () => {
      if (xhr.status === 404) { window.location.replace('/'); return; }
      const row = document.createElement('div');
      try {
        const res = JSON.parse(xhr.responseText);
        if (xhr.status === 200 && res.ok) {
          row.style.color = '#00e68a';
          const action = res.kind === 'video'
            ? `<a href="/vault/?play=${encodeURIComponent(res.name)}" style="color:#f5b942;margin-left:8px;">Play &rarr;</a>`
            : `<a href="/vault/" style="color:#f5b942;margin-left:8px;">View in Vault &rarr;</a>`;
          row.innerHTML = `[OK] ${res.name} (${res.kind}) ${action}`;
        } else {
          row.style.color = '#ff3b5c';
          row.textContent = `[FAIL] ${file.name}: ${res.error || xhr.status}`;
        }
      } catch (_) {
        row.style.color = '#ff3b5c';
        row.textContent = `[FAIL] ${file.name} (${xhr.status})`;
      }
      msg.prepend(row);
      resolve();
    };

    xhr.onerror = () => {
      const row = document.createElement('div');
      row.style.color = '#ff3b5c';
      row.textContent = `[ERR] Network error uploading ${file.name}`;
      msg.prepend(row);
      resolve();
    };

    xhr.send(file);
  });
}

async function uploadQueue(files) {
  for (let i = 0; i < files.length; i++) {
    await uploadSingle(files[i], i, files.length);
  }
}

syncVaultStatus();
setInterval(() => {
  if (remainingSec > 0) {
    remainingSec--;
    renderTimer();
    if (remainingSec <= 0) destroyVaultSession();
  }
}, 1000);
setInterval(syncVaultStatus, 5000);
