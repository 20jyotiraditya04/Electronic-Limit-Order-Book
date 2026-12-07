import asyncio
import json
import random
import re
from collections import deque
from pathlib import Path
import grpc
import websockets

import order_entry_pb2
import order_entry_pb2_grpc


def parse_skill_markdown(path: Path) -> dict:
    text = path.read_text()
    config = {"name": path.stem}
    for key, val in re.findall(r"\*\*([a-zA-Z0-9_]+)\*\*:\s*`([^`]+)`", text):
        if val.isdigit():
            config[key] = int(val)
        else:
            try:
                config[key] = float(val)
            except ValueError:
                config[key] = val
    return config


class MarketState:
    def __init__(self):
        self.fair_value = 10000  # $100.00 in 1-cent ticks
        self.best_bid = 9998
        self.best_ask = 10002
        self.recent_trades = deque(maxlen=50)
        self.last_shock = "Market open — normal liquidity"
        self.crash_ticks_remaining = 0  # > 0 while flash crash panic is active

    def parse_l2_frame(self, payload: str):
        # Format: B:10045:50:1,10040:30:2|A:10050:50:2,10055:80:1
        if not payload.startswith("B:"):
            return
        try:
            bid_part, ask_part = payload.split("|")
            bids = bid_part[2:].split(",")
            asks = ask_part[2:].split(",")
            if bids and bids[0]:
                self.best_bid = int(bids[0].split(":")[0])
            if asks and asks[0]:
                self.best_ask = int(asks[0].split(":")[0])
        except Exception:
            pass


async def ws_listener(state: MarketState):
    uri = "ws://127.0.0.1:8080"
    while True:
        try:
            async with websockets.connect(uri) as ws:
                while True:
                    msg = await ws.recv()
                    if msg.startswith("{"):
                        data = json.loads(msg)
                        if data.get("type") == "trade":
                            state.recent_trades.append(data["price"])
                    else:
                        state.parse_l2_frame(msg)
        except Exception:
            await asyncio.sleep(1.0)


async def fundamental_clock(state: MarketState):
    shocks = [
        ("Macro CPI cooler than expected", +18),
        ("Supply chain bottleneck reported", -15),
        ("Institutional block inflow detected", +22),
        ("Liquidity provider risk-off rebalance", -12),
    ]
    step = 0
    while True:
        await asyncio.sleep(1.0)
        step += 1

        # 1. Rare Flash Crash trigger (~0.2% probability per second -> ~once every 8 mins)
        if state.crash_ticks_remaining == 0 and random.random() < 0.002:
            drop = random.randint(120, 240)  # -$1.20 to -$2.40 sudden drop
            state.fair_value = max(5000, state.fair_value - drop)
            state.crash_ticks_remaining = 8  # 8 seconds of elevated panic & wide spreads
            state.last_shock = f"FLASH CRASH (-{drop} ticks) — liquidity vacuum"
            print(f"[!!!] {state.last_shock} -> Fair Value: {state.fair_value}")
            continue

        # 2. Post-crash stabilization & gradual rebound
        if state.crash_ticks_remaining > 0:
            state.crash_ticks_remaining -= 1
            rebound = random.randint(4, 14)
            state.fair_value = min(20000, state.fair_value + rebound)
            if state.crash_ticks_remaining == 0:
                print(f"[RECOVERY] Liquidity normalizing -> Fair Value: {state.fair_value}")
            continue

        # 3. Normal market random walk & periodic macro news shocks
        drift = random.choice([-2, -1, 0, 0, 1, 2])
        if step % 20 == 0:
            label, jump = random.choice(shocks)
            drift += jump
            state.last_shock = f"{label} ({jump:+d} ticks)"
            print(f"[NEWS SHOCK] {state.last_shock} -> Fair Value: {state.fair_value + drift}")
        state.fair_value = max(5000, min(20000, state.fair_value + drift))


