#pragma once
// ---------------------------------------------------------------------------
// Config.hpp: alle Balancing-Werte an einer Stelle. Hier kann das Spiel
// angepasst werden.
//
// Wofür? Zahlen wie "wie schnell fliegt ein Schiff", "was kostet die nächste
// Aufrüstung" oder "wie viele Piraten gibt es" sollen nicht quer über den
// Code verstreut sein. Wer das Spiel leichter oder schwerer machen will,
// ändert sie hier.
//
// Wer benutzt die Datei?
//   - Spiellogik (shared/World.cpp, WorldGen.cpp, Ai.cpp): die eigentlichen
//     Regeln (Bewegung, Scanner, Abbau, Kampf, Stationen, Gegner).
//   - Client (src/Hud.cpp, Render.cpp, Multiplayer.cpp, NetClient.cpp,
//     Save.cpp): Anzeigen (z. B. "Tempo 16 -> 19" in der Werft), Scannerring,
//     Karte, Vorhersage des eigenen Schiffs im Mehrspieler.
//   - Server (server/src/GameServer.cpp, Accounts.cpp, LoadTest.cpp):
//     Fortschritt speichern/prüfen, Snapshots füllen, Bots steuern.
//
// Abhängigkeiten: keine. Nur constexpr-Konstanten (zur Übersetzungszeit
// bekannt, kein Speicher, keine Linker-Probleme, auch im Server ohne raylib
// verwendbar).
//
// Einheiten: Längen in Welt-Einheiten (etwa Meter; die Karte ist 600 x 600
// groß), Zeiten in Sekunden, Geschwindigkeiten in Einheiten pro Sekunde.
// "Punkte" = Ressourcenpunkte: 1 Einheit Ladung bringt beim Verkauf genau
// 1 Punkt auf das Konto (World::Dock).
//
// WICHTIG für den Mehrspieler: Client und Server rechnen mit DIESEN Werten.
// Der Client sagt z. B. die Bewegung des eigenen Schiffs mit SPEED_VALUES
// voraus (NetClient.cpp). Sind die Werte auf beiden Seiten verschieden,
// springt das Schiff ständig zurück, und das HUD zeigt falsche Zahlen. Die
// Protokollversion (Protocol.hpp) prüft das NICHT: Nach einer Änderung hier
// also Client und Server gemeinsam neu bauen.
//
// Nicht alles steht hier: Werte der Piraten/Händler (Schild, Tempo, Ladung je
// Stufe) stehen in World::MakeShip (World.cpp), die Geschütztürme (Schaden 14,
// 0,55 s Nachladezeit) in World::UpdateTurrets.
// ---------------------------------------------------------------------------

