-- Run inside the "smartroom" database
CREATE TABLE IF NOT EXISTS readings (
  id BIGSERIAL PRIMARY KEY,
  sensor TEXT NOT NULL,
  value DOUBLE PRECISION NOT NULL,
  unit TEXT,
  ts TIMESTAMPTZ NOT NULL DEFAULT now()
);
CREATE INDEX IF NOT EXISTS readings_sensor_ts ON readings (sensor, ts DESC);
