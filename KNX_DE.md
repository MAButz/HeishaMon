# KNX-Unterstützung

*English version: [KNX.md](KNX.md)*

HeishaMon kann ein KNX-Gerät in deinem IP-Netz sein: Werte der Wärmepumpe werden auf KNX-Gruppenadressen gesendet, und die Wärmepumpe lässt sich über KNX-Gruppenadressen steuern. Das funktioniert auf der kleinen (ESP8266) und der großen (ESP32-S3) Platine.

Grundlage ist der Stack [thelsing/knx](https://github.com/thelsing/knx). Die Einrichtung folgt dem Muster von Tasmota: **alles wird auf der Weboberfläche von HeishaMon eingestellt, nichts wird mit der ETS programmiert.** Es gibt keinen ETS-Produktdatenbankeintrag für HeishaMon.

KNX ist nicht in der Standard-Firmware enthalten. Die Binärdateien in `binaries/` und die normalen Build-Skripte enthalten es nicht; siehe [Bauen](#bauen).

## Was du brauchst

- Eine mit KNX-Unterstützung gebaute Firmware.
- HeishaMon spricht **KNXnet/IP-Routing** (Multicast `224.0.23.12`, Port `3671`). Um Geräte auf der Zweidrahtleitung zu erreichen, brauchst du einen KNX-IP-**Router**. Eine reine KNX-IP-Schnittstelle (nur Tunneling) reicht nicht. Software wie Home Assistant, openHAB, ioBroker oder knxd kann Routing direkt mithören.
- Multicast muss zwischen HeishaMon und dem Router funktionieren. Manche WLAN-Access-Points und Switches filtern es (suche nach „IGMP Snooping" oder „Multicast-Optimierung", wenn keine Telegramme ankommen).

KNX läuft neben MQTT; beides kann gleichzeitig genutzt werden.

## Einrichtung

KNX wird in den **Einstellungen** (Settings) der Weboberfläche eingeschaltet, wie die anderen Funktionen: *Enable KNX (KNXnet/IP routing)*. Der Schalter wirkt beim Speichern der Einstellungen, ohne Neustart. KNX belegt keinen Speicher, bis es nach einem Start zum ersten Mal eingeschaltet wird.

Die Adressen werden auf der Seite **KNX** im Menü eingestellt. Den Menüpunkt gibt es nur, solange KNX eingeschaltet ist. Beim Ausschalten bleiben die gespeicherten Adressen erhalten.

Solange KNX eingeschaltet ist, zeigt die Startseite in der Statusleiste ein Feld **KNX** (gesendete und empfangene Telegramme, oder den Zustand, wenn KNX nicht läuft) und einen Reiter **KNX** mit den verknüpften Gruppenadressen und den aktuellen Werten.

| Einstellung | Bedeutung |
| ---- | ---- |
| Individual address | Die physikalische KNX-Adresse von HeishaMon (`Bereich.Linie.Gerät`, Standard `1.1.250`). Sie muss eindeutig sein und zur Linie deines KNX-IP-Routers passen. |
| Values sent to KNX | Eine Zeile je Wert: der Wert (jedes Topic, das per MQTT ausgegeben wird, steht mit seinem MQTT-Namen in einer Liste), der Datenpunkttyp und die Gruppenadresse. |
| Commands received from KNX | Eine Zeile je Befehl: der Befehl (jeder `Set...`-Befehl aus [MQTT-Topics.md](MQTT-Topics.md), auch die der Optional-PCB, oder eine [Regel](#regeln-per-knx-starten)), der Datenpunkttyp und die Gruppenadresse. |

Werte, Befehle und Datenpunkttypen werden aus Listen gewählt. Die Auswahl eines Werts oder Befehls wählt einen passenden Datenpunkttyp vor, den du ändern kannst.

**Save and restart** prüft die Konfiguration, speichert sie und startet HeishaMon neu. Ist etwas falsch (unbekannter Name, ungültige Gruppenadresse, doppelt verwendete Gruppenadresse, nicht unterstützter Datenpunkttyp), wird nichts gespeichert, und die Seite nennt die fehlerhafte Zeile.

Grenzen: 32 Werte und 16 Befehle auf der kleinen Platine, 64 Werte und 32 Befehle auf der großen. Eine Gruppenadresse kann nur in einer Zeile verwendet werden.

### Werte

- Ein Wert wird gesendet, wenn er sich ändert (verglichen nach der Umwandlung in den Datenpunkttyp; eine Temperatur, die sich nur in der dritten Nachkommastelle ändert, wird also nicht wiederholt).
- Eine Leseanfrage (`GroupValueRead`) auf der Gruppenadresse wird mit dem aktuellen Wert beantwortet, sobald die Wärmepumpe ihn einmal gemeldet hat.
- Telegramme werden zeitlich verteilt (höchstens etwa 30 pro Sekunde), auch wenn sich nach dem Start alle Werte auf einmal ändern.
- Ein Wert, der nicht in seinen Datenpunkttyp passt (zum Beispiel `-1` in einem vorzeichenlosen Typ), wird nicht gesendet; die KNX-Seite zählt diese Fälle.
- Nach einem Verlust der Netzwerkverbindung werden alle bekannten Werte einmal neu gesendet.
- Die Topic-Gruppen der MQTT-Einstellungen spielen keine Rolle: Ein Wert geht auch dann auf KNX, wenn seine Gruppe nicht per MQTT veröffentlicht wird.

Stürzt das Gerät in der ersten Minute nach dem Start von KNX ab, bleibt KNX nach dem folgenden Neustart aus (die KNX-Seite zeigt das an), damit die Weboberfläche erreichbar bleibt. Der nächste Neustart startet es wieder.

### Befehle

Ein Telegramm auf die Gruppenadresse führt den Befehl mit dem empfangenen Wert aus, genau wie eine Nachricht auf das MQTT-Topic `commands/<Name>`. Beispiele:

| Befehl | Datenpunkttyp | Wert |
| ---- | ---- | ---- |
| `SetHeatpump` | 1.001 | 1 = ein, 0 = aus |
| `SetForceDHW` | 1.001 | 1 = einmalige Warmwasserladung starten |
| `SetOperationMode` | 5.010 | 0 Heizen, 1 Kühlen, 2 Auto, 3 nur Warmwasser, 4 Heizen + Warmwasser, 5 Kühlen + Warmwasser, 6 Auto + Warmwasser |
| `SetDHWTemp` | 9.001 | Warmwasser-Solltemperatur, 40 bis 75 |
| `SetZ1HeatRequestTemperature` | 9.001 oder 6.010 | Verschiebung der Heizkurve -5 bis 5 oder direkte Temperatur |
| `SetQuietMode` | 5.010 | 0 aus, 1 bis 3 = Stufe |
| `SetPowerfulMode` | 5.010 | 0 aus, 1 = 30 min, 2 = 60 min, 3 = 90 min |
| `SetHolidayMode` | 1.001 | 1 = ein |

Ganze Zahlen werden als ganze Zahlen weitergegeben (`48`), andere Werte mit einer Nachkommastelle (`48.5`). Nur die 4-Byte-Gleitkommatypen (14.x) werden mit allen Stellen weitergegeben (`21.25`). `SetCurves` steht nicht zur Verfügung, weil es ein JSON-Dokument braucht. Im Modus *Listen only* werden Befehle ignoriert, wie Befehle per MQTT. Befehle der Optional-PCB setzen voraus, dass die Optional-PCB-Emulation eingeschaltet ist.

Lege einen Befehl und den zugehörigen Statuswert nicht auf dieselbe Gruppenadresse; nimm eine Gruppenadresse für den Befehl und eine andere für den Status, wie in KNX üblich.

### Regeln per KNX starten

Eine Gruppenadresse kann statt eines Befehls an die Wärmepumpe auch eine der [Regeln](README_DE.md) (Rules) auf dem Gerät starten. Dabei wirken zwei getrennte Dinge zusammen:

1. **Der Auslöser, auf der KNX-Seite.** Die Befehlsliste enthält unter *Start a rule* die Namen `DHWOneShot` und `Rule1` bis `Rule8`. Einem solchen Namen eine Gruppenadresse zu geben heißt nur: Ein Telegramm auf dieser Gruppenadresse startet den Regel-Block mit diesem Namen. Mehr macht die Firmware nicht. Enthalten die Regeln keinen Block mit diesem Namen, passiert nichts.
2. **Die Regel, auf der Rules-Seite.** Der Block ist gewöhnlicher Regeltext in derselben Sprache wie alle anderen HeishaMon-Regeln. Dort kannst du ihn lesen, ändern und löschen.

Fest vorgegeben sind nur die Namen. Was passiert, steht immer in deinen Regeln.

Beispiel: `Rule1` mit Datenpunkttyp 1.001 auf eine Gruppenadresse legen und Folgendes auf der Rules-Seite eintragen. Ein KNX-Taster schaltet dann den Flüstermodus:

```
on knx#Rule1 then
   if knx#Rule1 == 1 then
      @SetQuietMode = 3;
   else
      @SetQuietMode = 0;
   end
end
```

`knx#Rule1` ist der Wert des letzten Telegramms (`NULL` vor dem ersten). Jedes Telegramm startet den Block, auch mit unverändertem Wert. Nur die Namen aus der Liste sind erlaubt; Regeln mit einem anderen `knx#`-Namen werden abgelehnt. Regeln, die `knx#` verwenden, lassen sich nur auf einer Firmware mit KNX-Unterstützung laden.

#### Die Warmwasser-Einmalladung (DHWOneShot)

`SetForceDHW` allein wirkt nur, wenn die Wärmepumpe eingeschaltet ist und in einem Betriebsmodus mit Warmwasser läuft. `DHWOneShot` ist eine fertige Regel, die sich um den Rest kümmert: Eine `1` bereitet die Wärmepumpe vor, startet eine Warmwasserladung und stellt danach den Zustand von vorher wieder her. Eine `0` bricht eine laufende Einmalladung ab.

| Zustand vorher | Während der Ladung | Danach |
| ---- | ---- | ---- |
| ein, in einem Modus mit Warmwasser | unverändert | unverändert |
| ein, Heizen / Kühlen / Auto ohne Warmwasser | derselbe Modus mit Warmwasser | der Modus von vorher |
| **aus** (zum Beispiel im Sommer) | eingeschaltet, im Modus „nur Warmwasser", damit das Haus weder geheizt noch gekühlt wird | **wieder aus**, mit dem Modus von vorher |

Die Regel ist nicht in der Firmware versteckt. Die Firmware trägt ihren Text als Vorlage mit, und der Knopf *Add the hot water one-shot rules* auf der KNX-Seite hängt diese Vorlage an die Regeln des Geräts an. Danach steht sie auf der Rules-Seite wie eine selbst geschriebene Regel. Ohne den Knopfdruck (oder eigenes Einfügen des Textes) ist die Regel nicht vorhanden, und ein Telegramm bewirkt nichts. Deine vorhandenen Regeln bleiben erhalten; lehnt das Gerät die kombinierten Regeln ab, bleiben die alten bestehen.

Einrichten:

1. KNX-Seite: den Befehl `DHWOneShot` mit Datenpunkttyp 1.001 und einer Gruppenadresse anlegen, dann *Save and restart*.
2. KNX-Seite: einmal *Add the hot water one-shot rules* drücken. Auf der Rules-Seite prüfen, dass der Block `on knx#DHWOneShot then` vorhanden ist.
3. Eine `1` auf der Gruppenadresse startet die Einmalladung.

Um den Ablauf auf KNX zu verfolgen, sende `Force_DHW_State`, `Operating_Mode_State` und `Heatpump_State` auf eigene Gruppenadressen.

Gut zu wissen:

- Jeder Schritt wird an der Rückmeldung der Wärmepumpe geprüft und wiederholt, falls ein Befehl verloren ging, höchstens ein Befehl alle 30 Sekunden. Das Einschalten einer ausgeschalteten Wärmepumpe dauert deshalb etwa eine Minute, bevor die Ladung beginnt.
- Jedes Warten ist begrenzt. Startet die Wärmepumpe die Ladung nicht, gibt die Regel nach einigen Minuten auf und stellt den vorherigen Zustand wieder her. Eine Ladung, die nie als beendet gemeldet wird, wird nach vier Stunden gestoppt.
- Die Regel stellt wieder her, was sie sich beim Start gemerkt hat. Ändert jemand während der Ladung den Modus oder den Ein/Aus-Zustand, wird das am Ende überschrieben.
- Ein Neustart von HeishaMon während einer Einmalladung vergisst sie; der Zustand wird dann nicht wiederhergestellt.

Die Regel verlässt sich auf zwei Dinge, die die Wärmepumpe laut Dokumentation tut und die bisher nur gegen eine simulierte Wärmepumpe getestet sind, nicht an einer echten: `Force_DHW_State` wird 1, wenn die Ladung beginnt, und 0, wenn sie beendet ist; und der Betriebsmodus lässt sich ändern, während die Wärmepumpe aus ist. Regeltext, Zustände und Tests stehen in [Examples/Rules/KNX-DHW-One-Shot](Examples/Rules/KNX-DHW-One-Shot/README.md) (englisch).

### Datenpunkttypen

Die Seite schlägt für jeden Wert und jeden Befehl einen Datenpunkttyp vor. Du kannst die Typen aus der Liste verwenden; derselbe Typ muss für die Gruppenadresse in der ETS oder deiner Visualisierung eingestellt sein.

| Typ | Verwendung |
| ---- | ---- |
| 1.xxx | Ein/Aus-Zustände (`1.001` Schalten) |
| 5.001 | Prozent 0 bis 100 |
| 5.010, 20.xxx | ganze Zahlen 0 bis 255, Betriebsarten |
| 17.001 / 18.001 | Szenennummer 0 bis 63 / Szenensteuerung, nur das Bit „Lernen“ (0 oder 1) |
| 6.010 | ganze Zahlen -128 bis 127 |
| 7.001 / 8.001 | ganze Zahlen 0 bis 65535 / -32768 bis 32767 |
| 9.xxx | 2-Byte-Gleitkomma: `9.001` Temperatur, `9.002` Temperaturdifferenz, `9.024` Leistung in kW |
| 12.001 / 13.001 | 4-Byte-Zähler, ohne / mit Vorzeichen |
| 14.xxx | 4-Byte-Gleitkomma: `14.056` Leistung in W, `14.033` Frequenz, `14.019` Strom |
| 16.000 | Text, 14 Zeichen (Fehlercode, Wärmepumpenmodell) |

### Konfigurationsdatei

Die Seite speichert die Konfiguration in `/knx.txt` auf dem Gerät. Sie lässt sich unter `http://<heishamon>/knxconfig` herunterladen. Das Format ist eine Einstellung je Zeile:

```
pa=1.1.250
tx=Main_Outlet_Temp,9.001,1/2/3
tx=Heatpump_State,1.001,1/2/4
rx=SetDHWTemp,9.001,1/3/1
rx=SetForceDHW,1.001,1/3/2
```

`pa` ist die physikalische Adresse, `tx` ein Wert, der auf KNX gesendet wird, `rx` ein Befehl, der von KNX empfangen wird, jeweils als `Name,Datenpunkttyp,Gruppenadresse`. (Eine Zeile `enabled=...` wird akzeptiert und ignoriert: Der Schalter sitzt in den Einstellungen.) Werte können auch als `TOP6`, `XTOP0` oder `OPT1` angegeben werden. Gruppenadressen werden dreistufig (`1/2/3`) oder zweistufig (`1/515`) geschrieben.

## Wie es funktioniert

Der thelsing-Stack ist ein vollständiger KNX-Gerätestack (KNX IP, System B, Maske `57B0`). Ein solches Gerät bekommt normalerweise drei Tabellen von der ETS: die Gruppenadressen, die Kommunikationsobjekte und die Zuordnung von Adressen zu Objekten. HeishaMon baut diese Tabellen beim Start aus `/knx.txt` und lädt sie über denselben Ladevorgang in den Stack, den die ETS verwendet; der Stack läuft also unverändert. Die Tabellen liegen nur im RAM; im Betrieb wird nichts ins Flash geschrieben.

Die Quelldateien und ihre Aufgaben stehen in der englischen Fassung, [KNX.md](KNX.md#how-it-works).

Nicht umgesetzt: KNX Data Secure, KNXnet/IP-Tunneling, Programmierung per ETS, 1-Wire-/S0-/OpenTherm-Werte auf KNX, Senden von Werten aus einer Regel auf KNX.

## Bauen

Die Bibliothek einmal installieren. Sie steht nicht im Arduino-Bibliotheksverzeichnis und wird deshalb aus Git installiert (das ist Version 1.5.0):

```bash
ARDUINO_LIBRARY_ENABLE_UNSAFE_INSTALL=true arduino-cli lib install --git-url https://github.com/thelsing/knx.git#980c047ad7fc5e27bf2fae95e48acde5d5e0b4fd
```

Dann mit den KNX-Skripten statt der normalen bauen:

```bash
bash scripts/build_esp8266_knx.sh   # kleine Platine
bash scripts/build_esp32s3_knx.sh   # große Platine
```

Sie ergänzen diese Compiler-Schalter: `-DUSE_KNX -DMASK_VERSION=0x57B0 -DKNX_NO_AUTOMATIC_GLOBAL_INSTANCE -DKNX_NO_PRINT -DSMALL_GROUPOBJECT`. Mit PlatformIO das Environment `esp32-knx` verwenden.

KNX belegt auf dem ESP8266 etwa 100 kB Flash zusätzlich. Der Stack wurde mit Version 1.5.0 der Bibliothek getestet.

**Lizenz:** thelsing/knx steht unter der GPL-3.0. Eine Firmware-Binärdatei, die den Stack enthält, ist ein kombiniertes Werk und darf nur unter den Bedingungen der GPL-3.0 weitergegeben werden (was die MPL-2.0 von HeishaMon erlaubt). Siehe [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Simulation und Tests

Zum Testen auf einem nackten ESP8266-Board am USB-Anschluss, ohne Wärmepumpe und ohne etwas an eine echte KNX-Anlage zu senden, siehe [tests/bench](tests/bench/README.md) (englisch).

`tests/knx/` führt den KNX-Code der Firmware zusammen mit dem echten Stack auf deinem Rechner aus, auf einem simulierten Bus. Dafür braucht es weder ein Gerät noch die Arduino-Werkzeuge, nur `g++` und `python3`:

```bash
python3 tests/knx/run_tests.py
```

Dabei entsteht auch `knx_sim`, ein simulierter HeishaMon mit einem kleinen Wärmepumpen-Modell. Er kann eine `knx.txt` prüfen, bevor sie aufs Gerät kommt, Szenarien abspielen oder der KNX-Multicast-Gruppe deines Netzes beitreten, sodass die ETS oder eine Visualisierung mit ihm sprechen kann. Siehe [tests/knx/README.md](tests/knx/README.md) (englisch).
