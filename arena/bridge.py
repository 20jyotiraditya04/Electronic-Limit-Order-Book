import asyncio
import json
from pathlib import Path
from fastapi import FastAPI, WebSocket, WebSocketDisconnect
from fastapi.responses import HTMLResponse
from pydantic import BaseModel
import grpc
import websockets

import order_entry_pb2
import order_entry_pb2_grpc
from agent_runner import MarketState, fundamental_clock, parse_skill_markdown, run_bot

app = FastAPI()
channel = grpc.insecure_channel("127.0.0.1:50051")
stub = order_entry_pb2_grpc.OrderEntryStub(channel)
shared_state = MarketState()

SKILLS_DIR = Path(__file__).parent / "skills"
SKILLS_DIR.mkdir(parents=True, exist_ok=True)

DEFAULT_BOTS = {"mm_alpha", "momo_trend", "reversion_arb"}
active_participants = set(DEFAULT_BOTS)
running_bots: dict[str, dict] = {}
connected_browsers: set[WebSocket] = set()


class OrderPayload(BaseModel):
    user_id: str
    side: str
    price: int
    qty: int


class CancelPayload(BaseModel):
    user_id: str
    order_id: int


class CustomBotPayload(BaseModel):
    bot_id: str
    strategy: str
    spread_ticks: int = 4
    order_size: int = 10
    interval_sec: float = 0.8
    aggression_ticks: int = 3
    skew_factor: float = 0.25
    directive: str = "User-defined autonomous trading agent."


def sanitize_id(raw: str) -> str:
    return "".join(c for c in raw.strip() if c.isalnum() or c in ("_", "-"))[:24]


async def broadcast_fanout_loop():
    """Maintains a single upstream WS connection to C++ elob_server and fans out to all browsers."""
    while True:
        try:
            async with websockets.connect("ws://127.0.0.1:8080") as cpp_ws:
                async for msg in cpp_ws:
                    if msg.startswith("B:"):
                        shared_state.parse_l2_frame(msg)
                    elif msg.startswith("{"):
                        data = json.loads(msg)
                        if data.get("type") == "trade":
                            shared_state.recent_trades.append(data["price"])

                    if connected_browsers:
                        dead = []
                        for browser in list(connected_browsers):
                            try:
                                await browser.send_text(msg)
                            except Exception:
                                dead.append(browser)
                        for d in dead:
                            connected_browsers.discard(d)
        except Exception:
            await asyncio.sleep(1.0)


@app.on_event("startup")
async def startup_event():
    asyncio.create_task(broadcast_fanout_loop())
    asyncio.create_task(fundamental_clock(shared_state))

    # Automatically launch all default and previously saved user bots
    for md_path in sorted(SKILLS_DIR.glob("*.md")):
        skill = parse_skill_markdown(md_path)
        bid = skill.get("bot_id", md_path.stem)
        active_participants.add(bid)
        task = asyncio.create_task(run_bot(skill, stub, shared_state))
        running_bots[bid] = {
            "task": task,
            "skill": skill,
            "is_default": bid in DEFAULT_BOTS,
        }


@app.get("/", response_class=HTMLResponse)
def serve_ui():
    return (Path(__file__).parent / "index.html").read_text()


@app.websocket("/ws")
async def websocket_proxy(client_ws: WebSocket):
    await client_ws.accept()
    connected_browsers.add(client_ws)
    try:
        while True:
            await client_ws.receive_text()
    except (WebSocketDisconnect, Exception):
        connected_browsers.discard(client_ws)


@app.post("/api/register/{user_id}")
def register_user(user_id: str):
    clean_uid = sanitize_id(user_id)
    if not clean_uid:
        return {"user_id": "", "available_cash": 0, "available_shares": 0}
    active_participants.add(clean_uid)
    res = stub.RegisterAccount(order_entry_pb2.AccountRequest(user_id=clean_uid))
    return {
        "user_id": res.user_id,
        "available_cash": res.available_cash,
        "locked_cash": res.locked_cash,
        "available_shares": res.available_shares,
        "locked_shares": res.locked_shares,
    }


@app.post("/api/order")
def submit_order(payload: OrderPayload):
    clean_uid = sanitize_id(payload.user_id)
    if not clean_uid:
        return {"accepted": False, "order_id": 0, "message": "Invalid trader handle"}
    active_participants.add(clean_uid)
    side_enum = order_entry_pb2.BUY if payload.side.upper() == "BUY" else order_entry_pb2.SELL
    res = stub.SubmitOrder(order_entry_pb2.SubmitOrderRequest(
        price=max(100, min(100000, payload.price)),
        qty=max(1, min(500, payload.qty)),
        side=side_enum,
        user_id=clean_uid,
    ))
    return {"accepted": res.accepted, "order_id": res.order_id, "message": res.message}


