<?php
declare(strict_types=1);

$PRIMARY = 'https://guava.tail5131db.ts.net';
$BACKUP  = 'https://cyberexpert29.alwaysdata.net';
$CACHE_FILE = sys_get_temp_dir() . '/guava_gw_health_v1.json';
$CACHE_TTL = 8; // seconds between real health probes to primary node

function probe_guava(string $primary, string $cacheFile, int $ttl, bool $force = false): array {
    $now = time();
    if (!$force && is_file($cacheFile)) {
        $raw = @file_get_contents($cacheFile);
        if ($raw !== false) {
            $cached = @json_decode($raw, true);
            if (is_array($cached) && isset($cached['checked_at']) && ($now - (int)$cached['checked_at']) < $ttl) {
                $cached['cache_age_sec'] = $now - (int)$cached['checked_at'];
                return $cached;
            }
        }
    }

    $ch = curl_init($primary . '/api/telemetry');
    curl_setopt_array($ch, [
        CURLOPT_RETURNTRANSFER => true,
        CURLOPT_CONNECTTIMEOUT => 2,
        CURLOPT_TIMEOUT => 2,
        CURLOPT_FOLLOWLOCATION => false,
        CURLOPT_HTTPHEADER => ['Accept: application/json'],
    ]);
    $t0 = microtime(true);
    $body = curl_exec($ch);
    $code = (int)curl_getinfo($ch, CURLINFO_HTTP_CODE);
    $ms = (int)round((microtime(true) - $t0) * 1000);
    curl_close($ch);

    $data = ($code === 200 && is_string($body)) ? @json_decode($body, true) : null;
    $online = ($code === 200 && is_array($data) && isset($data['health']));
    $cpu = $online && isset($data['cpu_pct']) ? (float)$data['cpu_pct'] : null;
    $ram = $online && isset($data['ram_pct']) ? (float)$data['ram_pct'] : null;
    $health = $online ? (string)$data['health'] : 'OFFLINE';
    $overloaded = ($online && (($cpu !== null && $cpu >= 95.0) || ($ram !== null && $ram >= 96.0)));

    $state = [
        'checked_at' => $now,
        'cache_age_sec' => 0,
        'cache_ttl_sec' => $ttl,
        'primary_online' => $online,
        'primary_overloaded' => $overloaded,
        'primary_http_code' => $code,
        'probe_ms' => $ms,
        'primary_health' => $health,
        'primary_cpu_pct' => $cpu,
        'primary_ram_pct' => $ram,
    ];
    @file_put_contents($cacheFile, json_encode($state), LOCK_EX);
    return $state;
}

$reqUri = $_SERVER['REQUEST_URI'] ?? '/';
$parts = parse_url($reqUri);
$path = $parts['path'] ?? '/';
$query = isset($parts['query']) && $parts['query'] !== '' ? ('?' . $parts['query']) : '';
$forceRefresh = isset($_GET['refresh']) && $_GET['refresh'] === '1';
$forceMirror  = isset($_GET['mirror']) && $_GET['mirror'] === '1';

$st = probe_guava($PRIMARY, $CACHE_FILE, $CACHE_TTL, $forceRefresh);
$usePrimary = ($st['primary_online'] && !$st['primary_overloaded'] && !$forceMirror);

if ($path === '/lb-status' || $path === '/api/gateway') {
    header('Content-Type: application/json; charset=utf-8');
    header('Cache-Control: no-store');
    echo json_encode([
        'role' => 'Alwaysdata Smart Failover & Health-Check Gateway',
        'gateway_node' => 'alwaysdata',
        'primary' => $PRIMARY,
        'backup' => $BACKUP,
        'active_target' => $usePrimary ? $PRIMARY : $BACKUP,
        'failover_active' => !$usePrimary,
        'primary_online' => $st['primary_online'],
        'primary_overloaded' => $st['primary_overloaded'],
        'primary_health' => $st['primary_health'],
        'primary_cpu_pct' => $st['primary_cpu_pct'],
        'primary_ram_pct' => $st['primary_ram_pct'],
        'probe_ms' => $st['probe_ms'],
        'cache_age_sec' => $st['cache_age_sec'],
        'cache_ttl_sec' => $st['cache_ttl_sec'],
    ], JSON_PRETTY_PRINT | JSON_UNESCAPED_SLASHES);
    exit;
}

if ($usePrimary) {
    header('Cache-Control: no-store');
    header('X-Gateway-Node: guava-primary');
    header('Location: ' . $PRIMARY . $path . $query, true, 302);
    exit;
}

// Failover or Mirror Mode -> serve Alwaysdata local backup portfolio
header('Cache-Control: no-store');
header('X-Gateway-Node: alwaysdata-failover');
$reason = $forceMirror
    ? 'MIRROR MODE ACTIVE — Viewing Alwaysdata Backup Node'
    : ($st['primary_overloaded']
        ? 'FAILOVER ACTIVE — Primary Node (guava) High Load, Served by Alwaysdata Backup'
        : 'FAILOVER ACTIVE — Primary Node (guava) Offline/Restarting, Served by Alwaysdata Backup');

$banner = '<div id="gw-failover-bar" style="position:sticky;top:0;z-index:99999;background:#0a0f1d;border-bottom:1px solid #ffbe0b;color:#ffbe0b;font-family:Consolas,monospace;font-size:12px;padding:8px 14px;display:flex;justify-content:space-between;align-items:center;gap:10px;flex-wrap:wrap">'
    . '<span>&#9889; ' . htmlspecialchars($reason, ENT_QUOTES, 'UTF-8') . '</span>'
    . '<span style="display:flex;gap:10px;align-items:center">'
    . '<a href="/lb-status" style="color:#00f5d4;text-decoration:none;border:1px solid rgba(0,245,212,0.4);padding:2px 8px;border-radius:6px">LB Status</a>'
    . ($forceMirror ? '<a href="/" style="color:#00ff9d;text-decoration:none;border:1px solid rgba(0,255,157,0.4);padding:2px 8px;border-radius:6px">Switch to Live Primary (guava)</a>' : '')
    . '</span></div>'
    . ($forceMirror ? '' : '<script>setInterval(async()=>{try{const r=await fetch("/lb-status?refresh=1");const d=await r.json();if(d.primary_online&&!d.primary_overloaded)location.href=d.primary;}catch(_){}},10000);</script>');

$portfolioFile = __DIR__ . '/portfolio.html';
if (is_file($portfolioFile)) {
    $html = file_get_contents($portfolioFile);
    if ($html !== false) {
        if (stripos($html, '<body') !== false) {
            $html = preg_replace('/(<body[^>]*>)/i', '$1' . $banner, $html, 1);
        } else {
            $html = $banner . $html;
        }
        header('Content-Type: text/html; charset=utf-8');
        echo $html;
        exit;
    }
}

header('Content-Type: text/html; charset=utf-8');
echo '<!doctype html><html><body style="background:#06080f;color:#eef4ff;font-family:monospace;padding:2rem">'
    . $banner
    . '<h1>SURAJ // CYBER.EXPERT (Alwaysdata Failover Node)</h1>'
    . '<p>Primary node guava is temporarily unavailable. Auto-reconnecting every 10 seconds...</p>'
    . '</body></html>';
