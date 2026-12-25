#!/usr/bin/env python3
"""Read-only JSON post-run analysis CLI for howling-trader MCP exports."""

from __future__ import annotations

import argparse
from collections import defaultdict, deque
from dataclasses import dataclass
from datetime import datetime, time, timedelta, timezone
import json
import math
import sys
from typing import Any, Optional, Sequence, TextIO

DEFAULT_BUCKET_SECONDS = 60
DEFAULT_MAX_QUOTE_AGE_SECONDS = 60.0
DEFAULT_RTH_END = "21:00"
DEFAULT_RTH_START = "14:30"
DEFAULT_TAPER_START = "19:00"
DEFAULT_TOP_COUNT = 5
FLAT_PNL_EPSILON = 1e-9
GAP_EPSILON_SECONDS = 1e-6


@dataclass(frozen=True)
class TradeRecord:
    """Normalized trade row parsed from a get_trades payload."""

    executed_at: datetime
    symbol: str
    action: str
    price: float
    quantity: float
    confidence: Optional[float]
    dry_run: bool


@dataclass
class _OpenLot:
    """Remaining open buy lot tracked during FIFO matching."""

    symbol: str
    opened_at: datetime
    price: float
    remaining_qty: float
    confidence: Optional[float]


@dataclass(frozen=True)
class RoundTrip:
    """Completed FIFO lot match between a buy lot and a sell execution."""

    symbol: str
    entry_time: datetime
    exit_time: datetime
    quantity: float
    entry_price: float
    exit_price: float
    pnl: float
    buy_confidence: Optional[float]
    sell_confidence: Optional[float]

    @property
    def hold_minutes(self) -> float:
        """Return holding duration in minutes."""
        return (self.exit_time - self.entry_time).total_seconds() / 60.0

    @property
    def pnl_pct(self) -> float:
        """Return percentage price change from entry to exit."""
        if self.entry_price <= 0.0:
            return 0.0
        return ((self.exit_price - self.entry_price) / self.entry_price) * 100.0


@dataclass(frozen=True)
class CandleRecord:
    """Normalized OHLCV candle parsed from a get_candles payload."""

    symbol: str
    opened_at: datetime
    open_price: float
    close_price: float
    high_price: float
    low_price: float
    volume: float


@dataclass(frozen=True)
class QuoteRecord:
    """Normalized Level-1 quote parsed from a get_market_data payload."""

    symbol: str
    emitted_at: datetime
    bid: float
    ask: float
    last: float


def parse_iso_timestamp(value: str) -> datetime:
    """Parse an ISO-8601 timestamp with explicit timezone into UTC."""
    if not isinstance(value, str) or not value.strip():
        raise ValueError("Timestamp must be a non-empty ISO-8601 string.")
    normalized = value.strip()
    if normalized.endswith("Z"):
        normalized = normalized[:-1] + "+00:00"
    try:
        parsed = datetime.fromisoformat(normalized)
    except ValueError as err:
        raise ValueError(f"Invalid ISO-8601 timestamp '{value}'.") from err
    if parsed.tzinfo is None:
        raise ValueError(
            f"Timestamp '{value}' must include an explicit timezone offset."
        )
    return parsed.astimezone(timezone.utc)


def format_iso_utc(timestamp: datetime) -> str:
    """Format a datetime as an ISO-8601 UTC string ending in Z."""
    utc_dt = timestamp.astimezone(timezone.utc)
    if utc_dt.microsecond:
        return utc_dt.strftime("%Y-%m-%dT%H:%M:%S.%fZ")
    return utc_dt.strftime("%Y-%m-%dT%H:%M:%SZ")


def parse_hhmm(value: str) -> time:
    """Parse an HH:MM UTC clock string into a datetime.time object."""
    parts = value.strip().split(":")
    if len(parts) != 2 or not all(part.isdigit() for part in parts):
        raise ValueError(f"Expected HH:MM time format, got '{value}'.")
    hour, minute = int(parts[0]), int(parts[1])
    if not (0 <= hour <= 23 and 0 <= minute <= 59):
        raise ValueError(f"Invalid HH:MM time value '{value}'.")
    return time(hour=hour, minute=minute)


def _unwrap_mcp_payload(payload: Any) -> Any:
    """Unwrap an MCP tool content wrapper when JSON text is nested inside."""
    if not isinstance(payload, dict):
        return payload
    content = payload.get("content")
    if isinstance(content, list) and len(content) == 1:
        item = content[0]
        if (
            isinstance(item, dict)
            and item.get("type") == "text"
            and isinstance(item.get("text"), str)
        ):
            return json.loads(item["text"])
    return payload


def load_json_source(path: str, stdin: Optional[TextIO] = None) -> Any:
    """Load and parse JSON from a file path or '-' for stdin."""
    if path == "-":
        stream = stdin if stdin is not None else sys.stdin
        raw_text = stream.read()
    else:
        with open(path, "r", encoding="utf-8") as handle:
            raw_text = handle.read()
    try:
        parsed = json.loads(raw_text)
    except json.JSONDecodeError as err:
        raise ValueError(f"Failed to parse JSON from '{path}': {err}") from err
    return _unwrap_mcp_payload(parsed)


def _as_float(value: Any, field_name: str, default: float = 0.0) -> float:
    """Convert a numeric field to float and validate finiteness."""
    if value is None:
        return default
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        raise ValueError(f"Field '{field_name}' must be numeric.")
    result = float(value)
    if not math.isfinite(result):
        raise ValueError(f"Field '{field_name}' must be finite.")
    return result


def _as_optional_float(value: Any, field_name: str) -> Optional[float]:
    """Convert an optional numeric field to float."""
    if value is None:
        return None
    return _as_float(value, field_name)


def _classify_pnl(pnl: float) -> str:
    """Classify realized P&L into win, loss, or flat."""
    if pnl > FLAT_PNL_EPSILON:
        return "win"
    if pnl < -FLAT_PNL_EPSILON:
        return "loss"
    return "flat"


def _percentile(sorted_values: Sequence[float], ratio: float) -> float:
    """Compute a linear-interpolated percentile over a sorted non-empty list."""
    if len(sorted_values) == 1:
        return sorted_values[0]
    index = ratio * (len(sorted_values) - 1)
    lower = math.floor(index)
    upper = math.ceil(index)
    if lower == upper:
        return sorted_values[lower]
    fraction = index - lower
    return sorted_values[lower] + fraction * (
        sorted_values[upper] - sorted_values[lower]
    )


def _compute_hold_stats(round_trips: Sequence[RoundTrip]) -> dict[str, Any]:
    """Compute min, p25, median, avg, and max hold durations in minutes."""
    if not round_trips:
        return {
            "min": None,
            "p25": None,
            "median": None,
            "avg": None,
            "max": None,
        }
    durations = sorted(rt.hold_minutes for rt in round_trips)
    return {
        "min": durations[0],
        "p25": _percentile(durations, 0.25),
        "median": _percentile(durations, 0.50),
        "avg": sum(durations) / len(durations),
        "max": durations[-1],
    }