@app.post("/api/cancel")
def cancel_order(payload: CancelPayload):
    clean_uid = sanitize_id(payload.user_id)
    res = stub.CancelOrder(order_entry_pb2.CancelOrderRequest(
        order_id=payload.order_id,
        user_id=clean_uid,
    ))
    return {"cancelled": res.cancelled, "message": res.message}


@app.post("/api/deploy-bot")
async def deploy_custom_bot(payload: CustomBotPayload):
    clean_id = sanitize_id(payload.bot_id)
    if not clean_id or clean_id in DEFAULT_BOTS:
        return {"status": "error", "message": "Choose a unique non-reserved bot ID"}

    user_bot_count = sum(1 for info in running_bots.values() if not info["is_default"])
    if clean_id not in running_bots and user_bot_count >= 20:
        return {"status": "error", "message": "Arena bot limit reached (max 20 user bots)"}

    if clean_id in running_bots:
        running_bots[clean_id]["task"].cancel()

    safe_interval = max(0.5, min(10.0, payload.interval_sec))
    safe_size = max(1, min(100, payload.order_size))
    safe_spread = max(1, min(50, payload.spread_ticks))

    md_path = SKILLS_DIR / f"{clean_id}.md"
    md_content = (
        f"# Skill: {clean_id}\n"
        f"- **bot_id**: `{clean_id}`\n"
        f"- **strategy**: `{payload.strategy}`\n"
        f"- **spread_ticks**: `{safe_spread}`\n"
        f"- **threshold_ticks**: `{safe_spread}`\n"
        f"- **lookback_trades**: `{max(2, safe_spread)}`\n"
        f"- **aggression_ticks**: `{max(1, min(25, payload.aggression_ticks))}`\n"
        f"- **skew_factor**: `{max(0.0, min(2.0, payload.skew_factor))}`\n"
        f"- **order_size**: `{safe_size}`\n"
        f"- **interval_sec**: `{safe_interval}`\n"
        f"- **directive**: {payload.directive[:160]}\n"
    )
    md_path.write_text(md_content)

    skill = parse_skill_markdown(md_path)
    active_participants.add(clean_id)
    task = asyncio.create_task(run_bot(skill, stub, shared_state))
    running_bots[clean_id] = {"task": task, "skill": skill, "is_default": False}

    return {"status": "deployed", "bot_id": clean_id, "skill_file": f"skills/{clean_id}.md"}


@app.post("/api/stop-bot/{bot_id}")
async def stop_custom_bot(bot_id: str):
    clean_id = sanitize_id(bot_id)
    entry = running_bots.get(clean_id)
    if not entry or entry["is_default"]:
        return {"status": "protected_or_not_found", "bot_id": clean_id}
    running_bots.pop(clean_id)
    entry["task"].cancel()
    md_path = SKILLS_DIR / f"{clean_id}.md"
    if md_path.exists():
        md_path.unlink()
    return {"status": "stopped", "bot_id": clean_id}


@app.get("/api/bots")
def list_custom_bots():
    return {
        "bots": [
            {
                "bot_id": bid,
                "strategy": info["skill"].get("strategy"),
                "order_size": info["skill"].get("order_size"),
                "interval_sec": info["skill"].get("interval_sec"),
            }
            for bid, info in running_bots.items()
            if not info["is_default"]
        ]
    }


@app.get("/api/leaderboard")
def leaderboard():
    rows = []
    mid = (shared_state.best_bid + shared_state.best_ask) / 2.0
    for uid in sorted(active_participants):
        b = stub.GetBalance(order_entry_pb2.AccountRequest(user_id=uid))
        if b.success:
            total_cash = b.available_cash + b.locked_cash
            total_shares = b.available_shares + b.locked_shares
            equity = total_cash + int(total_shares * mid)
            pnl = equity - (10_000_000 + int(1000 * 10000))
            rows.append({
                "user_id": uid,
                "cash": total_cash,
                "shares": total_shares,
                "equity": equity,
                "pnl": pnl,
            })
    rows.sort(key=lambda r: r["equity"], reverse=True)
    return {"mark_price": mid, "participants": rows}