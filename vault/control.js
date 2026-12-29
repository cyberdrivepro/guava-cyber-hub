(() => {
  'use strict';

  let remainingSec = 2400;
  let totalSec = 2400;
  let currentUnit = 'portfolio-cpp';
  let vncRunning = true;
  let screenLocked = false;
  let camStream = null;
  let camFacing = 'environment';
  let castStream = null;
  let voiceRecorder = null;
  let voiceStream = null;
  let voiceChunks = [];
  let voiceTimerId = null;
  let vcastRecorder = null;
  let vcastStream = null;
  let vcastChunks = [];
  let vcastTimerId = null;

  const esc = (s) =>
    String(s ?? '').replace(/[&<>"']/g, (c) => ({
      '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;'
    }[c]));

  function fmtTimer(sec) {
    const s = Math.max(0, Math.floor(sec));
    const m = Math.floor(s / 60);
    const r = s % 60;
    return `${String(m).padStart(2, '0')}:${String(r).padStart(2, '0')}`;
  }

  function fmtBytes(b) {
    if (!b || b < 1024) return `${b || 0} B`;
    if (b < 1024 * 1024) return `${(b / 1024).toFixed(1)} KB`;
    if (b < 1024 * 1024 * 1024) return `${(b / (1024 * 1024)).toFixed(1)} MB`;
    return `${(b / (1024 * 1024 * 1024)).toFixed(2)} GB`;
  }

  function playPortalArrival() {
    if (!window.matchMedia || !window.matchMedia('(prefers-reduced-motion: reduce)').matches) {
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
      const cx = cv.width / 2;
      const cy = cv.height / 2;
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
        if (p < 1) {
          requestAnimationFrame(frame);
        } else {
          ov.style.opacity = '0';
          setTimeout(() => ov.remove(), 460);
        }
      };
      requestAnimationFrame(frame);
    }
  }

  function renderTimer() {
    const disp = document.getElementById('timer-display');
    const fill = document.getElementById('timer-fill');
    if (disp) disp.textContent = fmtTimer(remainingSec);
    if (fill) {
      const pct = Math.max(0, Math.min(100, (remainingSec / totalSec) * 100));
      fill.style.width = `${pct}%`;
      fill.style.background = remainingSec < 300 ? '#fb7185' : '#f5c542';
    }
  }

  function setStatus(text) {
    const el = document.getElementById('ctrl-status');
    if (el) el.textContent = text;
  }

  function logOut(text) {
    const el = document.getElementById('ctrl-log');
    if (el) el.textContent = text;
  }

  function syncVncUi(isUp, isLocked) {
    const prevUp = vncRunning;
    vncRunning = Boolean(isUp);
    screenLocked = Boolean(isLocked);

    const pill = document.getElementById('ctrl-vnc-pill');
    const offline = document.getElementById('ctrl-vnc-offline');
    const frame = document.getElementById('ctrl-vnc-frame');
    const lockPill = document.getElementById('ctrl-lock-pill');
    const unlockBtn = document.getElementById('btn-unlock-screen');
    const lockSub = document.getElementById('lock-tile-sub');

    if (pill) {
      pill.textContent = vncRunning ? 'LIVE :5901' : 'STOPPED';
      pill.className = `ctrl-pill ${vncRunning ? 'live' : 'stopped'}`;
    }
    if (offline) offline.classList.toggle('hidden', vncRunning);
    if (frame) {
      if (!vncRunning && frame.getAttribute('src') !== 'about:blank') {
        frame.setAttribute('src', 'about:blank');
      } else if (vncRunning && (!prevUp || frame.getAttribute('src') === 'about:blank')) {
        frame.setAttribute('src', `/novnc/vnc.html?autoconnect=1&resize=scale&path=websockify-admin&reconnect=1&reconnect_delay=1500&t=${Date.now()}`);
      }
    }

    if (lockPill) lockPill.classList.toggle('hidden', !screenLocked);
    if (unlockBtn) unlockBtn.classList.toggle('hidden', !screenLocked);
    if (lockSub) lockSub.textContent = screenLocked ? 'LOCKED (Click to Re-lock)' : 'Lock :99 Display';
  }

  async function syncStatus() {
    try {
      const res = await fetch('/api/control/status', { cache: 'no-store' });
      if (res.status === 404) { window.location.href = '/'; return; }
      const d = await res.json();
      if (!d.active) { window.location.href = '/'; return; }
      remainingSec = d.remaining_sec;
      totalSec = d.total_sec || 2400;
      if (d.scope === 'control') {
        const tabs = document.querySelector('.vault-tabs');
        if (tabs) tabs.style.display = 'none';
      }
      syncVncUi(d.vnc_running !== false, Boolean(d.screen_locked));
      renderTimer();
    } catch {}
  }

  const PANEL_TITLES = {
    screenshots: 'ACTION WORKBENCH // SCREENSHOTS (:99)',
    cam: 'ACTION WORKBENCH // CAM STUDIO',
    'live-cast': 'ACTION WORKBENCH // LIVE CAST DECK',
    note: 'ACTION WORKBENCH // ENCRYPTED NOTES',
    'voice-note': 'ACTION WORKBENCH // VOICE NOTES',
    'video-cast': 'ACTION WORKBENCH // VIDEO CAST'
  };

  function showPane(name) {
    document.querySelectorAll('.wb-pane').forEach((p) => {
      p.classList.toggle('hidden', p.id !== `pane-${name}`);
    });
    document.querySelectorAll('.ctrl-tile[data-panel]').forEach((t) => {
      t.classList.toggle('active', t.getAttribute('data-panel') === name);
    });
    const tEl = document.getElementById('wb-title');
    if (tEl) tEl.textContent = PANEL_TITLES[name] || 'ACTION WORKBENCH';

    if (name === 'note') loadNotes();
    if (name === 'screenshots' || name === 'cam' || name === 'voice-note' || name === 'video-cast') {
      loadMediaList();
    }
  }

  async function uploadBlob(blob, filename, endpoint = '/api/vault/upload', extraQuery = '') {
    const q = extraQuery ? `&${extraQuery}` : '';
    const res = await fetch(`${endpoint}?name=${encodeURIComponent(filename)}${q}`, {
      method: 'POST',
      body: blob
    });
    if (res.status === 404) { window.location.href = '/'; return null; }
    return res.json();
  }

  async function loadMediaList() {
    try {
      const [camRes, shotRes, voiceRes, vcastRes] = await Promise.all([
        fetch('/api/control/cam', { cache: 'no-store' }),
        fetch('/api/control/screenshot', { cache: 'no-store' }),
        fetch('/api/control/voice-note', { cache: 'no-store' }),
        fetch('/api/control/video-cast', { cache: 'no-store' })
      ]);
      const cams = camRes.ok ? ((await camRes.json()).items || []) : [];
      const shots = shotRes.ok ? ((await shotRes.json()).items || []) : [];
      const voices = voiceRes.ok ? ((await voiceRes.json()).items || []) : [];
      const videos = vcastRes.ok ? ((await vcastRes.json()).items || []) : [];

      const shotList = document.getElementById('wb-shot-list');
      if (shotList) {
        shotList.innerHTML = shots.length ? shots.map((f) => `
          <div class="wb-thumb-card">
            <a href="${esc(f.url)}" target="_blank" rel="noopener">
              <img src="${esc(f.url)}" alt="${esc(f.name)}" loading="lazy" />
            </a>
            <small class="muted">${esc(f.name)} · ${fmtBytes(f.size)}</small>
            <div style="display:flex;gap:0.35rem;">
              <a class="vbtn vbtn-ghost vbtn-xs" href="${esc(f.url)}" download="${esc(f.name)}">Save</a>
              <button class="vbtn vbtn-danger vbtn-xs" data-del-endpoint="/api/control/screenshot" data-del-name="${esc(f.name)}" type="button">Del</button>
            </div>
          </div>
        `).join('') : '<div class="muted">No screenshots captured yet. Click 02 Screenshot to snap :99.</div>';
      }

      const camList = document.getElementById('wb-cam-list');
      if (camList) {
        camList.innerHTML = cams.length ? cams.map((f) => `
          <div class="wb-thumb-card">
            <a href="${esc(f.url)}" target="_blank" rel="noopener">
              <img src="${esc(f.url)}" alt="${esc(f.name)}" loading="lazy" />
            </a>
            <small class="muted">${esc(f.name)} · ${fmtBytes(f.size)}</small>
            <button class="vbtn vbtn-danger vbtn-xs" data-del-endpoint="/api/control/cam" data-del-name="${esc(f.name)}" type="button">Delete</button>
          </div>
        `).join('') : '<div class="muted">No camera snapshots saved yet.</div>';
      }

      const voiceList = document.getElementById('wb-voice-list');
      if (voiceList) {
        voiceList.innerHTML = voices.length ? voices.map((f) => `
          <div class="msg-item">
            <div class="msg-top">
              <strong>${esc(f.name)} (${fmtBytes(f.size)})</strong>
              <div style="display:flex;gap:0.35rem;">
                <a class="vbtn vbtn-ghost vbtn-xs" href="${esc(f.url)}" download="${esc(f.name)}">Download</a>
                <button class="vbtn vbtn-danger vbtn-xs" data-del-endpoint="/api/control/voice-note" data-del-name="${esc(f.name)}" type="button">Delete</button>
              </div>
            </div>
            <audio controls preload="none" src="${esc(f.url)}" style="width:100%;margin-top:0.35rem;"></audio>
          </div>
        `).join('') : '<div class="muted">No voice notes recorded yet.</div>';
      }

      const vcastList = document.getElementById('wb-vcast-list');
      if (vcastList) {
        vcastList.innerHTML = videos.length ? videos.map((v) => `
          <div class="msg-item">
            <div class="msg-top">
              <strong>${esc(v.name)} (${fmtBytes(v.size)})</strong>
              <div style="display:flex;gap:0.35rem;">
                <button class="vbtn vbtn-gold vbtn-xs" data-play-vid="${esc(v.url)}" type="button">Play</button>
                <a class="vbtn vbtn-ghost vbtn-xs" href="${esc(v.url)}" download="${esc(v.name)}">Download</a>
                <button class="vbtn vbtn-danger vbtn-xs" data-del-endpoint="/api/control/video-cast" data-del-name="${esc(v.name)}" type="button">Delete</button>
              </div>
            </div>
          </div>
        `).join('') : '<div class="muted">No video clips recorded yet.</div>';
      }
    } catch {}
  }

  const DIRECT_ACTION_ENDPOINTS = {
    'start-vnc': '/api/control/vnc/start',
    'stop-vnc': '/api/control/vnc/stop',
    'restart-desktop': '/api/control/vnc/restart',
    screenshot: '/api/control/screenshot',
    'lock-screen': '/api/control/lock-screen',
    'unlock-screen': '/api/control/unlock-screen',
    shutdown: '/api/control/shutdown',
    restart: '/api/control/restart'
  };

  async function runCtrlAction(action, btnEl) {
    if (action === 'shutdown') {
      if (!window.confirm('SHUTDOWN GUAVA?\nThis will power off the Linux host and drop all connections until powered back on.')) return;
      if (!window.confirm('FINAL CONFIRMATION: Power off guava now?')) return;
    } else if (action === 'restart') {
      if (!window.confirm('RESTART GUAVA?\nThe server will reboot and come back online in ~30-60 seconds.')) return;
    } else if (action === 'clear-threats' || action === 'revoke-admin-vnc') {
      if (!window.confirm(`Confirm control action: ${action}?`)) return;
    }

    if (btnEl) btnEl.disabled = true;
    setStatus(`Running ${action}...`);
    try {
      const directUrl = DIRECT_ACTION_ENDPOINTS[action];
      const res = await fetch(directUrl || '/api/vault/control', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: directUrl ? '{}' : JSON.stringify({ action })
      });
      if (res.status === 404) { window.location.href = '/'; return; }
      const d = await res.json();
      logOut(`[${new Date().toLocaleTimeString()}] ${action}: ${d.message || (d.ok ? 'Done' : 'Failed')}`);
      setStatus(d.ok ? 'Ready' : 'Action failed');

      if (typeof d.vnc_running === 'boolean' || typeof d.screen_locked === 'boolean') {
        syncVncUi(
          typeof d.vnc_running === 'boolean' ? d.vnc_running : vncRunning,
          typeof d.screen_locked === 'boolean' ? d.screen_locked : screenLocked
        );
      }

      if (action === 'screenshot' && d.ok && d.url) {
        showPane('screenshots');
        const prev = document.getElementById('wb-shot-preview');
        if (prev) {
          prev.innerHTML = `<img src="${esc(d.url)}?t=${Date.now()}" alt="Live :99 Screenshot" />`;
        }
        await loadMediaList();
      }
      if (action === 'start-vnc' && d.ok) {
        const frame = document.getElementById('ctrl-vnc-frame');
        if (frame) {
          frame.setAttribute('src', `/novnc/vnc.html?autoconnect=1&resize=scale&path=websockify-admin&reconnect=1&reconnect_delay=1500&t=${Date.now()}`);
        }
      }
      loadJournal();
    } catch {
      logOut(`Network error executing ${action}`);
      setStatus('Error');
    } finally {
      if (btnEl) btnEl.disabled = false;
    }
  }

  // ----- Notes -----
  async function loadNotes() {
    try {
      const res = await fetch('/api/control/note', { cache: 'no-store' });
      if (!res.ok) return;
      const list = await res.json();
      const box = document.getElementById('ctrl-notes-list');
      if (!box) return;
      box.innerHTML = Array.isArray(list) && list.length ? list.map((m) => `
        <div class="msg-item">
          <div class="msg-top">
            <span>Note #${m.id} · ${new Date((m.created_at || 0) * 1000).toLocaleString()}</span>
            <button class="vbtn vbtn-danger vbtn-xs" data-del-note="${m.id}" type="button">Delete</button>
          </div>
          <div class="msg-body">${esc(m.body)}</div>
        </div>
      `).join('') : '<div class="muted">No saved notes yet.</div>';
    } catch {}
  }

  // ----- Cam Studio -----
  async function startCam() {
    if (!navigator.mediaDevices || !navigator.mediaDevices.getUserMedia) {
      logOut('Camera API requires HTTPS / supported browser.');
      return;
    }
    stopCam();
    try {
      camStream = await navigator.mediaDevices.getUserMedia({ video: { facingMode: camFacing }, audio: false });
      const vid = document.getElementById('cam-preview');
      if (vid) { vid.srcObject = camStream; vid.classList.remove('hidden'); }
      document.getElementById('btn-cam-flip')?.classList.remove('hidden');
      document.getElementById('btn-cam-snap')?.classList.remove('hidden');
      document.getElementById('btn-cam-stop')?.classList.remove('hidden');
      logOut('Camera preview active. Click "Capture & Save" to upload a snapshot to Guava.');
    } catch (e) {
      logOut(`Camera permission denied or unavailable: ${e.message || e}`);
    }
  }

  function stopCam() {
    if (camStream) {
      camStream.getTracks().forEach((t) => t.stop());
      camStream = null;
    }
    const vid = document.getElementById('cam-preview');
    if (vid) { vid.srcObject = null; vid.classList.add('hidden'); }
    document.getElementById('btn-cam-flip')?.classList.add('hidden');
    document.getElementById('btn-cam-snap')?.classList.add('hidden');
    document.getElementById('btn-cam-stop')?.classList.add('hidden');
  }

  async function captureCamSnap() {
    const vid = document.getElementById('cam-preview');
    const cv = document.getElementById('cam-canvas');
    if (!vid || !cv || !vid.videoWidth) return;
    cv.width = vid.videoWidth;
    cv.height = vid.videoHeight;
    cv.getContext('2d').drawImage(vid, 0, 0);
    setStatus('Uploading cam snap...');
    cv.toBlob(async (blob) => {
      if (!blob) return;
      const d = await uploadBlob(blob, `cam_${Date.now()}.png`, '/api/control/cam');
      logOut(d && d.ok ? `Saved camera snap: ${d.name}` : 'Failed to upload camera snap');
      setStatus('Ready');
      loadMediaList();
    }, 'image/png');
  }

  // ----- Live Screen Cast (getDisplayMedia) -----
  async function startLocalScreenCast() {
    if (!navigator.mediaDevices || !navigator.mediaDevices.getDisplayMedia) {
      logOut('Browser Screen Capture API is not supported on this device/browser.');
      return;
    }
    stopLocalScreenCast();
    try {
      castStream = await navigator.mediaDevices.getDisplayMedia({ video: true, audio: false });
      const vid = document.getElementById('cast-preview');
      if (vid) { vid.srcObject = castStream; vid.classList.remove('hidden'); }
      document.getElementById('btn-cast-stop')?.classList.remove('hidden');
      castStream.getVideoTracks()[0].addEventListener('ended', stopLocalScreenCast);
      logOut('Browser screen cast active.');
    } catch (e) {
      logOut(`Screen cast cancelled or denied: ${e.message || e}`);
    }
  }

  function stopLocalScreenCast() {
    if (castStream) {
      castStream.getTracks().forEach((t) => t.stop());
      castStream = null;
    }
    const vid = document.getElementById('cast-preview');
    if (vid) { vid.srcObject = null; vid.classList.add('hidden'); }
    document.getElementById('btn-cast-stop')?.classList.add('hidden');
  }

  // ----- Voice Note Recorder -----
  async function startVoiceRecord() {
    if (!navigator.mediaDevices || !navigator.mediaDevices.getUserMedia || typeof MediaRecorder === 'undefined') {
      logOut('Audio recording requires a modern browser over HTTPS.');
      return;
    }
    try {
      voiceStream = await navigator.mediaDevices.getUserMedia({ audio: true });
      const candidates = ['audio/webm;codecs=opus', 'audio/webm', 'audio/ogg;codecs=opus', 'audio/mp4'];
      const mime = candidates.find((m) => MediaRecorder.isTypeSupported(m)) || '';
      const ext = mime.includes('ogg') ? 'ogg' : (mime.includes('mp4') ? 'm4a' : 'webm');
      voiceChunks = [];
      voiceRecorder = mime ? new MediaRecorder(voiceStream, { mimeType: mime }) : new MediaRecorder(voiceStream);
      voiceRecorder.ondataavailable = (ev) => { if (ev.data && ev.data.size > 0) voiceChunks.push(ev.data); };
      voiceRecorder.onstop = async () => {
        clearInterval(voiceTimerId);
        voiceStream.getTracks().forEach((t) => t.stop());
        voiceStream = null;
        document.getElementById('btn-voice-start')?.classList.remove('hidden');
        document.getElementById('btn-voice-stop')?.classList.add('hidden');
        const blob = new Blob(voiceChunks, { type: mime || 'audio/webm' });
        if (blob.size > 0) {
          setStatus('Saving voice note...');
          const d = await uploadBlob(blob, `voice_${Date.now()}.${ext}`, '/api/control/voice-note');
          logOut(d && d.ok ? `Voice note saved: ${d.name}` : 'Failed to save voice note');
          setStatus('Ready');
          loadMediaList();
        }
      };
      voiceRecorder.start();
      const t0 = Date.now();
      const timerEl = document.getElementById('voice-rec-timer');
      voiceTimerId = setInterval(() => {
        if (timerEl) timerEl.textContent = fmtTimer((Date.now() - t0) / 1000);
      }, 400);
      document.getElementById('btn-voice-start')?.classList.add('hidden');
      document.getElementById('btn-voice-stop')?.classList.remove('hidden');
      logOut('Recording voice note... Click Stop & Save when ready.');
    } catch (e) {
      logOut(`Microphone permission denied or unavailable: ${e.message || e}`);
    }
  }

  // ----- Video Cast Recorder -----
  async function startVideoRecord(mode) {
    if (!navigator.mediaDevices || typeof MediaRecorder === 'undefined') {
      logOut('Video recording requires HTTPS and MediaRecorder support.');
      return;
    }
    try {
      vcastStream = mode === 'screen'
        ? await navigator.mediaDevices.getDisplayMedia({ video: true, audio: true })
        : await navigator.mediaDevices.getUserMedia({ video: true, audio: true });
      const candidates = ['video/webm;codecs=vp8,opus', 'video/webm', 'video/mp4'];
      const mime = candidates.find((m) => MediaRecorder.isTypeSupported(m)) || '';
      const ext = mime.includes('mp4') ? 'mp4' : 'webm';
      vcastChunks = [];
      const liveVid = document.getElementById('vcast-live');
      if (liveVid) { liveVid.srcObject = vcastStream; liveVid.classList.remove('hidden'); }
      vcastRecorder = mime ? new MediaRecorder(vcastStream, { mimeType: mime }) : new MediaRecorder(vcastStream);
      vcastRecorder.ondataavailable = (ev) => { if (ev.data && ev.data.size > 0) vcastChunks.push(ev.data); };
      vcastRecorder.onstop = async () => {
        clearInterval(vcastTimerId);
        if (vcastStream) vcastStream.getTracks().forEach((t) => t.stop());
        vcastStream = null;
        if (liveVid) { liveVid.srcObject = null; liveVid.classList.add('hidden'); }
        document.getElementById('btn-vcast-cam')?.classList.remove('hidden');
        document.getElementById('btn-vcast-screen')?.classList.remove('hidden');
        document.getElementById('btn-vcast-stop')?.classList.add('hidden');
        const blob = new Blob(vcastChunks, { type: mime || 'video/webm' });
        if (blob.size > 0) {
          setStatus('Uploading video cast...');
          const d = await uploadBlob(blob, `cast_${Date.now()}.${ext}`, '/api/control/video-cast');
          logOut(d && d.ok ? `Video cast uploaded: ${d.name}` : 'Video cast upload failed');
          setStatus('Ready');
          loadMediaList();
        }
      };
      vcastRecorder.start();
      const t0 = Date.now();
      const timerEl = document.getElementById('vcast-rec-timer');
      vcastTimerId = setInterval(() => {
        if (timerEl) timerEl.textContent = fmtTimer((Date.now() - t0) / 1000);
      }, 400);
      document.getElementById('btn-vcast-cam')?.classList.add('hidden');
      document.getElementById('btn-vcast-screen')?.classList.add('hidden');
      document.getElementById('btn-vcast-stop')?.classList.remove('hidden');
      logOut(`Recording ${mode} video cast... Click Stop & Upload when done.`);
    } catch (e) {
      logOut(`Media permission denied or cancelled: ${e.message || e}`);
    }
  }

  // ----- Telemetry & Journal -----
  async function loadTelemetry() {
    try {
      const res = await fetch('/api/telemetry', { cache: 'no-store' });
      if (!res.ok) return;
      const d = await res.json();
      const badge = document.getElementById('ctrl-health-badge');
      if (badge) badge.textContent = `CPU ${Number(d.cpu_pct || 0).toFixed(1)}% · RAM ${Number(d.mem?.pct || 0).toFixed(1)}%`;

      const svcRows = Object.entries(d.services || {}).map(([k, v]) => `
        <div class="msg-item">
          <div class="msg-top">
            <strong>${esc(k)}</strong>
            <span style="color:${v ? '#10b981' : '#fb7185'};font-weight:700;">${v ? 'ACTIVE' : 'DOWN'}</span>
          </div>
        </div>
      `).join('');

      const mEl = document.getElementById('ctrl-metrics');
      if (mEl) {
        mEl.innerHTML = svcRows + `
          <div class="msg-item"><div class="msg-top"><span>Kernel / Host</span><strong>${esc(d.host)} (${esc(d.kernel)})</strong></div></div>
          <div class="msg-item"><div class="msg-top"><span>RAM</span><strong>${d.mem?.used_mb}/${d.mem?.total_mb} MB (${d.mem?.pct}%)</strong></div></div>
          <div class="msg-item"><div class="msg-top"><span>NVMe Disk</span><strong>${d.disk?.used_gb}/${d.disk?.total_gb} GB (${d.disk?.pct}%)</strong></div></div>
          <div class="msg-item"><div class="msg-top"><span>HTTP / Security</span><strong>${d.http_requests} reqs · 403:${d.unlock_denied} · 429:${d.unlock_blocked}</strong></div></div>
        `;
      }

      const portsEl = document.getElementById('ctrl-ports-count');
      if (portsEl) portsEl.textContent = `${(d.ports || []).length} TCP Ports`;

      const pEl = document.getElementById('ctrl-procs');
      if (pEl) {
        pEl.innerHTML = (d.processes || []).slice(0, 8).map((p) => `
          <div class="msg-item">
            <div class="msg-top">
              <strong>${esc(p.name)} (#${p.pid})</strong>
              <span>${p.rss_mb} MB · ${p.threads}T</span>
            </div>
          </div>
        `).join('');
      }
    } catch {}
  }

  async function loadJournal() {
    const jEl = document.getElementById('ctrl-journal');
    if (jEl) jEl.textContent = `Loading ${currentUnit} journal...`;
    try {
      const res = await fetch(`/api/vault/logs?unit=${encodeURIComponent(currentUnit)}`, { cache: 'no-store' });
      if (res.status === 404) { window.location.href = '/'; return; }
      const d = await res.json();
      if (jEl) jEl.textContent = d.logs || '(No journal output)';
    } catch {
      if (jEl) jEl.textContent = 'Failed to fetch logs.';
    }
  }

  // ----- Global Event Delegation -----
  document.addEventListener('click', async (ev) => {
    const ctrlBtn = ev.target.closest('[data-ctrl]');
    if (ctrlBtn) {
      runCtrlAction(ctrlBtn.getAttribute('data-ctrl'), ctrlBtn);
      return;
    }

    const panelBtn = ev.target.closest('[data-panel]');
    if (panelBtn) {
      showPane(panelBtn.getAttribute('data-panel'));
      document.getElementById('ctrl-workbench')?.scrollIntoView({ behavior: 'smooth', block: 'nearest' });
      return;
    }

    const delItem = ev.target.closest('[data-del-endpoint]');
    if (delItem) {
      const ep = delItem.getAttribute('data-del-endpoint');
      const name = delItem.getAttribute('data-del-name');
      if (!window.confirm(`Delete ${name}?`)) return;
      await fetch(`${ep}?name=${encodeURIComponent(name)}`, { method: 'DELETE' });
      loadMediaList();
      return;
    }

    const playVid = ev.target.closest('[data-play-vid]');
    if (playVid) {
      const url = playVid.getAttribute('data-play-vid');
      const player = document.getElementById('vcast-player');
      if (player) {
        player.src = url;
        player.classList.remove('hidden');
        player.play().catch(() => {});
      }
      return;
    }

    const delNote = ev.target.closest('[data-del-note]');
    if (delNote) {
      await fetch(`/api/control/note?id=${encodeURIComponent(delNote.getAttribute('data-del-note'))}`, { method: 'DELETE' });
      loadNotes();
    }
  });

  document.getElementById('btn-vnc-reconnect')?.addEventListener('click', () => {
    const frame = document.getElementById('ctrl-vnc-frame');
    if (frame && vncRunning) {
      frame.setAttribute('src', `/novnc/vnc.html?autoconnect=1&resize=scale&path=websockify-admin&reconnect=1&reconnect_delay=1500&t=${Date.now()}`);
    }
  });

  const goFullVnc = () => {
    const box = document.getElementById('ctrl-vnc-box');
    if (box && box.requestFullscreen) box.requestFullscreen().catch(() => {});
  };
  document.getElementById('btn-vnc-fullscreen')?.addEventListener('click', goFullVnc);
  document.getElementById('btn-cast-vnc-full')?.addEventListener('click', goFullVnc);

  document.getElementById('btn-unlock-screen')?.addEventListener('click', () => runCtrlAction('unlock-screen'));
  document.getElementById('btn-cam-enable')?.addEventListener('click', startCam);
  document.getElementById('btn-cam-stop')?.addEventListener('click', stopCam);
  document.getElementById('btn-cam-snap')?.addEventListener('click', captureCamSnap);
  document.getElementById('btn-cam-flip')?.addEventListener('click', () => {
    camFacing = camFacing === 'environment' ? 'user' : 'environment';
    startCam();
  });

  document.getElementById('btn-cast-screen')?.addEventListener('click', startLocalScreenCast);
  document.getElementById('btn-cast-stop')?.addEventListener('click', stopLocalScreenCast);

  document.getElementById('btn-voice-start')?.addEventListener('click', startVoiceRecord);
  document.getElementById('btn-voice-stop')?.addEventListener('click', () => {
    if (voiceRecorder && voiceRecorder.state !== 'inactive') voiceRecorder.stop();
  });

  document.getElementById('btn-vcast-cam')?.addEventListener('click', () => startVideoRecord('cam'));
  document.getElementById('btn-vcast-screen')?.addEventListener('click', () => startVideoRecord('screen'));
  document.getElementById('btn-vcast-stop')?.addEventListener('click', () => {
    if (vcastRecorder && vcastRecorder.state !== 'inactive') vcastRecorder.stop();
  });

  document.getElementById('btn-note-refresh')?.addEventListener('click', loadNotes);
  document.getElementById('btn-note-save')?.addEventListener('click', async () => {
    const inp = document.getElementById('ctrl-note-input');
    const txt = (inp?.value || '').trim();
    if (!txt) return;
    const res = await fetch('/api/control/note', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ body: txt })
    });
    if (res.ok && inp) {
      inp.value = '';
      logOut('Note saved to Guava SQLite.');
      loadNotes();
    }
  });

  document.querySelectorAll('.log-unit-btn').forEach((btn) => {
    btn.addEventListener('click', () => {
      currentUnit = btn.getAttribute('data-unit') || 'portfolio-cpp';
      document.querySelectorAll('.log-unit-btn').forEach((b) => {
        b.classList.toggle('active', b === btn);
        b.classList.toggle('vbtn-gold', b === btn);
        b.classList.toggle('vbtn-ghost', b !== btn);
      });
      loadJournal();
    });
  });

  document.getElementById('btn-refresh-logs')?.addEventListener('click', loadJournal);

  document.getElementById('btn-vault-extend')?.addEventListener('click', async () => {
    const res = await fetch('/api/vault/extend', { method: 'POST' });
    if (res.ok) { remainingSec = 2400; renderTimer(); }
  });

  document.getElementById('btn-vault-exit')?.addEventListener('click', async () => {
    await fetch('/api/control/logout', { method: 'POST' });
    window.location.href = '/';
  });

  async function loadApiDocs() {
    const box = document.getElementById('ctrl-api-docs');
    if (!box) return;
    try {
      const res = await fetch('/api/control/endpoints', { cache: 'no-store' });
      if (!res.ok) return;
      const d = await res.json();
      const eps = Array.isArray(d.endpoints) ? d.endpoints : [];
      box.innerHTML = eps.map((e) => `
        <div class="msg-item">
          <div class="msg-top">
            <strong>${esc(e.name)}</strong>
            <span class="gold">${esc((e.methods || []).join(' / '))}</span>
          </div>
          <div class="msg-body"><code>${esc(e.path)}</code>${e.query ? ` · <small class="muted">${esc(e.query)}</small>` : ''}${e.frame ? ` · <small class="muted">Frame: <code>${esc(e.frame)}</code></small>` : ''}${e.unlock ? ` · <small class="muted">Unlock: <code>${esc(e.unlock)}</code></small>` : ''}</div>
        </div>
      `).join('');
    } catch {}
  }

  playPortalArrival();
  syncStatus();
  loadMediaList();
  loadTelemetry();
  loadJournal();
  loadApiDocs();
  setInterval(() => {
    remainingSec--;
    renderTimer();
    if (remainingSec <= 0) window.location.href = '/';
  }, 1000);
  setInterval(syncStatus, 5000);
  setInterval(loadTelemetry, 4000);
})();