def parse_trades_payload(payload: Any) -> list[TradeRecord]:
    """Extract normalized TradeRecord entries from a get_trades JSON object."""
    if isinstance(payload, list):
        raw_trades = payload
    elif isinstance(payload, dict) and isinstance(payload.get("trades"), list):
        raw_trades = payload["trades"]
    else:
        raise ValueError(
            "Expected get_trades JSON object with a 'trades' list."
        )

    records: list[TradeRecord] = []
    for item in raw_trades:
        if not isinstance(item, dict):
            raise ValueError("Each trade entry must be a JSON object.")
        symbol = str(item.get("symbol", "")).strip()
        action = str(item.get("action", "")).strip().upper()
        if not symbol:
            raise ValueError("Trade entry is missing 'symbol'.")
        if not action:
            raise ValueError("Trade entry is missing 'action'.")
        records.append(
            TradeRecord(
                executed_at=parse_iso_timestamp(item["executed_at"]),
                symbol=symbol,
                action=action,
                price=_as_float(item.get("price"), "price"),
                quantity=_as_float(item.get("quantity"), "quantity"),
                confidence=_as_optional_float(
                    item.get("confidence"), "confidence"
                ),
                dry_run=bool(item.get("dry_run", False)),
            )
        )
    return records


def _match_fifo_trades(
    trades: Sequence[TradeRecord],
) -> tuple[list[RoundTrip], dict[str, deque[_OpenLot]], list[dict[str, Any]]]:
    """Run per-symbol FIFO lot matching across chronologically sorted trades."""
    open_lots: dict[str, deque[_OpenLot]] = defaultdict(deque)
    round_trips: list[RoundTrip] = []
    unmatched_sells: list[dict[str, Any]] = []

    for trade in trades:
        if trade.action == "BUY" and trade.quantity > 0.0:
            open_lots[trade.symbol].append(
                _OpenLot(
                    symbol=trade.symbol,
                    opened_at=trade.executed_at,
                    price=trade.price,
                    remaining_qty=trade.quantity,
                    confidence=trade.confidence,
                )
            )
        elif trade.action == "SELL" and trade.quantity > 0.0:
            remaining_to_sell = trade.quantity
            symbol_lots = open_lots[trade.symbol]
            while remaining_to_sell > FLAT_PNL_EPSILON and symbol_lots:
                lot = symbol_lots[0]
                matched_qty = min(remaining_to_sell, lot.remaining_qty)
                pnl = (trade.price - lot.price) * matched_qty
                round_trips.append(
                    RoundTrip(
                        symbol=trade.symbol,
                        entry_time=lot.opened_at,
                        exit_time=trade.executed_at,
                        quantity=matched_qty,
                        entry_price=lot.price,
                        exit_price=trade.price,
                        pnl=pnl,
                        buy_confidence=lot.confidence,
                        sell_confidence=trade.confidence,
                    )
                )
                lot.remaining_qty -= matched_qty
                remaining_to_sell -= matched_qty
                if lot.remaining_qty <= FLAT_PNL_EPSILON:
                    symbol_lots.popleft()
            if remaining_to_sell > FLAT_PNL_EPSILON:
                unmatched_sells.append(
                    {
                        "symbol": trade.symbol,
                        "executed_at": format_iso_utc(trade.executed_at),
                        "price": trade.price,
                        "unmatched_quantity": remaining_to_sell,
                    }
                )
    return round_trips, open_lots, unmatched_sells


def _serialize_round_trip(round_trip: RoundTrip) -> dict[str, Any]:
    """Convert a RoundTrip into a JSON-serializable dictionary."""
    return {
        "symbol": round_trip.symbol,
        "entry_time": format_iso_utc(round_trip.entry_time),
        "exit_time": format_iso_utc(round_trip.exit_time),
        "hold_minutes": round_trip.hold_minutes,
        "quantity": round_trip.quantity,
        "entry_price": round_trip.entry_price,
        "exit_price": round_trip.exit_price,
        "pnl": round_trip.pnl,
        "pnl_pct": round_trip.pnl_pct,
        "buy_confidence": round_trip.buy_confidence,
        "sell_confidence": round_trip.sell_confidence,
    }


def _summarize_open_positions(
    open_lots: dict[str, deque[_OpenLot]],
) -> list[dict[str, Any]]:
    """Aggregate remaining open FIFO lots per symbol."""
    positions: list[dict[str, Any]] = []
    for symbol in sorted(open_lots):
        lots = [
            lot
            for lot in open_lots[symbol]
            if lot.remaining_qty > FLAT_PNL_EPSILON
        ]
        if not lots:
            continue
        total_qty = sum(lot.remaining_qty for lot in lots)
        cost_basis = sum(lot.remaining_qty * lot.price for lot in lots)
        positions.append(
            {
                "symbol": symbol,
                "quantity": total_qty,
                "avg_entry_price": cost_basis / total_qty,
                "cost_basis": cost_basis,
                "lot_count": len(lots),
                "earliest_opened_at": format_iso_utc(lots[0].opened_at),
            }
        )
    return positions


def _build_symbol_summaries(
    trades: Sequence[TradeRecord],
    round_trips: Sequence[RoundTrip],
    open_lots: dict[str, deque[_OpenLot]],
) -> list[dict[str, Any]]:
    """Build per-symbol metrics sorted by net realized P&L descending."""
    symbols = sorted({trade.symbol for trade in trades})
    trades_by_symbol: dict[str, list[TradeRecord]] = defaultdict(list)
    for trade in trades:
        trades_by_symbol[trade.symbol].append(trade)

    rts_by_symbol: dict[str, list[RoundTrip]] = defaultdict(list)
    for round_trip in round_trips:
        rts_by_symbol[round_trip.symbol].append(round_trip)

    rows: list[dict[str, Any]] = []
    for symbol in symbols:
        sym_trades = trades_by_symbol[symbol]
        sym_rts = rts_by_symbol[symbol]
        buys = sum(1 for item in sym_trades if item.action == "BUY")
        sells = sum(1 for item in sym_trades if item.action == "SELL")
        holds = sum(1 for item in sym_trades if item.action == "HOLD")
        buy_notional = sum(
            item.price * item.quantity
            for item in sym_trades
            if item.action == "BUY"
        )
        sell_notional = sum(
            item.price * item.quantity
            for item in sym_trades
            if item.action == "SELL"
        )
        wins = sum(1 for rt in sym_rts if _classify_pnl(rt.pnl) == "win")
        losses = sum(1 for rt in sym_rts if _classify_pnl(rt.pnl) == "loss")
        flats = len(sym_rts) - wins - losses
        net_pnl = sum(rt.pnl for rt in sym_rts)
        net_pnl_pct = (
            (net_pnl / buy_notional) * 100.0 if buy_notional > 0.0 else 0.0
        )
        win_rate_pct = (wins / len(sym_rts)) * 100.0 if sym_rts else None
        avg_hold = (
            sum(rt.hold_minutes for rt in sym_rts) / len(sym_rts)
            if sym_rts
            else None
        )
        open_qty = sum(lot.remaining_qty for lot in open_lots.get(symbol, ()))
        rows.append(
            {
                "symbol": symbol,
                "buys": buys,
                "sells": sells,
                "holds": holds,
                "round_trips": len(sym_rts),
                "wins": wins,
                "losses": losses,
                "flats": flats,
                "win_rate_pct": win_rate_pct,
                "buy_notional": buy_notional,
                "sell_notional": sell_notional,
                "net_pnl": net_pnl,
                "net_pnl_pct": net_pnl_pct,
                "avg_hold_minutes": avg_hold,
                "open_quantity": open_qty,
            }
        )

    rows.sort(key=lambda row: (-row["net_pnl"], row["symbol"]))
    return rows


