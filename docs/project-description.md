# DigTwinRoom – digitálne dvojča miestnosti

Školský projekt IoT, EUBA FHI. Autori: Yevhenii Yevsikov, Dmytro Lykov.

DigTwinRoom prenáša stav skutočnej miestnosti do jej virtuálnej kópie v reálnom čase. Mikrokontrolér ESP32 meria teplotu, vlhkosť, osvetlenie, hluk a pohyb. Dáta posiela cez Wi-Fi a MQTT na server, ten ich ukladá do databázy a webová aplikácia ich zobrazuje v kartách, v grafe histórie a v 3D modeli izby.

## 1. Prečo projekt vznikol

O stave miestnosti zvyčajne rozhodujeme odhadom: je tu teplo, dusno, tma, hlučno? Nikto však nevie povedať, ako sa to menilo počas dňa, a nikto nevidí stav miestnosti, keď v nej nie je. Projekt rieši tri praktické veci:

- **Komfort:** teplota a vlhkosť ukážu, kedy vetrať alebo vykurovať.
- **Prostredie na učenie a spánok:** osvetlenie a hluk sa merajú plynule, nie od ucha (užitočné napríklad na internáte).
- **Prítomnosť:** snímač pohybu hovorí, či je v miestnosti niekto prítomný.

Dáta sa ukladajú do databázy, takže vidíme aj trendy, nielen aktuálny stav. Zároveň je to kompletná ukážka IoT reťazca od senzora až po vizualizáciu.

## 2. Ako to funguje

```
DHT11, LDR, mikrofón, PIR
          │
        ESP32 ──Wi-Fi──► Mosquitto (MQTT broker) ──► FastAPI server ──► PostgreSQL
                                                        │ WebSocket
                                                        ▼
                                     Prehliadač: karty + graf histórie + 3D izba
```

1. **Meranie.** ESP32 číta senzory a každých 0,5 s odošle všetky hodnoty spolu (DHT11 sa číta raz za 2 s, pretože je pomalý). Hluk sa počíta ako RMS signálu mikrofónu a prepočítava na percentá, svetlo sa spriemeruje z viacerých vzoriek a kalibruje. PIR sa prvých 30 s ignoruje (zahrievanie).
2. **Prenos.** Každá hodnota ide ako JSON `{"value": 26.3, "unit": "C"}` do témy `room/living/sensors/<senzor>` (`temperature`, `humidity`, `light`, `noise`, `motion`, `lamp`). Stav dosky sa hlási v téme `room/living/status`.
3. **Spracovanie.** Server (FastAPI) je odberateľ MQTT tém. Každú správu uloží do tabuľky `readings` v PostgreSQL a okamžite ju pošle všetkým pripojeným prehliadačom cez WebSocket.
4. **Zobrazenie.** Webová stránka (`index.html`) ukazuje karty s aktuálnymi hodnotami, graf histórie vybraného senzora a 3D model izby (three.js). V modeli sa mení jas scény podľa svetla a pohyb rozsvieti indikátor.
5. **Spätný smer.** Tlačidlo lampy v rozhraní odošle `POST /api/light`, server publikuje príkaz do témy `room/living/cmd/light` a ESP32 ho vykoná a potvrdí. Tým je overená obojsmerná komunikácia (lampa je voliteľná, používa vstavanú LED na doske).

| Senzor | Meria | Pin ESP32 |
|---|---|---|
| DHT11 | teplota, vlhkosť | D25 |
| LDR modul | osvetlenie | D34 |
| Mikrofón (A0) | hluk | D35 |
| PIR HC-SR501 | pohyb | D27 (napájanie z VIN, 5 V) |

Moduly DHT11, LDR a mikrofón sú napájané z pinu D32 (výstup 3,3 V), pretože pin 3V3 bol na nepájivom poli zakrytý doskou ESP32.

### Rozhranie servera

| Adresa | Účel |
|---|---|
| `GET /` | webová aplikácia |
| `GET /api/latest` | posledná hodnota každého senzora |
| `GET /api/history?sensor=noise&hours=1` | história senzora |
| `POST /api/light` | zapnutie alebo vypnutie lampy |
| `WS /ws` | živé hodnoty pre prehliadač |

## 3. Ako nám projekt pomáha

- **Vidíme dianie aj naživo, aj spätne.** Namiesto odhadu máme čísla a graf za posledné hodiny.
- **Máme overený celý reťazec.** Zapojenie senzorov, firmvér, MQTT, databázu, REST a WebSocket sme postavili sami a vieme každú časť vysvetliť.
- **Rozšíriteľnosť.** Každý senzor je samostatná MQTT téma, takže nový senzor znamená pár riadkov kódu na doske, server ho prevezme automaticky.
- **Reálne skúsenosti.** Pri vývoji sme riešili praktické problémy (zdieľané AD prevodníky, nasýtenie svetelného senzora, sieť, ovládače), ktoré v učebniciach nie sú.

## 4. Spustenie

**Potrebné:** ESP32 so senzormi, Arduino IDE (balík *esp32*, knižnice PubSubClient, DHT sensor library, Adafruit Unified Sensor), Mosquitto, PostgreSQL, Python 3.

1. **Databáza.** Vytvor databázu `smartroom` a spusti `db/schema.sql`.
2. **Konfigurácia.** Skopíruj `.env.example` na `.env` a vyplň `PG_PASSWORD`.
3. **Mosquitto.** Do `mosquitto.conf` pridaj `listener 1883` a `allow_anonymous true`, reštartuj službu a povoľ port 1883 vo firewalle.
4. **Python.** `pip install -r requirements.txt`
5. **Firmvér.** V `firmware/room_twin/room_twin.ino` vyplň `WIFI_SSID`, `WIFI_PASS` a `MQTT_HOST` (IPv4 adresa PC, sieť 2,4 GHz) a nahraj ho do dosky.
6. **Server.** `python -m uvicorn server:app --reload` a otvor `http://localhost:8000`.
7. **Test bez hardvéru.** `simulator.py` posiela falošné hodnoty (nespúšťaj ho spolu s doskou).

## 5. Štruktúra repozitára

```
server.py            FastAPI server (MQTT -> PostgreSQL -> WebSocket)
index.html           dashboard a 3D izba
static/room.glb      3D model miestnosti
simulator.py         simulátor senzorov
test_db.py           test pripojenia k databáze
db/schema.sql        schéma databázy
firmware/room_twin/  kód pre ESP32
```

## 6. Obmedzenia a ďalší vývoj

- Systém je viazaný na miesto: Wi-Fi a adresa servera sú v kóde a všetko beží na jednom PC v rovnakej sieti. Riešenie: konfiguračný portál na doske a hosting servera v cloude alebo na Raspberry Pi.
- Senzory sú lacné: DHT11 má presnosť ±2 °C, svetlo a hluk sú len relatívne v %. Riešenie: presnejšie senzory (SHT31, BH1750, INMP441) a kalibrácia.
- Žiadne zabezpečenie: anonymný MQTT a dashboard bez prihlásenia. Riešenie: heslo a TLS pre MQTT, prihlásenie do webu.
- Jedna miestnosť je pevne v kóde (`living`). Riešenie: MQTT témy podľa miestnosti a ich výber v rozhraní.
- Plánované rozšírenia: CO₂ senzor (SCD40) a viac miestností.