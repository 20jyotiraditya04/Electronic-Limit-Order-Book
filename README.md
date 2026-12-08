
# Electronic Limit Order Book (ELOB) & Real-Time Trading Arena

A low-latency **C++20 Electronic Limit Order Book (ELOB)** matching engine paired with a **gRPC** transport layer, a **Python / FastAPI** WebSocket bridge with automated AI market-making agents, and a real-time web trading terminal.

> **Live Deployment:** Hosted 24/7 on Oracle Cloud Infrastructure (Ubuntu 24.04) behind Caddy reverse proxy at `http://137.23.42.4`.

---

## Architecture

```text
┌─────────────────────────────┐      WebSockets / HTTP      ┌──────────────────────────────┐
│   Web Trading Terminal      │ ◄─────────────────────────► │   FastAPI Bridge & AI Agents │
│   (Depth Ladder & Chart)    │                             │   (Python 3.12 + Uvicorn)    │
└─────────────────────────────┘                             └──────────────┬───────────────┘
                                                                           │ gRPC (Protobuf)
                                                                           ▼
                                                            ┌──────────────────────────────┐
                                                            │   ELOB Matching Engine       │
                                                            │   (C++20 Core Engine)        │
                                                            └──────────────────────────────┘
```

## Core Components

- **C++20 Matching Engine (elob_server):** High-throughput price-time priority limit order book supporting limit/market order matching, partial fills, cancellations, and live L2 order book depth snapshots over gRPC (proto/order_entry.proto).

- **gRPC & Protocol Buffers Layer:** Strongly typed binary RPC interface (order_entry.proto) generating both C++ server stubs and Python client stubs for sub-millisecond IPC.

- **Python / FastAPI Arena Bridge (arena/bridge.py):** Connects to the C++ gRPC server, orchestrates autonomous liquidity/market-making agents, and broadcasts real-time book updates and trade executions over WebSockets (WS LIVE).

- **Reverse Proxy & Process Management:** Configured for production deployment using Caddy (:80 -> 127.0.0.1:8000) and systemd daemons (elob-engine.service, elob-arena.service).

## Tech Stack

| Layer | Technologies |
|---|---|
| Matching Engine | C++20, CMake, OpenSSL, POSIX Threads (pthread) |
| RPC & Serialization | gRPC, Protocol Buffers (protoc) |
| Backend & Agents | Python 3.12, FastAPI, Uvicorn, WebSockets, Pydantic, grpcio |
| Frontend | HTML5, CSS3, Vanilla JavaScript (Live L2 Depth Ladder & Trade Tape) |
| Infrastructure | Ubuntu 24.04 LTS, Caddy Reverse Proxy, systemd |

## Project Structure

```text
Electronic-Limit-Order-Book/
├── proto/
│   └── order_entry.proto       # gRPC service & message definitions
├── src/
│   └── elob_server.cpp         # C++20 matching engine & gRPC server entrypoint
├── arena/
│   ├── bridge.py               # FastAPI server, WebSocket broadcaster & AI agents
│   └── ...                     # Frontend static assets & UI files
├── CMakeLists.txt              # CMake build configuration for elob_server
└── README.md
```

## Local Build & Quick Start

### 1. Prerequisites

Ensure you have a C++20 compiler (g++ 11+ or clang++ 14+), CMake (3.20+), Protobuf / gRPC C++ libraries, and Python 3.10+.

**Ubuntu / Debian:**

```bash
sudo apt update && sudo apt install -y \
  git build-essential cmake protobuf-compiler libprotobuf-dev \
  libgrpc++-dev protobuf-compiler-grpc libssl-dev \
  python3 python3-venv
```

**macOS (Homebrew):**

```bash
brew install cmake protobuf grpc openssl python
```

### 2. Clone & Compile the C++20 Engine

```bash
git clone [https://github.com/20jyotiraditya04/Electronic-Limit-Order-Book.git](https://github.com/20jyotiraditya04/Electronic-Limit-Order-Book.git)
cd Electronic-Limit-Order-Book

# Generate C++ Protobuf & gRPC sources
mkdir -p generated
protoc -I=proto --cpp_out=generated --grpc_out=generated \
  --plugin=protoc-gen-grpc=$(which grpc_cpp_plugin) proto/order_entry.proto

# Build the release binary
rm -rf build
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target elob_server -j$(nproc 2>/dev/null || sysctl -n hw.ncpu)
```

### 3. Set Up the Python Bridge & gRPC Stubs

```bash
python3 -m venv arena/.venv
source arena/.venv/bin/activate
pip install grpcio grpcio-tools websockets fastapi uvicorn pydantic

# Generate Python Protobuf & gRPC stubs
python -m grpc_tools.protoc -I=proto \
  --python_out=arena --grpc_python_out=arena proto/order_entry.proto
```

### 4. Run the Stack Locally

Open two terminals:

**Terminal 1 — Start the C++ Matching Engine:**

```bash
./build/elob_server
```

**Terminal 2 — Start the FastAPI WebSocket Arena:**

```bash
source arena/.venv/bin/activate
uvicorn bridge:app --host 127.0.0.1 --port 8000 --app-dir arena
```

Open http://127.0.0.1:8000 in your browser and verify that the connection indicator reads WS LIVE.

## Production Deployment (Ubuntu + systemd + Caddy)

To deploy on an Ubuntu 24.04 cloud VM (including low-memory 1 GB RAM instances using a 4 GB swap file and -j1 compilation):

### 1. Systemd Service Units

Create `/etc/systemd/system/elob-engine.service`:

```ini
[Unit]
Description=ELOB C++20 Matching Engine
After=network.target

[Service]
User=ubuntu
WorkingDirectory=/home/ubuntu/elob
ExecStart=/home/ubuntu/elob/build/elob_server
Restart=always
RestartSec=2

[Install]
WantedBy=multi-user.target
```

Create `/etc/systemd/system/elob-arena.service`:

```ini
[Unit]
Description=ELOB Web Bridge & AI Agents
After=elob-engine.service
Requires=elob-engine.service

[Service]
User=ubuntu
WorkingDirectory=/home/ubuntu/elob
ExecStart=/home/ubuntu/elob/arena/.venv/bin/uvicorn bridge:app --host 127.0.0.1 --port 8000 --app-dir /home/ubuntu/elob/arena
Restart=always
RestartSec=2

[Install]
WantedBy=multi-user.target
```

### 2. Caddy Reverse Proxy (/etc/caddy/Caddyfile)

```caddyfile
:80 {
    reverse_proxy 127.0.0.1:8000
}
```

### 3. Enable & Start Services

```bash
sudo systemctl daemon-reload
sudo systemctl enable --now elob-engine elob-arena
sudo systemctl reload caddy
```

## Recommended .gitignore

To prevent platform-specific CMake caches and generated artifacts from conflicting across macOS and Linux environments:

```gitignore
build/
generated/
arena/.venv/
arena/*_pb2.py
arena/*_pb2_grpc.py
__pycache__/
```