def _hour_bucket_label(timestamp: datetime) -> str:
    """Format a UTC timestamp into its YYYY-MM-DD HH:00Z hour bucket label."""
    return timestamp.astimezone(timezone.utc).strftime("%Y-%m-%d %H:00Z")


def _build_hourly_summaries(
    trades: Sequence[TradeRecord],
    round_trips: Sequence[RoundTrip],
) -> list[dict[str, Any]]:
    """Aggregate trade activity and realized P&L by UTC hour."""
    buckets: dict[str, dict[str, Any]] = {}

    def ensure_bucket(hour_label: str) -> dict[str, Any]:
        if hour_label not in buckets:
            buckets[hour_label] = {
                "hour_utc": hour_label,
                "buys": 0,
                "sells": 0,
                "holds": 0,
                "buy_notional": 0.0,
                "sell_notional": 0.0,
                "round_trips": 0,
                "wins": 0,
                "losses": 0,
                "flats": 0,
                "net_pnl": 0.0,
            }
        return buckets[hour_label]

    for trade in trades:
        bucket = ensure_bucket(_hour_bucket_label(trade.executed_at))
        if trade.action == "BUY":
            bucket["buys"] += 1
            bucket["buy_notional"] += trade.price * trade.quantity
        elif trade.action == "SELL":
            bucket["sells"] += 1
            bucket["sell_notional"] += trade.price * trade.quantity
        elif trade.action == "HOLD":
            bucket["holds"] += 1

    for round_trip in round_trips:
        bucket = ensure_bucket(_hour_bucket_label(round_trip.exit_time))
        bucket["round_trips"] += 1
        outcome = _classify_pnl(round_trip.pnl)
        if outcome == "win":
            bucket["wins"] += 1
        elif outcome == "loss":
            bucket["losses"] += 1
        else:
            bucket["flats"] += 1
        bucket["net_pnl"] += round_trip.pnl

    return [buckets[key] for key in sorted(buckets)]


def analyze_trades(
    trades: Sequence[TradeRecord],
    top_count: int = DEFAULT_TOP_COUNT,
) -> dict[str, Any]:
    """Analyze merged trade records with FIFO matching and session metrics."""
    if top_count < 0:
        raise ValueError("--top must be a non-negative integer.")

    sorted_trades = sorted(trades, key=lambda item: item.executed_at)
    round_trips, open_lots, unmatched_sells = _match_fifo_trades(sorted_trades)

    buys = sum(1 for item in sorted_trades if item.action == "BUY")
    sells = sum(1 for item in sorted_trades if item.action == "SELL")
    holds = sum(1 for item in sorted_trades if item.action == "HOLD")
    dry_run_count = sum(1 for item in sorted_trades if item.dry_run)
    live_count = len(sorted_trades) - dry_run_count

    gross_buy_notional = sum(
        item.price * item.quantity
        for item in sorted_trades
        if item.action == "BUY"
    )
    gross_sell_notional = sum(
        item.price * item.quantity
        for item in sorted_trades
        if item.action == "SELL"
    )

    winning_rts = [rt for rt in round_trips if _classify_pnl(rt.pnl) == "win"]
    losing_rts = [rt for rt in round_trips if _classify_pnl(rt.pnl) == "loss"]
    flat_count = len(round_trips) - len(winning_rts) - len(losing_rts)

    gross_profit = sum(rt.pnl for rt in winning_rts)
    gross_loss = abs(sum(rt.pnl for rt in losing_rts))
    net_realized_pnl = sum(rt.pnl for rt in round_trips)
    net_realized_pnl_pct = (
        (net_realized_pnl / gross_buy_notional) * 100.0
        if gross_buy_notional > 0.0
        else 0.0
    )

    win_rate_pct = (
        (len(winning_rts) / len(round_trips)) * 100.0 if round_trips else None
    )
    avg_win = gross_profit / len(winning_rts) if winning_rts else None
    avg_loss = (
        sum(rt.pnl for rt in losing_rts) / len(losing_rts)
        if losing_rts
        else None
    )
    profit_factor = (
        gross_profit / gross_loss if gross_loss > FLAT_PNL_EPSILON else None
    )

    top_winners = sorted(
        winning_rts, key=lambda rt: (-rt.pnl, rt.exit_time)
    )[:top_count]
    top_losers = sorted(
        losing_rts, key=lambda rt: (rt.pnl, rt.exit_time)
    )[:top_count]

    return {
        "summary": {
            "total_trades": len(sorted_trades),
            "buys": buys,
            "sells": sells,
            "holds": holds,
            "mode_breakdown": {
                "dry_run": dry_run_count,
                "live": live_count,
            },
            "first_trade_at": (
                format_iso_utc(sorted_trades[0].executed_at)
                if sorted_trades
                else None
            ),
            "last_trade_at": (
                format_iso_utc(sorted_trades[-1].executed_at)
                if sorted_trades
                else None
            ),
            "gross_buy_notional": gross_buy_notional,
            "gross_sell_notional": gross_sell_notional,
            "net_realized_pnl": net_realized_pnl,
            "net_realized_pnl_pct": net_realized_pnl_pct,
            "completed_round_trips": len(round_trips),
            "wins": len(winning_rts),
            "losses": len(losing_rts),
            "flats": flat_count,
            "win_rate_pct": win_rate_pct,
            "avg_win": avg_win,
            "avg_loss": avg_loss,
            "gross_profit": gross_profit,
            "gross_loss": gross_loss,
            "profit_factor": profit_factor,
            "hold_minutes": _compute_hold_stats(round_trips),
        },
        "open_positions": _summarize_open_positions(open_lots),
        "unmatched_sells": unmatched_sells,
        "by_symbol": _build_symbol_summaries(
            sorted_trades, round_trips, open_lots
        ),
        "by_hour_utc": _build_hourly_summaries(sorted_trades, round_trips),
        "top_winners": [_serialize_round_trip(rt) for rt in top_winners],
        "top_losers": [_serialize_round_trip(rt) for rt in top_losers],
    }


