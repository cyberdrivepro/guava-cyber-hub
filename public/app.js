const btns = document.querySelectorAll('[data-set-theme]');
btns.forEach(btn => {
  btn.addEventListener('click', () => {
    const t = btn.getAttribute('data-set-theme');
    document.documentElement.setAttribute('data-theme', t);
    btns.forEach(b => b.classList.remove('active'));
    btn.classList.add('active');
  });
});

document.getElementById('btn-fullscreen').addEventListener('click', () => {
  const el = document.getElementById('vnc-wrapper');
  if (el.requestFullscreen) el.requestFullscreen();
});

document.getElementById('btn-reload-vnc').addEventListener('click', () => {
  const f = document.getElementById('vnc-frame');
  f.src = f.src;
});

function setStreamPath(wsPath, active) {
  const f = document.getElementById('vnc-frame');
  const p = wsPath || 'websockify';
  const targetSrc = `/novnc/vnc.html?autoconnect=1&resize=scale&path=${encodeURIComponent(p)}&reconnect=1&reconnect_delay=2000`;
  if (!f.getAttribute('src').includes(`path=${p}&`)) {
    f.src = targetSrc;
  }
  const meta = document.getElementById('screen-meta');
  if (meta) {
    meta.textContent = active
      ? 'DISPLAY :99 (1280x720) · SESSION CONTROL ACTIVE'
      : 'DISPLAY :99 (1280x720) · cyber@guava (view-only)';
  }
}

function openStrangePortal(onDone) {
  const overlay = document.createElement('div');
  overlay.style.cssText = 'position:fixed;inset:0;z-index:999999;background:radial-gradient(circle at center,rgba(255,140,20,0.12),rgba(2,3,8,0.96) 65%);display:flex;align-items:center;justify-content:center;pointer-events:all;transition:opacity 0.25s;';
  const cvs = document.createElement('canvas');
  cvs.width = window.innerWidth;
  cvs.height = window.innerHeight;
  cvs.style.cssText = 'width:100%;height:100%;display:block;';
  overlay.appendChild(cvs);
  document.body.appendChild(overlay);

  // Subtle arcane rising hum if WebAudio allowed
  try {
    const actx = audioCtx || new (window.AudioContext || window.webkitAudioContext)();
    if (actx.state === 'suspended') actx.resume();
    const osc = actx.createOscillator();
    const gain = actx.createGain();
    osc.type = 'sawtooth';
    osc.frequency.setValueAtTime(110, actx.currentTime);
    osc.frequency.exponentialRampToValueAtTime(420, actx.currentTime + 1.5);
    gain.gain.setValueAtTime(0.015, actx.currentTime);
    gain.gain.exponentialRampToValueAtTime(0.06, actx.currentTime + 1.2);
    gain.gain.exponentialRampToValueAtTime(0.0001, actx.currentTime + 1.8);
    osc.connect(gain); gain.connect(actx.destination);
    osc.start(); osc.stop(actx.currentTime + 1.82);
  } catch (_) {}

  const ctx = cvs.getContext('2d');
  const sparks = [];
  const cx = cvs.width / 2;
  const cy = cvs.height / 2;
  const maxR = Math.min(cvs.width, cvs.height) * 0.30;
  const start = performance.now();
  const duration = 1850;
  let angle = 0;

  function drawMandala(r, rot, alpha) {
    ctx.save();
    ctx.translate(cx, cy);
    ctx.rotate(rot);
    ctx.globalAlpha = alpha;
    ctx.strokeStyle = '#ff9f1c';
    ctx.lineWidth = 1.4;
    for (let k = 0; k < 2; k++) {
      ctx.rotate(Math.PI / 4);
      const s = r * 1.32;
      ctx.strokeRect(-s / 2, -s / 2, s, s);
    }
    ctx.beginPath();
    for (let i = 0; i < 12; i++) {
      const a = (i / 12) * Math.PI * 2;
      ctx.moveTo(Math.cos(a) * r * 0.88, Math.sin(a) * r * 0.88);
      ctx.lineTo(Math.cos(a) * r * 1.06, Math.sin(a) * r * 1.06);
    }
    ctx.stroke();
    ctx.restore();
  }

  function tick(now) {
    const elapsed = now - start;
    const t = Math.min(1, elapsed / duration);
    const openEase = t < 0.72 ? (1 - Math.pow(1 - Math.min(1, t / 0.45), 3)) : (1 + Math.pow((t - 0.72) / 0.28, 2) * 3.8);
    const ringR = Math.max(12, maxR * openEase);

    ctx.globalCompositeOperation = 'source-over';
    ctx.fillStyle = 'rgba(2, 3, 8, 0.28)';
    ctx.fillRect(0, 0, cvs.width, cvs.height);

    ctx.globalCompositeOperation = 'lighter';

    // Core fiery energy gradient inside portal
    const coreGrad = ctx.createRadialGradient(cx, cy, ringR * 0.15, cx, cy, ringR * 1.12);
    coreGrad.addColorStop(0, t > 0.75 ? 'rgba(255, 225, 160, 0.55)' : 'rgba(255, 160, 40, 0.08)');
    coreGrad.addColorStop(0.75, 'rgba(255, 120, 15, 0.22)');
    coreGrad.addColorStop(1, 'rgba(255, 60, 0, 0)');
    ctx.fillStyle = coreGrad;
    ctx.beginPath();
    ctx.arc(cx, cy, ringR * 1.12, 0, Math.PI * 2);
    ctx.fill();

    // Doctor Strange segmented spinning fiery rings
    for (let r = ringR * 0.86; r <= ringR * 1.04; r += 4) {
      const ratio = (r - ringR * 0.86) / Math.max(1, ringR * 0.18);
      ctx.strokeStyle = `rgba(255, ${Math.round(190 - ratio * 110)}, 25, ${(0.95 - ratio * 0.55).toFixed(2)})`;
      ctx.lineWidth = 1.2 + Math.random() * 2.2;
      ctx.beginPath();
      const segStart = angle * (r % 2 === 0 ? 1.4 : -1.1) + Math.random() * 0.35;
      ctx.arc(cx, cy, r, segStart, segStart + Math.PI * (0.85 + Math.random() * 0.5));
      ctx.stroke();
    }

    drawMandala(ringR * 0.92, -angle * 0.9, Math.max(0.15, 0.55 * (1 - Math.max(0, t - 0.7))));

    // Spawn tangential sparks flying off the Sling-Ring perimeter
    const spawnCount = t < 0.85 ? 16 : 6;
    for (let i = 0; i < spawnCount; i++) {
      const a = Math.random() * Math.PI * 2;
      const spd = 2.6 + Math.random() * 5.2;
      const tx = -Math.sin(a) * spd + Math.cos(a) * 1.1;
      const ty = Math.cos(a) * spd + Math.sin(a) * 1.1;
      sparks.push({
        x: cx + Math.cos(a) * (ringR + (Math.random() - 0.5) * 10),
        y: cy + Math.sin(a) * (ringR + (Math.random() - 0.5) * 10),
        vx: tx, vy: ty, life: 1.0, size: 1.3 + Math.random() * 2.4
      });
    }

    for (let i = sparks.length - 1; i >= 0; i--) {
      const p = sparks[i];
      p.x += p.vx;
      p.y += p.vy;
      p.vy += 0.09; // gravity ember fall
      p.life -= 0.028;
      if (p.life <= 0) { sparks.splice(i, 1); continue; }
      ctx.strokeStyle = `rgba(255, ${Math.round(90 + p.life * 150)}, 30, ${p.life.toFixed(2)})`;
      ctx.lineWidth = p.size;
      ctx.beginPath();
      ctx.moveTo(p.x, p.y);
      ctx.lineTo(p.x - p.vx * 2.1, p.y - p.vy * 2.1);
      ctx.stroke();
    }

    // Center HUD text before warp flash
    if (t < 0.78) {
      ctx.globalCompositeOperation = 'source-over';
      ctx.fillStyle = 'rgba(255, 200, 100, 0.9)';
      ctx.font = 'bold 13px Consolas, monospace';
      ctx.textAlign = 'center';
      ctx.fillText('SLING-RING PORTAL // OPENING SECURE DIMENSION...', cx, cy + 4);
    }

    angle += 0.085;
    if (t < 1) {
      requestAnimationFrame(tick);
    } else {
      overlay.style.background = '#ff9f1c';
      onDone();
    }
  }
  requestAnimationFrame(tick);
}

