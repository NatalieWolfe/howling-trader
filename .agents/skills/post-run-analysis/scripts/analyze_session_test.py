"""Unit tests for analyze_session.py post-run analysis CLI."""

from __future__ import annotations

import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

import analyze_session as cli  # noqa: E402


def _write_json(directory: str, filename: str, payload: object) -> str:
    """Write payload as JSON inside directory and return its file path."""
    path = os.path.join(directory, filename)
    with open(path, "w", encoding="utf-8") as handle:
        json.dump(payload, handle)
    return path


class TradesAnalysisTest(unittest.TestCase):
    """Tests for FIFO trade matching and session trade metrics."""

    def test_fifo_multi_fill_scale_in(self) -> None:
        """Two buy fills closed by one sell match in FIFO order."""
        payload = {
            "trades": [
                {
                    "executed_at": "2026-04-15T14:30:00Z",
                    "symbol": "NVDA",
                    "action": "BUY",
                    "price": 100.0,
                    "quantity": 10,
                    "confidence": 0.70,
                    "dry_run": True,
                },
                {
                    "executed_at": "2026-04-15T14:35:00Z",
                    "symbol": "NVDA",
                    "action": "BUY",
                    "price": 102.0,
                    "quantity": 10,
                    "confidence": 0.80,
                    "dry_run": True,
                },
                {
                    "executed_at": "2026-04-15T14:45:00Z",
                    "symbol": "NVDA",
                    "action": "SELL",
                    "price": 105.0,
                    "quantity": 20,
                    "confidence": 0.90,
                    "dry_run": True,
                },
            ]
        }
        report = cli.analyze_trades(cli.parse_trades_payload(payload))
        summary = report["summary"]

        self.assertEqual(summary["total_trades"], 3)
        self.assertEqual(summary["buys"], 2)
        self.assertEqual(summary["sells"], 1)
        self.assertEqual(summary["holds"], 0)
        self.assertEqual(summary["mode_breakdown"], {"dry_run": 3, "live": 0})
        self.assertEqual(summary["completed_round_trips"], 2)
        self.assertEqual(summary["wins"], 2)
        self.assertEqual(summary["losses"], 0)
        self.assertEqual(summary["flats"], 0)
        self.assertAlmostEqual(summary["gross_buy_notional"], 2020.0)
        self.assertAlmostEqual(summary["gross_sell_notional"], 2100.0)
        self.assertAlmostEqual(summary["net_realized_pnl"], 80.0)
        self.assertAlmostEqual(
            summary["net_realized_pnl_pct"], (80.0 / 2020.0) * 100.0
        )
        self.assertEqual(report["open_positions"], [])
        self.assertEqual(report["unmatched_sells"], [])

        winners = report["top_winners"]
        self.assertEqual(len(winners), 2)
        self.assertAlmostEqual(winners[0]["pnl"], 50.0)
        self.assertAlmostEqual(winners[0]["hold_minutes"], 15.0)
        self.assertAlmostEqual(winners[0]["buy_confidence"], 0.70)
        self.assertAlmostEqual(winners[0]["sell_confidence"], 0.90)
        self.assertAlmostEqual(winners[1]["pnl"], 30.0)
        self.assertAlmostEqual(winners[1]["hold_minutes"], 10.0)
        self.assertAlmostEqual(winners[1]["buy_confidence"], 0.80)

    def test_partial_close_and_open_inventory(self) -> None:
        """One buy partially closed across two sells leaves remaining shares."""
        payload = {
            "trades": [
                {
                    "executed_at": "2026-04-15T15:00:00Z",
                    "symbol": "AAPL",
                    "action": "BUY",
                    "price": 200.0,
                    "quantity": 10,
                    "confidence": 0.65,
                    "dry_run": False,
                },
                {
                    "executed_at": "2026-04-15T15:10:00Z",
                    "symbol": "AAPL",
                    "action": "SELL",
                    "price": 203.0,
                    "quantity": 4,
                    "confidence": 0.75,
                    "dry_run": False,
                },
                {
                    "executed_at": "2026-04-15T15:25:00Z",
                    "symbol": "AAPL",
                    "action": "SELL",
                    "price": 199.0,
                    "quantity": 3,
                    "confidence": 0.85,
                    "dry_run": False,
                },
            ]
        }
        report = cli.analyze_trades(cli.parse_trades_payload(payload))
        summary = report["summary"]

        self.assertEqual(summary["mode_breakdown"], {"dry_run": 0, "live": 3})
        self.assertEqual(summary["completed_round_trips"], 2)
        self.assertEqual(summary["wins"], 1)
        self.assertEqual(summary["losses"], 1)
        self.assertAlmostEqual(summary["net_realized_pnl"], 9.0)
        self.assertAlmostEqual(summary["avg_win"], 12.0)
        self.assertAlmostEqual(summary["avg_loss"], -3.0)
        self.assertAlmostEqual(summary["profit_factor"], 4.0)

        open_positions = report["open_positions"]
        self.assertEqual(len(open_positions), 1)
        self.assertEqual(open_positions[0]["symbol"], "AAPL")
        self.assertAlmostEqual(open_positions[0]["quantity"], 3.0)
        self.assertAlmostEqual(open_positions[0]["avg_entry_price"], 200.0)
        self.assertAlmostEqual(open_positions[0]["cost_basis"], 600.0)
        self.assertEqual(open_positions[0]["lot_count"], 1)

    def test_win_loss_flat_hold_stats_hourly_and_symbol_sort(self) -> None:
        """Win/loss/flat counts, hold quantiles, hourly buckets, and sorting."""
        payload = {
            "trades": [
                # NVDA: +$40 win, 10m hold (exit 14:40Z).
                {
                    "executed_at": "2026-04-15T14:30:00Z",
                    "symbol": "NVDA",
                    "action": "BUY",
                    "price": 100.0,
                    "quantity": 10,
                    "confidence": 0.8,
                    "dry_run": True,
                },
                {
                    "executed_at": "2026-04-15T14:40:00Z",
                    "symbol": "NVDA",
                    "action": "SELL",
                    "price": 104.0,
                    "quantity": 10,
                    "confidence": 0.9,
                    "dry_run": True,
                },
                # AMD: $0 flat, 20m hold (exit 15:20Z).
                {
                    "executed_at": "2026-04-15T15:00:00Z",
                    "symbol": "AMD",
                    "action": "BUY",
                    "price": 50.0,
                    "quantity": 10,
                    "confidence": 0.5,
                    "dry_run": True,
                },
                {
                    "executed_at": "2026-04-15T15:20:00Z",
                    "symbol": "AMD",
                    "action": "SELL",
                    "price": 50.0,
                    "quantity": 10,
                    "confidence": 0.5,
                    "dry_run": True,
                },
                # MU: -$20 loss, 30m hold (exit 16:00Z), plus a HOLD.
                {
                    "executed_at": "2026-04-15T15:30:00Z",
                    "symbol": "MU",
                    "action": "BUY",
                    "price": 80.0,
                    "quantity": 10,
                    "confidence": 0.6,
                    "dry_run": False,
                },
                {
                    "executed_at": "2026-04-15T15:45:00Z",
                    "symbol": "MU",
                    "action": "HOLD",
                    "price": 79.0,
                    "quantity": 0,
                    "confidence": 0.1,
                    "dry_run": False,
                },
                {
                    "executed_at": "2026-04-15T16:00:00Z",
                    "symbol": "MU",
                    "action": "SELL",
                    "price": 78.0,
                    "quantity": 10,
                    "confidence": 0.7,
                    "dry_run": False,
                },
                # NVDA second win: +$60, 40m hold (exit 16:40Z).
                {
                    "executed_at": "2026-04-15T16:00:00Z",
                    "symbol": "NVDA",
                    "action": "BUY",
                    "price": 100.0,
                    "quantity": 10,
                    "confidence": 0.85,
                    "dry_run": True,
                },
                {
                    "executed_at": "2026-04-15T16:40:00Z",
                    "symbol": "NVDA",
                    "action": "SELL",
                    "price": 106.0,
                    "quantity": 10,
                    "confidence": 0.95,
                    "dry_run": True,
                },
            ]
        }
        report = cli.analyze_trades(
            cli.parse_trades_payload(payload), top_count=1
        )
        summary = report["summary"]

        self.assertEqual(summary["total_trades"], 9)
        self.assertEqual(summary["buys"], 4)
        self.assertEqual(summary["sells"], 4)
        self.assertEqual(summary["holds"], 1)
        self.assertEqual(summary["mode_breakdown"], {"dry_run": 6, "live": 3})
        self.assertEqual(summary["completed_round_trips"], 4)
        self.assertEqual(summary["wins"], 2)
        self.assertEqual(summary["losses"], 1)
        self.assertEqual(summary["flats"], 1)
        self.assertAlmostEqual(summary["win_rate_pct"], 50.0)
        self.assertAlmostEqual(summary["avg_win"], 50.0)
        self.assertAlmostEqual(summary["avg_loss"], -20.0)
        self.assertAlmostEqual(summary["profit_factor"], 5.0)
        self.assertAlmostEqual(summary["net_realized_pnl"], 80.0)

        # Hold durations: [10, 20, 30, 40].
        hold = summary["hold_minutes"]
        self.assertAlmostEqual(hold["min"], 10.0)
        self.assertAlmostEqual(hold["p25"], 17.5)
        self.assertAlmostEqual(hold["median"], 25.0)
        self.assertAlmostEqual(hold["avg"], 25.0)
        self.assertAlmostEqual(hold["max"], 40.0)

        # Per-symbol sorted by net P&L desc: NVDA (+100), AMD (0), MU (-20).
        by_symbol = report["by_symbol"]
        self.assertEqual(
            [row["symbol"] for row in by_symbol], ["NVDA", "AMD", "MU"]
        )
        self.assertAlmostEqual(by_symbol[0]["net_pnl"], 100.0)
        self.assertAlmostEqual(by_symbol[2]["net_pnl"], -20.0)

        # Hourly UTC grouping sorted chronologically.
        by_hour = report["by_hour_utc"]
        self.assertEqual(
            [row["hour_utc"] for row in by_hour],
            ["2026-04-15 14:00Z", "2026-04-15 15:00Z", "2026-04-15 16:00Z"],
        )
        self.assertAlmostEqual(by_hour[0]["net_pnl"], 40.0)
        self.assertAlmostEqual(by_hour[1]["net_pnl"], 0.0)
        self.assertAlmostEqual(by_hour[2]["net_pnl"], 40.0)

        # --top 1 limits winners and losers lists.
        self.assertEqual(len(report["top_winners"]), 1)
        self.assertAlmostEqual(report["top_winners"][0]["pnl"], 60.0)
        self.assertEqual(len(report["top_losers"]), 1)
        self.assertAlmostEqual(report["top_losers"][0]["pnl"], -20.0)

    def test_multi_file_pagination_merge_out_of_order(self) -> None:
        """Paginated get_trades files given out of order merge and sort."""
        page2 = {
            "trades": [
                {
                    "executed_at": "2026-04-15T14:40:00Z",
                    "symbol": "NVDA",
                    "action": "SELL",
                    "price": 110.0,
                    "quantity": 5,
                    "confidence": 0.9,
                    "dry_run": True,
                }
            ],
            "offset": 1,
            "has_more": False,
        }
        page1 = {
            "trades": [
                {
                    "executed_at": "2026-04-15T14:30:00Z",
                    "symbol": "NVDA",
                    "action": "BUY",
                    "price": 100.0,
                    "quantity": 5,
                    "confidence": 0.8,
                    "dry_run": True,
                }
            ],
            "offset": 0,
            "has_more": True,
        }
        with tempfile.TemporaryDirectory() as tmpdir:
            path2 = _write_json(tmpdir, "page2.json", page2)
            path1 = _write_json(tmpdir, "page1.json", page1)
            stdout = io.StringIO()
            exit_code = cli.main(
                ["trades", "--json", path2, path1], stdout=stdout
            )

        self.assertEqual(exit_code, 0)
        report = json.loads(stdout.getvalue())
        self.assertEqual(report["summary"]["completed_round_trips"], 1)
        self.assertAlmostEqual(report["summary"]["net_realized_pnl"], 50.0)
        self.assertEqual(
            report["summary"]["first_trade_at"], "2026-04-15T14:30:00Z"
        )
        self.assertEqual(
            report["summary"]["last_trade_at"], "2026-04-15T14:40:00Z"
        )

    def test_empty_trades_and_unmatched_sell(self) -> None:
        """Empty trade list produces zeroed stats; stray sell is recorded."""
        empty_report = cli.analyze_trades([])
        self.assertEqual(empty_report["summary"]["total_trades"], 0)
        self.assertIsNone(empty_report["summary"]["first_trade_at"])
        self.assertIsNone(empty_report["summary"]["win_rate_pct"])
        self.assertIsNone(empty_report["summary"]["hold_minutes"]["median"])

        stray_sell = cli.parse_trades_payload(
            {
                "trades": [
                    {
                        "executed_at": "2026-04-15T14:35:00Z",
                        "symbol": "RIVN",
                        "action": "SELL",
                        "price": 12.0,
                        "quantity": 5,
                        "dry_run": True,
                    }
                ]
            }
        )
        unmatched_report = cli.analyze_trades(stray_sell)
        self.assertEqual(
            unmatched_report["summary"]["completed_round_trips"], 0
        )
        self.assertEqual(len(unmatched_report["unmatched_sells"]), 1)
        self.assertAlmostEqual(
            unmatched_report["unmatched_sells"][0]["unmatched_quantity"], 5.0
        )