def parse_candles_payload(
    payload: Any,
) -> tuple[Optional[str], list[CandleRecord]]:
    """Extract symbol and normalized CandleRecord list from get_candles JSON."""
    if not isinstance(payload, dict) or not isinstance(
        payload.get("candles"), list
    ):
        raise ValueError(
            "Expected get_candles JSON object with a 'candles' list."
        )
    top_symbol = str(payload.get("symbol", "")).strip() or None
    records: list[CandleRecord] = []
    for item in payload["candles"]:
        if not isinstance(item, dict):
            raise ValueError("Each candle entry must be a JSON object.")
        symbol = str(item.get("symbol") or top_symbol or "").strip()
        if not symbol:
            raise ValueError("Candle entry is missing 'symbol'.")
        records.append(
            CandleRecord(
                symbol=symbol,
                opened_at=parse_iso_timestamp(item["opened_at"]),
                open_price=_as_float(item.get("open"), "open"),
                close_price=_as_float(item.get("close"), "close"),
                high_price=_as_float(item.get("high"), "high"),
                low_price=_as_float(item.get("low"), "low"),
                volume=_as_float(item.get("volume"), "volume"),
            )
        )
    return top_symbol, records


def _infer_step_seconds(
    candles: Sequence[CandleRecord],
    explicit_bucket_seconds: Optional[int],
) -> float:
    """Return explicit bucket width or infer minimum positive candle step."""
    if explicit_bucket_seconds is not None:
        return float(explicit_bucket_seconds)
    positive_diffs = [
        (candles[i].opened_at - candles[i - 1].opened_at).total_seconds()
        for i in range(1, len(candles))
        if candles[i].opened_at > candles[i - 1].opened_at
    ]
    if not positive_diffs:
        return float(DEFAULT_BUCKET_SECONDS)
    return min(positive_diffs)


def _gap_overlaps_rth(
    gap_start: datetime,
    gap_end: datetime,
    rth_start: time,
    rth_end: time,
) -> bool:
    """Return True if [gap_start, gap_end) overlaps RTH on any spanned date."""
    current_date = gap_start.date()
    end_date = gap_end.date()
    while current_date <= end_date:
        day_rth_start = datetime.combine(
            current_date, rth_start, tzinfo=timezone.utc
        )
        day_rth_end = datetime.combine(
            current_date, rth_end, tzinfo=timezone.utc
        )
        if max(gap_start, day_rth_start) < min(gap_end, day_rth_end):
            return True
        current_date += timedelta(days=1)
    return False


def _compute_window_return(
    candles: Sequence[CandleRecord],
    window_start: time,
    window_end: time,
) -> tuple[int, Optional[float], Optional[float], Optional[float]]:
    """Compute open, close, and return % for candles inside a UTC window."""
    in_window = [
        candle
        for candle in candles
        if window_start
        <= candle.opened_at.timetz().replace(tzinfo=None)
        < window_end
    ]
    if not in_window:
        return 0, None, None, None
    first_open = in_window[0].open_price
    last_close = in_window[-1].close_price
    return_pct = (
        ((last_close - first_open) / first_open) * 100.0
        if first_open > 0.0
        else None
    )
    return len(in_window), first_open, last_close, return_pct


def analyze_candles(
    candles_by_symbol: dict[str, list[CandleRecord]],
    rth_start: time,
    rth_end: time,
    taper_start: time,
    bucket_seconds: Optional[int] = None,
) -> dict[str, Any]:
    """Analyze per-symbol candle returns and RTH vs extended-hours gaps."""
    if rth_start >= rth_end:
        raise ValueError("--rth-start must be earlier than --rth-end.")
    if not (rth_start <= taper_start <= rth_end):
        raise ValueError(
            "--taper-start must fall between --rth-start and --rth-end."
        )
    if bucket_seconds is not None and bucket_seconds <= 0:
        raise ValueError("--bucket-seconds must be a positive integer.")

    results: list[dict[str, Any]] = []
    for symbol in sorted(candles_by_symbol):
        sorted_candles = sorted(
            candles_by_symbol[symbol], key=lambda item: item.opened_at
        )
        step_seconds = _infer_step_seconds(sorted_candles, bucket_seconds)
        rth_count, rth_open, rth_close, rth_return_pct = _compute_window_return(
            sorted_candles, rth_start, rth_end
        )
        (
            taper_count,
            taper_open,
            taper_close,
            post_taper_return_pct,
        ) = _compute_window_return(sorted_candles, taper_start, rth_end)

        rth_gaps: list[dict[str, Any]] = []
        extended_gaps: list[dict[str, Any]] = []
        for idx in range(1, len(sorted_candles)):
            prev_candle = sorted_candles[idx - 1]
            curr_candle = sorted_candles[idx]
            delta_seconds = (
                curr_candle.opened_at - prev_candle.opened_at
            ).total_seconds()
            if delta_seconds <= step_seconds + GAP_EPSILON_SECONDS:
                continue
            gap_start = prev_candle.opened_at + timedelta(seconds=step_seconds)
            gap_entry = {
                "from_opened_at": format_iso_utc(prev_candle.opened_at),
                "to_opened_at": format_iso_utc(curr_candle.opened_at),
                "gap_seconds": delta_seconds,
                "missing_buckets": max(
                    1, int(round(delta_seconds / step_seconds)) - 1
                ),
            }
            if _gap_overlaps_rth(
                gap_start, curr_candle.opened_at, rth_start, rth_end
            ):
                rth_gaps.append(gap_entry)
            else:
                extended_gaps.append(gap_entry)

        results.append(
            {
                "symbol": symbol,
                "bucket_count": len(sorted_candles),
                "step_seconds": step_seconds,
                "first_opened_at": (
                    format_iso_utc(sorted_candles[0].opened_at)
                    if sorted_candles
                    else None
                ),
                "last_opened_at": (
                    format_iso_utc(sorted_candles[-1].opened_at)
                    if sorted_candles
                    else None
                ),
                "rth_bucket_count": rth_count,
                "rth_open": rth_open,
                "rth_close": rth_close,
                "rth_return_pct": rth_return_pct,
                "post_taper_bucket_count": taper_count,
                "taper_open": taper_open,
                "taper_close": taper_close,
                "post_taper_return_pct": post_taper_return_pct,
                "rth_gap_count": len(rth_gaps),
                "extended_gap_count": len(extended_gaps),
                "rth_gaps": rth_gaps,
                "extended_gaps": extended_gaps,
            }
        )

    return {
        "config": {
            "rth_start_utc": rth_start.strftime("%H:%M"),
            "rth_end_utc": rth_end.strftime("%H:%M"),
            "taper_start_utc": taper_start.strftime("%H:%M"),
            "bucket_seconds": bucket_seconds,
        },
        "symbols": results,
    }


