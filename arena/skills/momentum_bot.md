# Skill: Momentum Taker
- **bot_id**: `momo_trend`
- **strategy**: `momentum`
- **lookback_trades**: `4`
- **order_size**: `12`
- **aggression_ticks**: `3`
- **interval_sec**: `1.1`
- **directive**: Monitor recent trade prints. When 4 consecutive trades move strictly upward, cross the spread with an aggressive BUY; when downward, cross with an aggressive SELL.