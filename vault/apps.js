(() => {
  'use strict';

  let remainingSec = 2400;
  let totalSec = 2400;
  let appsCache = [];
  let activeSlug = 'metro';

  const esc = (s) =>
    String(s ?? '').replace(/[&<>"']/g, (c) => ({
      '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;'
    }[c]));

  function fmtTimer(sec) {
    const s = Math.max(0, Math.floor(sec));
    return `${String(Math.floor(s / 60)).padStart(2, '0')}:${String(s % 60).padStart(2, '0')}`;
  }

  function fmtBytes(b) {
    if (!b || b < 1024) return `${b || 0} B`;
    if (b < 1024 * 1024) return `${(b / 1024).toFixed(1)} KB`;
    if (b < 1024 * 1024 * 1024) return `${(b / (1024 * 1024)).toFixed(1)} MB`;
    return `${(b / (1024 * 1024 * 1024)).toFixed(2)} GB`;
  }

  function playPortalArrival() {
    if (window.matchMedia && window.matchMedia('(prefers-reduced-motion: reduce)').matches) return;
    const ov = document.createElement('div');
    ov.style.cssText = 'position:fixed;inset:0;z-index:99999;background:rgba(4,5,10,0.88);display:flex;align-items:center;justify-content:center;pointer-events:none;transition:opacity 0.45s ease;';
    const cv = document.createElement('canvas');
    cv.width = window.innerWidth;
    cv.height = window.innerHeight;
    cv.style.cssText = 'position:absolute;inset:0;width:100%;height:100%;mix-blend-mode:screen;';
    ov.appendChild(cv);
    document.body.appendChild(ov);
    const ctx = cv.getContext('2d');
    const start = performance.now();
    const cx = cv.width / 2, cy = cv.height / 2;
    const maxR = Math.min(cx, cy) * 0.65;
    const frame = (now) => {
      const p = Math.min(1, (now - start) / 700);
      ctx.clearRect(0, 0, cv.width, cv.height);
      const r = Math.max(12, maxR * (1 - p * 0.85));
      for (let k = 0; k < 5; k++) {
        ctx.beginPath();
        ctx.strokeStyle = `rgba(255, ${120 + k * 24}, 30, ${(1 - p) * 0.85})`;
        ctx.lineWidth = 2 + Math.random() * 2.5;
        const a = p * 8 + k * 1.1;
        ctx.arc(cx, cy, Math.max(4, r - k * 12), a, a + Math.PI * 1.35);
        ctx.stroke();
      }
      if (p < 1) requestAnimationFrame(frame);
      else { ov.style.opacity = '0'; setTimeout(() => ov.remove(), 460); }
    };
    requestAnimationFrame(frame);
  }

  function renderTimer() {
    const disp = document.getElementById('timer-display');
    const fill = document.getElementById('timer-fill');
    if (disp) disp.textContent = fmtTimer(remainingSec);
    if (fill) {
      fill.style.width = `${Math.max(0, Math.min(100, (remainingSec / totalSec) * 100))}%`;
      fill.style.background = remainingSec < 300 ? '#fb7185' : '#f5c542';
    }
  }

  function setStatus(txt) {
    const el = document.getElementById('apps-status');
    if (el) el.textContent = txt;
  }

  async function syncStatus() {
    try {
      const res = await fetch('/api/apps/status', { cache: 'no-store' });
      if (res.status === 404) { window.location.href = '/'; return; }
      const d = await res.json();
      if (!d.active) { window.location.href = '/'; return; }
      remainingSec = d.remaining_sec;
      totalSec = d.total_sec || 2400;
      if (d.scope === 'apps') {
        const tabs = document.querySelector('.vault-tabs');
        if (tabs) tabs.style.display = 'none';
      }
      renderTimer();
    } catch {}
  }

  function selectApp(slug) {
    activeSlug = slug;
    renderAppsList();
    const item = appsCache.find((a) => a.slug === slug);
    if (!item) return;
    const m = item.manifest || {};
    const files = (item.files || []).filter((f) => f.name !== 'ota-manifest.json');

    const headEl = document.getElementById('sel-app-heading');
    if (headEl) headEl.textContent = `${m.appName || slug} (/apps/${slug}/)`;

    const prevEl = document.getElementById('sel-manifest-preview');
    if (prevEl) {
      prevEl.textContent =
        `LIVE: ${m.appName || slug} v${m.appVersion || '1.0.0'} (code ${m.versionCode || 1}) | Dataset: ${m.datasetVersion || '-'}\n` +
        `Manifest URL: ${item.manifestUrl}\n` +
        `APK URL     : ${m.apkUrl || item.latestApkUrl || '(none)'}\n` +
        `Changelog   : ${m.changelog || ''}`;
    }

    document.getElementById('pub-app-name').value = m.appName || slug;
    document.getElementById('pub-pkg-id').value = m.packageId || '';
    document.getElementById('pub-app-ver').value = m.appVersion || '1.0.0';
    document.getElementById('pub-ver-code').value = String((Number(m.versionCode) || 0) + 1);
    document.getElementById('pub-ds-ver').value = m.datasetVersion || '';
    document.getElementById('pub-apk-file').value = m.apkFile || '';
    document.getElementById('pub-ds-file').value = m.datasetFile || '';
    document.getElementById('pub-changelog').value = m.changelog || '';
    document.getElementById('pub-mandatory').checked = Boolean(m.mandatory);

    const delAppBtn = document.getElementById('btn-delete-app');
    if (delAppBtn) delAppBtn.classList.toggle('hidden', slug === 'metro');

    const fBox = document.getElementById('app-files-list');
    if (fBox) {
      fBox.innerHTML = files.length ? files.map((f) => `
        <div class="msg-item">
          <div class="msg-top">
            <strong>${esc(f.name)} (${fmtBytes(f.size)})</strong>
            <div style="display:flex;gap:0.35rem;flex-wrap:wrap;">
              <button class="vbtn vbtn-gold vbtn-xs" data-use-file="${esc(f.name)}" type="button">Use</button>
              <a class="vbtn vbtn-ghost vbtn-xs" href="${esc(f.url)}" target="_blank" rel="noopener">Download</a>
              <button class="vbtn vbtn-danger vbtn-xs" data-del-app-file="${esc(f.name)}" type="button">Delete</button>
            </div>
          </div>
        </div>
      `).join('') : '<div class="muted">No APK or dataset files uploaded for this app yet.</div>';
    }
  }

  function renderAppsList() {
    const cnt = document.getElementById('apps-count');
    if (cnt) cnt.textContent = `${appsCache.length} App${appsCache.length === 1 ? '' : 's'}`;
    const box = document.getElementById('apps-list');
    if (!box) return;
    box.innerHTML = appsCache.length ? appsCache.map((a) => {
      const m = a.manifest || {};
      const activeCls = a.slug === activeSlug ? 'style="border-color:#f5c542;box-shadow:0 0 14px rgba(245,197,66,0.2);"' : '';
      return `
        <div class="msg-item" ${activeCls}>
          <div class="msg-top">
            <strong>${esc(m.appName || a.slug)}</strong>
            <span class="gold">v${esc(m.appVersion || '1.0.0')} (#${m.versionCode || 1})</span>
          </div>
          <div class="msg-body" style="display:flex;justify-content:space-between;align-items:center;gap:0.5rem;margin-top:0.35rem;">
            <small class="muted">${esc(a.slug)} · ${esc(m.packageId || 'no package')}</small>
            <button class="vbtn ${a.slug === activeSlug ? 'vbtn-gold' : 'vbtn-ghost'} vbtn-xs" data-select-app="${esc(a.slug)}" type="button">Manage</button>
          </div>
        </div>
      `;
    }).join('') : '<div class="muted">No apps created yet.</div>';
  }

  async function loadApps() {
    try {
      const res = await fetch('/api/apps/list', { cache: 'no-store' });
      if (res.status === 404) { window.location.href = '/'; return; }
      const d = await res.json();
      appsCache = Array.isArray(d.apps) ? d.apps : [];
      if (!appsCache.some((a) => a.slug === activeSlug) && appsCache.length) {
        activeSlug = appsCache[0].slug;
      }
      renderAppsList();
      if (appsCache.length) selectApp(activeSlug);
    } catch {}
  }

  document.addEventListener('click', async (ev) => {
    const sel = ev.target.closest('[data-select-app]');
    if (sel) {
      selectApp(sel.getAttribute('data-select-app'));
      return;
    }
    const useBtn = ev.target.closest('[data-use-file]');
    if (useBtn) {
      const fn = useBtn.getAttribute('data-use-file') || '';
      if (fn.endsWith('.apk')) document.getElementById('pub-apk-file').value = fn;
      else if (fn.endsWith('.json')) document.getElementById('pub-ds-file').value = fn;
      return;
    }
    const delFile = ev.target.closest('[data-del-app-file]');
    if (delFile) {
      const fn = delFile.getAttribute('data-del-app-file') || '';
      if (!window.confirm(`Delete ${fn} from ${activeSlug}?`)) return;
      await fetch(`/api/apps/file?slug=${encodeURIComponent(activeSlug)}&name=${encodeURIComponent(fn)}`, { method: 'DELETE' });
      loadApps();
    }
  });

  document.getElementById('btn-create-app')?.addEventListener('click', async () => {
    const appName = (document.getElementById('new-app-name')?.value || '').trim();
    const slugRaw = (document.getElementById('new-app-slug')?.value || appName).trim().toLowerCase().replace(/[^a-z0-9]+/g, '-').replace(/^-|-$/g, '');
    const packageId = (document.getElementById('new-app-pkg')?.value || '').trim();
    if (!appName || !slugRaw) { setStatus('App Name & Slug required'); return; }
    const res = await fetch('/api/apps/create', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ slug: slugRaw, appName, packageId })
    });
    const d = await res.json().catch(() => ({}));
    if (d.ok) {
      document.getElementById('new-app-name').value = '';
      document.getElementById('new-app-slug').value = '';
      document.getElementById('new-app-pkg').value = '';
      activeSlug = d.slug || slugRaw;
      setStatus(`Created /apps/${activeSlug}/`);
      loadApps();
    } else {
      setStatus(d.error || 'Failed to create app');
    }
  });

  document.getElementById('btn-app-upload')?.addEventListener('click', () => {
    const inp = document.getElementById('app-file-input');
    const stEl = document.getElementById('app-upload-status');
    const file = inp?.files?.[0];
    if (!file || !activeSlug) { if (stEl) stEl.textContent = 'Select an app & pick .apk or .json file.'; return; }
    const xhr = new XMLHttpRequest();
    xhr.open('POST', `/api/apps/upload?slug=${encodeURIComponent(activeSlug)}&name=${encodeURIComponent(file.name)}`);
    xhr.upload.onprogress = (e) => {
      if (e.lengthComputable && stEl) stEl.textContent = `Uploading ${Math.round((e.loaded / e.total) * 100)}%...`;
    };
    xhr.onload = () => {
      try {
        const d = JSON.parse(xhr.responseText || '{}');
        if (d.ok) {
          if (stEl) stEl.textContent = `Uploaded ${d.name} (${fmtBytes(d.size_bytes)})`;
          if (d.name.endsWith('.apk')) document.getElementById('pub-apk-file').value = d.name;
          else if (d.name.endsWith('.json')) document.getElementById('pub-ds-file').value = d.name;
          loadApps();
        } else if (stEl) {
          stEl.textContent = d.error || 'Upload failed';
        }
      } catch {
        if (stEl) stEl.textContent = 'Upload error';
      }
    };
    xhr.onerror = () => { if (stEl) stEl.textContent = 'Network error'; };
    xhr.send(file);
  });

  document.getElementById('btn-app-publish')?.addEventListener('click', async () => {
    if (!activeSlug) return;
    const payload = {
      slug: activeSlug,
      appName: (document.getElementById('pub-app-name')?.value || '').trim(),
      packageId: (document.getElementById('pub-pkg-id')?.value || '').trim(),
      appVersion: (document.getElementById('pub-app-ver')?.value || '').trim(),
      versionCode: Number(document.getElementById('pub-ver-code')?.value || 0),
      datasetVersion: (document.getElementById('pub-ds-ver')?.value || '').trim(),
      apkFile: (document.getElementById('pub-apk-file')?.value || '').trim(),
      datasetFile: (document.getElementById('pub-ds-file')?.value || '').trim(),
      changelog: (document.getElementById('pub-changelog')?.value || '').trim(),
      mandatory: Boolean(document.getElementById('pub-mandatory')?.checked)
    };
    setStatus('Publishing...');
    const res = await fetch('/api/apps/publish', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(payload)
    });
    const d = await res.json().catch(() => ({}));
    setStatus(d.ok ? `Published ${activeSlug} v${payload.appVersion} (#${payload.versionCode})` : (d.error || 'Publish failed'));
    loadApps();
  });

  document.getElementById('btn-delete-app')?.addEventListener('click', async () => {
    if (!activeSlug || activeSlug === 'metro') return;
    if (!window.confirm(`Delete app "${activeSlug}" and all its OTA APKs?`)) return;
    const res = await fetch(`/api/apps/app?slug=${encodeURIComponent(activeSlug)}`, { method: 'DELETE' });
    const d = await res.json().catch(() => ({}));
    if (d.ok) { activeSlug = 'metro'; loadApps(); }
  });

  document.getElementById('btn-copy-manifest')?.addEventListener('click', () => {
    const item = appsCache.find((a) => a.slug === activeSlug);
    if (item && navigator.clipboard) {
      navigator.clipboard.writeText(item.manifestUrl).then(() => setStatus('Copied Manifest URL'));
    }
  });

  document.getElementById('btn-copy-apk')?.addEventListener('click', () => {
    const item = appsCache.find((a) => a.slug === activeSlug);
    if (item && navigator.clipboard) {
      navigator.clipboard.writeText(item.latestApkUrl).then(() => setStatus('Copied Latest APK URL'));
    }
  });

  document.getElementById('btn-vault-extend')?.addEventListener('click', async () => {
    const res = await fetch('/api/vault/extend', { method: 'POST' });
    if (res.ok) { remainingSec = 2400; renderTimer(); }
  });

  document.getElementById('btn-vault-exit')?.addEventListener('click', async () => {
    await fetch('/api/apps/logout', { method: 'POST' });
    window.location.href = '/';
  });

  playPortalArrival();
  syncStatus();
  loadApps();
  setInterval(() => {
    remainingSec--;
    renderTimer();
    if (remainingSec <= 0) window.location.href = '/';
  }, 1000);
  setInterval(syncStatus, 5000);
})();