async def run_bot(skill: dict, stub: order_entry_pb2_grpc.OrderEntryStub, state: MarketState):
    bot_id = skill["bot_id"]
    strategy = skill["strategy"]
    interval = float(skill.get("interval_sec", 1.0))
    size = int(skill.get("order_size", 10))

    stub.RegisterAccount(order_entry_pb2.AccountRequest(user_id=bot_id))
    open_orders = deque(maxlen=6)
    print(f"[BOT ONLINE] {bot_id} ({strategy}) loaded from {skill['name']}.md")

    while True:
        await asyncio.sleep(interval + random.uniform(0.0, 0.25))

        # Cancel stale resting orders for market makers
        if strategy == "market_maker" and len(open_orders) >= 4:
            old_id = open_orders.popleft()
            stub.CancelOrder(order_entry_pb2.CancelOrderRequest(order_id=old_id, user_id=bot_id))

        bal = stub.GetBalance(order_entry_pb2.AccountRequest(user_id=bot_id))
        net_inv = bal.available_shares - 1000

        if strategy == "market_maker":
            base_spread = int(skill.get("spread_ticks", 4))
            # Widen spread 6x during a flash crash to simulate liquidity withdrawal
            effective_spread = base_spread * 6 if state.crash_ticks_remaining > 0 else base_spread
            half_spread = max(1, effective_spread // 2)

            skew = int(net_inv * float(skill.get("skew_factor", 0.2)))
            mid = state.fair_value - skew
            bid_px = max(100, mid - half_spread)
            ask_px = min(100000, mid + half_spread)

            r1 = stub.SubmitOrder(order_entry_pb2.SubmitOrderRequest(
                price=bid_px, qty=size, side=order_entry_pb2.BUY, user_id=bot_id
            ))
            if r1.accepted:
                open_orders.append(r1.order_id)

            r2 = stub.SubmitOrder(order_entry_pb2.SubmitOrderRequest(
                price=ask_px, qty=size, side=order_entry_pb2.SELL, user_id=bot_id
            ))
            if r2.accepted:
                open_orders.append(r2.order_id)

        elif strategy == "momentum":
            # Panic-sell wave during the initial shock of a flash crash
            if state.crash_ticks_remaining >= 5:
                stub.SubmitOrder(order_entry_pb2.SubmitOrderRequest(
                    price=max(100, state.best_bid - 15),
                    qty=size * 3,
                    side=order_entry_pb2.SELL,
                    user_id=bot_id,
                ))
                continue

            n = int(skill.get("lookback_trades", 4))
            agg = int(skill.get("aggression_ticks", 3))
            if len(state.recent_trades) >= n:
                tail = list(state.recent_trades)[-n:]
                if all(tail[i] < tail[i + 1] for i in range(n - 1)):
                    stub.SubmitOrder(order_entry_pb2.SubmitOrderRequest(
                        price=state.best_ask + agg, qty=size, side=order_entry_pb2.BUY, user_id=bot_id
                    ))
                elif all(tail[i] > tail[i + 1] for i in range(n - 1)):
                    stub.SubmitOrder(order_entry_pb2.SubmitOrderRequest(
                        price=max(100, state.best_bid - agg), qty=size, side=order_entry_pb2.SELL, user_id=bot_id
                    ))

        elif strategy == "mean_reversion":
            thresh = int(skill.get("threshold_ticks", 8))
            if len(state.recent_trades) >= 10:
                avg_px = sum(state.recent_trades) / len(state.recent_trades)
                last_px = state.recent_trades[-1]
                if last_px - avg_px >= thresh:
                    stub.SubmitOrder(order_entry_pb2.SubmitOrderRequest(
                        price=int(last_px - 2), qty=size, side=order_entry_pb2.SELL, user_id=bot_id
                    ))
                elif avg_px - last_px >= thresh:
                    stub.SubmitOrder(order_entry_pb2.SubmitOrderRequest(
                        price=int(last_px + 2), qty=size, side=order_entry_pb2.BUY, user_id=bot_id
                    ))


async def main():
    channel = grpc.insecure_channel("127.0.0.1:50051")
    stub = order_entry_pb2_grpc.OrderEntryStub(channel)
    state = MarketState()

    skills_dir = Path(__file__).parent / "skills"
    skills = [parse_skill_markdown(p) for p in sorted(skills_dir.glob("*.md"))]

    tasks = [
        asyncio.create_task(ws_listener(state)),
        asyncio.create_task(fundamental_clock(state)),
        *[asyncio.create_task(run_bot(s, stub, state)) for s in skills],
    ]
    await asyncio.gather(*tasks)


if __name__ == "__main__":
    asyncio.run(main())