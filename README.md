# Guava Cyber Hub (C++17 Server + Stealth Vault + Cyber Control + Multi-App OTA)

Offline-ready C++17 single-binary HTTP + WebSocket server powering:
- **Public Portfolio (`public/`)**: System telemetry WebSocket (`/ws/telemetry`), Threat Interception Matrix, live X11 view-only VNC bridge (`/websockify`), and read-only Linux shell.
- **Stealth Vault Hub (`vault/index.html`, `upload.html`, `ops.html`, `ghost.html`)**: 40-minute gated storage, video streaming (`Range`), burn notes, and inbox.
- **Cyber Control Panel (`vault/control.html`)**: Interactive VNC (`5901`), Start/Stop VNC, and 3x3 hardware/control matrix + REST/WS Control APIs (`/api/control/*`).
- **Apps OTA Hub (`vault/apps.html`)**: Multi-app APK & dataset OTA manager (`/api/apps/*`, `/apps/<slug>/ota-manifest.json`, `/metro/ota-manifest.json`).

## Build & Run (Ubuntu / Debian)
```bash
g++ -O3 -Wall -Wextra -Werror -std=c++17 -pthread server.cpp -lsqlite3 -o server
./server 28299 ./public
```

## Required Runtime Secret Files (`chmod 600`)
Create these files in `/home/cyber/` (never commit secrets to Git):
- `/home/cyber/.portfolio-admin-secret`
- `/home/cyber/.portfolio-vault-secret`
- `/home/cyber/.portfolio-control-secret`
- `/home/cyber/.portfolio-apps-secret`