class CandlesAnalysisTest(unittest.TestCase):
    """Tests for candle RTH/post-taper return and gap classification."""

    def test_rth_taper_returns_and_gap_classification(self) -> None:
        """Computes RTH & post-taper returns and splits RTH vs ext gaps."""
        payload = {
            "symbol": "NVDA",
            "candles": [
                # Pre-market gap: 14:20 -> 14:29 (step inferred as 60s).
                {
                    "opened_at": "2026-04-15T14:20:00Z",
                    "open": 98.0,
                    "close": 99.0,
                    "high": 99.5,
                    "low": 97.5,
                    "volume": 100,
                },
                {
                    "opened_at": "2026-04-15T14:29:00Z",
                    "open": 99.0,
                    "close": 100.0,
                    "high": 100.0,
                    "low": 99.0,
                    "volume": 100,
                },
                # RTH start (14:30) and consecutive 14:31 candle.
                {
                    "opened_at": "2026-04-15T14:30:00Z",
                    "open": 100.0,
                    "close": 101.0,
                    "high": 101.5,
                    "low": 99.8,
                    "volume": 500,
                },
                {
                    "opened_at": "2026-04-15T14:31:00Z",
                    "open": 101.0,
                    "close": 102.0,
                    "high": 102.0,
                    "low": 100.9,
                    "volume": 400,
                },
                # RTH gap from 14:31 -> 19:00 (post-taper start).
                {
                    "opened_at": "2026-04-15T19:00:00Z",
                    "open": 105.0,
                    "close": 106.0,
                    "high": 106.5,
                    "low": 104.5,
                    "volume": 300,
                },
                # RTH gap from 19:00 -> 20:59 (last RTH candle).
                {
                    "opened_at": "2026-04-15T20:59:00Z",
                    "open": 109.0,
                    "close": 110.25,
                    "high": 110.5,
                    "low": 108.5,
                    "volume": 350,
                },
                # After-hours candle at 21:00, then ext gap to 21:05.
                {
                    "opened_at": "2026-04-15T21:00:00Z",
                    "open": 110.25,
                    "close": 110.5,
                    "high": 110.5,
                    "low": 110.0,
                    "volume": 50,
                },
                {
                    "opened_at": "2026-04-15T21:05:00Z",
                    "open": 110.5,
                    "close": 111.0,
                    "high": 111.0,
                    "low": 110.5,
                    "volume": 40,
                },
            ],
        }
        top_symbol, records = cli.parse_candles_payload(payload)
        self.assertEqual(top_symbol, "NVDA")

        report = cli.analyze_candles(
            candles_by_symbol={"NVDA": records},
            rth_start=cli.parse_hhmm("14:30"),
            rth_end=cli.parse_hhmm("21:00"),
            taper_start=cli.parse_hhmm("19:00"),
            bucket_seconds=None,
        )
        sym = report["symbols"][0]

        self.assertEqual(sym["bucket_count"], 8)
        self.assertAlmostEqual(sym["step_seconds"], 60.0)
        # RTH open=100.0 -> close=110.25 => +10.25%.
        self.assertAlmostEqual(sym["rth_return_pct"], 10.25)
        # Post-taper open=105.0 -> close=110.25 => +5.0%.
        self.assertAlmostEqual(sym["post_taper_return_pct"], 5.0)
        # Two RTH gaps (14:31->19:00, 19:00->20:59), two ext gaps.
        self.assertEqual(sym["rth_gap_count"], 2)
        self.assertEqual(sym["extended_gap_count"], 2)

    def test_explicit_vs_inferred_bucket_seconds(self) -> None:
        """Explicit --bucket-seconds overrides inferred minimum diff."""
        payload = {
            "symbol": "AAPL",
            "candles": [
                {
                    "opened_at": "2026-04-15T15:00:00Z",
                    "open": 200.0,
                    "close": 201.0,
                    "high": 201.0,
                    "low": 200.0,
                    "volume": 100,
                },
                {
                    "opened_at": "2026-04-15T15:10:00Z",
                    "open": 201.0,
                    "close": 202.0,
                    "high": 202.0,
                    "low": 201.0,
                    "volume": 100,
                },
            ],
        }
        _, records = cli.parse_candles_payload(payload)

        # Inferred step is 600s -> 0 gaps.
        inferred = cli.analyze_candles(
            candles_by_symbol={"AAPL": records},
            rth_start=cli.parse_hhmm("14:30"),
            rth_end=cli.parse_hhmm("21:00"),
            taper_start=cli.parse_hhmm("19:00"),
            bucket_seconds=None,
        )
        self.assertAlmostEqual(inferred["symbols"][0]["step_seconds"], 600.0)
        self.assertEqual(inferred["symbols"][0]["rth_gap_count"], 0)

        # Explicit 300s step -> 1 RTH gap (1 missing bucket).
        explicit = cli.analyze_candles(
            candles_by_symbol={"AAPL": records},
            rth_start=cli.parse_hhmm("14:30"),
            rth_end=cli.parse_hhmm("21:00"),
            taper_start=cli.parse_hhmm("19:00"),
            bucket_seconds=300,
        )
        self.assertAlmostEqual(explicit["symbols"][0]["step_seconds"], 300.0)
        self.assertEqual(explicit["symbols"][0]["rth_gap_count"], 1)
        self.assertEqual(
            explicit["symbols"][0]["rth_gaps"][0]["missing_buckets"], 1
        )

    def test_empty_candles_defaults_step_to_60s(self) -> None:
        """Empty candle payload reports zero buckets and 60s default step."""
        report = cli.analyze_candles(
            candles_by_symbol={"MU": []},
            rth_start=cli.parse_hhmm("14:30"),
            rth_end=cli.parse_hhmm("21:00"),
            taper_start=cli.parse_hhmm("19:00"),
            bucket_seconds=None,
        )
        sym = report["symbols"][0]
        self.assertEqual(sym["symbol"], "MU")
        self.assertEqual(sym["bucket_count"], 0)
        self.assertAlmostEqual(sym["step_seconds"], 60.0)
        self.assertIsNone(sym["rth_return_pct"])
        self.assertIsNone(sym["post_taper_return_pct"])
        self.assertEqual(sym["rth_gap_count"], 0)
        self.assertEqual(sym["extended_gap_count"], 0)