def parse_quotes_payload(
    payload: Any,
) -> tuple[Optional[str], list[QuoteRecord]]:
    """Extract symbol and normalized QuoteRecord list from market data JSON."""
    if not isinstance(payload, dict) or not isinstance(
        payload.get("quotes"), list
    ):
        raise ValueError(
            "Expected get_market_data JSON object with a 'quotes' list."
        )
    top_symbol = str(payload.get("symbol", "")).strip() or None
    records: list[QuoteRecord] = []
    for item in payload["quotes"]:
        if not isinstance(item, dict):
            raise ValueError("Each quote entry must be a JSON object.")
        symbol = str(item.get("symbol") or top_symbol or "").strip()
        if not symbol:
            raise ValueError("Quote entry is missing 'symbol'.")
        records.append(
            QuoteRecord(
                symbol=symbol,
                emitted_at=parse_iso_timestamp(item["emitted_at"]),
                bid=_as_float(item.get("bid"), "bid"),
                ask=_as_float(item.get("ask"), "ask"),
                last=_as_float(item.get("last"), "last"),
            )
        )
    return top_symbol, records


def _mean_or_none(values: Sequence[Optional[float]]) -> Optional[float]:
    """Return arithmetic mean of non-None values, or None when empty."""
    present = [value for value in values if value is not None]
    if not present:
        return None
    return sum(present) / len(present)


def analyze_fills(
    trades: Sequence[TradeRecord],
    quotes_by_symbol: dict[str, list[QuoteRecord]],
    max_quote_age_seconds: float = DEFAULT_MAX_QUOTE_AGE_SECONDS,
) -> dict[str, Any]:
    """Reconstruct top-of-book quotes and measure fill spread and slippage."""
    if max_quote_age_seconds < 0.0:
        raise ValueError("--max-quote-age must be non-negative.")

    sorted_trades = sorted(trades, key=lambda item: item.executed_at)
    sorted_quotes: dict[str, list[QuoteRecord]] = {
        symbol: sorted(items, key=lambda item: item.emitted_at)
        for symbol, items in quotes_by_symbol.items()
        if items
    }

    quote_index: dict[str, int] = defaultdict(int)
    book_state: dict[str, dict[str, Any]] = {}
    fills: list[dict[str, Any]] = []
    skipped_trades: list[dict[str, Any]] = []

    for trade in sorted_trades:
        symbol_quotes = sorted_quotes.get(trade.symbol)
        if not symbol_quotes:
            skipped_trades.append(
                {
                    "symbol": trade.symbol,
                    "action": trade.action,
                    "executed_at": format_iso_utc(trade.executed_at),
                    "reason": "no_market_data",
                }
            )
            continue

        first_quote_time = symbol_quotes[0].emitted_at
        last_quote_time = symbol_quotes[-1].emitted_at
        if trade.executed_at < first_quote_time:
            skipped_trades.append(
                {
                    "symbol": trade.symbol,
                    "action": trade.action,
                    "executed_at": format_iso_utc(trade.executed_at),
                    "reason": "before_quote_window",
                }
            )
            continue

        if trade.executed_at > last_quote_time:
            trailing_age = (
                trade.executed_at - last_quote_time
            ).total_seconds()
            if trailing_age > max_quote_age_seconds:
                skipped_trades.append(
                    {
                        "symbol": trade.symbol,
                        "action": trade.action,
                        "executed_at": format_iso_utc(trade.executed_at),
                        "reason": "after_quote_window",
                    }
                )
                continue

        state = book_state.setdefault(
            trade.symbol,
            {"bid": None, "ask": None, "last": None, "emitted_at": None},
        )
        idx = quote_index[trade.symbol]
        while (
            idx < len(symbol_quotes)
            and symbol_quotes[idx].emitted_at <= trade.executed_at
        ):
            quote = symbol_quotes[idx]
            if quote.bid > 0.0:
                state["bid"] = quote.bid
            if quote.ask > 0.0:
                state["ask"] = quote.ask
            if quote.last > 0.0:
                state["last"] = quote.last
            state["emitted_at"] = quote.emitted_at
            idx += 1
        quote_index[trade.symbol] = idx

        active_bid: Optional[float] = state["bid"]
        active_ask: Optional[float] = state["ask"]
        active_last: Optional[float] = state["last"]
        quote_emitted_at: datetime = state["emitted_at"]

        spread_dollars: Optional[float] = None
        mid_price: Optional[float] = None
        spread_bps: Optional[float] = None
        if active_bid is not None and active_ask is not None:
            spread_dollars = active_ask - active_bid
            mid_price = (active_bid + active_ask) / 2.0
            if mid_price > 0.0:
                spread_bps = (spread_dollars / mid_price) * 10000.0

        expected_side: Optional[str] = None
        expected_price: Optional[float] = None
        if trade.action == "BUY":
            expected_side = "ask"
            expected_price = active_ask
        elif trade.action == "SELL":
            expected_side = "bid"
            expected_price = active_bid

        diff_vs_expected = (
            trade.price - expected_price
            if expected_price is not None
            else None
        )
        diff_vs_mid = (
            trade.price - mid_price if mid_price is not None else None
        )

        fills.append(
            {
                "symbol": trade.symbol,
                "action": trade.action,
                "executed_at": format_iso_utc(trade.executed_at),
                "fill_price": trade.price,
                "quantity": trade.quantity,
                "bid": active_bid,
                "ask": active_ask,
                "last": active_last,
                "mid": mid_price,
                "spread_dollars": spread_dollars,
                "spread_bps": spread_bps,
                "expected_side": expected_side,
                "expected_price": expected_price,
                "diff_vs_expected": diff_vs_expected,
                "diff_vs_mid": diff_vs_mid,
                "quote_emitted_at": format_iso_utc(quote_emitted_at),
                "quote_age_seconds": (
                    trade.executed_at - quote_emitted_at
                ).total_seconds(),
            }
        )

    buy_diffs = [
        row["diff_vs_expected"] for row in fills if row["action"] == "BUY"
    ]
    sell_diffs = [
        row["diff_vs_expected"] for row in fills if row["action"] == "SELL"
    ]

    return {
        "summary": {
            "total_trades": len(sorted_trades),
            "matched_trades": len(fills),
            "skipped_trades": len(skipped_trades),
            "avg_spread_dollars": _mean_or_none(
                [row["spread_dollars"] for row in fills]
            ),
            "avg_spread_bps": _mean_or_none(
                [row["spread_bps"] for row in fills]
            ),
            "avg_diff_vs_expected": _mean_or_none(
                [row["diff_vs_expected"] for row in fills]
            ),
            "buy_avg_diff_vs_ask": _mean_or_none(buy_diffs),
            "sell_avg_diff_vs_bid": _mean_or_none(sell_diffs),
            "avg_diff_vs_mid": _mean_or_none(
                [row["diff_vs_mid"] for row in fills]
            ),
        },
        "fills": fills,
        "skipped_trades": skipped_trades,
    }


