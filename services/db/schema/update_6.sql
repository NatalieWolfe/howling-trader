CREATE TABLE market_hours (
  market_date           TEXT PRIMARY KEY,
  market_opened_at      TIMESTAMP NULL,
  market_closed_at      TIMESTAMP NULL,
  pre_market_opened_at  TIMESTAMP NULL,
  after_hours_closed_at TIMESTAMP NULL,
  updated_at            TIMESTAMP NOT NULL
);

UPDATE howling_version SET v = 6, updated_at = CURRENT_TIMESTAMP;
