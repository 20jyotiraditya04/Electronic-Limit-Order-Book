import asyncio
from pathlib import Path
from fastapi import FastAPI
from fastapi.responses import HTMLResponse
from pydantic import BaseModel
import grpc

import order_entry_pb2
import order_entry_pb2_grpc
from agent_runner import MarketState, parse_skill_markdown, run_bot, ws_listener

app = FastAPI()
channel = grpc.insecure_channel("127.0.0.1:50051")
stub = order_entry_pb2_grpc.OrderEntryStub(channel)
shared_state = MarketState()

SKILLS_DIR = Path(__file__).parent / "skills"
SKILLS_DIR.mkdir(parents=True, exist_ok=True)

active_participants = {"mm_alpha", "momo_trend", "reversion_arb"}
running_custom_bots: dict[str, dict] = {}  # bot_id -> {"task": asyncio.Task, "skill": dict}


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
    strategy: str          # "market_maker", "momentum", or "mean_reversion"
    spread_ticks: int = 4
    order_size: int = 10
    interval_sec: float = 0.8
    aggression_ticks: int = 3
    skew_factor: float = 0.25
    directive: str = "User-defined autonomous trading agent."


@app.on_event("startup")
async def startup_event():
    asyncio.create_task(ws_listener(shared_state))


@app.get("/", response_class=HTMLResponse)
def serve_ui():
    return (Path(__file__).parent / "index.html").read_text()


@app.post("/api/register/{user_id}")
def register_user(user_id: str):
    active_participants.add(user_id)
    res = stub.RegisterAccount(order_entry_pb2.AccountRequest(user_id=user_id))
    return {
        "user_id": res.user_id,
        "available_cash": res.available_cash,
        "locked_cash": res.locked_cash,
        "available_shares": res.available_shares,
        "locked_shares": res.locked_shares,
    }


@app.post("/api/order")
def submit_order(payload: OrderPayload):
    active_participants.add(payload.user_id)
    side_enum = order_entry_pb2.BUY if payload.side.upper() == "BUY" else order_entry_pb2.SELL
    res = stub.SubmitOrder(order_entry_pb2.SubmitOrderRequest(
        price=payload.price,
        qty=payload.qty,
        side=side_enum,
        user_id=payload.user_id,
    ))
    return {"accepted": res.accepted, "order_id": res.order_id, "message": res.message}


@app.post("/api/cancel")
def cancel_order(payload: CancelPayload):
    res = stub.CancelOrder(order_entry_pb2.CancelOrderRequest(
        order_id=payload.order_id,
        user_id=payload.user_id,
    ))
    return {"cancelled": res.cancelled, "message": res.message}


@app.post("/api/deploy-bot")
async def deploy_custom_bot(payload: CustomBotPayload):
    clean_id = "".join(c for c in payload.bot_id.strip() if c.isalnum() or c in ("_", "-"))
    if not clean_id:
        return {"status": "error", "message": "Invalid bot_id"}

    # Stop existing task if redeploying the same bot_id
    if clean_id in running_custom_bots:
        running_custom_bots[clean_id]["task"].cancel()

    # Persist as a real Markdown Skill file in arena/skills/
    md_path = SKILLS_DIR / f"{clean_id}.md"
    md_content = (
        f"# Skill: {clean_id}\n"
        f"- **bot_id**: `{clean_id}`\n"
        f"- **strategy**: `{payload.strategy}`\n"
        f"- **spread_ticks**: `{payload.spread_ticks}`\n"
        f"- **threshold_ticks**: `{payload.spread_ticks}`\n"
        f"- **lookback_trades**: `{max(2, payload.spread_ticks)}`\n"
        f"- **aggression_ticks**: `{payload.aggression_ticks}`\n"
        f"- **skew_factor**: `{payload.skew_factor}`\n"
        f"- **order_size**: `{payload.order_size}`\n"
        f"- **interval_sec**: `{payload.interval_sec}`\n"
        f"- **directive**: {payload.directive}\n"
    )
    md_path.write_text(md_content)

    skill = parse_skill_markdown(md_path)
    active_participants.add(clean_id)
    task = asyncio.create_task(run_bot(skill, stub, shared_state))
    running_custom_bots[clean_id] = {"task": task, "skill": skill}

    return {"status": "deployed", "bot_id": clean_id, "skill_file": f"skills/{clean_id}.md"}


@app.post("/api/stop-bot/{bot_id}")
async def stop_custom_bot(bot_id: str):
    entry = running_custom_bots.pop(bot_id, None)
    if not entry:
        return {"status": "not_found", "bot_id": bot_id}
    entry["task"].cancel()
    return {"status": "stopped", "bot_id": bot_id}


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
            for bid, info in running_custom_bots.items()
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