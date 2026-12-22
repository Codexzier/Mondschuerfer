# Mondschürfer

Ein kleines 3D-Weltraumspiel in C++ (raylib), gebaut ausschließlich mit den Modellen
aus dem **Kenney Space Kit** und vertont mit den Kenney-Paketen **Sci-Fi Sounds** und
**Interface Sounds**; die Musik stammt von **dekker187**. Du fliegst ein Raumschiff über die Mondoberfläche, suchst
mit dem Scanner nach Kristallen, baust sie ab, verkaufst sie an der Handelsstation und
rüstest dein Schiff in der Werft auf. Piraten machen dir dabei das Leben schwer.

**Ziel:** 100.000 Ressourcenpunkte auf dem Konto. Danach geht es im Einzelspieler auf der
**Weltraumkarte** weiter (siehe [Spielregeln](#spielregeln)).

Neben dem Einzelspieler gibt es einen **Mehrspieler**: Mehrere Piloten schürfen gleichzeitig auf
einem gemeinsamen Mond, den ein eigener Server rechnet (z. B. als Docker-Container auf einem
Raspberry Pi oder Heimserver). Mit Konten, Bestenliste, Zuschauermodus und einer kleinen
Verwaltungs-Webseite für den Betreiber. Siehe [Mehrspieler](#mehrspieler).

![Spielszene](docs/spielszene.png)
![Voll ausgebaute Handelsstation](docs/station_ausgebaut.png)

---

## Bauen mit CLion

Das Projekt ist ein normales CMake-Projekt. CLion erkennt es automatisch.
raylib 5.5 wird beim ersten Laden des Projekts automatisch von GitHub geladen und mitgebaut
(einmalig Internet nötig, danach nicht mehr).

### Windows

1. Ordner `Mondschuerfer` in CLion öffnen (*File → Open*).
2. Toolchain: die mitgelieferte **MinGW**-Toolchain von CLion reicht (Standard).
   Visual Studio (MSVC) funktioniert ebenfalls.
3. Warten, bis CMake fertig ist, dann die Konfiguration **Mondschuerfer** starten (▶).

Die `.exe` ist statisch gelinkt und läuft auch außerhalb von CLion, solange die Datei
`assets.pak` daneben liegt (wird beim Bauen automatisch erzeugt, siehe „Assets verpacken“). Bei MinGW-Toolchains, die
keinen vollständig statischen Link erlauben (z. B. die mit CLion mitgelieferte GCC 15),
werden zusätzlich `libwinpthread-1.dll` und `libgcc_s_seh-1.dll` neben die `.exe` kopiert.
Diese gehören dann beim Weitergeben dazu.

### Linux (Pop!_OS, Ubuntu, Debian)

1. Entwicklerpakete installieren (für raylib/GLFW):
   ```bash
   sudo apt install build-essential cmake git libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libgl1-mesa-dev
   ```
2. Ordner `Mondschuerfer` in CLion öffnen.
3. Warten, bis CMake fertig ist, dann **Mondschuerfer** starten (▶).

### Ohne CLion (Kommandozeile)

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/Mondschuerfer        # Windows: build\Mondschuerfer.exe
```

### Was gebaut wird: CMake-Optionen

| Option | Standard | Baut |
|---|---|---|
| `MONDSCHUERFER_CLIENT` | `ON` | das Spiel `Mondschuerfer` (Einzelspieler **und** Mehrspieler-Client), braucht raylib |
| `MONDSCHUERFER_SERVER` | `OFF` | den Mehrspieler-Server `mondschuerfer-server` und das Messwerkzeug `mondschuerfer-loadtest` (ohne Grafik, ohne raylib-Bibliothek) |

Beide lassen sich kombinieren, z. B. Spiel und Server in einem Build-Ordner:
`cmake -S . -B build -DMONDSCHUERFER_SERVER=ON`. In CLion trägt man die Option unter
*Settings → Build, Execution, Deployment → CMake → CMake options* ein.

Die Netzwerkbibliothek **ENet** und der Webserver **cpp-httplib** liegen im Projekt unter
`third_party/` und werden mitgebaut; dafür ist kein Download nötig. Heruntergeladen wird nur
raylib für das Spiel (falls es nicht installiert ist).

### Assets verpacken (assets.pak)

Beim Bauen packt das Werkzeug `PackAssets` (`tools/PackAssets.cpp`) den Asset-Ordner (ohne
`NewAssets/`) in **eine verschlüsselte Datei `assets.pak`** neben dem Spiel. Weitergegeben
werden nur Spiel und `assets.pak`; ein Ordner `assets` aus älteren Builds kann weg. Fehlt
`assets.pak`, lädt das Spiel wie früher aus dem Ordner `assets` (zum Entwickeln).

| Option | Standard | Bedeutung |
|---|---|---|
| `MONDSCHUERFER_ASSET_DIR` | `assets/` im Projekt | Ordner, der gepackt wird. Lizenzierte Assets gehören **nicht** in das öffentliche Repo, sondern in einen eigenen Ordner. |
| `MONDSCHUERFER_ASSET_KEY` | `assets.key` im Projekt | Schlüsseldatei, beliebiger Inhalt, z. B. `openssl rand -hex 32 > assets.key`. Steht in `.gitignore`, **nie einchecken**. Nach dem Anlegen CMake neu laden. Fehlt sie, nimmt der Build einen öffentlich bekannten Testschlüssel und warnt. |

Für Releases über GitHub Actions den Schlüssel als Repository-Secret `ASSETS_KEY` hinterlegen.
Grenze: Der Schlüssel steckt im Spiel. Das Paket schützt gegen Durchklicken und
Entpackprogramme, nicht gegen gezielte Analyse; der eigentliche Schutz ist die Lizenz
(Einzelheiten in `src/AssetPack.hpp`).

### Mehrspieler-Server ohne Docker bauen

Der Server braucht nur einen C++17-Compiler und CMake (≥ 3.16), kein raylib und kein Internet:

```bash
cmake -S . -B build/srv -DMONDSCHUERFER_CLIENT=OFF -DMONDSCHUERFER_SERVER=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/srv --target mondschuerfer-server mondschuerfer-loadtest -j

# Starten. Die Webseite ist so nur auf diesem Rechner erreichbar. Ohne ADMIN_USER/ADMIN_PASSWORD
# (Passwort mind. 10 Zeichen) startet nur das Spiel, nicht die Webseite.
ADMIN_USER=mondverwalter ADMIN_PASSWORD='hier-ein-langes-passwort' \
    ./build/srv/server/mondschuerfer-server --data ./data --web-bind 127.0.0.1
```

`mondschuerfer-server --help` zeigt alle Optionen. Betrieb mit Docker, Einstellungen, Ports,
Sicherheit und Datensicherung: [server/README.md](server/README.md).

---

## Steuerung

Gespielt wird mit Tastatur, mit Tastatur und Maus oder mit einem Gamecontroller (Xbox oder
PlayStation). Alle Geräte gehen jederzeit, auch gemischt. Die Tastenhilfe unten links, die
Hinweise wie „[F] Andocken“ und die Hilfe im Pausenmenü passen sich dem zuletzt benutzten Gerät
an (mit Controller z. B. „[Y] Andocken“ bzw. „[Dreieck] Andocken“). Eine Übersicht steht auch in
den **Optionen**.

**Tastatur**

| Taste | Aktion |
|---|---|
| W / S oder ↑ / ↓ | Schub vorwärts / bremsen, rückwärts |
| A / D | Drehen (Standard) bzw. seitlich fliegen (Optionen → Steuerung → *A/D seitlich*) |
| Y / X | Seitlich fliegen, die Nase bleibt in ihrer Richtung (Standard) bzw. drehen; auf einer US-Tastatur Z / X |
| ← / → | Drehen |
| Leertaste | Schießen (2 Schuss pro Sekunde) |
| E | Scanner an / aus |
| F | Abbauen (an Lagerstätte oder Wrack) / Andocken (an Station) / Person bzw. Rettungskapsel einsammeln (Mission) |
| R | Schild reparieren (an der Handelsstation) |
| 1 – 5 | Upgrade bzw. Fähigkeit kaufen (Werft, je Reiter) / Schiff kaufen (beim Raumschiffsverkäufer, mit Umschalt: in Zahlung geben) |
| 1 – 3 | Schiff wechseln (Handelsstation, Tab „Schiff“) / Mission annehmen (Tab „Missionen“) |
| Tab | Karteireiter wechseln (Handelsstation: Station / Schiff / Missionen; Werft: Schiff / Ressourcen / Geschick) |
| ESC / P | Pause |
| Enter | Chat (nur Mehrspieler): Eingabe öffnen, mit Text noch einmal Enter = senden, ESC = abbrechen |
| H | Steuerung einblenden |
| M | Ton an / aus |
| F11 | Vollbild |

**Maus** (zusätzlich zur Tastatur; Schießen, Scanner und Andocken bleiben auf Leertaste, E und F)

| Maus | Aktion |
|---|---|
| Linksklick auf den Boden | Das Schiff fliegt dorthin und hält dort an. Das Ziel zeigt ein pulsierender oranger Ring. |
| Linke Maustaste halten | Das Schiff folgt dem Mauszeiger (je weiter weg der Zeiger, desto schneller). |
| Rechte Maustaste | Flugziel löschen |
| Mausrad | Zoom (bei offener Chat-Eingabe über dem Chatfenster: im Chatverlauf blättern) |

Lenkt man mit W/A/S/D, Y/X (oder dem Controller), wird ein Mausziel gelöscht. Klicks auf Fenster des
HUD (Statusfenster, Radar, Hinweise) setzen kein Ziel. Liegt das Ziel in einer Station, kommt
das Schiff nicht ganz hin; nach 4 Sekunden ohne Fortschritt wird das Ziel aufgegeben.

**Controller** – raylib erkennt die Knöpfe an ihrer *Lage*, deshalb gilt dieselbe Belegung an
denselben Stellen für Xbox- und PlayStation-Controller:

| Aktion | Xbox | PlayStation |
|---|---|---|
| Flugrichtung (das Schiff dreht sich dorthin, wohin der Stick **im Bild** zeigt) | Linker Stick | Linker Stick |
| Tempo (halb gedrückt = halbe Höchstgeschwindigkeit) | RT (rechter Trigger) | R2 |
| Bremsen / rückwärts | LT (linker Trigger) | L2 |
| Seitlich fliegen (links / rechts) | LB / RB | L1 / R1 |
| Schießen | A | Kreuz |
| Scanner an / aus | B | Kreis |
| Abbauen / Andocken / Abdocken | Y | Dreieck |
| Pause (Menü) | Menü-Taste (drei Striche) | Options (rechts neben dem Touchpad) |
| Zoom | Rechter Stick hoch / runter | Rechter Stick hoch / runter |

Alternativ gibt es in den **Optionen → Steuerung** die **Tank-Steuerung**: Dann fliegt das Schiff
mit dem linken Stick nach vorn geneigt vorwärts in Richtung seiner Nase (halb geneigt = halbes
Höchsttempo), nach hinten geneigt rückwärts, und links / rechts dreht es sich. RT / LT
gelten dabei weiter (und gehen dem Stick vor), ebenso LB / RB zum seitlichen Fliegen.

**In allen Menüs** (Hauptmenü, Pause, Optionen, Stationsfenster, Mehrspieler-Menüs, Zuschauen)
bewegt der linke Stick den Mauszeiger (zusätzlich als oranger Ring gezeichnet), **A** (Kreuz)
klickt, das **Steuerkreuz** wählt in Knopflisten wie die Pfeiltasten, **B** (Kreis) heißt
„zurück“ wie ESC, die Menü-Taste schließt die Pause wieder. Im Stationsfenster dockt **Y**
(Dreieck) wie F ab. Lautstärkeregler: A halten und ziehen, oder Steuerkreuz links/rechts.
Texteingaben (Serveradresse, Name, Passwort) brauchen die Tastatur.

**Zu Fuß als SG-Team** (FPS-Modus; Mehrspieler siehe [Regeln im Mehrspieler](#regeln-im-mehrspieler-kurz)): Nach *Neues Spiel* und
*Fortsetzen* wählst du die Rolle: **Pilot** (mit dem Schiff wie bisher) oder **SG-Team**. Als
SG-Team beginnst du im **Command Center**. Dort stellst du mit *Kameraden* 0 bis 3 Kameraden ein,
rechts steht das Scoreboard deiner Einsätze (beste zuerst). *Ziel* wählt, wohin das Tor führt:
*Mondkarte (gemeinsam)* oder eine **Einsatzkarte**; rechts unter dem Scoreboard zeigt eine
Vorschau ihren Grundriss. Mitgeliefert sind fünf Einsatzkarten: *Marktflecken* (Dorf mit Marktplatz
und Stadtmauer, Tag), *Dunkelwald* (Wald mit Lichtungen und Wassermühle, Abend), *Gruftberg*
(Friedhof mit Krypta, drumherum alter Friedhof, Gruftfeld, Totenacker und Kapellenruine, Nacht), *Mühlental* (Höfe, Felder, Mühlen und Waldrand, Tag)
und die Weltraumkarte *Sternenwacht* (Raumstation mit Andockplätzen und Trägerschiff). Dazu kommen
eigene Einsatzkarten aus dem Karteneditor (Ordner `karten`).
*Tor anwählen* öffnet nach 3 Sekunden das Wurmloch, und das Team kommt auf der Mondkarte an einem
der Stargates heraus bzw. am Stargate der Einsatzkarte, die Kameraden kurz nacheinander. Eine
Einsatzkarte ist eine eigene Welt nur für dein Team: ihr Gelände, Himmel und Licht, keine Schiffe,
statt gelber Kristalle **Fundstücke** wie Kisten, Urnen oder Laternen (leuchten gelb; E halten nimmt
eins auf, es zählt wie eine Probe) und die Bodenpiraten an den Gegner-Startplätzen. Auf Karten mit
dem Thema Friedhof sind die Gegner
**Zombies**: viermal so viele Gruppen von je sechs bis zehn, langsamer als du, mit mehr Schild; sie
schießen nicht, sondern schlagen aus der Nähe zu. Zuerst dösen sie vor sich hin. Wach werden sie,
wenn du oder ein Kamerad zu nah kommt, in der Nähe sprintet (Umschalt) oder schießt; ein wacher
Zombie weckt alle um sich herum, so pflanzt sich der Alarm fort. Sie kreisen euch von mehreren
Seiten ein und stürmen auf den letzten Metern los. Auftrag und Punkte sind dieselben.

Auf einer **Weltraumkarte** (Thema Weltraum) gibt es keinen Boden: Das Team läuft auf Decks, die im
All schweben, und wer über eine Kante ohne Geländer läuft, stürzt ab und ist gefallen. Das Stargate
steht auf dem Hangardeck vor dem **Trägerschiff**; dort kommt das Team an, und dort ist der
**Rückzugspunkt**: Der Schild lädt sofort und schnell, die Ersatzmunition wird wieder voll.
Statt Fundstücken verteidigt ihr die **Raumstation** gegen **5 Angriffswellen** von Bodenpiraten,
die an den Gegner-Startplätzen (Andockplätzen) ankommen und ohne anderes Ziel auf die Station
schießen. Jede Welle ist größer als die vorige; die erste kommt 20 Sekunden nach der Ankunft, die
nächste 20 Sekunden, nachdem die vorige abgewehrt ist. Links oben stehen der Zustand der Station und
die Wellen. Fällt die Station, ist der Einsatz gescheitert; nach der fünften Welle geht es durch das
Stargate auf dem Trägerschiff zurück. Jede abgewehrte Welle bringt 100 Punkte. *Als Pilot
spielen* führt zurück ins Schiff; umgekehrt bringt dich an der Handelsstation der Knopf *Als
SG-Team spielen* ins Command Center.

Etwa 40 % der Kristalle sind **gelb** und ohne Scanner zu sehen: Schiffe bauen sie
nicht ab, erst muss zu Fuß eine Probe genommen werden (3 Sekunden halten). Danach ist der Kristall
wieder grün, und Piloten wie Händler können ihn abbauen.

Mit dir kommen bis zu drei **Kameraden** (SG1-2 bis SG1-4) durch das Tor. Sie folgen dir in einer Formation, die
sich nach deiner Laufrichtung richtet (drehst du dich nur um, bleiben sie, wo sie sind), und
schießen auf Gegner in Sichtweite; gefallene Kameraden kommen nach 20 Sekunden zurück. An
gelben Kristallen, mindestens 60 m entfernt, streifen Gruppen von zwei bis vier **Bodenpiraten**
umher. Sie kämpfen aus der Deckung: Unter Beschuss laufen sie hinter Felsen oder Mauern, schauen
seitlich hervor, schießen eine Salve und laden nur in Deckung nach. Bist du zu weit weg, rücken
sie von Deckung zu Deckung vor (immer nur einer, die anderen geben Deckungsfeuer). Wer dich sieht
oder Schüsse hört, alarmiert seine Gruppe; einer versucht, dich seitlich zu umgehen, und verlieren
sie dich, suchen sie dort, wo du zuletzt warst. Nach dem ersten Blick brauchen sie einen Moment,
bis sie schießen, und treffen umso besser, je länger sie dich sehen (schlechter auf Entfernung
und wenn du sprintest). Unter 35 % Schild fliehen sie außer Sichtweite und kommen mit
aufgeladenem Schild zurück. Ist eine Gruppe ausgeschaltet, kommt später eine neue. Der Schild lädt sich nach 5 Sekunden
ohne Treffer wieder auf. Fällst du, verlierst du deine getragenen Proben und stehst nach
5 Sekunden am Ankunftstor wieder auf, solange noch ein Kamerad steht. Fällt das ganze Team, ist
der Einsatz gescheitert.

Zu Fuß zeigt die **Minikarte** oben rechts wie im Schiff die ganze Karte (auf einer Einsatzkarte
ihr Spielfeld): dich als Pfeil, dein Team, Stargates, Kristalle und Gegner im Radarkreis. Über
den Gegnern steht ihr **HP-Balken** (abschaltbar in *Optionen → Steuerung*). Auf den Einsatzkarten
wirkt die Schwerkraft der Erde (1 G, kurze Sprünge), auf der Mondkarte die des Mondes. Beim
Nachladen senkt sich die Waffe schnell; wer währenddessen abdrückt, hört nur ein Klicken. Über
der Mondkarte steht ein Sternenhimmel, über den regelmäßig Kometen ziehen. Die Einsatzkarten
bekommen zufällig eine Skybox passend zu ihrem Himmel (Tag/Abend: Tageshimmel, Nacht:
Sternenhimmel mit Kometen); zwei große Trägerschiffe gehen am Horizont auf und ziehen langsam
über den Himmel (nur zu Fuß zu sehen).

**Rückkehr:** Mit 5 Proben (im Mehrspieler stellt der Betreiber die Zahl ein) gehst du zu einem Stargate (näher als 12 m, auch ein Kamerad dort
genügt). Es wird angewählt und öffnet sich nach 3 Sekunden; die Treppe hinauf und hindurch, und
das Team ist zurück im Command Center. Punkte: 100 je Probe, 25 je ausgeschaltetem Bodenpiraten
und 200 für die Rückkehr (ein gescheiterter Einsatz zählt nur die Piraten). *Pause → Einsatz
abbrechen* zählt als gescheitert, *Speichern & zum Hauptmenü* verwirft einen laufenden Einsatz.

| Aktion | Tastatur / Maus | Xbox | PlayStation |
|---|---|---|---|
| Laufen | W / S, A / D | Linker Stick | Linker Stick |
| Zielen | Maus | Rechter Stick | Rechter Stick |
| Schießen | Linksklick | RT | R2 |
| Springen | Leertaste | A | Kreuz |
| Sprinten | Shift halten | Linken Stick drücken | Linken Stick drücken |
| Nachladen | R | X | Quadrat |
| Probe nehmen (am gelben Kristall) | E halten | B halten | Kreis halten |

**Im Mehrspieler** gelten dieselben Tasten. Unterschiede:

| Taste | Aktion im Mehrspieler |
|---|---|
| ESC / P (Controller: Menü-Taste) | Pause mit *Weiterspielen*, *Optionen* oder *Abmelden & zum Hauptmenü* (der Server speichert dann deinen Fortschritt), zu Fuß zusätzlich *Einsatz abbrechen*. Die Welt läuft während der Pause (und in den Optionen) weiter, dein Schiff bzw. deine Figur bekommt nur keine Steuerbefehle. |
| ESC / F im Stationsfenster (Controller: B / Y) | Abdocken |
| Tab | im Anmeldefenster zwischen Name und Passwort wechseln; im Command Center rechts zwischen *SG-Teams* und *Scoreboard* (Controller: RB) |
| T / Klick ins Chatfenster (im Command Center) | eigener Chat des Command Centers unten in der Mitte: Eingabe öffnen, Enter = senden, ESC = abbrechen. Die Nachrichten sehen nur die Spieler, die gerade im Command Center sind. |
| Zuschauer: Mausrad / Ziehen / R / ESC | Zoom / Karte verschieben / ganze Karte / Zuschauen beenden (Controller: rechter Stick / A halten und linken Stick bewegen / – / B) |

---

## Spielregeln

**Startmenü:** Neues Spiel · Fortsetzen · Mehrspieler · Karteneditor · Simulation (spielt selbst) · Optionen · Beenden

Gibt es eigene Mondkarten, fragt *Neues Spiel* zuerst nach der Karte: *Standardkarte (Zufall)* wie
bisher oder eine Mondkarte aus dem Karteneditor (Einsatzkarten wählt das SG-Team im Command Center). Der Spielstand merkt sich die Karte. Danach (und nach
*Fortsetzen*) kommt die Rollenwahl: Pilot oder SG-Team (siehe „Zu Fuß als SG-Team“).

Auf der Karte ist Leben (nur Kulisse, ohne Einfluss aufs Spiel, auch im Mehrspieler): Rover fahren
um Felsen und Krater herum und hinterlassen Reifenspuren, die nach einer einstellbaren Zeit
verblassen (Optionen → Grafik). Eine Monorail verbindet die Stationen; der Zug hält an jedem Ende
10 Sekunden. Neben jeder Station startet oder landet alle 20 bis 30 Sekunden eine Rakete. Fünf Tore
sind die Stargates der SG-Teams und leuchten, wenn ein Team sie benutzt, und entdeckte Kristalle
glimmen.

- **Scanner (E):** Kristall-Lagerstätten sind unsichtbar, bis der Scanner sie erfasst.
  Der Scanner hat 10 Energieeinheiten und verbraucht 1 pro Sekunde, er läuft also höchstens
  10 Sekunden und schaltet sich dann ab. Ausgeschaltet lädt er 1 Einheit pro Sekunde nach.
  Entdeckte Lagerstätten bleiben markiert (grüner Lichtstrahl, grüne Punkte auf dem Radar).
- **Abbau (F):** In der Nähe einer entdeckten Lagerstätte F drücken. Nach **5 Sekunden** ist das
  Lager gefüllt, sofern die Lagerstätte genug hergibt. Weiter draußen liegen ergiebigere Vorkommen.
- **Handelsstation:** Andocken (F) verkauft die komplette Ladung, 1 Ressource = 1 Punkt.
  Dort kann auch der Schild repariert werden (2 Punkte pro Schildpunkt).
  Je mehr Ressourcen insgesamt abgeliefert wurden, desto größer wird die Station:
  8 Ausbaustufen mit Korridoren, Hangars, Kuppeln, Antennen, Geschütztürmen und Raketen.
- **Werft (Skilltree):** Reiter „Schiff“: Upgrades für Antrieb (Tempo), Panzerung (maximaler
  Schild), Bewaffnung (Schaden und Feuerrate), Lager (Kapazität) und Kanonen. Sie gehören zum
  Schiff und stehen nur noch hier, nicht mehr oben links. Für 5.000 Punkte schaltest du den
  Skilltree frei; seine Fähigkeiten gehören dir als Pilot und gelten für jedes Schiff:
  - Reiter „Ressourcen“: **Sammelmodul** (je Stufe 5 % kürzere Abbauzeit, 10 Stufen à 1.000),
    **Traktorstrahl** (15.000: Wracks bis 15 m greifen und im Flug mitziehen, statt daneben
    stehenzubleiben), **Traktor-Reichweite** (+5 % je Stufe, 5 Stufen à 3.000) und
    **Traktor-Kupplung** (15.000, braucht den Traktorstrahl, für Container-Missionen).
  - Reiter „Geschick“: **Combo-Multiplikator** (5 Stufen à 5.000): Abschüsse mit höchstens 4 s
    Abstand bilden eine Kette, jeder weitere bringt +0,25 auf die Abschussprämie, auf Stufe 1
    bis x2, je Stufe +0,5 bis x4. Die laufende Kette steht oben links.

  Bezahlt wird mit Ressourcenpunkten, das senkt also den Kontostand.
- **Raumschiffsverkäufer** (lime-grüne Station südlich der Mitte): Hier gibt es weitere Schiffe.
  Beim Kauf wird das alte Schiff geparkt, oder du gibst es in Zahlung (50 % von Kaufpreis und
  bezahlten Upgrades werden gutgeschrieben). Jedes Schiff hat eigene Upgrades, sie lassen sich
  nicht übertragen. Zwischen den eigenen Schiffen wechselst du an der Handelsstation im Tab „Schiff“.

  | Schiff | Schild | Scanner | Antrieb | Waffen | Lager | Preis |
  |---|---|---|---|---|---|---|
  | Startschiff | 100 | 50 % | 100 % | 100 % | 300 | – |
  | The Cargo | 120 | 150 % | 80 % | 120 % | 1.200 | 20.000 |
  | Hunter | 80 | 30 % | 100 % | 160 % | 300 | 15.000 |
  | Speedster | 60 | 60 % | 130 % | 80 % | 150 | 10.000 |

  Die Prozente beziehen sich auf die Grundwerte (Scanner 34 m, Tempo 16, Schaden 10).
- **Mini-Missionen:** An der Handelsstation im Tab „Missionen“ nimmst du eine Mission an (immer
  nur eine gleichzeitig). Die Belohnung kommt sofort aufs Konto. Ziele stehen pulsierend auf
  dem Radar, der Fortschritt oben in der Mitte, der Funkspruch (Videoclip mit Untertitel) unten rechts.
  - *Personen einsammeln* (2.000 Punkte): drei Personen (gelb) mit F abholen und an einer
    Handelsstation abliefern.
  - *Piraten abschießen* (2.500 Punkte): drei Missionspiraten (rot) abschießen.
  - *Konvoi verteidigen* (3.500 Punkte): drei Frachter (grün) fliegen zu einer anderen Station,
    unterwegs greifen zwei Piratenwellen an. Kommt keiner an, ist die Mission gescheitert.
  Stürzt du ab, scheitert die Mission, und das Angebot steht wieder an der Station.
  Auf der Weltraumkarte gibt es eigene Missionen beim Raumschiffsverkäufer (Reiter *Missionen*):
  - *Rettungskapseln bergen* (5.000 Punkte): drei treibende Kapseln (gelb) mit F aufnehmen und an
    einem Trägerschiff abliefern.
  - *Asteroiden abfangen* (7.500 Punkte): nach dem Abdocken kommen im Abstand von 20 Sekunden drei
    kleinere Asteroiden (rot auf dem Radar) auf die Raumstation zu. Schlägt einer ein, ist die
    Mission gescheitert (ein Einschlag kostet ein Zehntel der Struktur).
  - *Versorgungsfrachter eskortieren* (10.000 Punkte): drei Frachter fliegen vom Trägerschiff zur
    Raumstation, unterwegs greifen zwei Piratenwellen an.
  - *Container kapern* (15.000 Punkte, auch auf der Schlachtkarte, braucht die Traktor-Kupplung,
    vorerst nur im Einzelspieler): einen Alien-Frachter (rot auf dem Radar) mit drei Begleitern
    abschießen, den treibenden Container (gelb) mit F ankoppeln und langsamer zu einem
    Trägerschiff schleppen.
- **Kampf:** Leertaste feuert 2 Schuss pro Sekunde mit je 10 Schaden. Dein Schild hat zu Beginn
  100 Punkte: nach 10 Treffern stürzt das Schiff ab, und das Spiel ist zu Ende.
  - *Piraten* (rötlich) greifen an, sobald du in ihre Nähe kommst.
  - *Händler/Miner* bauen selbst Kristalle ab und wehren sich nur, wenn du sie angreifst.
  - Abgeschossene Schiffe stürzen ab und hinterlassen ein **Wrack**, das du wie eine
    Lagerstätte abbauen kannst (orangefarbener Lichtstrahl).
  - Die Geschütztürme der Stationen schützen dich vor Piraten.
- **Weltraumkarte:** Hast du auf dem Mond 100.000 Punkte, geht es mit *Weiter ins
  All* auf die Weltraumkarte (im Mehrspieler gleich nach dem Ziel, siehe unten). Aufrüstungen, Schiffe und Leben kommen mit, der Kontostand beginnt
  bei 0, das Ziel sind wieder 100.000. Es gibt keinen Boden und keine Kristalle: Punkte bringen nur
  abgeschossene Piraten (2.000, Elite-Piraten 5.000). Die Piraten fliegen dort Alien-Raumschiffe
  (Elite-Piraten violett getönt). Abgeschossene Schiffe stürzen im All nicht ab, sondern taumeln
  geradeaus weiter und explodieren nach 2,5 Sekunden. Alle fünf Minuten taucht ein
  **Alien-Mutterschiff** auf (höchstens vier gleichzeitig): zehnfacher Schild, Waffe wie Stufe 5.
  Sobald es in deinem Radarkreis war, bleibt es violett auf der Minikarte, und rechts unter der
  Minikarte steht sein Schild. Wird es zwei Minuten nicht getroffen, erholt sich der Schild. Der
  Abschuss bringt 50.000 Punkte, aufgeteilt nach dem Schaden, den jeder Spieler angerichtet hat.
  In der Mitte steht die Raumstation, im Süden
  liegen zwei Trägerschiffe, eins mit der Werft und eins mit dem Raumschiffsverkäufer (dort schützen
  Geschütztürme). Beim Raumschiffsverkäufer kannst du im All auch dein Schiff reparieren und
  wechseln (Reiter *Schiff*). Etwa jede
  Minute fliegt ein Asteroid langsam auf die Station zu (Warnung mit Himmelsrichtung, orange auf dem
  Radar). Schieß ihn ab, bevor er einschlägt: Jeder Einschlag kostet ein Viertel der Struktur.
  Berührst du ihn mit deinem Schiff, verliert es je Sekunde ein Zehntel seines Schilds. Im All
  gibt es eigene Mini-Missionen (siehe oben) und eigene Funksprüche: *Willkommen im All* bei der
  Ankunft, *Willkommen zurück im All* beim Fortsetzen und nach dem Kartenwechsel.
  Explodiert die Station, stehen alle Kontostände auf 0, und nach 30 Sekunden kommt eine neue.
- **Alien-Station:** Das Ziel im All führt mit *Weiter zur Alien-Station* auf die dritte Karte
  (Kontostand wieder 0). Im Norden liegt die Raumstation der Aliens: Besiege sie in **20 Minuten**
  (Schild und Restzeit oben in der Mitte), sonst repariert sie sich ganz und die Zeit beginnt von
  vorn. In ihrer Nähe schießen ihre Geschütze. Die Alien-Schiffe starten an der Station und erholen
  sich, wenn sie 5 Sekunden nicht getroffen werden. **Tarnschiffe** (Typ 2) sieht man nur als leichte
  Krümmung des Bildes, auch nicht auf dem Radar; kurz nach einem Schuss oder Treffer tauchen sie auf.
  Im Süden liegt nur ein Trägerschiff: reparieren (Reiter *Schiff*) und Kartenwechsel (Reiter
  *Karte*), kein Schiffswechsel. Die besiegte Station bringt 100.000 Punkte, aufgeteilt nach dem
  Schaden; nach einer Minute kommt eine neue.
- **Schlachtkarte** (vorerst nur im Einzelspieler): Der erste Sieg über die Alien-Station führt mit
  *Weiter zur Schlachtkarte* auf die vierte Karte (der Kontostand bleibt). Das Feld ist größer als
  die Weltraumkarte, die Front liegt in der Mitte. Im Norden stehen drei **Alien-Großkampfschiffe**
  mit je vier rot leuchtenden **Schwachstellen**: Treffer dort zählen voll, Treffer am Rumpf nur zu
  einem Viertel. Jede zerstörte Schwachstelle bringt 5.000 Punkte und Trümmer; sind alle vier weg,
  explodiert das Schiff, und 50.000 Punkte werden nach dem Schaden aufgeteilt. Sind alle drei
  zerstört, ist die Schlacht gewonnen, nach einer Minute beginnt eine neue (kein Zeitlimit). Im
  Süden kämpfen zwei verbündete Großkampfschiffe und verbündete Jäger (türkis auf dem Radar) mit
  dir; ganz im Süden liegt das Trägerschiff mit Werft und Raumschiffsverkäufer. Abschüsse bringen
  2.000 bzw. 5.000 Punkte (mit Combo). Jedes abgeschossene Schiff, auch von Verbündeten,
  hinterlässt **Trümmer** (300 bis 1.000), die du wie ein Wrack abbaust (mit Traktorstrahl im
  Flug); verkauft wird die Ladung beim Andocken am Trägerschiff.
  Ab dem ersten Ziel im All ist der **Kartenwechsel** zwischen Mond und All frei: Reiter *Karte* an der
  Handelsstation (Mond) bzw. an den Trägerschiffen ([1] bis [3] für die anderen Karten). Zur
  Alien-Station und von ihr weg geht es so, sobald du sie einmal besiegt hast; bis dahin führt das
  Ziel im All wieder dorthin. Ebenso zur Schlachtkarte und von ihr weg, sobald du dort einmal
  gewonnen hast. Der Kontostand gilt für alle Karten und bleibt beim Wechsel; das Ziel
  auf dem Mond bringt dann ebenfalls eine neue Runde statt des Sprungs ins All. *Fortsetzen* führt
  auf die Karte, auf der du zuletzt warst.
- **Fortsetzen:** Das Spiel speichert automatisch beim Andocken, nach jedem SG-Einsatz und beim Schließen des Fensters,
  außerdem über *Pause → Speichern & zum Hauptmenü*. Der Spielstand liegt als
  `mondschuerfer_spielstand.txt` neben der ausführbaren Datei. Nach einem Absturz wird er gelöscht.
- **Simulation:** Ein Autopilot spielt selbst: scannen, abbauen, verkaufen, kämpfen, aufrüsten.
  Eine beliebige Taste führt zurück ins Menü.
- **Karteneditor:** Zuerst kommt die Liste der gespeicherten Karten mit *Karte laden*, *Neue
  Mondkarte* und *Neue Einsatzkarte* (leere Karte). Eine Mondkarte ist nur Kulisse ohne Kollision: Gelände, Krater, Felsen, Straßen,
  Monorail, Gebäude und Fundstücke. Stationen stehen an ihren festen Plätzen (der Editor zeigt
  alle möglichen Bauplätze), Kristalle und Piraten erscheinen wie bisher zufällig.
  Links im Werkzeugfenster wählst du ein Segment, *Zufall generieren* füllt die Karte mit Kratern,
  Felsen und Fundstücken (Straßen, Monorail und Gebäude bleiben stehen). Bilden die
  Monorail-Schienen einen geschlossenen Kreis, fährt darauf ein Zug, im Editor und im Spiel.
  Gesetzte Mondfahrzeuge fahren im Spiel los, gesetzte Tore sind Stargates für das SG-Team. Die
  Monorail zwischen den Stationen und die Raketenstartplätze zeigt der Editor mit an.
  Gespeichert wird im Ordner `karten` neben der ausführbaren Datei.
  *An Server senden* schickt die Karte an einen Mehrspieler-Server (Anmeldung mit Spielername und
  Passwort). Das geht nur, wenn der Betreiber es dem Spieler auf der Verwaltungsseite erlaubt hat;
  dort wählt er auch, welche Mondkarte alle Spieler sehen.

  Eine **Einsatzkarte** ist ein eigenes Spielfeld für das SG-Team mit Teilen aus dem Fantasy Town
  Kit und dem Graveyard Kit (Mauern, Dächer und Treppen, Dorf, Wege, Natur, Friedhof,
  Friedhofsmauer, Hof & Mühle, Gruft & Licht) und für den Weltraum (Decks, Weltraum,
  Ausstattung). Oben im Werkzeugfenster stellst du Thema (Dorf, Wald, Friedhof, Weltraum;
  Friedhof bringt Zombies), Größe (60 bis 160 m), Boden und Himmel (Tag, Abend, Nacht) ein; eine
  Weltraumkarte hat keinen Boden und immer den Weltraumhimmel. Die Figuren laufen dort nur auf den
  *Decks*; unter *Weltraum* stehen die beiden Raumstationen und Trägerschiffe, unter *Ausstattung*
  Geländer, Wände, Container und Konsolen. Mauern, Treppen und Deko sind für die Figuren Hindernisse. Mauern, Zäune und Hecken
  stehen an einer Kante ihres Felds (mit R die Kante wählen), mehrere Mauern in einem Feld bleiben
  stehen. Mit Q/E wählst du die Ebene, so stehen Dächer auf den Mauern. Die mitgelieferten
  Einsatzkarten lassen sich ebenso öffnen; gespeichert wird dann eine eigene Kopie im Ordner
  `karten`, die die mitgelieferte ersetzt. Unter
  *Markierungen* setzt du das Stargate (genau eins), Fundstücke (Kiste, Fass, Urne, Kelch, Laterne,
  Kürbis, Schaufel, Knochen; gemischt erlaubt) und Gegner-Startplätze; gespeichert wird erst mit
  einem Stargate und mindestens 5 Fundstücken. Ältere Karten mit Kristallplätzen laufen weiter.
  Eine Weltraumkarte braucht statt der Fundstücke eine Raumstation und mindestens einen
  Gegner-Startplatz (dort kommen die Wellen an); das Stargate gehört auf ein Deck beim
  Trägerschiff.

  | Eingabe | Wirkung |
  |---|---|
  | Linksklick (halten) | Segment setzen (malen), es rastet im 3-m-Raster ein (Einsatzkarte: 1 m) |
  | Rechtsklick (halten) | Teil unter dem Zeiger löschen (radieren) |
  | R | Segment um 90° drehen |
  | Q / E | Ebene tiefer / höher (nur Einsatzkarte) |
  | WASD / Pfeiltasten / mittlere Maustaste ziehen | Ansicht verschieben |
  | Mausrad | zoomen |
  | Strg+S | speichern |
  | ESC | Auswahl aufheben, dann zurück zur Kartenliste |

Alle Balancing-Werte (Preise, Upgrades, Gegner, Ausbaustufen ...) stehen in `shared/Config.hpp`
(sie gelten für Einzelspieler und Server gleichermaßen).

---

## Mehrspieler

Im Mehrspieler fliegen mehrere Piloten über denselben Mond. Die Welt rechnet ein **Server**; das
Spiel schickt ihm nur deine Tasten und zeigt, was er zurückmeldet (dein eigenes Schiff sagt es
dabei selbst voraus, damit sich die Steuerung direkt anfühlt).

### Mitspielen

1. **Hauptmenü → Mehrspieler.**
2. **Serveradresse** eingeben: `localhost`, eine LAN-Adresse wie `192.168.1.20` oder ein Name wie
   `mein-server.de`, optional mit Port (`:7777` ist Standard). → **Verbinden**.
   Das Spiel merkt sich Adresse und Spielernamen in `mondschuerfer_client.txt` neben der
   ausführbaren Datei (das Passwort nie; siehe [Musik und Optionen](#musik-und-optionen)).
3. In der **Lobby** stehen Servername, Spieler online und die Einstellungen des Servers.
   Dann wählen:
   - **Zuschauen** – ohne Konto die ganze Karte von oben ansehen, mit Spielerliste und
     Bestenliste (bis zu 16 Zuschauer).
   - **Mitspielen** – Name und Passwort eingeben:
     - **Neues Konto anlegen** beim ersten Mal. Name: 3–16 Zeichen, nur Buchstaben (A–Z),
       Ziffern, `_` und `-`; jeden Namen gibt es pro Server nur einmal (Groß/Klein egal).
       Passwort: mindestens 6 Zeichen.
     - **Anmelden** bei jedem weiteren Mal – du spielst mit deinem letzten Stand weiter.
4. **Rolle wählen:** Pilot oder SG-Team (vorausgewählt ist die zuletzt gespielte Rolle). Hat der
   Server den FPS-Modus ausgeschaltet, geht es gleich als Pilot weiter.
   - **Event einrichten** steht darunter nur für Konten mit der Rolle *Event Manager* (vergibt
     der Betreiber auf der Verwaltungsseite). Der Event-Editor zeigt links die Events des Servers,
     rechts Name, **Von** und **Bis** (JJJJ-MM-TT; *Bis* leer = nur ein Tag) und alle
     Einsatzkarten. Ein Klick schaltet jede Karte zwischen *wie sonst*, *wählbar* (an diesen Tagen
     zusätzlich im Command Center) und *gesperrt*. Die Mondkarte ist immer wählbar.
     **Speichern** (Enter, Strg+S), **Löschen** (zweimal klicken), **Zurück** (ESC) zur Rollenwahl.
5. **Abmelden:** ESC → *Abmelden & zum Hauptmenü*. Der Server speichert deinen Fortschritt.

Das Passwort verlässt deinen Rechner nicht: Das Spiel berechnet daraus einen Schlüssel, und nur
damit meldet es sich an. Die Spielverbindung selbst ist aber **nicht verschlüsselt** – nimm für das
Spiel ein eigenes Passwort, das du sonst nirgends benutzt.

### Regeln im Mehrspieler (kurz)

- Grundregeln wie im Einzelspieler; jeder hat **eigenen** Kontostand, eigene Aufrüstungen und muss
  Lagerstätten **selbst** entdecken. Abbauen kann sie aber jeder – wer zuerst kommt …
- **Absturz:** Nach 4 Sekunden gibt es ein neues Schiff an einer Handelsstation, aber der
  Fortschritt (Kontostand, Aufrüstungen, gekaufte Schiffe, Runde, Schiffszeit) beginnt **von vorn**.
- **Schiffszeit:** wie lange du schon mit dem aktuellen Schiff fliegst.
- **Ziel erreicht** (100.000 Punkte): Eintrag in die **Bestenliste** (die schnellsten Runden),
  alle Spieler sehen es, und eine **neue Runde** beginnt mit Kontostand 0 – die Aufrüstungen
  behältst du.
- **Weltraumkarte:** Als Pilot geht es nach dem Ziel auf dem Mond gleich ins All, auf eine
  gemeinsame Weltraumkarte für alle, die es geschafft haben (Regeln wie im Einzelspieler: nur
  Piratenabschüsse bringen Punkte, Asteroiden abschießen, die Raumstation schützen). Explodiert die
  Station, stehen die Kontostände **aller** Piloten im All auf 0. Wer sich im All abmeldet, kommt
  dort wieder an. Sind alle Leben verbraucht, beginnt der Fortschritt von vorn auf dem Mond.
  Den Kartenwechsel (Reiter *Karte*) gibt es wie im Einzelspieler ab dem ersten Ziel im All. Das Ziel im
  All führt alle, die die Alien-Station noch nicht besiegt haben, auf eine gemeinsame Alien-Station;
  ihr Sieg gilt für alle Piloten dort.
- Was alle zusammen abliefern, lässt die Handelsstationen wachsen.
- **SG-Teams:** Im Command Center gründest du ein Team (SG1, SG2 …, bis zu 4 Spieler) oder trittst
  einem bei. Der Gründer wählt das **Ziel** (*Mondkarte (gemeinsam)* oder eine Einsatzkarte, die der
  Betreiber freigegeben hat; ändert er es, melden sich alle neu bereit). Alle melden *Bereit*, der
  Gründer wählt das Tor an; das Team kommt nacheinander durch dasselbe Stargate auf die Mondkarte bzw.
  auf seine Einsatzkarte – eine eigene Welt nur für dieses Team (keine Schiffe, die Kristalle werden
  nach der Probe nur grün, auf dem Friedhof Zombies, im Weltraum Gegnerwellen). Die Einsatzkarten kommen mit *An Server senden*
  aus dem Karteneditor auf den Server und werden auf der Verwaltungsseite freigegeben. Die Kameraden
  sind die Mitspieler (keine NPC-Kameraden), die Gegner Bodenpiraten. Die Proben (Standard 5) zählen für das
  ganze Team; nach dem Einsatz ist das Team wieder zusammen im Command Center. Allein geht es mit
  *Tor anwählen (allein)*. Zum SG-Team wechselst du angedockt an einer Handelsstation, zurück ins
  Schiff im Command Center. Piloten sehen die Teams (auch auf der Minikarte) und die gelben Kristalle.
- **Scoreboard:** Im Command Center zeigt der Reiter *Scoreboard* alle Spieler des Servers nach
  Punkten (Summe ihrer Einsätze), dazu Proben, Bodenpiraten, als Pilot abgeschossene Schiffe und
  Rückkehren. Der Server speichert es im Konto. Ist ein Team zurück, sehen alle die Meldung mit
  seinen Punkten.
- **Friendly Fire:** Figuren anderer Teams triffst du nur, wenn der Betreiber es einschaltet; das
  eigene Team nie.
- Die **Pause** hält die Welt nicht an.
- Die Anzahl der Piraten, Stationen, die Mondfarbe und die maximale Spielerzahl stellt der
  Betreiber des Servers ein, ebenso den FPS-Modus, den Anteil gelber Kristalle, das Proben-Ziel,
  die Bodenpiraten je Team und Friendly Fire.

### Einen Server betreiben

Am einfachsten mit Docker: `cp .env.example .env`, darin `ADMIN_PASSWORD` setzen, dann
`docker compose up -d --build`. Die Spieler verbinden sich über **UDP-Port 7777**, die
Verwaltungs-Webseite (Auslastung, Spieler, Bestenliste, Einstellungen) liegt auf
<http://localhost:8080>. Alles Weitere – Einstellungen, Ports und Router, Hardware-Empfehlung,
Sicherheit, Datensicherung, Updates, Fehlersuche, Betrieb ohne Docker –
steht in **[server/README.md](server/README.md)**.

### Wie funktioniert das?

Wer aus dem Code lernen möchte, wie der Mehrspieler aufgebaut ist (geteilte Spiellogik,
Netzwerkprotokoll, Vorhersage und Interpolation, Anmeldung, Threads im Server …), findet eine
ausführliche Erklärung mit Leseempfehlung und Übungen in
**[docs/Mehrspieler.md](docs/Mehrspieler.md)**.

---

## Ton

Schüsse, Treffer, Explosionen, Scanner, Abbau, Andocken, Stationen und Menüs haben eigene
Soundeffekte. Triebwerk, Schub, Scanner und Abbau laufen als Dauergeräusch, bei kritischem
Schild ertönt ein Warnton. Geräusche anderer Schiffe werden mit der Entfernung leiser und
kommen von links oder rechts. Die Hintergrund-Simulation im Hauptmenü bleibt stumm (dort läuft
nur die Menümusik, siehe [Musik und Optionen](#musik-und-optionen)).

Welche Datei zu welchem Ereignis gehört, steht in der Tabelle `kSfx` (und `kLoops`) in
`src/Audio.cpp`. Dort lassen sich Dateien, Lautstärke und Tonhöhen-Variation anpassen.
Einträge mit dem Kommentar *Notlösung* sind mit dem nächstbesten Ton belegt, weil die beiden
Pakete nichts wirklich Passendes enthalten. Ohne Audiogerät läuft das Spiel stumm weiter.

---

## Musik und Optionen

Die Musikstücke von **dekker187** (erstellt mit Suno) liegen in `assets/music/`:

| Stück | Datei | Läuft … |
|---|---|---|
| *Main Menu Theme* | `main_menu_theme.mp3` | im Hauptmenü, in den Optionen aus dem Hauptmenü, in der Rollenwahl und in den Mehrspieler-Menüs (Serveradresse, Lobby, Anmeldung); Endlosschleife |
| *Lunar Silence 01–03* | `lunar_silence_01.mp3` … `_03.mp3` | im Spiel: Einzelspiel samt Pause und Endbildschirmen, Simulation, Mehrspieler-Spiel und Zuschauen; nacheinander, nach dem dritten wieder das erste |
| *Entering Pirate Territory* | `enteringPirateTerritory.mp3` | im Spiel, solange die eigene Mini-Mission „Piraten abschießen“ läuft (Endlosschleife, beginnt jedes Mal von vorn) |
| *Deep Space Horizon* | `deepSpaceHorizon.mp3` | einmal, sobald man das Ziel (100.000) erreicht; danach wieder die Spielmusik |
| *Breathing Pulse* | `breathingPulse.mp3` | als SG-Team in den ersten 10 Sekunden eines Einsatzes und solange ein Stargate für die Rückkehr angewählt wird oder offen ist (Endlosschleife, beginnt jedes Mal von vorn) |
| *Lunar SG1 Team (Mondkarte)* | `lunar_sg1_team.mp3` | als SG-Team im Command Center (Endlosschleife, setzt beim nächsten Besuch an derselben Stelle fort) |

Beim Wechsel zwischen den Stücken blendet die Musik weich über (das alte Stück wird in 1 s
leiser, das neue in 1,5 s lauter). Menü- und Spielmusik, die gerade nicht laufen, werden angehalten
und setzen später an derselben Stelle fort.

**Optionen** (Hauptmenü → *Optionen*, oder in der Pause → *Optionen*) mit drei Karteireitern:

*Ton*
- **Musik: An / Aus** – Umschalter (Mausklick, oder Zeile wählen und Enter).
- **Musiklautstärke** – Schieberegler in 5-%-Schritten (mit der Maus ziehen oder ← / → drücken).
  Die Änderung ist sofort zu hören.
- **Clip-Lautstärke** – Lautstärke der Funkspruch-Clips der Missionen, ebenfalls in 5-%-Schritten
  (Standard 100 %; der Ton jedes Clips wird beim Laden auf volle Lautstärke gebracht).
- **Untertitel einblenden: An / Aus** – Text neben den Funkspruch-Clips unten rechts (Missionen,
  Begrüßung bei *Neues Spiel* und *Fortsetzen*); Standard an. Aus = nur Clip und Überschrift.

*Grafik* (wirkt auf die 3D-Welt; HUD und Menüs bleiben scharf)
- **Tilt-Shift** – Kameraeffekt, der die Welt wie ein Miniaturmodell wirken lässt: Die Bildmitte
  bleibt scharf, nach oben und unten wird das Bild unscharf.
  Schieberegler in 10-%-Schritten, ganz links „Aus“. Wirkt sofort, im Spiel wie in den
  Menü-Hintergründen.
- **Kantenglättung** – glättet die Kanten der 3D-Welt (MSAA). Regler mit den Stufen Aus, 2x, 4x,
  8x und 16x; Standard 4x. Kann die Grafikkarte eine Stufe nicht, steht daneben, wie viel sie
  kann, und es wird diese Stufe benutzt.
- **FXAA** – glättet Kanten zusätzlich per Shader; Regler in 10-%-Schritten, ganz links „Aus“
  (Standard). Lässt sich zusammen mit der Kantenglättung einschalten.
- **Stil-Look** – Aus (Standard) oder Retro-Pixel fein, mittel, grob: Die 3D-Welt wird in große
  Pixel mit weniger Farbstufen zerlegt (wie 360, 240 bzw. 160 Bildzeilen). HUD und Menüs bleiben
  scharf; FXAA ist dabei ohne Wirkung.
- **Schatten** – Schiffe und andere bewegte Objekte (Rover, Züge, Raketen, Personen) werfen echte
  Schatten auf Boden, Stationen und Felsen (Schattenkarte); auf Einsatzkarten auch Häuser, Bäume
  und Mauern. Stufen Aus, Niedrig, Mittel (Standard)
  und Hoch (schärfere Kanten, mehr Grafikspeicher). „Aus“ zeigt wie bisher runde Schatten unter den
  Schiffen.
- **Sandsturm** – Staub in der Farbe des Mondes, der die Sicht einschränkt: Nur ein Kreis um das
  eigene Schiff bleibt klar, weiter weg verschwinden andere Schiffe, Felsen und Leuchteffekte in
  wogenden Schwaden, dazu fliegen Sandkörner mit dem Wind. Regler in 10-%-Schritten (je stärker,
  desto kleiner der klare Kreis); Standard „Aus“. Nicht im Karteneditor und nicht in der
  Kartenübersicht des Zuschauers.
- **Triebwerksschweif** – kurzer Schweif aus glühenden Partikeln hinter den Triebwerken, solange
  ein Schiff Schub gibt: Aus, Kurz, Mittel (Standard) oder Lang.
- **Treffer-Aufblitzen** – wie stark Schiffe bei einem Treffer aufleuchten und Explosionen
  (zerstörte Schiffe) aufblitzen: ein Lichtball, der die Umgebung kurz anstrahlt, ganz nah am
  eigenen Schiff hellt sich das ganze Bild auf. Regler in 10-%-Schritten, Standard 100 %.
- **Bodensteine** – viele kleine, kantige Steine (Low-Poly) auf dem Boden, damit man zu Fuß nicht
  über eine glatte Fläche läuft: Aus, Nur zu Fuß (Standard) oder Immer (auch aus dem Schiff, nicht
  im Karteneditor und nicht in der Kartenübersicht des Zuschauers). Reine Optik, ohne Kollision.
  Auf Einsatzkarten mit dem Thema Dorf oder Wald wächst stattdessen Gras, auf dem Friedhof liegen
  graue Feldsteine.
- **Sternenstaub (All)** – nur auf der Weltraumkarte der Piloten: feine Staubkörnchen, die fest im
  Raum stehen und beim Fliegen vorbeiziehen (tiefere langsamer), damit man sieht, dass sich das
  Schiff bewegt. Aus, Staub oder Staub und Streifen (Standard; im schnellen Flug ziehen die Körnchen
  Streifen gegen die Flugrichtung). Reine Optik.
- **Weltraumnebel (All)** – nur auf der Weltraumkarte der Piloten: farbige Nebelwolken tief unter
  der Flughöhe, mal dicht, mal dünn, manche Gebiete frei. Regler in 10-%-Schritten, Standard 60 %.
  Reine Optik, die Sicht auf Schiffe bleibt frei.
- **Fahrspuren (Rover)** – wie lange die Reifenspuren der Rover sichtbar bleiben: Aus, 15 s, 30 s,
  1 min (Standard), 2 min oder 5 min. Danach verblassen sie; „Aus“ spart am meisten Leistung.

*Steuerung*
- A/D seitlich an / aus: welches Tastenpaar im Flug dreht (aus = A / D drehen, Y / X seitlich,
  Standard; an = A / D seitlich, Y / X drehen). ← / → drehen immer, der Controller bleibt gleich.
- Tank-Steuerung an / aus: wie der linke Stick des Controllers lenkt (aus = Flugrichtung im Bild,
  an = vor / zurück fliegen und links / rechts drehen, siehe oben).
- HP-Balken an / aus: Schild über den Gegnern zu Fuß (Standard an).
- Übersicht der Flug- und Menütasten für Tastatur/Maus, Xbox- und PlayStation-Controller
  (alle übrigen Tasten, z. B. im Stationsfenster, stehen oben im Abschnitt „Steuerung“).

Bedienung:
- Maus: Karteireiter anklicken, Umschalter/Zeile anklicken, Regler ziehen.
- Tastatur: **Tab** nächste Seite (Umschalt+Tab vorige), ↑ / ↓ Zeile wählen (ganz oben die
  Karteireiter, dort wechselt ← / → die Seite), ← / → Regler verstellen, Enter umschalten, ESC zurück.
- Controller: **LB / RB** (PlayStation: L1 / R1) wechselt die Seite, Zeiger mit dem linken Stick,
  A klickt (Regler: A halten und ziehen), Steuerkreuz wie die Pfeiltasten, B zurück.

Die Taste **M** schaltet weiterhin jederzeit den *ganzen* Ton stumm (Effekte, Musik und Clips); die
Einstellungen in den Optionen bleiben dabei erhalten.

Die Einstellungen stehen zusammen mit Serveradresse und Spielername in
`mondschuerfer_client.txt` neben der ausführbaren Datei und gelten beim nächsten Start wieder:

```
server localhost:7777
name Anna
music 1
music_volume 0.50
clip_volume 1.00
subtitles 1
tilt_shift 0.50
msaa 4
fxaa 0.00
track_time 60
shadows 2048
sandstorm 0.00
trail 2
hit_flash 1.00
pixel_look 0
ground_stones 1
space_dust 2
nebula 0.60
```

`music` und `subtitles` sind `1` (an) oder `0` (aus), `music_volume`, `clip_volume`, `tilt_shift`, `fxaa`, `sandstorm`,
`hit_flash` und `nebula` je eine Zahl von `0` bis `1`
(Punkt oder Komma; `0` = aus), `msaa` eine der Stufen `0`, `2`, `4`, `8`, `16`, `track_time` die
Sekunden der Fahrspuren (`0`, `15`, `30`, `60`, `120`, `300`), `shadows` die Auflösung der
Schattenkarte (`0`, `1024`, `2048`, `4096`), `trail` und `pixel_look` die Stufe `0` (aus) bis `3`, `ground_stones`
`0` (aus), `1` (nur zu Fuß) oder `2` (immer), `space_dust` `0` (aus), `1` (Staub) oder `2` (mit Streifen). Fehlt die Datei
oder eine Zeile, gelten die Standardwerte (Musik an, Musiklautstärke 50 %, Clip-Lautstärke 100 %, Untertitel an, Tilt-Shift 50 %,
Kantenglättung 4x, FXAA aus, Fahrspuren 1 min, Schatten Mittel, Sandsturm aus, Schweif Mittel, Aufblitzen 100 %,
Stil-Look aus, Bodensteine nur zu Fuß, Sternenstaub mit Streifen, Weltraumnebel 60 %).

Im Code: `src/Options.*` (Bildschirm), `src/Audio.*` (Laden, Abspielen, Überblenden),
`src/MusicMix.hpp` (die Überblend-Rechnung, ohne raylib testbar), `src/TiltShift.*`
(Tilt-Shift, Kantenglättung, FXAA, Retro-Pixel), `src/Effects.*` (Schattenkarte, Sandsturm),
`src/Render.cpp` (Schweif, Explosionsblitze, Sandkörner), `src/ClientConfig.*` (Datei).

---

## Projektstruktur

```
Mondschuerfer/
├── CMakeLists.txt        CMake-Projekt (lädt raylib 5.5 automatisch; Optionen CLIENT/SERVER)
├── docker-compose.yml    Server als Docker-Container betreiben (ausführlich kommentiert)
├── .env.example          Vorlage für .env: Admin-Zugang und Startwerte des Servers
├── .dockerignore         was beim Bauen des Images an Docker geschickt wird
├── assets/
│   ├── models/*.glb      Alle 153 Modelle des Kenney Space Kit (unverändert)
│   ├── sounds/scifi/     Kenney Sci-Fi Sounds (73 Dateien, unverändert)
│   ├── sounds/interface/ Kenney Interface Sounds (100 Dateien, unverändert)
│   ├── music/            Musik von dekker187: main_menu_theme.mp3, lunar_silence_01–03.mp3 u. a.
│   └── Kenney_*_License.txt
├── shared/               Gemeinsamer Code für Spiel UND Server (ohne raylib-Funktionen)
│   ├── Config.hpp        Balancing (auch die Mehrspieler-Werte MP_*)
│   ├── World.hpp/.cpp    Spiellogik: Flug, Scanner, Abbau, Kampf, Stationen, Mehrspieler-Regeln
│   ├── WorldGen.cpp      Mondoberfläche, Stationsaufbau (alle Ausbaustufen), Lagerstätten
│   ├── MapAnim.cpp       Kartenanimation: Rover und Fahrspuren, Monorail zwischen Stationen, Raketen, Tore
│   ├── GameMap.*         Eigene Karten: Dateiformat, Segmente, Monorail-Kreise
│   ├── Ai.cpp            Verhalten von Piraten und Händlern, Autopilot für die Simulation
│   ├── GameSettings.*    Spielparameter des Servers (Schwierigkeit, Stationen, Mondfarbe ...)
│   ├── Protocol.*        Netzwerkprotokoll: Nachrichten, Kodieren/Dekodieren, Quantisierung
│   ├── Crypto.*          SHA-256, HMAC, PBKDF2 für die Anmeldung
│   ├── Models.*          Modellnamen <-> Nummern (ModelBounds.inc: Abmessungen der Modelle)
│   ├── SoundEvents.hpp   Geräusch-Ereignisse der Spiellogik
│   └── Util.*            kleine Hilfen (Text, Winkel, Abstände)
├── src/                  Das Spiel (raylib)
│   ├── main.cpp          Fenster, Menüs, Spielzustände, Kamera
│   ├── Render.cpp        3D-Darstellung und Effekte
│   ├── Hud.cpp/.hpp      HUD, Radar, Stations- und Endbildschirme
│   ├── CommandCenter.*   Command Center des SG-Teams (Kulisse, Team, Scoreboard)
│   ├── Ui.cpp/.hpp       UI-Bausteine (Knöpfe, Schieberegler, Umschalter, Textfelder), Controller in Menüs
│   ├── Options.cpp/.hpp  Bildschirm "Optionen" (Karteireiter Ton, Grafik, Steuerung)
│   ├── TiltShift.cpp/.hpp Kameraeffekte: Tilt-Shift, Kantenglättung (MSAA), FXAA, Retro-Pixel (Werte aus den Optionen)
│   ├── Effects.cpp/.hpp  Grafikeffekte: Schattenkarte, Sandsturm, Bildblitz
│   ├── Controls.cpp/.hpp Flugsteuerung: Tastatur, Maus (Klick/Halten), Controller; Tastennamen
│   ├── ControlsMath.hpp  Rechnungen der Steuerung (Stick-Richtung, Trigger, Anflug), ohne raylib testbar
│   ├── Assets.cpp/.hpp   Modelle laden, Beleuchtungs-Shader
│   ├── AssetPack.cpp/.hpp Asset-Paket assets.pak: Aufbau, Verschlüsselung, Lesen
│   ├── Audio.cpp/.hpp    Soundeffekte, Dauergeräusche, Musik, Zuordnung Ereignis -> Datei
│   ├── ClipPlayer.cpp/.hpp Funkspruch-Clips der Missionen (assets/clips, MPEG-1)
│   ├── MusicMix.hpp      Überblenden der Musik (reine Rechnung, ohne raylib)
│   ├── Save.cpp/.hpp     Spielstand
│   ├── MapEditor.*       Karteneditor (Kartenliste, Werkzeuge, Raster) und Kartenauswahl
│   ├── MapFiles.*        Eigene Karten im Ordner "karten" speichern und laden
│   ├── EventEditor.*     Mehrspieler: Event-Editor (Einsatzkarten für einzelne Tage, Rolle Event Manager)
│   ├── NetClient.*       Mehrspieler: Verbindung, Anmeldung, Vorhersage, Interpolation
│   ├── Multiplayer.*     Mehrspieler: Menüs (Adresse, Lobby, Anmeldung), Spielen, Zuschauen
│   └── ClientConfig.*    Einstellungsdatei: Serveradresse, Spielername, Musik
├── server/               Der Mehrspieler-Server (ohne Grafik), Anleitung: server/README.md
│   ├── src/              main, GameServer, Accounts, SharedState, WebServer, LoadTest
│   ├── web/              Verwaltungs-Webseite (index.html, app.js, style.css)
│   ├── Dockerfile        Container-Image
│   └── Caddyfile         optionaler HTTPS-Vorbau für die Webseite
├── tools/PackAssets.cpp   Werkzeug: packt den Asset-Ordner beim Bauen in assets.pak
├── third_party/          Fremde Bibliotheken im Projekt (siehe third_party/README.md)
│   ├── enet/             ENet 1.3.18 (Netzwerk über UDP)
│   ├── httplib/          cpp-httplib 0.22.0 (Webserver der Verwaltungsseite)
│   ├── pl_mpeg/          pl_mpeg (Videoclips abspielen, nur das Spiel)
│   └── raylib/           nur raylib.h und raymath.h 5.5 (für den Server)
└── docs/
    ├── Mehrspieler.md    Wie der Mehrspieler funktioniert (zum Lernen aus dem Code)
    └── *.png             Bildschirmfotos
```

**Technischer Hinweis:** Die GLB-Dateien des Space Kits enthalten einen Knoten, den der
glTF-Parser von raylib ablehnt. `Assets.cpp` korrigiert das beim Laden im Speicher, die
Dateien selbst bleiben unverändert. Die orangefarbenen Gesteinsfarben des Kits werden beim
Laden in Mondgrau umgefärbt.

### Kommandozeilen-Optionen (nur für Tests)

`--mode sim|game|dock0|dock1|pause|continue|options`, `--seed N`, `--steps N` (Simulation beschleunigen),
`--report` (Fortschritt auf der Konsole), `--screenshot datei.png --shot-at Sekunden`,
`--quit-after Sekunden`. Im normalen Spiel werden sie nicht gebraucht.

Weitere Testoptionen: `--size B H` (Fenstergröße, mindestens 960 × 540), `--norender` (nichts zeichnen,
schnelle Läufe), `--nohud`, `--shot-every Sekunden` (Bildserie), `--cam PX PY PZ TX TY TZ` (feste Kamera),
`--zoom Z`, `--pos X Z`, `--scan`, `--thrust-test`, `--pirates N`, `--hp H`, `--balance N`, `--deliver N`
(Gesamtablieferung = Ausbaustufe der Stationen). Die Bedeutung jeder Option steht bei `TestOptions` in
`src/main.cpp`.

`--mode options` öffnet direkt die Optionen (für Bildschirmfotos). `--music-test` prüft die Musik: Es
spielt einen festen Ablauf durch (Menü, neues Spiel, Musik aus und wieder an, Lautstärke 20 %, zurück
ins Menü) und schreibt alle 0,25 s eine Zeile `MUSICTEST …` (Blenden, Lautstärken, läuft das Stück,
Position im Stück) nach stderr. Dafür braucht es ein Audiogerät. Achtung: Es speichert die
Musik-Einstellungen wie ein Spieler in den Optionen.

**Steuerung testen** (ohne echte Maus bzw. ohne Controller):

- `--mouse-test X Z` setzt im Einzelspiel ein Flugziel bei (X, Z), genau wie ein Linksklick auf
  diese Stelle am Boden. Mehrmals angegeben, kommt jeweils 4 s nach dem Ankommen das nächste Ziel.
  Alle 2 s und bei jedem Zielende steht eine Zeile `MOUSETEST …` auf stderr (Schiffsposition, Ziel,
  Abstand, Tempo, `ende=angekommen|aufgegeben|abgebrochen`). Beispiel:
  `--mode game --seed 3 --norender --mouse-test 0 60 --mouse-test 30 10 --quit-after 30`
- `--pad-test WINKEL TRIGGER` täuscht einen Controller vor: linker Stick dauerhaft in Richtung
  WINKEL (Grad im Bild, 0 = oben, 90 = rechts), rechter Trigger = TRIGGER (0 bis 1). Jede Sekunde
  eine Zeile `PADTEST …` mit der Flugrichtung im Bild (`bild=`) und dem Tempo (`speed=`, Soll:
  `soll_speed=`).
- `--pad-name NAME` täuscht einen Controller mit diesem Namen vor (z. B.
  `"DualSense Wireless Controller"`), damit Hilfetexte und HUD die Controller-Namen zeigen – für
  Bildschirmfotos.

Diese Optionen ändern das normale Spiel nicht; die Zeile `REPORT …` (`--report`) bleibt gleich.

Für Entwickler: `--dump-model-bounds > shared/ModelBounds.inc` misst alle Modelle in `assets/models`
neu und gibt die Tabelle aus, aus der der Server die Größe der Stationen kennt (nötig, wenn Modelle
hinzukommen oder sich ändern).

**Mehrspieler-Testoptionen** (starten direkt im Mehrspieler-Bildschirm, z. B. für automatische Tests
mit mehreren Spielen auf einem Rechner):

| Option | Wirkung |
|---|---|
| `--mp-connect ADRESSE` | sofort mit dem Server verbinden (`host` oder `host:port`) |
| `--mp-name NAME` | Spielername für die automatische Anmeldung |
| `--mp-pass PASSWORT` | Passwort dazu (nur für Tests – steht sichtbar in der Prozessliste!) |
| `--mp-register` | Konto anlegen; ist der Name schon vergeben, stattdessen anmelden |
| `--mp-spectate` | direkt zuschauen |
| `--mp-autopilot` | der Autopilot fliegt das eigene Schiff (wie die Simulation) |

Beispiel: Server lokal starten, dann zwei Testpiloten und einen Zuschauer:

```bash
./Mondschuerfer --mp-connect localhost --mp-name Testpilot1 --mp-pass geheim123 --mp-register --mp-autopilot
./Mondschuerfer --mp-connect localhost --mp-name Testpilot2 --mp-pass geheim123 --mp-register --mp-autopilot --size 960 540
./Mondschuerfer --mp-connect localhost --mp-spectate --report
```

Mit `--report` schreibt das Spiel alle 10 Sekunden eine Zustandszeile nach stderr (im Mehrspieler:
Phase, Spieler, Kontostand …).

---

## Lizenzen und Mitwirkende

- Grafik: **Kenney Space Kit** von Kenney (www.kenney.nl), CC0 1.0 (siehe `assets/Kenney_SpaceKit_License.txt`)
- Ton: **Kenney Sci-Fi Sounds** und **Kenney Interface Sounds** von Kenney (www.kenney.nl), CC0 1.0
  (siehe `assets/Kenney_SciFiSounds_License.txt` und `assets/Kenney_InterfaceSounds_License.txt`)
- Musik: **dekker187** (erstellt mit Suno), bereitgestellt vom Projektinhaber – *Main Menu Theme*
  und *Lunar Silence 01* (`assets/music/`)
- Bibliothek: **raylib** von Ramon Santamaria, zlib-Lizenz
- Im Projekt mitgeliefert unter `third_party/` (Einzelheiten in `third_party/README.md`):
  - **ENet** 1.3.18 von Lee Salzman, MIT-Lizenz (`third_party/enet/LICENSE`) – Netzwerk für Spiel und Server
  - **cpp-httplib** 0.22.0 von yhirose, MIT-Lizenz (`third_party/httplib/LICENSE`) – Webserver der Verwaltungsseite
  - **pl_mpeg** von Dominic Szablewski, MIT-Lizenz (im Kopf von `third_party/pl_mpeg/pl_mpeg.h`) – Videoclips der Missionen
  - **raylib**-Header `raylib.h` und `raymath.h` (5.5), zlib-Lizenz (`third_party/raylib/LICENSE`) – Datentypen
    und Vektor-Mathe für den Server
