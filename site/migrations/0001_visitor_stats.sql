-- Clothbound.app first-party privacy-preserving visitor analytics schema
-- No cookies, no raw IPs stored; daily hashes auto-prune after 3 days.

CREATE TABLE IF NOT EXISTS site_totals (
  id INTEGER PRIMARY KEY CHECK (id = 1),
  unique_visitors INTEGER NOT NULL DEFAULT 0,
  page_views INTEGER NOT NULL DEFAULT 0,
  updated_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%SZ', 'now'))
);

INSERT OR IGNORE INTO site_totals (id, unique_visitors, page_views)
VALUES (1, 0, 0);

CREATE TABLE IF NOT EXISTS daily_site_stats (
  day TEXT PRIMARY KEY,
  unique_visitors INTEGER NOT NULL DEFAULT 0,
  page_views INTEGER NOT NULL DEFAULT 0
);

CREATE TABLE IF NOT EXISTS daily_page_stats (
  day TEXT NOT NULL,
  path TEXT NOT NULL,
  unique_visitors INTEGER NOT NULL DEFAULT 0,
  page_views INTEGER NOT NULL DEFAULT 0,
  PRIMARY KEY (day, path)
);

CREATE TABLE IF NOT EXISTS daily_visitors (
  day TEXT NOT NULL,
  path TEXT NOT NULL,
  visitor_hash TEXT NOT NULL,
  last_seen_at INTEGER NOT NULL,
  PRIMARY KEY (day, path, visitor_hash)
);

CREATE INDEX IF NOT EXISTS idx_daily_visitors_day ON daily_visitors(day);