class FillsAnalysisTest(unittest.TestCase):
    """Tests for delta-encoded quote carry-forward and fill quality metrics."""

    def test_delta_encoded_carry_forward_and_spread_slippage(self) -> None:
        """Carries forward non-zero bid/ask/last across 0.0 delta quotes."""
        trades = cli.parse_trades_payload(
            {
                "trades": [
                    {
                        "executed_at": "2026-04-15T14:35:05Z",
                        "symbol": "NVDA",
                        "action": "BUY",
                        "price": 100.12,
                        "quantity": 10,
                        "dry_run": True,
                    },
                    {
                        "executed_at": "2026-04-15T14:35:15Z",
                        "symbol": "NVDA",
                        "action": "SELL",
                        "price": 99.98,
                        "quantity": 10,
                        "dry_run": True,
                    },
                ]
            }
        )
        _, quotes = cli.parse_quotes_payload(
            {
                "symbol": "NVDA",
                "quotes": [
                    # Full initial quote.
                    {
                        "emitted_at": "2026-04-15T14:35:00Z",
                        "bid": 100.00,
                        "ask": 100.10,
                        "last": 100.05,
                    },
                    # Delta update: only last changes, bid/ask are 0.0.
                    {
                        "emitted_at": "2026-04-15T14:35:03Z",
                        "bid": 0.0,
                        "ask": 0.0,
                        "last": 100.08,
                    },
                    # Delta update before SELL: only bid changes.
                    {
                        "emitted_at": "2026-04-15T14:35:10Z",
                        "bid": 100.02,
                        "ask": 0.0,
                        "last": 0.0,
                    },
                    # Quote after SELL should not affect prior trades.
                    {
                        "emitted_at": "2026-04-15T14:35:20Z",
                        "bid": 99.50,
                        "ask": 99.60,
                        "last": 99.55,
                    },
                ],
            }
        )

        report = cli.analyze_fills(trades, {"NVDA": quotes})
        self.assertEqual(report["summary"]["matched_trades"], 2)
        self.assertEqual(report["summary"]["skipped_trades"], 0)

        buy_fill = report["fills"][0]
        self.assertEqual(buy_fill["action"], "BUY")
        self.assertAlmostEqual(buy_fill["bid"], 100.00)
        self.assertAlmostEqual(buy_fill["ask"], 100.10)
        self.assertAlmostEqual(buy_fill["last"], 100.08)
        self.assertAlmostEqual(buy_fill["mid"], 100.05)
        self.assertAlmostEqual(buy_fill["spread_dollars"], 0.10)
        self.assertAlmostEqual(
            buy_fill["spread_bps"], (0.10 / 100.05) * 10000.0
        )
        self.assertEqual(buy_fill["expected_side"], "ask")
        self.assertAlmostEqual(buy_fill["diff_vs_expected"], 0.02)
        self.assertAlmostEqual(buy_fill["diff_vs_mid"], 0.07)

        sell_fill = report["fills"][1]
        self.assertEqual(sell_fill["action"], "SELL")
        self.assertAlmostEqual(sell_fill["bid"], 100.02)
        self.assertAlmostEqual(sell_fill["ask"], 100.10)
        self.assertAlmostEqual(sell_fill["last"], 100.08)
        self.assertAlmostEqual(sell_fill["mid"], 100.06)
        self.assertAlmostEqual(sell_fill["spread_dollars"], 0.08)
        self.assertEqual(sell_fill["expected_side"], "bid")
        self.assertAlmostEqual(sell_fill["diff_vs_expected"], -0.04)
        self.assertAlmostEqual(sell_fill["diff_vs_mid"], -0.08)

    def test_missing_quote_and_partial_book_handling(self) -> None:
        """Skips uncovered symbols/windows and tolerates missing ask/bid."""
        trades = cli.parse_trades_payload(
            {
                "trades": [
                    # Before first NVDA quote -> skipped.
                    {
                        "executed_at": "2026-04-15T14:30:00Z",
                        "symbol": "NVDA",
                        "action": "BUY",
                        "price": 100.0,
                        "quantity": 1,
                        "dry_run": True,
                    },
                    # Covered by NVDA quote that only has bid (ask=0.0).
                    {
                        "executed_at": "2026-04-15T14:35:05Z",
                        "symbol": "NVDA",
                        "action": "BUY",
                        "price": 100.5,
                        "quantity": 1,
                        "dry_run": True,
                    },
                    # Hours after NVDA quote window -> skipped.
                    {
                        "executed_at": "2026-04-15T18:00:00Z",
                        "symbol": "NVDA",
                        "action": "SELL",
                        "price": 101.0,
                        "quantity": 1,
                        "dry_run": True,
                    },
                    # Symbol with no market data -> skipped.
                    {
                        "executed_at": "2026-04-15T14:35:05Z",
                        "symbol": "AAPL",
                        "action": "BUY",
                        "price": 200.0,
                        "quantity": 1,
                        "dry_run": True,
                    },
                ]
            }
        )
        _, nvda_quotes = cli.parse_quotes_payload(
            {
                "symbol": "NVDA",
                "quotes": [
                    {
                        "emitted_at": "2026-04-15T14:35:00Z",
                        "bid": 100.0,
                        "ask": 0.0,
                        "last": 100.1,
                    }
                ],
            }
        )

        report = cli.analyze_fills(trades, {"NVDA": nvda_quotes})
        self.assertEqual(report["summary"]["matched_trades"], 1)
        self.assertEqual(report["summary"]["skipped_trades"], 3)

        matched = report["fills"][0]
        self.assertAlmostEqual(matched["bid"], 100.0)
        self.assertIsNone(matched["ask"])
        self.assertIsNone(matched["spread_dollars"])
        self.assertIsNone(matched["spread_bps"])
        self.assertIsNone(matched["diff_vs_expected"])
        self.assertIsNone(matched["diff_vs_mid"])

        reasons = [item["reason"] for item in report["skipped_trades"]]
        self.assertEqual(
            reasons,
            [
                "before_quote_window",
                "no_market_data",
                "after_quote_window",
            ],
        )