def _fmt_qty(value: float) -> str:
    """Format a share quantity without trailing .0 when integral."""
    if abs(value - round(value)) <= FLAT_PNL_EPSILON:
        return str(int(round(value)))
    return f"{value:.2f}"


def _fmt_money(value: Optional[float], signed: bool = False) -> str:
    """Format a dollar amount with optional leading sign."""
    if value is None:
        return "-"
    if signed:
        prefix = "+" if value >= 0 else "-"
        return f"{prefix}${abs(value):,.2f}"
    return f"${value:,.2f}"


def _fmt_price(value: Optional[float]) -> str:
    """Format a quote or fill price."""
    if value is None:
        return "-"
    return f"{value:.2f}"


def _fmt_signed_price(value: Optional[float]) -> str:
    """Format a signed price difference."""
    if value is None:
        return "-"
    return f"{value:+.4f}"


def _fmt_pct(value: Optional[float], signed: bool = False) -> str:
    """Format a percentage value."""
    if value is None:
        return "-"
    if signed:
        return f"{value:+.2f}%"
    return f"{value:.2f}%"


def _fmt_opt_float(value: Optional[float], decimals: int = 2) -> str:
    """Format an optional floating-point number."""
    if value is None:
        return "-"
    return f"{value:.{decimals}f}"


def _short_utc_time(iso_timestamp: str) -> str:
    """Extract HH:MM:SS from an ISO-8601 UTC timestamp for compact tables."""
    parsed = parse_iso_timestamp(iso_timestamp)
    return parsed.strftime("%H:%M:%S")


def _render_table(
    headers: Sequence[str],
    rows: Sequence[Sequence[str]],
    right_align: Sequence[bool],
) -> list[str]:
    """Render a compact ASCII table aligned to column widths."""
    widths = [len(header) for header in headers]
    for row in rows:
        for idx, cell in enumerate(row):
            widths[idx] = max(widths[idx], len(cell))

    def format_row(cells: Sequence[str]) -> str:
        formatted = []
        for idx, cell in enumerate(cells):
            if right_align[idx]:
                formatted.append(cell.rjust(widths[idx]))
            else:
                formatted.append(cell.ljust(widths[idx]))
        return "  ".join(formatted)

    lines = [format_row(headers), "  ".join("-" * width for width in widths)]
    for row in rows:
        lines.append(format_row(row))
    return lines


def _format_open_positions_section(
    open_positions: Sequence[dict[str, Any]],
) -> list[str]:
    """Render the remaining open positions table."""
    if not open_positions:
        return ["Open Pos:     none"]
    position_rows = [
        [
            position["symbol"],
            _fmt_qty(position["quantity"]),
            _fmt_price(position["avg_entry_price"]),
            _fmt_money(position["cost_basis"]),
            str(position["lot_count"]),
            position["earliest_opened_at"],
        ]
        for position in open_positions
    ]
    return [
        "",
        "Open Positions",
        "--------------",
        *_render_table(
            ["Symbol", "Qty", "AvgEntry", "CostBasis", "Lots", "Earliest"],
            position_rows,
            [False, True, True, True, True, False],
        ),
    ]


def _format_symbol_summary_section(
    symbol_rows_data: Sequence[dict[str, Any]],
) -> list[str]:
    """Render the per-symbol summary table sorted by net P&L."""
    if not symbol_rows_data:
        return []
    symbol_rows = [
        [
            row["symbol"],
            str(row["buys"]),
            str(row["sells"]),
            str(row["round_trips"]),
            f"{row['wins']}/{row['losses']}/{row['flats']}",
            _fmt_pct(row["win_rate_pct"]),
            _fmt_money(row["net_pnl"], signed=True),
            _fmt_pct(row["net_pnl_pct"], signed=True),
            _fmt_qty(row["open_quantity"]),
        ]
        for row in symbol_rows_data
    ]
    return [
        "",
        "Per-Symbol Summary",
        "------------------",
        *_render_table(
            ["Sym", "B", "S", "RT", "W/L/F", "Win%", "Net P&L", "P&L%", "Open"],
            symbol_rows,
            [False, True, True, True, True, True, True, True, True],
        ),
    ]


def _format_hourly_summary_section(
    hourly_rows_data: Sequence[dict[str, Any]],
) -> list[str]:
    """Render the chronological UTC hourly summary table."""
    if not hourly_rows_data:
        return []
    hour_rows = [
        [
            row["hour_utc"],
            str(row["buys"]),
            str(row["sells"]),
            str(row["round_trips"]),
            f"{row['wins']}/{row['losses']}/{row['flats']}",
            _fmt_money(row["buy_notional"]),
            _fmt_money(row["net_pnl"], signed=True),
        ]
        for row in hourly_rows_data
    ]
    return [
        "",
        "Hourly Summary (UTC)",
        "--------------------",
        *_render_table(
            ["Hour (UTC)", "B", "S", "RT", "W/L/F", "Buy $", "Net P&L"],
            hour_rows,
            [False, True, True, True, True, True, True],
        ),
    ]


def _format_round_trips_section(
    title: str, entries: Sequence[dict[str, Any]]
) -> list[str]:
    """Render a top winners or top losers table."""
    if not entries:
        return []
    round_trip_rows = [
        [
            item["symbol"],
            _short_utc_time(item["entry_time"]),
            _short_utc_time(item["exit_time"]),
            f"{item['hold_minutes']:.1f}m",
            _fmt_qty(item["quantity"]),
            _fmt_money(item["pnl"], signed=True),
            _fmt_opt_float(item["buy_confidence"], 2),
            _fmt_opt_float(item["sell_confidence"], 2),
        ]
        for item in entries
    ]
    headers = [
        "Sym",
        "Entry",
        "Exit",
        "Hold",
        "Qty",
        "P&L",
        "BConf",
        "SConf",
    ]
    return [
        "",
        title,
        "-" * len(title),
        *_render_table(
            headers,
            round_trip_rows,
            [False, False, False, True, True, True, True, True],
        ),
    ]