async function openSession(code) {
  const res = await fetch('/api/session', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ action: 'open', code: String(code || '') })
  });
  const data = await res.json();
  if (res.ok && data.ok) {
    if (data.next) {
      console.log('%c[PORTAL] Opening secure dimension...', 'color:#ffb703;font-weight:bold;');
      openStrangePortal(() => {
        try { sessionStorage.setItem('portal_entry', '1'); } catch (_) {}
        window.location.href = data.next;
      });
    } else if (data.ws) {
      setStreamPath(data.ws, true);
      console.log('%c[ACTIVE] Interactive session enabled.', 'color:#00ff9d;font-weight:bold;');
    }
  } else {
    console.error('[DENIED]', data.error || res.status);
  }
  return data;
}

async function closeSession() {
  const res = await fetch('/api/session', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ action: 'close' })
  });
  const data = await res.json();
  setStreamPath(data.ws || 'websockify', false);
  console.log('%c[CLOSED] View-only mode restored.', 'color:#ffbe0b;font-weight:bold;');
  return data;
}

window.unlock = openSession;
window.vault = openSession;
window.lock = closeSession;

async function checkAuthState() {
  try {
    const res = await fetch('/api/session');
    const data = await res.json();
    if (data.active && data.ws) setStreamPath(data.ws, true);
  } catch (_) {}
}

function fmtUptime(sec) {
  const d = Math.floor(sec / 86400);
  const h = Math.floor((sec % 86400) / 3600);
  const m = Math.floor((sec % 3600) / 60);
  const s = sec % 60;
  return d > 0 ? `${d}d ${h}h ${m}m` : `${h}h ${m}m ${s}s`;
}