class CliInvocationTest(unittest.TestCase):
    """End-to-end tests exercising main() text and JSON modes."""

    def test_trades_stdin_and_human_output(self) -> None:
        """main() reads trades from stdin ('-') and formats tables cleanly."""
        mcp_wrapped = {
            "content": [
                {
                    "type": "text",
                    "text": json.dumps(
                        {
                            "trades": [
                                {
                                    "executed_at": "2026-04-15T14:30:00Z",
                                    "symbol": "NVDA",
                                    "action": "BUY",
                                    "price": 120.0,
                                    "quantity": 5,
                                    "confidence": 0.75,
                                    "dry_run": True,
                                },
                                {
                                    "executed_at": "2026-04-15T14:40:00Z",
                                    "symbol": "NVDA",
                                    "action": "SELL",
                                    "price": 122.0,
                                    "quantity": 5,
                                    "confidence": 0.85,
                                    "dry_run": True,
                                },
                            ]
                        }
                    ),
                }
            ]
        }
        stdout = io.StringIO()
        stderr = io.StringIO()
        exit_code = cli.main(
            ["trades", "-"],
            stdin=io.StringIO(json.dumps(mcp_wrapped)),
            stdout=stdout,
            stderr=stderr,
        )
        self.assertEqual(exit_code, 0)
        self.assertEqual(stderr.getvalue(), "")
        output = stdout.getvalue()
        self.assertIn("Session Trade Summary", output)
        self.assertIn("Per-Symbol Summary", output)
        self.assertIn("Hourly Summary (UTC)", output)
        self.assertIn("Top Winners", output)
        self.assertIn("+$10.00", output)

    def test_candles_and_fills_cli_json_and_text(self) -> None:
        """main() supports --json before or after subcommand and text mode."""
        candles_payload = {
            "symbol": "NVDA",
            "candles": [
                {
                    "opened_at": "2026-04-15T14:30:00Z",
                    "open": 100.0,
                    "close": 102.0,
                    "high": 102.5,
                    "low": 99.5,
                    "volume": 1000,
                },
                {
                    "opened_at": "2026-04-15T19:00:00Z",
                    "open": 102.0,
                    "close": 104.0,
                    "high": 104.5,
                    "low": 101.5,
                    "volume": 900,
                },
            ],
        }
        trades_payload = {
            "trades": [
                {
                    "executed_at": "2026-04-15T14:31:00Z",
                    "symbol": "NVDA",
                    "action": "BUY",
                    "price": 100.10,
                    "quantity": 10,
                    "dry_run": True,
                }
            ]
        }
        quotes_payload = {
            "symbol": "NVDA",
            "quotes": [
                {
                    "emitted_at": "2026-04-15T14:30:59Z",
                    "bid": 100.00,
                    "ask": 100.10,
                    "last": 100.05,
                }
            ],
        }
        with tempfile.TemporaryDirectory() as tmpdir:
            candles_path = _write_json(tmpdir, "candles.json", candles_payload)
            trades_path = _write_json(tmpdir, "trades.json", trades_payload)
            quotes_path = _write_json(tmpdir, "quotes.json", quotes_payload)

            # --json before subcommand for candles.
            out_candles = io.StringIO()
            code = cli.main(
                [
                    "--json",
                    "candles",
                    "--bucket-seconds",
                    "60",
                    candles_path,
                ],
                stdout=out_candles,
            )
            self.assertEqual(code, 0)
            parsed_candles = json.loads(out_candles.getvalue())
            self.assertEqual(parsed_candles["symbols"][0]["symbol"], "NVDA")
            self.assertEqual(parsed_candles["symbols"][0]["rth_gap_count"], 1)

            # Human-readable candles output.
            out_candles_txt = io.StringIO()
            code = cli.main(
                ["candles", "--bucket-seconds", "60", candles_path],
                stdout=out_candles_txt,
            )
            self.assertEqual(code, 0)
            self.assertIn("Candle Session Summary", out_candles_txt.getvalue())
            self.assertIn("Detected Gaps", out_candles_txt.getvalue())

            # --json after subcommand for fills.
            out_fills = io.StringIO()
            code = cli.main(
                ["fills", "--json", trades_path, quotes_path],
                stdout=out_fills,
            )
            self.assertEqual(code, 0)
            parsed_fills = json.loads(out_fills.getvalue())
            self.assertEqual(parsed_fills["summary"]["matched_trades"], 1)
            self.assertAlmostEqual(
                parsed_fills["fills"][0]["diff_vs_expected"], 0.0
            )

            # Human-readable fills output.
            out_fills_txt = io.StringIO()
            code = cli.main(
                ["fills", trades_path, quotes_path], stdout=out_fills_txt
            )
            self.assertEqual(code, 0)
            self.assertIn("Fill Quality Analysis", out_fills_txt.getvalue())

    def test_invalid_inputs_return_nonzero(self) -> None:
        """Errors like naive timestamps or missing files exit with code 1."""
        stderr = io.StringIO()
        code = cli.main(
            ["trades", "-"],
            stdin=io.StringIO(
                json.dumps(
                    {
                        "trades": [
                            {
                                "executed_at": "2026-04-15T14:30:00",
                                "symbol": "NVDA",
                                "action": "BUY",
                                "price": 100.0,
                                "quantity": 1,
                            }
                        ]
                    }
                )
            ),
            stderr=stderr,
        )
        self.assertEqual(code, 1)
        self.assertIn("timezone offset", stderr.getvalue())

        stderr_missing = io.StringIO()
        code_missing = cli.main(
            ["trades", "/nonexistent/path/trades.json"],
            stderr=stderr_missing,
        )
        self.assertEqual(code_missing, 1)
        self.assertIn("error:", stderr_missing.getvalue())

        stderr_window = io.StringIO()
        code_window = cli.main(
            [
                "candles",
                "--rth-start",
                "21:00",
                "--rth-end",
                "14:30",
                "-",
            ],
            stdin=io.StringIO(json.dumps({"symbol": "NVDA", "candles": []})),
            stderr=stderr_window,
        )
        self.assertEqual(code_window, 1)
        self.assertIn("--rth-start", stderr_window.getvalue())

        stderr_bucket = io.StringIO()
        code_bucket = cli.main(
            ["candles", "--bucket-seconds", "0", "-"],
            stdin=io.StringIO(json.dumps({"symbol": "NVDA", "candles": []})),
            stderr=stderr_bucket,
        )
        self.assertEqual(code_bucket, 1)
        self.assertIn("--bucket-seconds", stderr_bucket.getvalue())

    def test_overnight_gap_classified_as_extended(self) -> None:
        """Gap from Day 1 after-hours to Day 2 RTH open is extended-hours."""
        payload = {
            "symbol": "NVDA",
            "candles": [
                {
                    "opened_at": "2026-04-15T20:59:00Z",
                    "open": 100.0,
                    "close": 101.0,
                    "high": 101.0,
                    "low": 100.0,
                    "volume": 100,
                },
                {
                    "opened_at": "2026-04-16T14:30:00Z",
                    "open": 102.0,
                    "close": 103.0,
                    "high": 103.0,
                    "low": 102.0,
                    "volume": 100,
                },
            ],
        }
        _, records = cli.parse_candles_payload(payload)
        report = cli.analyze_candles(
            candles_by_symbol={"NVDA": records},
            rth_start=cli.parse_hhmm("14:30"),
            rth_end=cli.parse_hhmm("21:00"),
            taper_start=cli.parse_hhmm("19:00"),
            bucket_seconds=60,
        )
        sym = report["symbols"][0]
        self.assertEqual(sym["rth_gap_count"], 0)
        self.assertEqual(sym["extended_gap_count"], 1)


if __name__ == "__main__":
    unittest.main()