def format_trades_report(report: dict[str, Any]) -> str:
    """Render a human-readable summary report for the trades subcommand."""
    summary = report["summary"]
    mode = summary["mode_breakdown"]
    hold = summary["hold_minutes"]
    lines: list[str] = ["Session Trade Summary", "====================="]

    lines.append(
        f"Trades:       {summary['total_trades']} "
        f"(BUY={summary['buys']}, SELL={summary['sells']}, "
        f"HOLD={summary['holds']})"
    )
    lines.append(
        f"Mode:         dry_run={mode['dry_run']}, live={mode['live']}"
    )
    if summary["first_trade_at"] and summary["last_trade_at"]:
        lines.append(
            f"Window (UTC): {summary['first_trade_at']} -> "
            f"{summary['last_trade_at']}"
        )
    else:
        lines.append("Window (UTC): (none)")

    lines.append(
        f"Notional:     buy={_fmt_money(summary['gross_buy_notional'])}, "
        f"sell={_fmt_money(summary['gross_sell_notional'])}"
    )
    lines.append(
        f"Realized P&L: "
        f"{_fmt_money(summary['net_realized_pnl'], signed=True)} "
        f"({_fmt_pct(summary['net_realized_pnl_pct'], signed=True)} "
        f"of buy notional)"
    )
    lines.append(
        f"Round-Trips:  {summary['completed_round_trips']} "
        f"(W={summary['wins']}, L={summary['losses']}, F={summary['flats']}, "
        f"win_rate={_fmt_pct(summary['win_rate_pct'])})"
    )

    profit_factor = summary["profit_factor"]
    if profit_factor is not None:
        profit_factor_display = f"{profit_factor:.2f}"
    elif summary["gross_profit"] > FLAT_PNL_EPSILON:
        profit_factor_display = "inf"
    else:
        profit_factor_display = "-"
    lines.append(
        f"Win / Loss:   avg_win={_fmt_money(summary['avg_win'], signed=True)}, "
        f"avg_loss={_fmt_money(summary['avg_loss'], signed=True)}, "
        f"pf={profit_factor_display}"
    )
    lines.append(
        f"Hold (min):   min={_fmt_opt_float(hold['min'], 1)}, "
        f"p25={_fmt_opt_float(hold['p25'], 1)}, "
        f"med={_fmt_opt_float(hold['median'], 1)}, "
        f"avg={_fmt_opt_float(hold['avg'], 1)}, "
        f"max={_fmt_opt_float(hold['max'], 1)}"
    )

    lines.extend(_format_open_positions_section(report["open_positions"]))

    if report["unmatched_sells"]:
        lines.append(
            f"Unmatched:    {len(report['unmatched_sells'])} sell fill(s) "
            f"without open buy lots"
        )

    lines.extend(_format_symbol_summary_section(report["by_symbol"]))
    lines.extend(_format_hourly_summary_section(report["by_hour_utc"]))
    lines.extend(
        _format_round_trips_section("Top Winners", report["top_winners"])
    )
    lines.extend(
        _format_round_trips_section("Top Losers", report["top_losers"])
    )

    return "\n".join(lines)


def format_candles_report(report: dict[str, Any]) -> str:
    """Render a human-readable summary report for the candles subcommand."""
    config = report["config"]
    lines: list[str] = [
        "Candle Session Summary",
        "======================",
        (
            f"Windows (UTC): "
            f"RTH={config['rth_start_utc']}..{config['rth_end_utc']}, "
            f"taper={config['taper_start_utc']}..{config['rth_end_utc']}"
        ),
    ]

    symbols = report["symbols"]
    if not symbols:
        lines.append("No candle data found.")
        return "\n".join(lines)

    table_rows = []
    for item in symbols:
        if item["first_opened_at"] and item["last_opened_at"]:
            span = (
                f"{_short_utc_time(item['first_opened_at'])}"
                f"..{_short_utc_time(item['last_opened_at'])}"
            )
        else:
            span = "-"
        table_rows.append(
            [
                item["symbol"],
                str(item["bucket_count"]),
                f"{int(round(item['step_seconds']))}s",
                span,
                _fmt_pct(item["rth_return_pct"], signed=True),
                _fmt_pct(item["post_taper_return_pct"], signed=True),
                str(item["rth_gap_count"]),
                str(item["extended_gap_count"]),
            ]
        )

    lines.append("")
    lines.extend(
        _render_table(
            [
                "Sym",
                "Bkts",
                "Step",
                "Span (UTC)",
                "RTH%",
                "Taper%",
                "RTHGap",
                "ExtGap",
            ],
            table_rows,
            [False, True, True, False, True, True, True, True],
        )
    )

    gap_lines: list[str] = []
    for item in symbols:
        for label, gaps in (
            ("RTH", item["rth_gaps"]),
            ("EXT", item["extended_gaps"]),
        ):
            for gap in gaps:
                gap_lines.append(
                    f"  {item['symbol']} [{label}] "
                    f"{gap['from_opened_at']} -> {gap['to_opened_at']} "
                    f"({int(round(gap['gap_seconds']))}s, "
                    f"~{gap['missing_buckets']} missing)"
                )
    if gap_lines:
        lines.append("")
        lines.append("Detected Gaps")
        lines.append("-------------")
        lines.extend(gap_lines)

    return "\n".join(lines)


def format_fills_report(report: dict[str, Any]) -> str:
    """Render a human-readable summary report for the fills subcommand."""
    summary = report["summary"]
    lines: list[str] = ["Fill Quality Analysis", "====================="]
    lines.append(
        f"Matched:     {summary['matched_trades']} / {summary['total_trades']} "
        f"(skipped={summary['skipped_trades']})"
    )
    lines.append(
        f"Avg Spread:  {_fmt_money(summary['avg_spread_dollars'])} "
        f"({_fmt_opt_float(summary['avg_spread_bps'], 2)} bps)"
    )
    lines.append(
        f"Avg Diff:    vs_ask(BUY)="
        f"{_fmt_signed_price(summary['buy_avg_diff_vs_ask'])}, "
        f"vs_bid(SELL)={_fmt_signed_price(summary['sell_avg_diff_vs_bid'])}, "
        f"vs_mid={_fmt_signed_price(summary['avg_diff_vs_mid'])}"
    )

    fills = report["fills"]
    if fills:
        lines.append("")
        rows = [
            [
                row["symbol"],
                row["action"],
                _short_utc_time(row["executed_at"]),
                _fmt_price(row["fill_price"]),
                _fmt_price(row["bid"]),
                _fmt_price(row["ask"]),
                _fmt_price(row["last"]),
                _fmt_opt_float(row["spread_dollars"], 2),
                _fmt_opt_float(row["spread_bps"], 1),
                _fmt_signed_price(row["diff_vs_expected"]),
                _fmt_signed_price(row["diff_vs_mid"]),
            ]
            for row in fills
        ]
        lines.extend(
            _render_table(
                [
                    "Sym",
                    "Act",
                    "Time",
                    "Fill",
                    "Bid",
                    "Ask",
                    "Last",
                    "Sprd",
                    "Bps",
                    "vsExp",
                    "vsMid",
                ],
                rows,
                [
                    False,
                    False,
                    False,
                    True,
                    True,
                    True,
                    True,
                    True,
                    True,
                    True,
                    True,
                ],
            )
        )

    skipped = report["skipped_trades"]
    if skipped:
        counts: dict[str, int] = defaultdict(int)
        for item in skipped:
            counts[item["reason"]] += 1
        parts = [f"{reason}={counts[reason]}" for reason in sorted(counts)]
        lines.append("")
        lines.append(f"Skipped trades: {', '.join(parts)}")

    return "\n".join(lines)


