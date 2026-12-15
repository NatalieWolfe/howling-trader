CREATE TABLE market_hours (
  market_date   TEXT PRIMARY KEY,
  is_open       BOOLEAN NOT NULL,
  regular_open  TIMESTAMP NULL,
  regular_close TIMESTAMP NULL,
  pre_open      TIMESTAMP NULL,
  post_close    TIMESTAMP NULL,
  updated_at    TIMESTAMP NOT NULL
);

UPDATE howling_version SET v = 6, updated_at = CURRENT_TIMESTAMP;
