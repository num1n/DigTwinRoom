import json
import random
import time
import paho.mqtt.client as mqtt

ROOM = "living"
lamp_on = 0


def publish_lamp(client):
    client.publish(
        f"room/{ROOM}/sensors/lamp",
        json.dumps({"value": lamp_on, "unit": "bool", "ts": int(time.time())}),
    )


def on_connect(client, userdata, flags, reason_code, properties):
    print("Simulator connected:", reason_code)
    client.subscribe(f"room/{ROOM}/cmd/light")
    publish_lamp(client)


def on_message(client, userdata, msg):
    global lamp_on
    try:
        state = json.loads(msg.payload)["state"]
        lamp_on = 1 if state == "on" else 0
        print("Lamp command received:", state)
        publish_lamp(client)  # report the new state straight away
    except Exception as e:
        print("Bad command:", e)


client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
client.on_connect = on_connect
client.on_message = on_message
client.connect("localhost", 1883)
client.loop_start()

# name: [current value, unit, max step, min, max]
sensors = {
    "temperature": [22.0, "C", 0.3, 15, 32],
    "humidity":    [45.0, "%", 1.0, 20, 80],
    "light":       [60.0, "%", 5.0, 0, 100],
    "noise":       [30.0, "%", 8.0, 0, 100],
}

while True:
    for name, s in sensors.items():
        s[0] = min(s[4], max(s[3], s[0] + random.uniform(-s[2], s[2])))
        payload = {"value": round(s[0], 1), "unit": s[1], "ts": int(time.time())}
        client.publish(f"room/{ROOM}/sensors/{name}", json.dumps(payload))
    client.publish(
        f"room/{ROOM}/sensors/motion",
        json.dumps({"value": random.choice([0, 0, 0, 1]), "unit": "bool", "ts": int(time.time())}),
    )
    publish_lamp(client)
    print("Published")
    time.sleep(3)