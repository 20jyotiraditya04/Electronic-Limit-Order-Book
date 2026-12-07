# Skill: Automated Market Maker
- **bot_id**: `mm_alpha`
- **strategy**: `market_maker`
- **spread_ticks**: `4`
- **order_size**: `15`
- **skew_factor**: `0.25`
- **interval_sec**: `0.6`
- **directive**: Continuously provide two-sided liquidity around the fair value. If net inventory exceeds +100 shares, lower bid and ask quotes to offload risk; if below -100, raise quotes.