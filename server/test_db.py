import os
import psycopg
from dotenv import load_dotenv

load_dotenv()

conn = psycopg.connect(
    host="localhost",
    port=5432,
    dbname="smartroom",
    user="postgres",
    password=os.environ["PG_PASSWORD"],
)

with conn:
    with conn.cursor() as cur:
        cur.execute(
            "INSERT INTO readings (sensor, value, unit) VALUES (%s, %s, %s)",
            ("temperature", 23.4, "C"),
        )
        cur.execute("SELECT sensor, value, unit, ts FROM readings ORDER BY ts DESC LIMIT 5")
        for row in cur.fetchall():
            print(row)

conn.close()