def build_parser() -> argparse.ArgumentParser:
    """Build the CLI argument parser for all post-run analysis subcommands."""
    parser = argparse.ArgumentParser(
        prog="analyze_session.py",
        description=(
            "Analyze howling-reader-mcp JSON exports for trades, candles, "
            "and fill quality."
        ),
    )
    parser.add_argument(
        "--json",
        dest="as_json",
        action="store_true",
        default=False,
        help="Emit machine-readable JSON output.",
    )

    subparsers = parser.add_subparsers(dest="command", required=True)

    trades_parser = subparsers.add_parser(
        "trades",
        help="Analyze executed trades with FIFO round-trip matching.",
    )
    trades_parser.add_argument(
        "--top",
        type=int,
        default=DEFAULT_TOP_COUNT,
        help="Number of top winners and losers to display (default: 5).",
    )
    trades_parser.add_argument(
        "--json",
        dest="as_json",
        action="store_true",
        default=argparse.SUPPRESS,
        help="Emit machine-readable JSON output.",
    )
    trades_parser.add_argument(
        "files",
        nargs="+",
        help="One or more get_trades JSON files (or '-' for stdin).",
    )

    candles_parser = subparsers.add_parser(
        "candles",
        help="Analyze OHLCV candle returns and RTH/extended-hours gaps.",
    )
    candles_parser.add_argument(
        "--rth-start",
        default=DEFAULT_RTH_START,
        help="RTH start time in HH:MM UTC (default: 14:30).",
    )
    candles_parser.add_argument(
        "--rth-end",
        default=DEFAULT_RTH_END,
        help="RTH end time in HH:MM UTC (default: 21:00).",
    )
    candles_parser.add_argument(
        "--taper-start",
        default=DEFAULT_TAPER_START,
        help="Post-taper window start in HH:MM UTC (default: 19:00).",
    )
    candles_parser.add_argument(
        "--bucket-seconds",
        type=int,
        default=None,
        help="Expected candle step in seconds (inferred if omitted).",
    )
    candles_parser.add_argument(
        "--json",
        dest="as_json",
        action="store_true",
        default=argparse.SUPPRESS,
        help="Emit machine-readable JSON output.",
    )
    candles_parser.add_argument(
        "files",
        nargs="+",
        help="One or more get_candles JSON files (or '-' for stdin).",
    )

    fills_parser = subparsers.add_parser(
        "fills",
        help="Evaluate trade fill prices against reconstructed Level-1 quotes.",
    )
    fills_parser.add_argument(
        "--max-quote-age",
        type=float,
        default=DEFAULT_MAX_QUOTE_AGE_SECONDS,
        help=(
            "Max seconds after a symbol's last quote to still match a trade "
            "(default: 60)."
        ),
    )
    fills_parser.add_argument(
        "--json",
        dest="as_json",
        action="store_true",
        default=argparse.SUPPRESS,
        help="Emit machine-readable JSON output.",
    )
    fills_parser.add_argument(
        "trades_file",
        help="get_trades JSON file (or '-' for stdin).",
    )
    fills_parser.add_argument(
        "market_files",
        nargs="+",
        help="One or more get_market_data JSON files.",
    )

    return parser


def _run_trades_command(
    args: argparse.Namespace, stdin: Optional[TextIO]
) -> tuple[dict[str, Any], str]:
    """Execute the trades subcommand and return (json_data, text_report)."""
    all_trades: list[TradeRecord] = []
    for path in args.files:
        payload = load_json_source(path, stdin=stdin)
        all_trades.extend(parse_trades_payload(payload))
    report = analyze_trades(all_trades, top_count=args.top)
    return report, format_trades_report(report)


def _run_candles_command(
    args: argparse.Namespace, stdin: Optional[TextIO]
) -> tuple[dict[str, Any], str]:
    """Execute the candles subcommand and return (json_data, text_report)."""
    candles_by_symbol: dict[str, list[CandleRecord]] = defaultdict(list)
    for path in args.files:
        payload = load_json_source(path, stdin=stdin)
        top_symbol, records = parse_candles_payload(payload)
        if top_symbol is not None:
            candles_by_symbol.setdefault(top_symbol, [])
        for record in records:
            candles_by_symbol[record.symbol].append(record)
    report = analyze_candles(
        candles_by_symbol=candles_by_symbol,
        rth_start=parse_hhmm(args.rth_start),
        rth_end=parse_hhmm(args.rth_end),
        taper_start=parse_hhmm(args.taper_start),
        bucket_seconds=args.bucket_seconds,
    )
    return report, format_candles_report(report)


def _run_fills_command(
    args: argparse.Namespace, stdin: Optional[TextIO]
) -> tuple[dict[str, Any], str]:
    """Execute the fills subcommand and return (json_data, text_report)."""
    trades_payload = load_json_source(args.trades_file, stdin=stdin)
    trades = parse_trades_payload(trades_payload)

    quotes_by_symbol: dict[str, list[QuoteRecord]] = defaultdict(list)
    for path in args.market_files:
        payload = load_json_source(path, stdin=stdin)
        top_symbol, records = parse_quotes_payload(payload)
        if top_symbol is not None:
            quotes_by_symbol.setdefault(top_symbol, [])
        for record in records:
            quotes_by_symbol[record.symbol].append(record)

    report = analyze_fills(
        trades=trades,
        quotes_by_symbol=quotes_by_symbol,
        max_quote_age_seconds=args.max_quote_age,
    )
    return report, format_fills_report(report)


def main(
    argv: Optional[Sequence[str]] = None,
    stdin: Optional[TextIO] = None,
    stdout: Optional[TextIO] = None,
    stderr: Optional[TextIO] = None,
) -> int:
    """CLI entrypoint returning process exit status."""
    out_stream = stdout if stdout is not None else sys.stdout
    err_stream = stderr if stderr is not None else sys.stderr
    parser = build_parser()
    args = parser.parse_args(argv)

    try:
        if args.command == "trades":
            report, rendered = _run_trades_command(args, stdin)
        elif args.command == "candles":
            report, rendered = _run_candles_command(args, stdin)
        elif args.command == "fills":
            report, rendered = _run_fills_command(args, stdin)
        else:
            raise ValueError(f"Unknown command '{args.command}'.")
    except (OSError, ValueError) as err:
        print(f"error: {err}", file=err_stream)
        return 1

    if getattr(args, "as_json", False):
        print(json.dumps(report, indent=2, allow_nan=False), file=out_stream)
    else:
        print(rendered, file=out_stream)
    return 0


if __name__ == "__main__":
    sys.exit(main())
