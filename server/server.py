import os
import json
import asyncio
from datetime import datetime, timezone
from contextlib import asynccontextmanager
from typing import Literal
from fastapi.responses import FileResponse
from fastapi.staticfiles import StaticFiles
import psycopg
from psycopg.rows import dict_row
import paho.mqtt.client as mqtt
from dotenv import load_dotenv
from fastapi import FastAPI, WebSocket, WebSocketDisconnect
from fastapi.middleware.cors import CORSMiddleware
from pydantic import BaseModel

load_dotenv()

DB = dict(host="localhost", port=5432, dbname="smartroom",
          user="postgres", password=os.environ["PG_PASSWORD"])
ROOM = "living"

clients: set[WebSocket] = set()
loop: asyncio.AbstractEventLoop | None = None
mqtt_client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
mqtt_db = None  # connection used only by the MQTT thread


async def broadcast(message: dict):
    for ws in list(clients):
        try:
            await ws.send_json(message)
        except Exception:
            clients.discard(ws)


def on_connect(client, userdata, flags, reason_code, properties):
    print("MQTT connected:", reason_code)
    client.subscribe(f"room/{ROOM}/sensors/+")


def on_message(client, userdata, msg):
    try:
        sensor = msg.topic.split("/")[-1]
        data = json.loads(msg.payload)
        value = float(data["value"])
        unit = data.get("unit")
        mqtt_db.execute(
            "INSERT INTO readings (sensor, value, unit) VALUES (%s, %s, %s)",
            (sensor, value, unit),
        )
        message = {"sensor": sensor, "value": value, "unit": unit,
                   "ts": datetime.now(timezone.utc).isoformat()}
        asyncio.run_coroutine_threadsafe(broadcast(message), loop)
    except Exception as e:
        print("Bad message on", msg.topic, "-", e)


@asynccontextmanager
async def lifespan(app: FastAPI):
    global loop, mqtt_db
    loop = asyncio.get_running_loop()
    mqtt_db = psycopg.connect(**DB, autocommit=True)
    mqtt_client.on_connect = on_connect
    mqtt_client.on_message = on_message
    mqtt_client.connect("localhost", 1883)
    mqtt_client.loop_start()
    yield
    mqtt_client.loop_stop()
    mqtt_db.close()


app = FastAPI(lifespan=lifespan)
app.mount("/static", StaticFiles(directory="static"), name="static")
app.add_middleware(CORSMiddleware, allow_origins=["*"],
                   allow_methods=["*"], allow_headers=["*"])


@app.get("/api/latest")
def latest():
    with psycopg.connect(**DB, row_factory=dict_row) as conn:
        return conn.execute(
            "SELECT DISTINCT ON (sensor) sensor, value, unit, ts "
            "FROM readings ORDER BY sensor, ts DESC"
        ).fetchall()

@app.get("/")
def index():
    return FileResponse("index.html")

@app.get("/api/history")
def history(sensor: str, hours: float = 1):
    with psycopg.connect(**DB, row_factory=dict_row) as conn:
        return conn.execute(
            "SELECT value, ts FROM readings WHERE sensor = %s "
            "AND ts > now() - %s * interval '1 hour' ORDER BY ts",
            (sensor, hours),
        ).fetchall()


class LightCmd(BaseModel):
    state: Literal["on", "off"]


@app.post("/api/light")
def set_light(cmd: LightCmd):
    mqtt_client.publish(f"room/{ROOM}/cmd/light",
                        json.dumps({"state": cmd.state}), qos=1)
    return {"sent": cmd.state}


@app.websocket("/ws")
async def ws_endpoint(ws: WebSocket):
    await ws.accept()
    clients.add(ws)
    try:
        while True:
            await ws.receive_text()
    except WebSocketDisconnect:
        clients.discard(ws)