function esc(str) {
  return String(str).replace(/[&<>"']/g, c => ({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
}

let liveCpuPct = 5;
let audioEnabled = false;
let audioCtx = null;
let lastThreatTotal = -1;
let telemPaused = false;
let lastTelemetryData = null;

function playTone(freq, durSec) {
  if (!audioEnabled) return;
  try {
    if (!audioCtx) audioCtx = new (window.AudioContext || window.webkitAudioContext)();
    if (audioCtx.state === 'suspended') audioCtx.resume();
    const osc = audioCtx.createOscillator();
    const gain = audioCtx.createGain();
    osc.type = 'sine';
    osc.frequency.value = freq;
    gain.gain.setValueAtTime(0.035, audioCtx.currentTime);
    gain.gain.exponentialRampToValueAtTime(0.0001, audioCtx.currentTime + durSec);
    osc.connect(gain);
    gain.connect(audioCtx.destination);
    osc.start();
    osc.stop(audioCtx.currentTime + durSec);
  } catch (_) {}
}

const audioBtn = document.getElementById('btn-audio');
if (audioBtn) {
  audioBtn.addEventListener('click', () => {
    audioEnabled = !audioEnabled;
    audioBtn.textContent = audioEnabled ? 'AUDIO ON' : 'AUDIO OFF';
    audioBtn.classList.toggle('on', audioEnabled);
    if (audioEnabled) playTone(880, 0.08);
  });
}

function applyTelemetry(d) {
  if (!d || d.status === 'initializing') return;
  lastTelemetryData = d;
  if (telemPaused) return;
  liveCpuPct = Number(d.cpu_pct) || 0;

  const pill = document.getElementById('health-pill');
  const dot = document.getElementById('health-dot');
  pill.textContent = d.health;
  pill.className = 'health-pill' + (d.health === 'ELEVATED' ? ' warn' : d.health === 'CRITICAL' ? ' crit' : '');
  dot.style.background = d.health === 'HEALTHY' ? 'var(--ok)' : d.health === 'ELEVATED' ? 'var(--warn)' : 'var(--crit)';
  dot.style.boxShadow = `0 0 12px ${dot.style.background}`;

  document.getElementById('viewer-count').textContent = `${d.vnc_viewers} live viewer${d.vnc_viewers === 1 ? '' : 's'}`;
  document.getElementById('host-meta').textContent = `${d.host} · ${d.os} · kernel ${d.kernel}`;

  document.getElementById('cpu-pct').textContent = `${d.cpu_pct.toFixed(1)}%`;
  document.getElementById('cpu-bar').style.width = `${Math.min(100, d.cpu_pct).toFixed(1)}%`;
  document.getElementById('cpu-sub').textContent = `Load: ${d.load_1m.toFixed(2)} / ${d.load_5m.toFixed(2)} / ${d.load_15m.toFixed(2)}`;
  document.getElementById('core-list').innerHTML = (d.cores || []).map(c => `<span>${esc(c.name)}: ${c.pct.toFixed(1)}%</span>`).join('');

  document.getElementById('ram-pct').textContent = `${d.ram_pct.toFixed(1)}%`;
  document.getElementById('ram-bar').style.width = `${Math.min(100, d.ram_pct).toFixed(1)}%`;
  document.getElementById('ram-sub').textContent = `${d.used_ram_mb} / ${d.total_ram_mb} MB (free ${d.free_ram_mb} MB · cache ${d.cached_mb} MB)`;
  document.getElementById('swap-sub').textContent = `Swap: ${d.swap_used_mb} / ${d.swap_total_mb} MB (${d.swap_pct.toFixed(1)}%)`;

  document.getElementById('disk-pct').textContent = `${d.disk_pct.toFixed(1)}%`;
  document.getElementById('disk-bar').style.width = `${Math.min(100, d.disk_pct).toFixed(1)}%`;
  document.getElementById('disk-sub').textContent = `${d.disk_used_gb.toFixed(2)} / ${d.disk_total_gb.toFixed(2)} GB (avail ${d.disk_free_gb.toFixed(2)} GB)`;
  document.getElementById('disk-io').textContent = `I/O: R ${d.disk_read_kbps.toFixed(1)} KB/s · W ${d.disk_write_kbps.toFixed(1)} KB/s`;

  document.getElementById('sys-uptime').textContent = fmtUptime(d.uptime_sec);
  document.getElementById('srv-sub').textContent = `C++ Server Up: ${fmtUptime(d.server_uptime_sec)}`;
  document.getElementById('req-sub').textContent = `HTTP Requests: ${d.requests_served}`;
  const sec = d.security || {};
  document.getElementById('sec-sub').textContent = `403 Denied: ${sec.unlock_denied || 0} · 429 Blocked: ${sec.unlock_blocked || 0}`;

  const cpuVal = Number(d.cpu_pct) || 0;
  const cpuCtxt = Number(d.ctxt_per_sec) || 0;
  const cpuBpm = cpuVal > 0.05 ? Math.min(185, Math.round(36 + cpuVal * 1.3 + Math.min(24, cpuCtxt / 800))) : 0;
  const cpuAmp = cpuVal > 0.05 ? Math.min(1, 0.32 + (cpuVal / 100) * 0.68) : 0;
  realScopes.cpu.pushSample(cpuBpm, cpuAmp, `${cpuVal.toFixed(1)}% · ${cpuBpm} BPM · ${cpuCtxt} ctxt/s`, cpuVal);

  const ramVal = Number(d.ram_pct) || 0;
  const ramBpm = ramVal > 0 ? Math.min(170, Math.round(30 + ramVal * 1.05)) : 0;
  const ramAmp = ramVal > 0 ? Math.min(1, 0.28 + (ramVal / 100) * 0.72) : 0;
  realScopes.ram.pushSample(ramBpm, ramAmp, `${ramVal.toFixed(1)}% · ${ramBpm} BPM · ${d.used_ram_mb} MB`, ramVal);

  const diskIops = Number(d.disk_iops) || 0;
  const diskKbps = (Number(d.disk_read_kbps) || 0) + (Number(d.disk_write_kbps) || 0);
  const diskAct = diskIops + diskKbps * 0.05;
  const diskBpm = diskAct > 0 ? Math.min(190, Math.round(44 + Math.log10(1 + diskAct) * 48)) : 0;
  const diskAmp = diskAct > 0 ? Math.min(1, 0.38 + Math.log10(1 + diskAct) * 0.24) : 0;
  realScopes.disk.pushSample(diskBpm, diskAmp, diskAct > 0 ? `${diskIops} IOPS · ${diskBpm} BPM` : `IDLE · 0 IOPS`, diskIops > 0 ? Math.min(100, diskIops) : 0);

  const rpm = Number(d.req_per_min) || 0;
  const ens = (d.network || []).find(n => n.iface === 'ens5');
  const netKbps = ens ? ((Number(ens.rx_kbps) || 0) + (Number(ens.tx_kbps) || 0)) : 0;
  const traffic = rpm + netKbps * 3;
  const pulseBpm = traffic > 0 ? Math.min(195, Math.round(38 + Math.log10(1 + traffic) * 38)) : 0;
  const pulseAmp = traffic > 0 ? Math.min(1, 0.32 + Math.log10(1 + traffic) * 0.22) : 0;
  realScopes.pulse.pushSample(pulseBpm, pulseAmp, traffic > 0 ? `${rpm} REQ/MIN · ${pulseBpm} BPM` : `0 REQ/MIN · IDLE`, Math.min(100, rpm / 12));

  document.getElementById('net-list').innerHTML = (d.network || []).map(n => `
    <div class="net-row">
      <strong>${esc(n.iface)}</strong>
      <span>RX ${n.rx_kbps.toFixed(1)} KB/s (${n.rx_mb.toFixed(1)} MB)</span>
      <span>TX ${n.tx_kbps.toFixed(1)} KB/s (${n.tx_mb.toFixed(1)} MB)</span>
    </div>
  `).join('');

  document.getElementById('ports-list').innerHTML = (d.ports || []).map(p => `<span class="chip">:${p}</span>`).join('');
  const tcpChip = document.getElementById('tcp-live-chip');
  if (tcpChip && d.tcp) {
    tcpChip.textContent = `TCP Estab: ${d.tcp.estab || 0} · ${d.tcp.seg_per_sec || 0} seg/s`;
  }

  const svcNames = [
    ['cpp_server', 'C++17 HTTP/WS'],
    ['desktop_vnc', 'Linux X11 + VNC'],
    ['docker', 'Docker Engine'],
    ['prized_agent', 'Prized Agent'],
    ['sshd', 'OpenSSH']
  ];
  document.getElementById('services-list').innerHTML = svcNames.map(([k, label]) => {
    const up = d.services && d.services[k];
    return `<div class="svc-pill ${up ? 'up' : 'down'}"><span>${label}</span><span>${up ? 'UP' : 'DOWN'}</span></div>`;
  }).join('');

  document.getElementById('hw-summary').innerHTML = `
    <div>CPU: ${esc(d.cpu_model)} (${d.cpus} vCPU · ${esc(d.arch)})</div>
    <div>OS: ${esc(d.os)}</div>
    <div>Kernel: ${esc(d.kernel)}</div>
    <div>Engine: ${esc(d.engine)}</div>
  `;

  renderProcTable(d);

  const tTotal = Number(d.threats_total) || 0;
  const tPill = document.getElementById('threat-total-pill');
  const tFeed = document.getElementById('threat-feed');
  if (tPill) tPill.textContent = `${tTotal} INTERCEPTED`;
  if (lastThreatTotal >= 0 && tTotal > lastThreatTotal) playTone(520, 0.06);
  lastThreatTotal = tTotal;
  if (tFeed) {
    const list = d.threats || [];
    if (!list.length) {
      tFeed.innerHTML = `<div class="muted-meta">PERIMETER QUIET // ZERO BLOCKED PROBES SINCE SERVER BOOT (watching live 403/404/408/414/429 events)</div>`;
    } else {
      tFeed.innerHTML = list.map(ev => {
        const tsStr = ev.ts ? new Date(ev.ts * 1000).toLocaleTimeString() : '--:--:--';
        const cls = (ev.code === 404 || ev.code === 408) ? 'threat-row warn' : 'threat-row';
        return `<div class="${cls}">
          <span class="threat-ts">[${esc(tsStr)}]</span>
          <span class="threat-ip">${esc(ev.ip)}</span>
          <span class="threat-path">${esc(ev.method)} ${esc(ev.path)}</span>
          <span class="threat-rule">${ev.code} · ${esc(ev.rule)}</span>
        </div>`;
      }).join('');
    }
  }
}

function renderProcTable(d) {
  if (!d) return;
  const q = ((document.getElementById('proc-filter') || {}).value || '').trim().toLowerCase();
  const list = q ? (d.processes || []).filter(p =>
    (p.name || '').toLowerCase().includes(q) || String(p.pid).includes(q)
  ) : (d.processes || []);
  document.getElementById('procs-total').textContent = `Total kernel tasks: ${d.procs_total} (showing ${list.length} of ${(d.processes || []).length} by RAM)`;
  document.getElementById('proc-tbody').innerHTML = list.length ? list.map(p => `
    <tr>
      <td>${p.pid}</td>
      <td><strong>${esc(p.name)}</strong></td>
      <td>${esc(p.state)}</td>
      <td>${p.threads}</td>
      <td>${p.rss_mb.toFixed(1)} MB</td>
    </tr>
  `).join('') : '<tr><td colspan="5">No matching processes.</td></tr>';
}

const procFilterEl = document.getElementById('proc-filter');
if (procFilterEl) procFilterEl.addEventListener('input', () => renderProcTable(lastTelemetryData));

const pauseBtn = document.getElementById('btn-pause-telem');
if (pauseBtn) {
  pauseBtn.addEventListener('click', () => {
    telemPaused = !telemPaused;
    pauseBtn.textContent = telemPaused ? 'Resume Live' : 'Pause Live';
    playTone(telemPaused ? 440 : 880, 0.05);
    if (!telemPaused && lastTelemetryData) applyTelemetry(lastTelemetryData);
  });
}

const exportBtn = document.getElementById('btn-export-telem');
if (exportBtn) {
  exportBtn.addEventListener('click', () => {
    if (!lastTelemetryData) return;
    const blob = new Blob([JSON.stringify(lastTelemetryData, null, 2)], { type: 'application/json' });
    const a = document.createElement('a');
    a.href = URL.createObjectURL(blob);
    a.download = `guava-telemetry-${Date.now()}.json`;
    a.click();
    setTimeout(() => URL.revokeObjectURL(a.href), 1500);
    playTone(760, 0.05);
  });
}

async function refreshTelemetry() {
  try {
    const res = await fetch('/api/telemetry');
    const d = await res.json();
    applyTelemetry(d);
  } catch (e) {
    document.getElementById('health-pill').textContent = 'OFFLINE';
    document.getElementById('health-pill').className = 'health-pill crit';
  }
}

function updateClock() {
  document.getElementById('clock').textContent = new Date().toLocaleTimeString();
}

// Copy Encrypted Mail
const copyMailBtn = document.getElementById('btn-copy-mail');
if (copyMailBtn) {
  copyMailBtn.addEventListener('click', async () => {
    try {
      await navigator.clipboard.writeText('surajexpert1325@gmail.com');
      copyMailBtn.textContent = 'Copied: surajexpert1325@gmail.com';
      setTimeout(() => { copyMailBtn.textContent = 'Copy Encrypted Mail'; }, 2200);
    } catch (_) {
      copyMailBtn.textContent = 'surajexpert1325@gmail.com';
    }
  });
}

// Live Read-Only Kernel Command Shell (/api/shell)
const tLog = document.getElementById('tactical-log');
const tInput = document.getElementById('tactical-input');
const tForm = document.getElementById('tactical-form');

async function runTacticalCmd(raw) {
  const cmd = String(raw || '').trim();
  if (!cmd || !tLog) return;
  playTone(720, 0.05);
  if (cmd === 'clear') { tLog.textContent = ''; return; }
  tLog.textContent += `\ncyber@guava:~$ ${cmd}\n...`;
  tLog.scrollTop = tLog.scrollHeight;
  try {
    const res = await fetch('/api/shell?cmd=' + encodeURIComponent(cmd));
    const d = await res.json();
    tLog.textContent = tLog.textContent.replace(/\n\.\.\.$/, '') + `\n${d.out || '(no output)'}`;
  } catch (_) {
    tLog.textContent = tLog.textContent.replace(/\n\.\.\.$/, '') + `\n[error] /api/shell unreachable`;
  }
  tLog.scrollTop = tLog.scrollHeight;
}

document.querySelectorAll('.cmd-chip').forEach(btn => {
  btn.addEventListener('click', () => runTacticalCmd(btn.getAttribute('data-cmd')));
});
if (tForm) {
  tForm.addEventListener('submit', e => {
    e.preventDefault();
    runTacticalCmd(tInput.value);
    tInput.value = '';
  });
}

// Live WebCrypto AES-256-GCM Vault Simulation (Encrypt + Decrypt)
async function deriveVaultAesKey(pass, salt, usage) {
  const enc = new TextEncoder();
  const keyMat = await crypto.subtle.importKey('raw', enc.encode(pass || 'default'), 'PBKDF2', false, ['deriveKey']);
  return crypto.subtle.deriveKey(
    { name: 'PBKDF2', salt, iterations: 100000, hash: 'SHA-256' },
    keyMat,
    { name: 'AES-GCM', length: 256 },
    false,
    [usage]
  );
}

const aesBtn = document.getElementById('btn-aes-encrypt');
if (aesBtn) {
  aesBtn.addEventListener('click', async () => {
    const plain = document.getElementById('aes-plain').value || '';
    const pass = document.getElementById('aes-key').value || 'default';
    const outEl = document.getElementById('aes-output');
    try {
      const salt = crypto.getRandomValues(new Uint8Array(16));
      const iv = crypto.getRandomValues(new Uint8Array(12));
      const aesKey = await deriveVaultAesKey(pass, salt, 'encrypt');
      const cipherBuf = await crypto.subtle.encrypt({ name: 'AES-GCM', iv }, aesKey, new TextEncoder().encode(plain));
      const combined = new Uint8Array(salt.length + iv.length + cipherBuf.byteLength);
      combined.set(salt, 0); combined.set(iv, salt.length); combined.set(new Uint8Array(cipherBuf), salt.length + iv.length);
      let bin = ''; for (let i = 0; i < combined.length; i++) bin += String.fromCharCode(combined[i]);
      outEl.textContent = `gAAAA${btoa(bin)}`;
      playTone(760, 0.05);
    } catch (err) {
      outEl.textContent = 'WebCrypto requires HTTPS/localhost context.';
    }
  });
}

const aesDecBtn = document.getElementById('btn-aes-decrypt');
if (aesDecBtn) {
  aesDecBtn.addEventListener('click', async () => {
    let tok = (document.getElementById('aes-plain').value || '').trim();
    const pass = document.getElementById('aes-key').value || 'default';
    const outEl = document.getElementById('aes-output');
    try {
      if (tok.startsWith('gAAAA')) tok = tok.slice(5);
      const raw = atob(tok);
      const bytes = new Uint8Array(raw.length);
      for (let i = 0; i < raw.length; i++) bytes[i] = raw.charCodeAt(i);
      if (bytes.length < 29) { outEl.textContent = 'Paste a valid gAAAA... token in Payload box to decrypt.'; return; }
      const aesKey = await deriveVaultAesKey(pass, bytes.slice(0, 16), 'decrypt');
      const pbuf = await crypto.subtle.decrypt({ name: 'AES-GCM', iv: bytes.slice(16, 28) }, aesKey, bytes.slice(28));
      outEl.textContent = new TextDecoder().decode(pbuf);
      playTone(880, 0.05);
    } catch (_) {
      outEl.textContent = 'Decryption failed (wrong key or invalid gAAAA ciphertext).';
    }
  });
}

const aesCopyBtn = document.getElementById('btn-aes-copy');
if (aesCopyBtn) {
  aesCopyBtn.addEventListener('click', async () => {
    try {
      await navigator.clipboard.writeText(document.getElementById('aes-output').textContent || '');
      aesCopyBtn.textContent = 'Copied!';
      setTimeout(() => { aesCopyBtn.textContent = 'Copy'; }, 1500);
    } catch (_) {}
  });
}

async function refreshUptime() {
  try {
    const res = await fetch('/api/uptime');
    const data = await res.json();
    const m = (data.monitors || [])[0];
    if (!m) return;
    const pill = document.getElementById('uptime-pill');
    const isUp = m.status === 2;
    pill.textContent = m.status_text || (isUp ? 'UP' : 'DOWN');
    pill.className = 'svc-pill ' + (isUp ? 'up' : 'down');
    document.getElementById('uptime-meta').textContent = `${m.name} · checked every ${Math.round(m.interval_sec / 60)}m`;

    document.getElementById('uptime-sla-grid').innerHTML = `
      <div class="sla-box"><span>24h Uptime</span><strong>${esc(m.ratios.h24)}%</strong></div>
      <div class="sla-box"><span>7d Uptime</span><strong>${esc(m.ratios.d7)}%</strong></div>
      <div class="sla-box"><span>30d Uptime</span><strong>${esc(m.ratios.d30)}%</strong></div>
      <div class="sla-box"><span>Avg Latency</span><strong style="color:var(--c2)">${m.avg_ms} ms</strong></div>
    `;

    const rts = (m.response_times || []).slice().reverse();
    const maxRt = Math.max(100, ...rts.map(x => x.value));
    document.getElementById('uptime-sparkline').innerHTML = rts.map(x => {
      const h = Math.max(14, Math.round((x.value / maxRt) * 100));
      return `<div class="spark-bar" style="height:${h}%" title="${x.value} ms"></div>`;
    }).join('');

    document.getElementById('uptime-logs').innerHTML = (m.logs || []).slice(0, 3).map(l => {
      const badge = l.type === 2 ? 'UP' : (l.type === 1 ? 'DOWN' : 'EVENT');
      const mins = Math.round((l.duration || 0) / 60);
      return `<div>[${badge}] ${esc(l.detail)} · duration ${mins}m</div>`;
    }).join('');
  } catch (_) {}
}

// 100% Real-Data Live CRT ECG Sweep Monitor (ZERO Math.random, ZERO fake idle beats)
// Speed (BPM) and QRS spike height come directly from /proc & live server telemetry.
// When activity is 0 (e.g. 0 IOPS), it draws a true clean flatline.
function ecgWave(phase) {
  const p = phase - Math.floor(phase);
  // Deterministic medical P-Q-R-S-T cardiac complex
  if (p >= 0.08 && p < 0.18) {
    const t = (p - 0.08) / 0.10;
    return 0.18 * Math.sin(t * Math.PI);
  }
  if (p >= 0.22 && p < 0.25) {
    return -0.18 * ((p - 0.22) / 0.03);
  }
  if (p >= 0.25 && p < 0.285) {
    return -0.18 + 1.18 * ((p - 0.25) / 0.035);
  }
  if (p >= 0.285 && p < 0.32) {
    return 1.0 - 1.28 * ((p - 0.285) / 0.035);
  }
  if (p >= 0.32 && p < 0.355) {
    return -0.28 * (1 - (p - 0.32) / 0.035);
  }
  if (p >= 0.48 && p < 0.65) {
    const t = (p - 0.48) / 0.17;
    return 0.26 * Math.sin(t * Math.PI);
  }
  return 0;
}

function createRealScope(canvasId, baseColor) {
  const canvas = document.getElementById(canvasId);
  const ctx = canvas ? canvas.getContext('2d') : null;
  const W = canvas ? canvas.width : 320;
  const H = canvas ? canvas.height : 62;
  const trace = new Float32Array(W);
  const stamp = new Float32Array(W);

  let targetBpm = 0;
  let currentBpm = 0;
  let targetAmp = 0;
  let currentAmp = 0;
  let label = 'SYNCING...';
  let activeColor = baseColor;

  let headX = 0;
  let phase = 0;
  let clockMs = 0;
  let lastFrame = performance.now();
  const pxPerSec = 92; // constant clinical ECG sweep speed (high BPM = packed peaks!)
  const gapPx = 18;

  function step(now) {
    requestAnimationFrame(step);
    if (!ctx || document.hidden) { lastFrame = now; return; }
    const dtMs = now - lastFrame;
    if (dtMs < 28) return; // ~33 FPS silky smooth, ultra-light CPU
    const dt = Math.min(0.1, dtMs / 1000);
    lastFrame = now;
    clockMs += dt * 1000;

    // Smooth transition toward real reported rate/amplitude (no fake random jitter)
    currentBpm += (targetBpm - currentBpm) * Math.min(1, dt * 4);
    currentAmp += (targetAmp - currentAmp) * Math.min(1, dt * 4);
    if (targetBpm === 0 && currentBpm < 1) { currentBpm = 0; currentAmp = 0; }

    const advance = dt * pxPerSec;
    const steps = Math.max(1, Math.round(advance));
    const subDt = dt / steps;

    for (let s = 0; s < steps; s++) {
      if (currentBpm > 0) {
        phase = (phase + (currentBpm / 60) * subDt) % 1;
        trace[headX] = ecgWave(phase) * currentAmp;
      } else {
        trace[headX] = 0;
      }
      stamp[headX] = clockMs;
      headX = (headX + 1) % W;
    }

    draw();
  }

  function draw() {
    ctx.clearRect(0, 0, W, H);
    const midY = Math.round(H * 0.67);
    const rise = H * 0.56;

    // Faint reference baseline
    ctx.strokeStyle = 'rgba(255,255,255,0.06)';
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(0, midY);
    ctx.lineTo(W, midY);
    ctx.stroke();

    // Draw trailing older segment then bright glowing recent segment with clean erase gap
    const sweepEnd = headX;
    const gapEnd = (sweepEnd + gapPx) % W;

    function strokeSegment(startX, count, alpha, glow) {
      if (count < 2) return;
      ctx.save();
      ctx.globalAlpha = alpha;
      ctx.strokeStyle = activeColor;
      ctx.lineWidth = glow ? 2.1 : 1.5;
      ctx.lineJoin = 'round';
      ctx.lineCap = 'round';
      ctx.shadowBlur = glow ? 10 : 0;
      ctx.shadowColor = activeColor;

      ctx.beginPath();
      let prevX = -1;
      for (let i = 0; i < count; i++) {
        const idx = (startX + i) % W;
        const y = midY - trace[idx] * rise;
        if (i === 0 || idx < prevX) {
          if (i > 0) {
            ctx.stroke();
            ctx.beginPath();
          }
          ctx.moveTo(idx, y);
        } else {
          ctx.lineTo(idx, y);
        }
        prevX = idx;
      }
      ctx.stroke();
      ctx.restore();
    }

    const totalLen = W - gapPx;
    const tailLen = Math.floor(totalLen * 0.52);
    const freshLen = totalLen - tailLen;

    // Older dimmer phosphor half
    strokeSegment(gapEnd, tailLen, 0.36, false);
    // Bright glowing active half
    strokeSegment((gapEnd + tailLen) % W, freshLen, 1.0, true);

    // Laser phosphor sweep tip
    const tipX = (sweepEnd - 1 + W) % W;
    const tipY = midY - trace[tipX] * rise;
    ctx.save();
    ctx.fillStyle = activeColor;
    ctx.globalAlpha = 0.32;
    ctx.beginPath();
    ctx.arc(tipX, tipY, 5.5, 0, Math.PI * 2);
    ctx.fill();
    ctx.globalAlpha = 1;
    ctx.fillStyle = '#ffffff';
    ctx.shadowBlur = 10;
    ctx.shadowColor = activeColor;
    ctx.beginPath();
    ctx.arc(tipX, tipY, 2.3, 0, Math.PI * 2);
    ctx.fill();
    ctx.restore();

    // Crisp HUD pill in top-right
    ctx.save();
    ctx.font = 'bold 10px Consolas, monospace';
    const textW = ctx.measureText(label).width;
    const padX = 6;
    const boxW = textW + padX * 2;
    ctx.fillStyle = 'rgba(4, 7, 14, 0.80)';
    ctx.strokeStyle = 'rgba(255, 255, 255, 0.14)';
    ctx.lineWidth = 1;
    ctx.fillRect(W - boxW - 5, 4, boxW, 16);
    ctx.strokeRect(W - boxW - 5, 4, boxW, 16);
    ctx.fillStyle = activeColor;
    ctx.textAlign = 'right';
    ctx.fillText(label, W - 5 - padX, 15);
    ctx.restore();
  }

  requestAnimationFrame(step);

  return {
    pushSample(bpm, amp, realLabel, alertPct) {
      targetBpm = Math.max(0, Number(bpm) || 0);
      targetAmp = Math.max(0, Math.min(1, Number(amp) || 0));
      label = realLabel;
      if (alertPct >= 85) activeColor = '#ff3b6b';
      else if (alertPct >= 68) activeColor = '#ffbe0b';
      else activeColor = baseColor;
    }
  };
}

const realScopes = {
  cpu: createRealScope('cpu-ecg', '#00f5d4'),
  ram: createRealScope('ram-ecg', '#ff007f'),
  disk: createRealScope('disk-ecg', '#3a86ff'),
  pulse: createRealScope('pulse-ecg', '#00ff9d')
};

async function refreshGithub() {
  try {
    const res = await fetch('/api/github');
    const g = await res.json();
    if (!g.login) return;
    document.getElementById('gh-meta').textContent = `@${g.login} · live GitHub API sync`;
    document.getElementById('gh-kpis').innerHTML = `
      <span class="chip">${g.public_repos} Public Repos</span>
      <span class="chip">${g.total_stars} Total Stars</span>
      <span class="chip">${g.followers} Followers</span>
    `;
    document.getElementById('gh-top-repos').innerHTML = (g.top_repos || []).map(r => `
      <div class="gh-repo-card">
        <a href="${esc(r.url)}" target="_blank" rel="noopener">${esc(r.name)}</a>
        <p>${esc(r.desc || 'Security / systems repository')}</p>
        <div class="gh-repo-foot">${esc(r.lang)} · ★ ${r.stars} · updated ${esc(r.updated)}</div>
      </div>
    `).join('');
  } catch (_) {}
}

const contactForm = document.getElementById('contact-form');
if (contactForm) {
  contactForm.addEventListener('submit', async e => {
    e.preventDefault();
    const st = document.getElementById('contact-status');
    const btn = document.getElementById('btn-send-dispatch');
    btn.disabled = true;
    st.textContent = 'Transmitting...';
    try {
      const res = await fetch('/api/contact', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({
          sender: document.getElementById('c-sender').value,
          contact: document.getElementById('c-contact').value,
          message: document.getElementById('c-message').value
        })
      });
      const d = await res.json();
      if (res.ok && d.ok) {
        st.textContent = 'Delivered to Private Vault Inbox!';
        contactForm.reset();
      } else {
        st.textContent = d.error || 'Failed to send.';
      }
    } catch (_) {
      st.textContent = 'Network error.';
    } finally {
      btn.disabled = false;
    }
  });
}

// Live RTT Latency Tester (/api/ping) + Real Browser RTT Sparkline
const rttHistory = [];
async function measurePing() {
  const pill = document.getElementById('rtt-pill');
  const btn = document.getElementById('btn-ping-node');
  const barsEl = document.getElementById('rtt-bars');
  try {
    const t0 = performance.now();
    const res = await fetch('/api/ping', { cache: 'no-store' });
    await res.json();
    const rtt = Math.max(1, Math.round(performance.now() - t0));
    rttHistory.push(rtt);
    if (rttHistory.length > 18) rttHistory.shift();
    const avg = Math.round(rttHistory.reduce((a, b) => a + b, 0) / rttHistory.length);
    if (pill) pill.textContent = `RTT ${rtt} ms`;
    if (btn) btn.textContent = `Node RTT: ${rtt} ms (avg ${avg})`;
    if (barsEl) {
      const mx = Math.max(50, ...rttHistory);
      barsEl.innerHTML = rttHistory.map(v => {
        const h = Math.max(3, Math.round((v / mx) * 18));
        const col = v > 300 ? '#ff3b6b' : v > 150 ? '#ffbe0b' : 'var(--c2)';
        return `<span class="rtt-bar" style="height:${h}px;background:${col}" title="${v} ms"></span>`;
      }).join('');
    }
  } catch (_) {
    if (pill) pill.textContent = 'RTT ERR';
  }
}
const pingBtn = document.getElementById('btn-ping-node');
if (pingBtn) pingBtn.addEventListener('click', () => { playTone(980, 0.05); measurePing(); });

// Scroll-spy + Back-to-Top button
const topBtn = document.getElementById('btn-top');
if (topBtn) topBtn.addEventListener('click', () => window.scrollTo({ top: 0, behavior: 'smooth' }));
const navLinks = Array.from(document.querySelectorAll('.nav-links a'));
window.addEventListener('scroll', () => {
  const y = window.scrollY || 0;
  if (topBtn) topBtn.classList.toggle('show', y > 450);
  let activeHref = '';
  for (const a of navLinks) {
    const sec = document.querySelector(a.getAttribute('href'));
    if (sec && sec.getBoundingClientRect().top <= 160) activeHref = a.getAttribute('href');
  }
  navLinks.forEach(a => a.classList.toggle('active', a.getAttribute('href') === activeHref));
}, { passive: true });

// Lightweight 3D Hologram Core (CPU-Synced, Drag-to-Rotate)
(function initHoloCore() {
  const canvas = document.getElementById('holo-canvas');
  if (!canvas) return;
  const ctx = canvas.getContext('2d');
  const W = canvas.width, H = canvas.height;
  let mode = 'core';
  let rotX = 0.45, rotY = 0.0;
  let drag = false, lastX = 0, lastY = 0;

  document.querySelectorAll('[data-holo-mode]').forEach(b => {
    b.addEventListener('click', () => {
      mode = b.getAttribute('data-holo-mode');
      document.querySelectorAll('[data-holo-mode]').forEach(x => x.classList.remove('active'));
      b.classList.add('active');
      playTone(660, 0.05);
    });
  });

  canvas.addEventListener('pointerdown', e => { drag = true; lastX = e.clientX; lastY = e.clientY; });
  window.addEventListener('pointerup', () => { drag = false; });
  window.addEventListener('pointermove', e => {
    if (!drag) return;
    rotY += (e.clientX - lastX) * 0.012;
    rotX += (e.clientY - lastY) * 0.012;
    lastX = e.clientX; lastY = e.clientY;
  });

  function proj(x, y, z) {
    const cy = Math.cos(rotY), sy = Math.sin(rotY);
    const cx = Math.cos(rotX), sx = Math.sin(rotX);
    const x1 = x * cy - z * sy;
    const z1 = x * sy + z * cy;
    const y2 = y * cx - z1 * sx;
    const z2 = y * sx + z1 * cx;
    const sc = 190 / (4.2 + z2);
    return { x: W / 2 + x1 * sc, y: H / 2 + y2 * sc, z: z2 };
  }

  let lastDraw = performance.now();
  function frame(now) {
    requestAnimationFrame(frame);
    if (document.hidden || now - lastDraw < 32) return;
    const dt = (now - lastDraw) / 1000;
    lastDraw = now;
    if (!drag) {
      const speed = 0.55 + Math.min(2.2, liveCpuPct * 0.025);
      rotY += dt * speed;
      rotX += dt * speed * 0.35;
    }

    ctx.clearRect(0, 0, W, H);
    const color = liveCpuPct >= 80 ? '#ff3b6b' : liveCpuPct >= 50 ? '#ffbe0b' : '#00f5d4';

    if (mode === 'core') {
      const rings = 6, segs = 14;
      ctx.strokeStyle = color;
      for (let i = 1; i < rings; i++) {
        const phi = (i / rings) * Math.PI;
        ctx.beginPath();
        for (let j = 0; j <= segs; j++) {
          const th = (j / segs) * Math.PI * 2;
          const p = proj(1.35 * Math.sin(phi) * Math.cos(th), 1.35 * Math.cos(phi), 1.35 * Math.sin(phi) * Math.sin(th));
          if (j === 0) ctx.moveTo(p.x, p.y); else ctx.lineTo(p.x, p.y);
        }
        ctx.globalAlpha = 0.45;
        ctx.lineWidth = 1.1;
        ctx.stroke();
      }
      ctx.strokeStyle = '#ff007f';
      for (let j = 0; j < 8; j++) {
        const th = (j / 8) * Math.PI;
        ctx.beginPath();
        for (let i = 0; i <= 20; i++) {
          const phi = (i / 20) * Math.PI * 2;
          const p = proj(1.35 * Math.sin(phi) * Math.cos(th), 1.35 * Math.cos(phi), 1.35 * Math.sin(phi) * Math.sin(th));
          if (i === 0) ctx.moveTo(p.x, p.y); else ctx.lineTo(p.x, p.y);
        }
        ctx.globalAlpha = 0.42;
        ctx.stroke();
      }
    } else if (mode === 'torus') {
      ctx.strokeStyle = color;
      ctx.lineWidth = 1.5;
      ctx.beginPath();
      const steps = 140;
      for (let i = 0; i <= steps; i++) {
        const t = (i / steps) * Math.PI * 2;
        const r = 0.95 + 0.42 * Math.cos(3 * t);
        const p = proj(r * Math.cos(2 * t), 0.55 * Math.sin(3 * t), r * Math.sin(2 * t));
        if (i === 0) ctx.moveTo(p.x, p.y); else ctx.lineTo(p.x, p.y);
      }
      ctx.globalAlpha = 0.85;
      ctx.stroke();
    } else {
      const pts = [];
      for (let x = -1; x <= 1; x++) {
        for (let y = -1; y <= 1; y++) {
          for (let z = -1; z <= 1; z++) {
            pts.push(proj(x * 0.95, y * 0.95, z * 0.95));
          }
        }
      }
      pts.sort((a, b) => b.z - a.z);
      for (const p of pts) {
        const alpha = Math.max(0.2, Math.min(1, (2.2 - p.z) / 3.2));
        ctx.fillStyle = p.z < 0 ? color : '#3a86ff';
        ctx.globalAlpha = alpha;
        ctx.beginPath();
        ctx.arc(p.x, p.y, 2.8, 0, Math.PI * 2);
        ctx.fill();
      }
    }
    ctx.globalAlpha = 1;
    ctx.fillStyle = '#92a4c5';
    ctx.font = '10px Consolas, monospace';
    ctx.fillText(`MODE: ${mode.toUpperCase()} · CPU SYNC: ${liveCpuPct.toFixed(1)}%`, 8, H - 8);
  }
  requestAnimationFrame(frame);
})();

// WebSocket Push Telemetry (/ws/telemetry) with HTTP polling fallback
let wsTelemetry = null;
let wsConnected = false;
let wsRetryTimer = null;

function connectTelemetryWS() {
  if (wsTelemetry && (wsTelemetry.readyState === WebSocket.OPEN || wsTelemetry.readyState === WebSocket.CONNECTING)) return;
  if (wsRetryTimer) { clearTimeout(wsRetryTimer); wsRetryTimer = null; }
  const wsPill = document.getElementById('ws-pill');
  try {
    const proto = window.location.protocol === 'https:' ? 'wss:' : 'ws:';
    const ws = new WebSocket(`${proto}//${window.location.host}/ws/telemetry`);
    wsTelemetry = ws;
    ws.onopen = () => {
      wsConnected = true;
      if (wsPill) { wsPill.textContent = 'WS 1s LIVE'; wsPill.classList.add('live'); }
    };
    ws.onmessage = e => {
      try {
        const d = JSON.parse(e.data);
        applyTelemetry(d);
      } catch (_) {}
    };
    ws.onclose = () => {
      wsConnected = false;
      if (wsTelemetry === ws) wsTelemetry = null;
      if (wsPill) { wsPill.textContent = 'HTTP'; wsPill.classList.remove('live'); }
      if (!wsRetryTimer) {
        wsRetryTimer = setTimeout(() => {
          wsRetryTimer = null;
          if (!document.hidden) connectTelemetryWS();
        }, 4000);
      }
    };
    ws.onerror = () => { try { ws.close(); } catch (_) {} };
  } catch (_) {}
}

checkAuthState();
refreshTelemetry();
connectTelemetryWS();
measurePing();
refreshUptime();
refreshGithub();
updateClock();
runTacticalCmd('whoami');
setInterval(() => { if (!document.hidden && !wsConnected) refreshTelemetry(); }, 2500);
setInterval(() => { if (!document.hidden) measurePing(); }, 15000);
setInterval(() => { if (!document.hidden) refreshUptime(); }, 30000);
setInterval(() => { if (!document.hidden) refreshGithub(); }, 300000);
setInterval(() => { if (!document.hidden) updateClock(); }, 1000);
document.addEventListener('visibilitychange', () => {
  if (!document.hidden) {
    refreshTelemetry();
    refreshUptime();
    if (!wsConnected) connectTelemetryWS();
  }
});