namespace cfg {

// Spielziel: so viele Ressourcenpunkte muss der Kontostand erreichen.
// Achtung: Die Zahl steht zusätzlich als Text in Meldungen ("Ziel: 100.000
// Ressourcenpunkte", World.cpp und GameServer.cpp) und im HUD (Hud.cpp).
// Bei einer Änderung dort mit anpassen.
constexpr int GOAL_POINTS = 100000;
// Kontostand beim Start (neues Spiel, neuer Mehrspieler-Spieler, nach dem
// letzten Leben). Zum Testen der neuen Inhalte 10.000; im normalen Spiel 0.
constexpr long long START_BALANCE = 10000;

// Welt
constexpr float WORLD_HALF = 300.0f;        // Spielfeld geht von -WORLD_HALF bis +WORLD_HALF (x und z), also 600 x 600
// Flughöhe über der Mondoberfläche (y). Alle Schiffe fliegen in dieser Höhe,
// die Spiellogik ist also im Grunde zweidimensional (x/z). Stationen sind keine
// Kollisionsobjekte, Schiffe fliegen hindurch.
constexpr float SHIP_ALTITUDE = 3.2f;

// Kartenanimation (shared/MapAnim.cpp, nur Kulisse ohne Einfluss aufs Spiel)
constexpr int MAP_ROVERS = 14;            // zusätzliche fahrende Mondfahrzeuge in der Zufallskarte
constexpr int MAP_GATES = 5;              // Tore in der Zufallskarte (Stargates der SG-Teams)
constexpr float TRACK_TIME_MAX = 300.0f;  // längste einstellbare Dauer der Fahrspuren in Sekunden (Optionen, Seite "Grafik")

// Scanner (Taste E)
// Voll geladen reicht der Scanner 10 s (MAX_ENERGY / DRAIN). Ausgeschaltet
// lädt er sich in 10 s wieder voll auf. Einschalten geht erst ab 1 Einheit.
constexpr float SCANNER_MAX_ENERGY = 10.0f; // 10 Sekunden Betrieb
constexpr float SCANNER_DRAIN = 1.0f;       // Einheiten pro Sekunde im Betrieb
constexpr float SCANNER_REGEN = 1.0f;       // Einheiten pro Sekunde, wenn aus
// Ein Scannerring wächst in SCANNER_PULSE_TIME Sekunden von 0 auf
// SCANNER_RADIUS und beginnt dann von vorn (mit "Ping"). Lagerstätten, die
// der Ring überstreicht, gelten für diesen Spieler als entdeckt.
// SCANNER_RADIUS ist der Grundwert; jeder Schiffstyp hat einen Faktor darauf
// (SHIP_TYPES unten, das Startschiff 50 %).
constexpr float SCANNER_RADIUS = 34.0f;
constexpr float SCANNER_PULSE_TIME = 1.25f;

// Abbau (Taste F)
// Ein Abbauvorgang dauert MINING_TIME. Am Ende wird auf einen Schlag so viel
// geladen, wie ins Lager passt (höchstens der Rest der Lagerstätte).
constexpr float MINING_TIME = 5.0f;         // Sekunden, bis das Lager gefüllt ist
// Höchstabstand zum Starten. Abgebrochen wird erst ab MINING_RANGE + 1,5,
// damit leichtes Abdriften während des Abbaus nicht sofort stört.
constexpr float MINING_RANGE = 6.5f;

// Andocken: Abstand zur Stationsmitte (auf dem Boden gemessen), ab dem F
// andockt. Stationen haben dabei Vorrang vor Lagerstätten und Wracks.
constexpr float DOCK_RANGE = 15.0f;

// Drehgeschwindigkeit des Spielerschiffs in rad/s (2,9 rad/s ≈ 166 Grad pro
// Sekunde). An einer Stelle festgelegt, weil Server (World::MakeShip) und
// Client-Vorhersage (NetClient) exakt denselben Wert brauchen; sonst würde
// das vorhergesagte Schiff bei jeder Drehung vom Server abweichen.
constexpr float PLAYER_TURN_RATE = 2.9f;

// Seitlich fliegen (A/D, Controller LB/RB): Schub quer zur Nase mit 60 % der
// Kraft des Hauptschubs; quer fliegt das Schiff höchstens 60 % seines
// Höchsttempos. Gilt wie PLAYER_TURN_RATE für Server und Client-Vorhersage.
constexpr float SHIP_STRAFE_FACTOR = 0.6f;

// Waffen
// PLAYER_FIRE_INTERVAL und PLAYER_DAMAGE werden derzeit nirgends benutzt: Die
// echten Werte des Spielerschiffs kommen aus WEAPON_RATE[0] / WEAPON_DAMAGE[0]
// (siehe Aufrüstungen unten, World::ApplyUpgrades). Sie sind gleich groß.
constexpr float PLAYER_FIRE_INTERVAL = 0.5f; // 2 Schuss pro Sekunde
constexpr float PLAYER_DAMAGE = 10.0f;
// Reichweite eines Schusses: 55 * 1,05 ≈ 58 Einheiten (dazu kommen 40 % der
// Schiffsgeschwindigkeit, World::FireBullet). Die KI zielt mit Vorhalt und
// rechnet dafür ebenfalls mit BULLET_SPEED (Ai.cpp).
constexpr float BULLET_SPEED = 55.0f;
constexpr float BULLET_LIFE = 1.05f;        // Sekunden, bis ein Geschoss verschwindet
constexpr float SHIP_HIT_RADIUS = 1.7f;     // Treffer, wenn das Geschoss so nah an der Schiffsmitte ist (3D-Abstand)

// Reparatur an der Handelsstation: Punkte pro Schildpunkt.
// Beispiel: 100er-Schild ganz leer -> 200 Punkte. Reicht das Geld nicht,
// wird so weit repariert, wie es reicht (World::Repair).
constexpr int REPAIR_COST_PER_POINT = 2;

// Upgrades: Index 0 = Startwert, danach je Stufe (1..UPGRADE_LEVELS).
// Die Tabellen haben deshalb UPGRADE_LEVELS + 1 Einträge, und die Stufe eines
// Spielers (PlayerState::upgrades[typ]) dient direkt als Index. Darum wird sie
// überall, wo sie von außen kommt (Spielstand, Konto, Netzwerk), auf
// 0..UPGRADE_LEVELS begrenzt.
constexpr int UPGRADE_LEVELS = 5;
// Die Zahlenwerte der Aufzählung sind Teil von Netzwerkprotokoll
// (DockAction-Parameter), Kontodatei und Spielstand: Reihenfolge nicht ändern.
enum Upgrade { UP_SPEED = 0, UP_ARMOR = 1, UP_WEAPON = 2, UP_CARGO = 3, UP_GUNS = 4, UP_COUNT = 5 };
// Höchste Stufe je Upgrade (die Kanonen höchstens MAX_GUNS - 1 Stufen, alle anderen UPGRADE_LEVELS).
// Die Stufe dient trotzdem als Index in Tabellen mit UPGRADE_LEVELS + 1 Einträgen.
// Wie viele Kanonen ein Schiff wirklich bekommt, legt sein Schiffstyp fest
// (ShipType::guns, ShipUpgradeMax in GameSettings.hpp).
constexpr int MAX_GUNS = 5;
constexpr int UPGRADE_MAX[UP_COUNT] = {UPGRADE_LEVELS, UPGRADE_LEVELS, UPGRADE_LEVELS, UPGRADE_LEVELS, MAX_GUNS - 1};

// Höchstgeschwindigkeit (Einheiten/s). Die Beschleunigung ist 1,9 x dieser
// Wert (World::UpdateShipPhysics): ein schnelleres Schiff zieht also auch
// kräftiger an. Rückwärts geht es mit halbem Tempo. Zum Vergleich: Die Karte
// ist 600 breit, mit Tempo 16 also knapp 40 s von Rand zu Rand.
constexpr float SPEED_VALUES[UPGRADE_LEVELS + 1]  = {16.0f, 19.0f, 22.0f, 25.0f, 28.5f, 32.0f};
// Schild (Ship::maxHp). Piraten treffen mit 10: Startschild hält 10 Treffer,
// höchste Stufe 42 Treffer.
constexpr float ARMOR_VALUES[UPGRADE_LEVELS + 1]  = {100.0f, 150.0f, 200.0f, 260.0f, 330.0f, 420.0f};
// Schaden pro Treffer und Sekunden zwischen zwei Schüssen. Schaden pro
// Sekunde: Start 10 / 0,5 = 20, höchste Stufe 40 / 0,3 ≈ 133. Ein normaler
// Pirat (anfangs 40 Schild) braucht am Anfang also 4 Treffer.
constexpr float WEAPON_DAMAGE[UPGRADE_LEVELS + 1] = {10.0f, 14.0f, 19.0f, 25.0f, 32.0f, 40.0f};
constexpr float WEAPON_RATE[UPGRADE_LEVELS + 1]   = {0.50f, 0.45f, 0.40f, 0.36f, 0.33f, 0.30f};
// Anzahl gleichzeitiger Schüsse (Ship::guns) je Kanonen-Stufe, höchstens
// ShipType::guns des Schiffs. Ausrichtung (World::FireBullet): 2 parallel
// nach vorn; 3 = Mitte und je GUN_ANGLE_INNER Grad links/rechts; 4 = zwei
// parallel und je GUN_ANGLE_INNER Grad; 5 = Mitte, je GUN_ANGLE_INNER und je
// GUN_ANGLE_OUTER Grad.
constexpr int   GUN_COUNT[UPGRADE_LEVELS + 1]     = {1, 2, 3, 4, 5, 5};
constexpr float GUN_ANGLE_INNER = 3.0f;
constexpr float GUN_ANGLE_OUTER = 5.0f;
// Lagerkapazität (Ship::cargoMax) = so viele Punkte bringt eine volle Ladung.
// Mit Startlager 300 bräuchte man über 330 Fahrten bis zum Ziel, mit dem
// größten Lager (4000) nur noch 25. Das Lager ist deshalb meist die
// lohnendste erste Aufrüstung und zugleich die billigste (UPGRADE_COST).
constexpr int   CARGO_VALUES[UPGRADE_LEVELS + 1]  = {300, 600, 1000, 1600, 2500, 4000};

// Preis der NÄCHSTEN Stufe: UPGRADE_COST[typ][aktuelle Stufe].
// Bezahlt wird vom Kontostand, also von demselben Geld, das für das Spielziel
// zählt. Alles zusammen kostet 108.000 Punkte: Aufrüsten macht schneller
// reich, wirft den Kontostand aber erst einmal zurück.
constexpr int UPGRADE_COST[UP_COUNT][UPGRADE_LEVELS] = {
    {800, 2000, 4000, 7000, 12000},    // Antrieb   (zusammen 25.800)
    {1000, 2500, 5000, 8000, 13000},   // Panzerung (zusammen 29.500)
    {1000, 2500, 5000, 8000, 13000},   // Bewaffnung (zusammen 29.500)
    {600, 1600, 3500, 6500, 11000},    // Lager     (zusammen 23.200)
    {4000, 9000, 15000, 22000, 0},     // Kanonen   (höchstens 4 Stufen, zusammen 50.000)
};

// Skilltree (nur in der Werft, World::BuySkill): Fähigkeiten des PILOTEN,
// sie gelten für jedes seiner Schiffe (die Upgrades oben bleiben pro
// Schiff). Erst einmal den Skilltree freischalten (SKILLTREE_COST), dann
// die Fähigkeiten Stufe für Stufe kaufen. SKILL_NEEDS: Fähigkeit, die
// mindestens Stufe 1 haben muss (-1 = keine Voraussetzung).
// Die Zahlenwerte sind Teil von Netzwerkprotokoll (DockAction BuySkill),
// Kontodatei und Spielstand: Reihenfolge nicht ändern, neue hinten anfügen.
enum Skill { SK_COLLECT = 0, SK_TRACTOR = 1, SK_TRACTOR_RANGE = 2, SK_COUPLING = 3, SK_COMBO = 4, SK_COUNT = 5 };
constexpr int SKILLTREE_COST = 5000;
constexpr int SKILL_MAX[SK_COUNT]   = {10, 1, 5, 1, 5};
constexpr int SKILL_COST[SK_COUNT]  = {1000, 15000, 3000, 15000, 5000};   // Preis jeder Stufe
constexpr int SKILL_NEEDS[SK_COUNT] = {-1, -1, SK_TRACTOR, SK_TRACTOR, -1};
constexpr const char* SKILL_NAMES[SK_COUNT] = {"Sammelmodul", "Traktorstrahl", "Traktor-Reichweite", "Traktor-Kupplung", "Combo-Multiplikator"};
// Modifiziertes Sammelmodul: Abbauzeit je Stufe 5 % kürzer (Stufe 10: halbe MINING_TIME)
constexpr float SKILL_COLLECT_STEP = 0.05f;
// Traktorstrahl: Wracks bis TRACTOR_RANGE (je Stufe Reichweite +5 %) packen
// und im Flug hinterherziehen, statt daneben stehenzubleiben. Das Wrack
// schwebt TRACTOR_TOW_DIST hinter dem Heck auf TRACTOR_TOW_Y.
constexpr float TRACTOR_RANGE = 15.0f;
constexpr float TRACTOR_RANGE_STEP = 0.05f;
constexpr float TRACTOR_TOW_DIST = 5.5f;
constexpr float TRACTOR_TOW_Y = 1.4f;
// Combo-Multiplikator: Abschüsse mit höchstens COMBO_WINDOW Sekunden Abstand
// bilden eine Kette; jeder weitere Abschuss erhöht den Faktor um COMBO_STEP.
// Höchstwert: COMBO_MAX_BASE auf Stufe 1, je weitere Stufe + COMBO_MAX_STEP
// (Stufe 5: x4). Gilt nur für Abschussprämien (OrbitBounty).
constexpr float COMBO_WINDOW = 4.0f;
constexpr float COMBO_STEP = 0.25f;
constexpr float COMBO_MAX_BASE = 2.0f;
constexpr float COMBO_MAX_STEP = 0.5f;

// Schiffstypen (Raumschiffsverkäufer)
// Typ 0 ist das Startschiff. Die anderen kauft man beim Raumschiffsverkäufer.
// Die Prozentwerte beziehen sich auf die Aufrüstungstabellen oben (Stufe 0
// des Startschiffs = 100 %): Tempo = SPEED_VALUES[Stufe] * speed %, Schaden =
// WEAPON_DAMAGE[Stufe] * weapon %, Scanner = SCANNER_RADIUS * scanner %.
// Schild und Lager sind die Werte auf Stufe 0; Aufrüstungen wachsen im selben
// Verhältnis wie beim Startschiff (ARMOR_VALUES bzw. CARGO_VALUES).
// guns = so viele Kanonen lassen sich höchstens kaufen (1..MAX_GUNS).
// Jedes Schiff hat seine eigenen Aufrüstungen (sie lassen sich nicht übertragen).
// Das hier sind die Standardwerte (Einzelspieler und neuer Server). Im
// Mehrspieler stellt der Betreiber sie auf der Verwaltungsseite ein und kann
// weitere Schiffe hinzufügen (GameSettings::ships, ShipType in GameSettings.hpp).
// Die Nummern sind Teil von Netzwerkprotokoll, Kontodatei und Spielstand:
// Reihenfolge nicht ändern.
enum ShipTypeId { SHIP_START = 0, SHIP_CARGO = 1, SHIP_HUNTER = 2, SHIP_SPEEDSTER = 3, SHIP_TYPE_COUNT = 4 };
struct ShipTypeDef {
    const char* name;
    const char* model;   // Modellname aus assets/models
    int shield;          // Schild auf Stufe 0
    int scanner;         // Prozent von SCANNER_RADIUS
    int speed;           // Prozent von SPEED_VALUES
    int weapon;          // Prozent von WEAPON_DAMAGE
    int cargo;           // Lager auf Stufe 0
    int cost;            // Kaufpreis in Punkten
    int guns;            // höchstens so viele Kanonen
};
// Für Hunter und Speedster ist kein Antrieb vorgegeben: Hunter wie das
// Startschiff, Speedster etwas schneller.
constexpr ShipTypeDef SHIP_TYPES[SHIP_TYPE_COUNT] = {
    {"Startschiff", "craft_speederA", 100, 50, 100, 100, 300, 5000, 3},
    {"The Cargo", "craft_cargoA", 120, 150, 80, 120, 1200, 20000, 3},
    {"Hunter", "craft_miner", 80, 30, 100, 160, 300, 15000, 3},
    {"Speedster", "craft_speederD", 60, 60, 130, 80, 150, 10000, 3},
};
// In Zahlung geben: so viel Prozent von Kaufpreis und bezahlten
// Aufrüstungen des alten Schiffs werden gutgeschrieben.
constexpr int TRADE_IN_PERCENT = 50;

// Leben: So viele Abstürze verträgt ein Spieler. Einzelspieler fest, im
// Mehrspieler der Standard (GameSettings::lives, einstellbar bis limits::MAX_LIVES).
constexpr int START_LIVES = 3;

// Station wächst mit der Gesamtmenge abgelieferter Ressourcen
// (World::totalDelivered). Stufe i ist erreicht, sobald insgesamt
// STATION_THRESHOLDS[i] Punkte abgeliefert wurden. Mit jeder Stufe kommen
// Bauteile und Geschütztürme an den Handelsstationen dazu (WorldGen.cpp).
// Im Einzelspieler zählt nur das eigene Abliefern, die letzte Stufe fällt
// deshalb ungefähr mit dem Spielziel zusammen. Im Mehrspieler zählen alle
// Spieler zusammen (und der Wert bleibt auf dem Server gespeichert).
constexpr int STATION_STAGES = 8; // Stufe 0..7
constexpr int STATION_THRESHOLDS[STATION_STAGES] = {0, 1500, 5000, 12000, 25000, 45000, 70000, 100000};

// Lagerstätten
// DEPOSIT_COUNT: so viele liegen im Einzelspieler auf der Karte (Sollwert;
// abgebaute werden nachgeliefert). Im Mehrspieler siehe MP_DEPOSITS_* unten.
constexpr int DEPOSIT_COUNT = 48;
// Mittlerer Abstand in Sekunden, bis eine neue Lagerstätte erscheint, solange
// weniger als der Sollwert da sind (zufällig 0,6- bis 1,2-fach, also 15–30 s).
// Im Mehrspieler geteilt durch (Spielerzahl / 2), mindestens durch 1.
constexpr float DEPOSIT_RESPAWN = 25.0f;

// Gegner
// Einzelspieler: Es beginnt mit PIRATES_BASE Piraten, je 12.000 abgelieferten
// Punkten kommt einer dazu, höchstens PIRATES_MAX (erreicht bei 84.000).
// Mehrspieler: feste Zahl aus den Server-Einstellungen (GameSettings::enemyShips).
constexpr int PIRATES_BASE = 4;
constexpr int PIRATES_MAX = 11;
constexpr int MINERS_COUNT = 4;             // neutrale Händler/Schürfer (in beiden Modi)
// Bis zu diesem Abstand bemerkt ein Pirat ein Ziel. Wurde er gerade beschossen,
// verfolgt er seinen Angreifer bis 70 Einheiten weit (Ai.cpp).
constexpr float PIRATE_AGGRO = 30.0f;
constexpr float PIRATE_DAMAGE = 10.0f;      // 10 Treffer = 100 Schild
constexpr float ELITE_DAMAGE = 10.0f;      // auch Elite-Piraten: 10 Treffer = 100 Schild
// Schutzzone um JEDE Station: Piraten drehen davor ab und entstehen
// mindestens 25 Einheiten weiter draußen. Die Türme schießen etwas weiter
// (TURRET_RANGE > STATION_SAFE_RADIUS), damit auch Piraten am Rand der Zone
// noch getroffen werden.
constexpr float STATION_SAFE_RADIUS = 34.0f; // Geschütztürme schützen die Stationen
constexpr float TURRET_RANGE = 36.0f;

// Mini-Missionen (Handelsstation, Tab "Missionen", World.cpp Abschnitt "Missionen")
// So viele Missionen gibt es gleichzeitig auf der Karte (Angebote und
// laufende zusammen). Einzelspieler fest, im Mehrspieler der Standard
// (GameSettings::missions, einstellbar bis limits::MAX_MISSIONS).
constexpr int MISSION_SLOTS = 3;
constexpr float MISSION_RESPAWN = 20.0f;   // Sekunden nach einer erfüllten Mission bis zum neuen Angebot
constexpr int MISSION_GOAL = 3;            // Personen, Piraten bzw. Frachter je Mission
constexpr float CUE_TIME = 10.0f;          // so lange steht ein Funkspruch (Clip, Untertitel) unten rechts; länger als jeder Clip
// Konvoi: Tempo und Schild der Frachter, Umweg über offenes Gelände (die
// Stationen liegen nah beieinander und im Schutz der Geschütztürme) und
// Startzeit der beiden Piratenwellen (Sekunden seit dem Abflug, je 2 Piraten).
constexpr float CONVOY_SPEED = 8.5f;
constexpr float CONVOY_HP = 150.0f;
constexpr float CONVOY_DETOUR = 100.0f;
constexpr float CONVOY_WAVES[2] = {8.0f, 22.0f};
// Missionsarten. Index = MissionType (World.hpp); die Zahlenwerte gehen über
// das Netzwerk (SnapMe): Reihenfolge nicht ändern. Funkspruch je Phase
// (0 Start, 1 Ende, 2 Fehlschlag): Clip-Datei aus assets/clips (MPEG-1 mit
// MP2-Ton, abgespielt von src/ClipPlayer.cpp) und Untertitel.
// Leerer Untertitel = kein Funkspruch in dieser Phase. Fehlt die Clip-Datei,
// steht nur der Untertitel da.
// orbit: Die Mission gibt es nur auf der Weltraumkarte der Piloten (Angebote
// beim Raumschiffsverkäufer auf dem Trägerschiff), sonst nur auf dem Mond.
struct MissionDef {
    const char* name;
    const char* text;      // Kurzbeschreibung im Stationsfenster
    int reward;            // Punkte, sofort aufs Konto
    const char* clip[3];
    const char* subtitle[3];
    bool orbit = false;
};
constexpr int MISSION_TYPE_COUNT = 7;
constexpr MissionDef MISSIONS[MISSION_TYPE_COUNT] = {
    {"Personen einsammeln", "Drei verirrte Personen abholen [F] und zu einer Handelsstation bringen.", 2000,
     {"clip_collectingpersonal_start.mpg", "clip_collectingpersonal_end.mpg", ""},
     {"Im Sektor haben sich Personen verlaufen. Hole sie die Personen ab und bringen sie uns zur Station.",
      "Danke das sie die Personen eingesammelt und gebracht haben.", ""}},
    {"Piraten abschießen", "Drei unerlaubte Piraten im Sektor abschießen.", 2500,
     {"clip_shotthem_start.mpg", "clip_shotthem_end.mpg", ""},
     {"Im Sektor befinden sich unerlaubte Piraten. Sie können sich etwas dazu verdienen, in dem sie sie abschießen.",
      "Danke, dass sie unsere Feinde erledigt haben. Sie können mit der Arbeit fortsetzen.", ""}},
    {"Konvoi verteidigen", "Drei Frachter auf dem Weg zu einer anderen Station vor Piraten schützen.", 3500,
     {"clip_convoi_start.mpg", "clip_convoi_end.mpg", "clip_convoi_fail.mpg"},
     {"Wir müssen Ware an die nächsten Station bringen. Bitte verteidigen sie den Konvoi.",
      "Die Ware ist sicher angekommen. Setzen sie nun ihre Aufgabe fort.",
      "Sie haben versagt. Setzen sie ihre vorige Arbeit fort."}},
    // --- Weltraumkarte der Piloten ---
    {"Rettungskapseln bergen", "Drei treibende Rettungskapseln aufnehmen [F] und zu einem Trägerschiff bringen.", 5000,
     {"clip_capsules_start.mpg", "clip_capsules_end.mpg", ""},
     {"Commander, nach einem Angriff treiben Rettungskapseln im All. Bergen Sie drei Kapseln und bringen Sie sie zu einem unserer Trägerschiffe.",
      "Alle Kapseln sind an Bord, die Besatzungen sind in Sicherheit. Vielen Dank, Commander.", ""},
     true},
    {"Asteroiden abfangen", "Drei Asteroiden zerstören, bevor sie die Raumstation treffen.", 7500,
     {"clip_asteroids_start.mpg", "clip_asteroids_end.mpg", "clip_asteroids_fail.mpg"},
     {"Achtung, Commander! Drei Asteroiden nehmen Kurs auf die Raumstation. Fangen Sie sie ab, bevor sie einschlagen.",
      "Alle drei Asteroiden sind zerstört. Die Raumstation ist in Sicherheit. Gute Arbeit!",
      "Einschlag! Ein Asteroid hat die Raumstation getroffen. Die Mission ist gescheitert."},
     true},
    {"Versorgungsfrachter eskortieren", "Drei Versorgungsfrachter vom Trägerschiff zur Raumstation begleiten.", 10000,
     {"clip_supply_start.mpg", "clip_supply_end.mpg", "clip_supply_fail.mpg"},
     {"Unsere Versorgungsfrachter fliegen jetzt zur Raumstation. Begleiten Sie sie und halten Sie uns die Aliens vom Leib.",
      "Die Versorgungsgüter sind an der Raumstation angekommen. Danke für den Geleitschutz, Commander.",
      "Alle Frachter wurden zerstört. Die Raumstation wartet vergeblich auf ihre Versorgung."},
     true},
    // Weltraumkarte und Schlachtkarte, braucht die Traktor-Kupplung (Skilltree); noch ohne Clips
    {"Container kapern", "Alien-Frachter abschießen, Container ankoppeln [F] und zum Trägerschiff schleppen. Braucht die Traktor-Kupplung.", 15000,
     {"", "", ""},
     {"Commander, ein Alien-Frachter mit Begleitschutz ist unterwegs. Schießen Sie ihn ab und schleppen Sie seinen Container zu uns.",
      "Der Container ist an Bord. Hervorragende Arbeit, Commander.",
      "Der Container ist verloren. Die Mission ist gescheitert."},
     true},
};
// Funksprüche außerhalb der Missionen (PlayerState::cue ab CUE_NEWSTART):
// beim Beginn eines neuen Spiels und beim Fortsetzen (Einzelspieler: Knopf
// "Fortsetzen", Mehrspieler: Anmeldung mit vorhandenem Fortschritt).
// Auf der Weltraumkarte eigene: bei der Ankunft im All (CUE_ORBIT_NEWSTART;
// war das Ziel im All schon einmal erreicht, CUE_ORBIT_RETURN) und beim
// Fortsetzen bzw. Anmelden dort (CUE_ORBIT_RETURN).
constexpr int CUE_NEWSTART = MISSION_TYPE_COUNT * 3;
constexpr int CUE_RETURN = CUE_NEWSTART + 1;
constexpr int CUE_ORBIT_NEWSTART = CUE_NEWSTART + 2;
constexpr int CUE_ORBIT_RETURN = CUE_NEWSTART + 3;
constexpr int CUE_COUNT = CUE_ORBIT_RETURN + 1;   // gültige Werte für PlayerState::cue: 0 .. CUE_COUNT - 1
struct CueDef {
    const char* name;      // Überschrift im Funkspruch-Kasten
    const char* clip;      // Datei in assets/clips, "" = keine
    const char* subtitle;
};
constexpr CueDef GENERAL_CUES[CUE_COUNT - CUE_NEWSTART] = {
    {"Willkommen", "clip_newstart.mpg",
     "Willkommen Commander, Sammeln und liefern sie uns die Kristalle. Wenn sie genug geliefert haben, können sie den Mond verlassen."},
    {"Willkommen zurück", "clip_return.mpg",
     "Schön das sie wieder da sind. Beginnen sie mit der Arbeit und bringen sie weiter die Kristalle."},
    {"Willkommen im All", "clip_orbit_newstart.mpg",
     "Willkommen im All, Commander. Beschützen Sie die Raumstation vor Asteroiden und Aliens. Aufträge gibt es beim Raumschiffsverkäufer."},
    {"Willkommen zurück im All", "clip_orbit_return.mpg",
     "Willkommen zurück im All, Commander. Die Raumstation braucht weiter Ihren Schutz."},
};
// Überschrift, Clip und Untertitel des Funkspruchs cue (0 .. CUE_COUNT - 1).
constexpr CueDef CueInfo(int cue) {
    return cue >= CUE_NEWSTART ? GENERAL_CUES[cue - CUE_NEWSTART]
                               : CueDef{MISSIONS[cue / 3].name, MISSIONS[cue / 3].clip[cue % 3], MISSIONS[cue / 3].subtitle[cue % 3]};
}
// Gehört der Funkspruch cue zur Weltraumkarte? Gezeigt wird ein Funkspruch
// nur auf seiner Karte (die Mond-Clips handeln vom Mond). Ungültig = false.
constexpr bool CueOnOrbit(int cue) {
    return cue >= 0 && cue < CUE_COUNT && (cue >= CUE_NEWSTART ? cue >= CUE_ORBIT_NEWSTART : MISSIONS[cue / 3].orbit);
}

// Mehrspieler (nur Server)
constexpr float MP_RESPAWN_TIME = 4.0f;      // Sekunden bis zum neuen Raumschiff nach einem Absturz
// Lagerstätten-Sollwert = DEPOSIT_COUNT + (Spieler - 1) * MP_DEPOSITS_PER_PLAYER,
// höchstens MP_DEPOSITS_MAX (erreicht ab 25 Spielern). Die Obergrenze hält
// die Karte übersichtlich und die Lagerstätten-Liste klein, die der Server
// bei jeder Änderung komplett an die Clients schickt.
constexpr int MP_DEPOSITS_PER_PLAYER = 8;     // zusätzliche Lagerstätten je weiterem Spieler
constexpr int MP_DEPOSITS_MAX = 240;          // Obergrenze für Lagerstätten auf der Karte
// Neues Schiff erscheint auf einem Kreis um eine zufällige Handelsstation.
// 24 ist auch der Startabstand im Einzelspieler (World::NewGame): außerhalb
// von DOCK_RANGE, aber noch im Schutz der Geschütztürme.
constexpr float MP_SPAWN_DISTANCE = 24.0f;    // Abstand des neuen Schiffs zur Handelsstation

// Trupp zu Fuß (FPS-Modus, shared/Trooper.cpp). Längen in Metern, Tempo in m/s.
// Die Figur ist ein Drittel so groß wie ein Mensch in Weltgröße (sonst wirken
// Gebäude und Stargates neben ihr winzig).
constexpr float MOON_GRAVITY = 1.62f;         // Schwerkraft des Mondes (m/s²): Sprünge tragen weit
constexpr float EARTH_GRAVITY = 9.81f;        // 1 G auf den Einsatzkarten (ein Stück eines Planeten)
constexpr float TROOPER_WALK = 2.4f;          // Gehen
constexpr float TROOPER_SPRINT = 4.2f;        // Sprinten (nur vorwärts)
constexpr float TROOPER_ACCEL = 30.0f;        // so schnell folgt das Tempo am Boden der Eingabe (m/s²)
constexpr float TROOPER_AIR_CONTROL = 0.25f;  // Anteil davon in der Luft
constexpr float TROOPER_JUMP = 1.27f;         // Absprung nach oben: knapp 0,5 m hoch (fast Figurengröße), gut 1,5 s in der Luft
constexpr float TROOPER_JUMP_EARTH = 2.4f;    // ... bei 1 G: knapp 0,3 m hoch, 0,5 s in der Luft
constexpr float TROOPER_RADIUS = 0.13f;       // Kollision mit Felsen und Stationsteilen
constexpr float TROOPER_HEIGHT = 0.6f;        // Teile, die höher anfangen, gehen über den Kopf hinweg
constexpr float TROOPER_EYE = 0.55f;          // Augenhöhe (Ego-Kamera)
constexpr float TROOPER_STEP = 0.2f;          // so hohe Kanten steigt die Figur ohne Sprung hinauf (Bodenplatten der Stationen: 0,18 m)
constexpr float TROOPER_PITCH_MAX = 1.45f;    // Blick nach oben/unten (Bogenmaß, gut 80°)
constexpr float TROOPER_HP = 100.0f;          // Schild
constexpr int TROOPER_MAG = 30;               // Schuss pro Magazin
constexpr int TROOPER_AMMO = 120;             // Ersatzmunition beim Aussteigen
constexpr float TROOPER_RELOAD = 1.8f;        // Sekunden zum Nachladen
constexpr float TROOPER_FIRE_INTERVAL = 0.15f;
constexpr float TROOPER_DAMAGE = 20.0f;
constexpr float TROOPER_BULLET_SPEED = 70.0f;
constexpr float TROOPER_BULLET_LIFE = 1.2f;
constexpr float TROOPER_REGEN_DELAY = 5.0f;   // so lange ohne Treffer, dann lädt sich der Schild wieder auf ...
constexpr float TROOPER_REGEN = 10.0f;        // ... mit so viel pro Sekunde
constexpr float TROOPER_RESPAWN = 5.0f;       // Spieler gefallen: nach so vielen Sekunden wieder am Ankunftstor
// KI-Figuren (Ai.cpp): Kameraden des SG-Teams (nur Einzelspieler, im
// Mehrspieler sind die Kameraden andere Spieler) und Bodenpiraten. Beide gibt
// es nur während eines Einsatzes.
constexpr int TROOPER_SIGHT_CELLS = 6;        // so viele Rasterfelder weit nehmen KI-Figuren Gegner ins Visier (Mondkarte mapgrid::CELL, Einsatzkarte mapgrid::MISSION_CELL)
constexpr int SG_MATES_MAX = 3;               // NPC-Kameraden, im Command Center wählbar 0 bis 3
constexpr float MATE_DAMAGE = 12.0f;
constexpr float MATE_FIRE_INTERVAL = 0.35f;
constexpr float MATE_SPREAD = 0.035f;         // Streuung der Schüsse (Bogenmaß)
constexpr float MATE_RESPAWN = 20.0f;         // gefallene Kameraden kommen nach so vielen Sekunden beim Spieler wieder
constexpr int GROUND_PIRATE_GROUPS = 3;       // Gruppen je Team gleichzeitig auf der Karte (Standard von GameSettings::groundPirates)
constexpr int GROUND_PIRATE_MIN = 2;          // Figuren je Gruppe ...
constexpr int GROUND_PIRATE_MAX = 4;          // ... bis
constexpr float GROUND_PIRATE_HP = 60.0f;
constexpr float GROUND_PIRATE_DAMAGE = 6.0f;
constexpr float GROUND_PIRATE_FIRE_INTERVAL = 0.45f;
constexpr float GROUND_PIRATE_SPREAD = 0.05f;
constexpr float GROUND_PIRATE_SPAWN_DIST = 60.0f;   // neue Gruppen mindestens so weit vom Team entfernt
constexpr float GROUND_PIRATE_RESPAWN = 40.0f;      // ist eine Gruppe ganz ausgeschaltet, kommt danach eine neue
constexpr float GROUND_PIRATE_RETREAT = 0.35f;      // unter diesem Anteil des Schilds ziehen sie sich zurück
constexpr float GROUND_PIRATE_RETURN = 0.9f;        // ... und kommen mit so viel Schild wieder (spätestens nach 15 s)
// Kampfverhalten der Bodengegner (Ai.cpp). Abstände in Rasterfeldern wie
// TROOPER_SIGHT_CELLS.
constexpr int AI_HEAR_CELLS = 10;             // so weit hören KI-Gegner Schüsse
constexpr int AI_ALERT_CELLS = 12;            // so weit alarmiert ein Pirat seine Gruppe
constexpr float AI_REACT_MIN = 0.5f;          // Reaktionszeit bei einem neuen Ziel (s) ...
constexpr float AI_REACT_MAX = 0.9f;          // ... bis
constexpr int AI_BURST_MIN = 3;               // Schuss je Salve ...
constexpr int AI_BURST_MAX = 5;               // ... bis
constexpr float AI_BURST_PAUSE_MIN = 0.6f;    // Pause zwischen zwei Salven (s) ...
constexpr float AI_BURST_PAUSE_MAX = 1.2f;    // ... bis
constexpr float AI_AIM_TIME = 3.0f;           // nach so langer Sicht auf das Ziel schießt er am genauesten
constexpr float AI_SPREAD_FIRST = 2.0f;       // Streuung beim ersten Blick (Vielfaches von GROUND_PIRATE_SPREAD) ...
constexpr float AI_SPREAD_BEST = 0.7f;        // ... und nach AI_AIM_TIME
// Zombies: die Gegner auf Einsatzkarten mit dem Thema Friedhof (statt der
// Bodenpiraten, gleiche Gruppen und Startplätze). Langsamer als eine gehende
// Figur, mehr Schild, schlagen aus der Nähe zu statt zu schießen.
constexpr int ZOMBIE_MIN = 6;                 // Figuren je Gruppe ...
constexpr int ZOMBIE_MAX = 10;                // ... bis
constexpr int ZOMBIE_GROUP_FACTOR = 4;        // so viel mal mehr Gruppen als Bodenpiraten (GameSettings::groundPirates)
constexpr float ZOMBIE_HP = 80.0f;
constexpr float ZOMBIE_DAMAGE = 15.0f;        // je Schlag
constexpr float ZOMBIE_HIT_INTERVAL = 1.2f;   // Sekunden zwischen zwei Schlägen
constexpr float ZOMBIE_REACH = 0.55f;         // so nah (m, waagerecht) muss der Zombie an seinem Ziel sein
constexpr float ZOMBIE_CHASE = 0.7f;          // Tempo im Angriff als Anteil von TROOPER_WALK
// Zombies schlafen, bis sich etwas regt (Rasterfelder wie TROOPER_SIGHT_CELLS):
constexpr int ZOMBIE_NOTICE_CELLS = 3;        // eine Figur kommt so nah ...
constexpr int ZOMBIE_SPRINT_CELLS = 8;        // ... oder sprintet so nah vorbei ...
constexpr int ZOMBIE_SHOT_CELLS = 12;         // ... oder schießt so nah (oder trifft ihn)
constexpr int ZOMBIE_CHAIN_CELLS = 6;         // ein jagender Zombie weckt alle anderen bis hierhin (Kette)
constexpr int ZOMBIE_RUSH_CELLS = 3;          // ab hier stürmt er mit vollem Tempo auf sein Ziel zu
constexpr float ZOMBIE_SLEEP = 15.0f;         // ohne Ziel schläft er nach so vielen Sekunden wieder ein
// Gelbe Kristalle (FPS-Modus): Erst nimmt ein Trupp zu Fuß eine Probe, dann
// sind sie wieder grün und abbaubar. Bisher nur im Einzelspieler (nicht in
// der Simulation und nicht im Mehrspieler).
constexpr float YELLOW_SHARE = 0.4f;          // Anteil gelber Lagerstätten (0 = keine)
constexpr float SAMPLE_TIME = 3.0f;           // Sekunden E halten für eine Probe
constexpr float SAMPLE_RANGE = 3.0f;          // so nah (m, waagerecht) muss die Figur an der Lagerstättenmitte stehen
constexpr int SAMPLE_GOAL = 5;                // Proben je Team: dann öffnet sich ein Stargate für die Rückkehr
constexpr int SG_TEAM_MAX = 4;                // Mehrspieler: so viele Spieler je SG-Team (SG1, SG2 ...)
// Stargates und Einsätze (Trooper.cpp, Command Center in src/CommandCenter.cpp).
// Ein Tor wird 3 s angewählt, ist dann offen und schließt sich in 1 s.
constexpr float GATE_DIAL = 3.0f;             // Anwahl (Command Center und Rückkehr)
constexpr float GATE_CLOSE = 1.0f;            // Schließen
constexpr float GATE_ARRIVE_MAX = 30.0f;      // Ankunft: spätestens dann schließt das Tor
constexpr float GATE_MATE_INTERVAL = 0.7f;    // Ankunft: Abstand der Kameraden hintereinander
constexpr float GATE_RETURN_RANGE = 12.0f;    // Rückkehr: so nah muss ein Teammitglied am Tor sein
constexpr float GATE_IDLE_CLOSE = 20.0f;      // Rückkehr: so lange niemand in der Nähe, dann schließt es
constexpr float GATE_STAIR_WIDTH = 1.2f;      // Treppe vor dem Tor (der Ring schwebt über dem Boden)
constexpr float GATE_STAIR_DEPTH = 1.82f;     // Länge der Treppe (7 Stufen)
constexpr int SG_POINTS_SAMPLE = 100;         // Punkte je zurückgebrachte Probe
constexpr int SG_POINTS_PIRATE = 25;          // ... je ausgeschalteten Bodenpiraten (auch bei einem gescheiterten Einsatz)
constexpr int SG_POINTS_RETURN = 200;         // ... für die Rückkehr durch das Stargate
constexpr int SG_LOG_MAX = 100;               // so viele Einsätze merkt sich der Spielstand (Scoreboard)
// Weltraumkarte (Einsatzkarte mit dem Thema Weltraum, Trooper.cpp): kein
// Boden, nur Decks; Wellen von Bodenpiraten greifen die Raumstation an.
constexpr int SPACE_WAVES = 5;                // so viele Wellen, danach öffnet sich das Stargate zur Rückkehr
constexpr float SPACE_WAVE_FIRST = 20.0f;     // Sekunden nach der Ankunft bis zur ersten Welle
constexpr float SPACE_WAVE_PAUSE = 20.0f;     // Pause nach einer abgewehrten Welle
constexpr float SPACE_STATION_HP = 3000.0f;   // Zustand der Raumstation (Treffer der Bodenpiraten ziehen ab)
constexpr float SPACE_FALL = 3.0f;            // so tief unter das Deck gestürzt: gefallen (ins All)
constexpr float SPACE_REST_RANGE = 5.0f;      // Rückzugspunkt: so nah am Stargate auf dem Trägerschiff ...
constexpr float SPACE_REST_REGEN = 40.0f;     // ... lädt der Schild so schnell (ohne Wartezeit), Munition wird voll
constexpr float RAIDER_RANGE = 4.0f;          // Angreifer schießen aus so viel Abstand (zur Hülle) auf die Station
constexpr int SG_POINTS_WAVE = 100;           // Punkte je abgewehrte Welle

// Weltraumkarte der Piloten (shared/Orbit.cpp): Wer auf dem Mond das Ziel
// erreicht, fliegt dort weiter, bis wieder GOAL_POINTS auf dem Konto sind.
// Keine Kristalle: Punkte gibt es nur für abgeschossene Piraten. Ab und an
// fliegt ein Asteroid langsam auf die Raumstation in der Mitte zu; trifft er
// sie, verliert sie Strukturpunkte. Bei 0 explodiert sie, alle Piloten auf
// der Karte haben dann Kontostand 0, und nach ORBIT_STATION_RESPAWN kommt
// eine neue Station. Am Trägerschiff im Süden: Werft und Raumschiffsverkäufer.
constexpr int ORBIT_BOUNTY_PIRATE = 2000;        // Abschuss eines Piraten
constexpr int ORBIT_BOUNTY_ELITE = 5000;         // ... eines Elite-Piraten
constexpr int ORBIT_PIRATES = 8;                 // so viele Piraten gleichzeitig (Einzelspieler)
constexpr float ORBIT_STATION_HP = 1000.0f;      // Strukturpunkte der Raumstation
constexpr float ORBIT_STATION_SCALE = 40.0f;     // Maßstab des Modells (40 m breit)
constexpr float ORBIT_STATION_RESPAWN = 30.0f;   // Sekunden nach der Explosion bis zur neuen Station
constexpr float ORBIT_CARRIER_Z = 150.0f;        // Trägerschiffe: so weit südlich der Station (Mitte)
constexpr float ORBIT_ASTEROID_FIRST = 45.0f;    // Sekunden bis zum ersten Asteroiden
constexpr float ORBIT_ASTEROID_INTERVAL = 75.0f; // danach im Mittel so oft (mal 0,8 bis 1,2)
constexpr float ORBIT_ASTEROID_DIST = 230.0f;    // Abstand zur Station beim Auftauchen
constexpr float ORBIT_ASTEROID_SPEED = 3.5f;     // Einheiten pro Sekunde (gut eine Minute bis zur Station)
constexpr float ORBIT_ASTEROID_HP = 250.0f;      // so viel Schaden hält ein Asteroid aus
constexpr float ORBIT_ASTEROID_DAMAGE = 250.0f;  // Strukturpunkte je Einschlag (vier Treffer: Station zerstört)
constexpr float ORBIT_ASTEROID_SIZE = 7.0f;      // Maßstab des Modells (gut 6 m breit)
constexpr float ORBIT_ASTEROID_CONTACT = 0.1f;   // Schiff berührt einen Asteroiden: ein Zehntel des vollen Schilds je Sekunde
// Mission "Asteroiden abfangen" (World::UpdateMissions): drei kleinere
// Asteroiden, der erste nach dem Abdocken, dann je ORBIT_MISSION_ASTEROID_GAP
// Sekunden später. Ein Einschlag kostet weniger Struktur als ein normaler
// Asteroid (die Mission soll die Station nicht allein zerstören können).
constexpr float ORBIT_MISSION_ASTEROID_GAP = 20.0f;
constexpr float ORBIT_MISSION_ASTEROID_SIZE = 4.5f;
constexpr float ORBIT_MISSION_ASTEROID_HP = 120.0f;
constexpr float ORBIT_MISSION_ASTEROID_DAMAGE = 100.0f;
// Piraten und Elite-Piraten im All fliegen das Alien-Raumschiff des Nutzers
// (assets/models/ships/, Farbton wie auf dem Mond: Render.cpp).
constexpr const char* ORBIT_PIRATE_MODEL = "ships/alien-spacecraft";
// Abgeschossene Schiffe im All stürzen nicht ab: Sie taumeln in ihrer
// Flugrichtung weiter (mindestens so schnell) und explodieren dann.
constexpr float ORBIT_TUMBLE_TIME = 2.5f;        // Sekunden bis zur Explosion
constexpr float ORBIT_TUMBLE_SPEED = 6.0f;       // Mindestgeschwindigkeit beim Taumeln
// Alien-Mutterschiff (ShipKind::Boss, Orbit.cpp): alle ORBIT_BOSS_INTERVAL
// Sekunden kommt eins, solange weniger als ORBIT_BOSS_MAX da sind. Schild und
// Belohnung sind zehnmal so hoch wie beim Elite-Piraten, die Waffe schießt wie
// die Spielerwaffe auf Stufe 5. Nach ORBIT_BOSS_REGEN_DELAY Sekunden ohne
// Treffer erholt sich der Schild (von 0 auf voll in ORBIT_BOSS_REGEN_TIME).
// Die Belohnung teilen sich die Spieler nach ihrem Anteil am Schaden.
// Entdeckt ist es, sobald es im Radarkreis eines Spielers war (wie die
// Minikarte, Hud.cpp); dann bleibt es für ihn bis zur Zerstörung auf der Karte.
constexpr const char* ORBIT_BOSS_MODEL = "ships/alien-mothership";
constexpr float ORBIT_BOSS_INTERVAL = 300.0f;    // fünf Minuten (auch bis zum ersten)
constexpr int ORBIT_BOSS_MAX = 4;
constexpr float ORBIT_BOSS_FACTOR = 10.0f;       // Schild: Elite-Pirat mal 10
constexpr int ORBIT_BOSS_BOUNTY = 10 * ORBIT_BOUNTY_ELITE;   // 50.000, geteilt nach Schaden
constexpr float ORBIT_BOSS_REGEN_DELAY = 120.0f;
constexpr float ORBIT_BOSS_REGEN_TIME = 30.0f;
constexpr float ORBIT_BOSS_SIGHT = 90.0f;        // Radarkreis der Minikarte

// Alien-Station, die dritte Karte der Piloten (shared/AlienStation.cpp): Wer
// auf der Weltraumkarte das Ziel erreicht, fliegt dort weiter. Die Aliens
// haben im Norden eine Raumstation, die in ALIEN_TIME_LIMIT besiegt werden
// muss (Gesamtbedingung der Karte). Ihre Schiffe erholen sich, Typ 2 tarnt
// sich. Im Süden nur ein Trägerschiff: Reparatur und Kartenwechsel, kein
// Schiffswechsel. Die Station ist vorerst das Alien-Mutterschiff in groß
// (ALIEN_STATION_MODEL, Platzhalter bis zum eigenen Modell).
constexpr const char* ALIEN_STATION_MODEL = "ships/alien-mothership";
constexpr float ALIEN_STATION_SCALE = 22.0f;     // Mutterschiff-Modell: gut 70 m lang
constexpr float ALIEN_STATION_Z = -120.0f;       // Lage der Station (Norden)
constexpr float ALIEN_STATION_HP = 30000.0f;     // Schild der Station
constexpr float ALIEN_TIME_LIMIT = 1200.0f;      // 20 Minuten; danach repariert sie sich ganz
constexpr float ALIEN_STATION_RESPAWN = 60.0f;   // Sekunden nach dem Sieg bis zur neuen Station
constexpr int ALIEN_STATION_BOUNTY = GOAL_POINTS;   // 100.000, geteilt nach Schaden
constexpr float ALIEN_GUN_RANGE = 50.0f;         // Geschütze der Station: so weit über die Hülle hinaus
constexpr float ALIEN_GUN_INTERVAL = 0.5f;       // ein Schuss je Geschütz und so viele Sekunden
constexpr int ALIEN_GUNS = 2;                    // so viele Ziele gleichzeitig
constexpr float ALIEN_GUN_DAMAGE = 12.0f;
constexpr int ALIEN_PIRATES = 10;                // so viele Alien-Schiffe gleichzeitig (Einzelspieler)
constexpr float ALIEN_CLOAKER_SHARE = 0.35f;     // Anteil der Tarnschiffe (Typ 2, ShipKind::Elite)
constexpr const char* ALIEN_CLOAKER_MODEL = "ships/alien-mothership";   // Typ 2 (alien_spacecraft_02)
constexpr float ALIEN_REGEN_DELAY = 5.0f;        // Alien-Schiffe: so lange ohne Treffer, dann erholt sich der Schild ...
constexpr float ALIEN_REGEN_TIME = 8.0f;         // ... von 0 auf voll in so vielen Sekunden
constexpr float ALIEN_DECLOAK_TIME = 1.5f;       // Tarnschiff sichtbar nach einem Schuss ...
constexpr float ALIEN_DECLOAK_HIT = 0.8f;        // ... bzw. nach einem Treffer
constexpr float ALIEN_CLOAK_FADE = 2.5f;         // Tarnung ein- und ausblenden (je Sekunde)

// Schlachtkarte, die vierte Karte der Piloten (shared/Battle.cpp): Wer die
// Alien-Station zum ersten Mal besiegt, fliegt hier weiter. Offenes
// Schlachtfeld (größer als die Weltraumkarte), die Front in der Mitte. Im
// Norden drei Alien-Großkampfschiffe mit je vier Schwachstellen, im Süden
// zwei verbündete Großkampfschiffe und das Trägerschiff (Werft und
// Raumschiffsverkäufer, dort werden auch Trümmer verkauft). Verbündete Jäger
// (ShipKind::Ally) kämpfen gegen die Aliens (Typ 1 und Tarnschiffe).
// Ziel: alle drei Alien-Großkampfschiffe zerstören, ohne Zeitlimit; danach
// beginnt nach BATTLE_RESPAWN eine neue Schlacht. Platzhaltermodelle: das
// Trägerschiff für die Verbündeten, das Alien-Mutterschiff für die Aliens.
constexpr float BATTLE_HALF = 450.0f;            // Spielfeld -450..+450 m (Weltraumkarte: ±300)
constexpr float BATTLE_CARRIER_Z = 390.0f;       // Trägerschiffe (Werft, Verkäufer) ganz im Süden
constexpr float BATTLE_ALLY_Z = 220.0f;          // verbündete Großkampfschiffe
constexpr float BATTLE_ALLY_X = 190.0f;          // ... je so weit links und rechts der Mitte
constexpr float BATTLE_ALIEN_Z = -260.0f;        // Alien-Großkampfschiffe im Norden
constexpr float BATTLE_ALIEN_X = 230.0f;         // ... links, Mitte, rechts
constexpr float BATTLE_FRONT_Z = 140.0f;         // Front: Jäger kreuzen zwischen -BATTLE_FRONT_Z und +BATTLE_FRONT_Z
constexpr const char* BATTLE_ALLY_MODEL = "carrier/carrier-b";
constexpr float BATTLE_ALLY_SCALE = 36.0f;
constexpr const char* BATTLE_ALIEN_MODEL = "ships/alien-mothership";
constexpr float BATTLE_ALIEN_SCALE = 14.0f;      // gut 45 m lang
constexpr int BATTLE_CAPITALS = 3;               // Alien-Großkampfschiffe je Schlacht
constexpr int BATTLE_WEAK_POINTS = 4;            // leuchtende Schwachstellen je Alien-Großkampfschiff
constexpr float BATTLE_WEAK_HP = 2000.0f;        // so viel Schaden hält eine Schwachstelle aus
constexpr float BATTLE_WEAK_RADIUS = 3.5f;       // Trefferkreis einer Schwachstelle (x/z)
constexpr float BATTLE_HULL_FACTOR = 0.25f;      // Rumpftreffer: so viel Schaden an der nächsten Schwachstelle
constexpr int BATTLE_WEAK_BOUNTY = 5000;         // Schwachstelle zerstört (ohne Combo)
constexpr int BATTLE_CAPITAL_BOUNTY = 50000;     // Großkampfschiff zerstört, geteilt nach Schaden
constexpr float BATTLE_RESPAWN = 60.0f;          // Sekunden nach dem Sieg bis zur neuen Schlacht
constexpr float BATTLE_GUN_RANGE = 45.0f;        // Geschütze der Großkampfschiffe: so weit über die Hülle hinaus
constexpr float BATTLE_GUN_INTERVAL = 0.6f;      // ein Schuss je Geschütz und so viele Sekunden
constexpr int BATTLE_GUNS = 2;                   // so viele Ziele gleichzeitig
constexpr float BATTLE_GUN_DAMAGE = 10.0f;
constexpr int BATTLE_ALIENS = 16;                // Alien-Jäger gleichzeitig (Einzelspieler; mit Verbündeten höchstens ca. 40 Schiffe)
constexpr int BATTLE_ALLIES = 12;                // verbündete Jäger gleichzeitig
constexpr float BATTLE_ALLY_AGGRO = 60.0f;       // Sichtweite der verbündeten Jäger
// Trümmer (Wracks im All): Ladung je Schiffsart; liegen in BATTLE_WRECK_Y
// und verschwinden nach BATTLE_WRECK_LIFE Sekunden
constexpr int BATTLE_SALVAGE_PIRATE = 300;
constexpr int BATTLE_SALVAGE_ELITE = 600;
constexpr int BATTLE_SALVAGE_ALLY = 400;
constexpr int BATTLE_SALVAGE_FREIGHTER = 800;
constexpr int BATTLE_SALVAGE_WEAK = 1000;        // Trümmer einer zerstörten Schwachstelle
constexpr float BATTLE_WRECK_Y = SHIP_ALTITUDE - 1.4f;
constexpr float BATTLE_WRECK_LIFE = 180.0f;
// Container-Mission (Raumschiffsverkäufer, Weltraumkarte und Schlachtkarte,
// braucht die Traktor-Kupplung): Alien-Frachter mit Begleitschutz
// abschießen, Container ankoppeln [F] und langsamer zum Trägerschiff schleppen.
constexpr float CONTAINER_FREIGHTER_HP = 300.0f;
constexpr float CONTAINER_FREIGHTER_SPEED = 7.0f;
constexpr int CONTAINER_ESCORTS = 3;
constexpr float CONTAINER_TOW_DIST = 6.5f;       // Container hängt so weit hinter dem Heck
constexpr float CONTAINER_TOW_SPEED = 0.6f;      // Höchsttempo beim Schleppen (Anteil)
constexpr float CONTAINER_DELIVER_RANGE = 30.0f; // so nah am Trägerschiff gilt er als abgeliefert
constexpr const char* CONTAINER_MODEL = "monorail_trainBox";
constexpr float CONTAINER_SCALE = 3.0f;

} // namespace cfg
