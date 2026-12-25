# Desktop widgets

See [Build and configuration](widgets/native/BUILD.md) for setup instructions.

## TODO

- [ ] Add a compact stock watchlist to the Nasdaq widget. Let each computer
  have its own list of tickers. Use free data feeds where possible.
  - Show real-time quotes during the regular U.S. trading session.
  - Use 15-minute delayed quotes before and after the session. Label them
    `PRE · 15m delay` or `POST · 15m delay` and flag stale prices.
  - Show the price and percentage change for each ticker. Use the previous
    regular close before and during the session, and today's close after it.
  - On AC power, stream live quotes over WebSocket and redraw only changed
    prices, at most 10 times per second. On battery, fetch once a minute.
  - Disconnect while hidden or outside trading hours, including holidays.
