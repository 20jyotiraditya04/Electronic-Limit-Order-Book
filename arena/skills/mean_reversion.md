# Skill: Mean Reversion Arbitrageur
- **bot_id**: `reversion_arb`
- **strategy**: `mean_reversion`
- **threshold_ticks**: `8`
- **order_size**: `10`
- **interval_sec**: `0.9`
- **directive**: Track the 20-trade rolling average price. Whenever the market overshoots by more than 8 ticks, fade the move by placing a counter-trend limit order.