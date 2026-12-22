#pragma once
// ---------------------------------------------------------------------------
// World: die komplette Spiellogik von Mondschürfer.
//
// Die Klasse enthält den Zustand der Spielwelt (Schiffe, Lagerstätten,
// Wracks, Geschosse, Stationen ...) und die Regeln, nach denen er sich mit
// jedem Zeitschritt verändert (Update). Sie zeichnet NICHTS und spielt keine
// Töne ab. Dadurch kann derselbe Code an drei Stellen arbeiten:
//
//   1. Einzelspieler (src/main.cpp):
//        NewGame() erzeugt eine Welt mit genau einem Spieler (players[0],
//        Schiff ships[0]). main.cpp liest die Tastatur, ruft Update() auf,
//        zeichnet die Welt (Render.cpp) und das HUD (Hud.cpp).
//
//   2. Server (server/src/GameServer.cpp):
//        NewServerWorld() erzeugt die Welt ohne Spieler. Für jeden Spieler,
//        der sich anmeldet, legt AddPlayer() einen PlayerState und ein Schiff
//        an. isServer = true schaltet die Mehrspieler-Regeln ein (neues Schiff
//        nach Absturz, Zielrunden, feste Gegnerzahl, Lagerstätten pro Spieler
//        aufgedeckt) und erzeugt keine Partikel, sondern nur Effekt-Ereignisse.
//
//   3. Mehrspieler-Client (src/NetClient.cpp):
//        BuildMirror() baut nur die Kulisse (Mondoberfläche, Stationen). Den
//        Rest (Schiffe, Lagerstätten ...) füllt der Client mit den Daten vom
//        Server. isMirror = true. Update() wird hier NICHT aufgerufen; der
//        Client nutzt die Welt nur zum Zeichnen und für die Vorhersage des
//        eigenen Schiffs (UpdateShipPhysics).
//
// Wo steht was?
//   World.hpp      diese Datei: alle Datentypen und die Schnittstelle
//   World.cpp      Spielregeln (Update, Scanner, Abbau, Kampf, Stationen)
//   WorldGen.cpp   Aufbau: Mondoberfläche, Stationen, Lagerstätten
//   MapAnim.cpp    Kartenanimation: Rover, Monorail zwischen Stationen, Raketen (nur Kulisse)
//   Ai.cpp         KI der Piraten/Händler, der Kameraden und Bodenpiraten zu Fuß und der Autopilot (Simulation)
//   Trooper.cpp    Trupp zu Fuß (FPS-Modus): Rolle, Einsatz, Stargates, Bewegung, Hindernisse, Schüsse, Treffer, KI-Figuren erzeugen
//   Orbit.cpp      Weltraumkarte der Piloten (zweite Pilotenkarte)
//   AlienStation.cpp  Alien-Station (dritte Pilotenkarte)
//   src/Render.cpp World::Draw (nur im Client)
//
// Abhängigkeiten: nur raylib.h/raymath.h (Datentypen wie Vector3/Color und
// Vektor-Mathe, die raymath komplett im Header definiert), Config.hpp
// (Balancing), GameSettings.hpp (Server-Einstellungen), SoundEvents.hpp
// (Geräusch-Ereignisse) und Util.hpp (Fmt, Dist2D, Winkel). Die .cpp-Dateien
// brauchen zusätzlich Models.hpp (Modellnamen -> IDs). Keine
// raylib-Funktionen, kein Fenster, keine Grafik. Draw() ist zwar hier
// deklariert, aber in src/Render.cpp definiert und nur im Client vorhanden.
//
// Koordinaten: Der Boden ist die x/z-Ebene, y zeigt nach oben (wie in
// raylib üblich). Alle Schiffe fliegen in derselben Höhe
// (cfg::SHIP_ALTITUDE), Abstände werden deshalb meist mit Dist2D nur auf dem
// Boden gemessen. Winkel ("yaw") sind im Bogenmaß; yaw = 0 heißt: Die Nase
// zeigt nach -z (siehe ForwardFromYaw in Util.hpp).
//
// Verweise zwischen Objekten (Ziel eines Piraten, Schiff eines Spielers,
// Schütze eines Geschosses ...) sind immer IDs, nie Zeiger oder
// Vektor-Indizes. Die Listen (ships, deposits ...) ändern sich ständig:
// push_back kann den Speicher verschieben, erase verschiebt die Indizes. Eine
// ID bleibt dagegen gültig; gesucht wird mit FindShip/FindDeposit/FindWreck.
// ---------------------------------------------------------------------------
#include "raylib.h"
#include "raymath.h"
#include "Config.hpp"
#include "GameMap.hpp"
#include "GameSettings.hpp"
#include "SoundEvents.hpp"
#include "Util.hpp"
#include <deque>
#include <random>
#include <string>
#include <vector>

// Wer gehört zu wem? Bestimmt, wen ein Geschoss treffen darf (UpdateBullets)
// und wen die Geschütztürme angreifen (nur Piraten).
enum class Faction { Player, Pirate, Neutral };
// ShipKind wird im Netzwerk (Snapshots) und im Spielstand als Zahl
// übertragen bzw. gespeichert: Zahlenwerte nicht ändern.
// Convoy = Frachter der Mission "Konvoi verteidigen" (Faction::Player: Spieler
// treffen sie nicht, Piraten greifen sie an).
// Boss = Alien-Mutterschiff der Weltraumkarte (Faction::Pirate, Orbit.cpp).
// Ally = verbündeter Jäger der Schlachtkarte (Faction::Player, Battle.cpp),
// Freighter = Alien-Frachter der Container-Mission (Faction::Pirate, ohne Waffen).
enum class ShipKind { Player = 0, Pirate = 1, Elite = 2, Miner = 3, Convoy = 4, Boss = 5, Ally = 6, Freighter = 7 };
// Zustände der KI (Ai.cpp). Wander/Attack: Piraten (und wütende Händler).
// GoMine -> Mining -> GoSell -> Docked -> GoMine: der Kreislauf der Händler.
// Flee: Händler flieht vor einem Piraten.
enum class AiState { Wander = 0, Attack = 1, GoMine = 2, Mining = 3, GoSell = 4, Docked = 5, Flee = 6 };
// Dealer = Raumschiffsverkäufer (andere Schiffe kaufen, World::BuyShip)
enum class StationType { Trade = 0, Shipyard = 1, Dealer = 2 };

// Eingaben für ein Schiff (vom Spieler, vom Autopiloten oder über das Netzwerk).
// Die KI-Schiffe benutzen dieselbe Struktur: UpdateAi berechnet ein ShipInput
// und gibt es an UpdateShipPhysics. So fliegen alle Schiffe nach denselben
// physikalischen Regeln.
struct ShipInput {
    float thrust = 0.0f;   // -1..1 (negativ = bremsen/rückwärts)
    float turn = 0.0f;     // -1 (rechts) .. 1 (links)
    float strafe = 0.0f;   // -1 (links) .. 1 (rechts): seitlich fliegen, die Nase bleibt
    bool fire = false;     // gedrückt halten = Dauerfeuer (begrenzt durch fireInterval)
    // Einmalige Tastendrücke: nur in EINEM Schritt true (Scanner an/aus,
    // F = andocken/abbauen/abbrechen). Der Server bildet sie aus Zählern in
    // den Eingabepaketen, damit kein Druck verloren geht.
    bool scanToggle = false;
    bool interact = false;
};

// Ein Raumschiff: Spieler, Pirat, Elite-Pirat oder neutraler Händler/Schürfer.
struct Ship {
    int id = 0;                   // eindeutig (World::nextId), bleibt für die Lebensdauer gleich
    ShipKind kind = ShipKind::Player;
    Faction faction = Faction::Player;
    int model = -1;               // Modell-ID (Models.hpp)
    Vector3 pos{};
    Vector3 vel{};                // Geschwindigkeit (Einheiten/s); y ist außer beim Absturz 0
    float yaw = 0.0f;             // Flugrichtung (Bogenmaß, 0 = Nase nach -z)
    float bank = 0.0f;            // Schräglage in Kurven (nur Optik, Render.cpp kippt das Modell)
    float hp = 100.0f, maxHp = 100.0f;   // Schild: bei 0 stürzt das Schiff ab
    float maxSpeed = 16.0f;       // Startwerte = Stufe 0 aus Config.hpp; ApplyUpgrades/MakeShip setzen sie
    float turnRate = 2.8f;        // Drehgeschwindigkeit in rad/s bei voll eingeschlagenem Ruder
    float damage = 10.0f;         // Schaden pro Treffer
    float fireInterval = 0.5f;    // Sekunden zwischen zwei Schüssen
    int guns = 1;                 // gleichzeitige Schüsse (Upgrade Kanonen, ShipGuns)
    float fireCd = 0.0f;          // Restzeit bis zum nächsten möglichen Schuss
    int cargo = 0;                // Ladung (Spieler/Händler); bei Piraten: Beute, die im Wrack landet
    int cargoMax = 0;
    float hitFlash = 0.0f;        // 1 beim Treffer, klingt ab (Aufblitzen in Render.cpp/Hud.cpp)
    bool crashing = false;        // Schild auf 0: Schiff trudelt zu Boden (dann Explosion + Wrack)
    float crashT = 0.0f;          // Sekunden seit Absturzbeginn
    float crashSpin = 0.0f;       // Drehgeschwindigkeit beim Trudeln (rad/s, zufällige Richtung)
    // Wird in Update am Ende des Schritts aus ships entfernt. Ausnahme im
    // Einzelspieler/Client: ships[0] (eigenes Schiff) bleibt immer stehen.
    // FindShip findet tote Schiffe nicht mehr.
    bool dead = false;
    bool hostileToPlayer = false; // Händler/Miner nach einem Angriff
    float thrustVisual = 0.0f;    // geglätteter Schub 0..1 für die Triebwerksflamme (nur Optik)
    int playerId = -1;            // >= 0: Schiff eines menschlichen Spielers (PlayerState::id)
    bool docked = false;          // Spieler ist angedockt: nicht angreifbar, bewegt sich nicht
    bool chatting = false;        // Mehrspieler: Spieler tippt im Chat (Sprechblase, nur Optik)

    // KI (Ai.cpp)
    AiState ai = AiState::Wander;
    Vector3 waypoint{};      // aktuelles Flugziel (Wander, Flucht, Abdrehen im Kampf)
    int targetShip = -1;     // Schiffs-ID
    int targetDeposit = -1;  // Lagerstätten-ID
    int station = -1;        // Index der Station, an der ein Händler angedockt hat
    float aiTimer = 0.0f;    // Restzeit des aktuellen Zustands (z. B. Abbau, Aufenthalt in der Station)
    float thinkT = 0.0f;     // Piraten suchen nur alle 0,35 s ein neues Ziel (spart Rechenzeit)
    float breakOff = 0.0f;   // Kampf: Restzeit des Abdrehmanövers, wenn ein Pirat zu nah war
    float aggroT = 0.0f;     // nach Treffer: verfolgt Angreifer länger
    // Abbaustrahl für die ANDEREN: Händler beim Abbau (Ai.cpp) und auf dem
    // Server Spielerschiffe, damit die anderen Spieler den Strahl sehen.
    // Der eigene Strahl wird aus PlayerState::mining gezeichnet.
    bool mining = false;
    Vector3 mineTarget{};
    // Unsichtbar und nicht angreifbar: Händler in der Station, das eigene
    // Schiff im Einzelspieler nach dem Absturz, der Platzhalter im Client
    // (BuildMirror, z. B. bei Zuschauern).
    bool hidden = false;
    // Gehört zu einer Mini-Mission (Mission::id): Missionspirat oder
    // Konvoi-Frachter. -1 = normales Schiff.
    int mission = -1;
    // Alien-Mutterschiff (ShipKind::Boss, Orbit.cpp): Schaden je Spieler-ID
    // (Belohnung nach Anteil), Sekunden seit dem letzten Treffer (Erholung)
    // und die Spieler, die es entdeckt haben (Minikarte, HUD).
    std::vector<std::pair<int, float>> bossDamage;
    float calmT = 0.0f;
    std::vector<int> seenBy;
    // Alien-Station (AlienStation.cpp): Tarnschiffe (Typ 2, ShipKind::Elite)
    // sind getarnt (cloak 1 = nur eine leichte Krümmung zu sehen, 0 =
    // sichtbar); nach einem Schuss oder Treffer zeigen sie sich decloakT
    // Sekunden lang. Im Mehrspieler kommt cloak vom Server.
    float cloak = 0.0f;
    float decloakT = 0.0f;
    // Container-Mission: Spielerschiff schleppt einen Container, Anteil des
    // Höchsttempos (UpdateShipPhysics; 1 = frei)
    float towSpeed = 1.0f;
};

// Zustand einer Lagerstätte im FPS-Modus (Zahlenwerte bleiben fest, sie
// stehen im Spielstand): grün wie bisher; gelb = erst muss ein Trupp zu Fuß
// eine Probe nehmen, Schiffe bauen sie nicht ab; beprobt = danach wieder
// grün und abbaubar.
enum class Sample { Green = 0, Yellow = 1, Taken = 2 };

// Eine Kristall-Lagerstätte, die abgebaut werden kann.
struct Deposit {
    int id = 0;
    Vector3 pos{};
    float yaw = 0.0f;
    float scale = 1.0f;
    int model = -1;
    int amount = 0;                 // noch vorhanden; bei 0 wird sie entfernt
    int initial = 0;                // Anfangsmenge (Render.cpp lässt die Kristalle mit amount/initial schrumpfen)
    bool revealed = false;          // Einzelspieler/Client: für den eigenen Spieler entdeckt
    float revealT = 0.0f;           // Einblend-Animation (0..1)
    Sample sample = Sample::Green;  // gelbe sind von Anfang an entdeckt (ohne Scanner sichtbar)
    bool item = false;              // Fundstück einer Einsatzkarte (MapItems): nach dem Aufnehmen (Taken) weg statt grün
    // Server: IDs der Spieler, die sie entdeckt haben. Jeder Spieler muss
    // selbst scannen; der Server schickt jedem nur die von ihm entdeckten
    // (Zuschauer bekommen alle).
    std::vector<int> revealedFor;
};

// Wrack eines abgeschossenen Schiffs: kann wie eine Lagerstätte abgebaut
// werden (ohne vorher zu scannen). Verschwindet nach 300 s.
struct Wreck {
    int id = 0;
    Vector3 pos{};
    float yaw = 0.0f;
    float tilt = 0.0f;              // Schieflage am Boden (nur Optik)
    int model = -1;                 // dasselbe Modell wie das Schiff
    int amount = 0;
    int initial = 0;
    float age = 0.0f;               // Sekunden seit dem Aufschlag (die ersten 60 s raucht es)
    // Traktorstrahl: in diesem Schritt von einem Schiff gezogen (World::UpdatePlayer);
    // sonst sinkt ein angehobenes Wrack wieder auf den Boden (World::Update)
    bool towed = false;
    // Mehrspieler-Client: letzter Stand vom Server; pos gleitet dorthin
    // (UpdateCosmetics), damit ein gezogenes Wrack nicht ruckelt
    Vector3 netPos{};
};

struct Bullet {
    Vector3 pos{};
    Vector3 vel{};
    float life = 0.0f;     // Restlebensdauer in Sekunden (bei <= 0 entfernt)
    float damage = 0.0f;
    Faction faction = Faction::Player;
    int ownerId = -1;      // Schiffs-ID des Schützen, -1 = Geschützturm oder Figur (ground)
    int ownerPlayer = -1;  // Spieler-ID, falls ein Spieler geschossen hat (für Abschüsse)
    // Geschoss einer Figur zu Fuß (Trupp): fliegt mit Höhenrichtung, endet am
    // Boden oder an einem Hindernis (TrooperBlock), trifft Figuren der
    // anderen Fraktion und keine Schiffe.
    bool ground = false;
    int ownerTrooper = -1; // Figur des Schützen (Trooper::id), damit Getroffene zurückschießen
};

// Ein Effekt-Teilchen (Rauch, Funken, Explosion). Gibt es nur im
// Einzelspieler und im Client; der Server erzeugt stattdessen FxEvents.
struct Particle {
    Vector3 pos{};
    Vector3 vel{};
    float life = 0.0f;     // Restzeit; life/maxLife steuert Größe und Durchsichtigkeit beim Ausblenden
    float maxLife = 1.0f;
    float size = 0.3f;
    Color color = WHITE;
    float gravity = 0.0f;  // > 0: fällt nach unten und bleibt am Boden liegen (Trümmer)
    // Leuchtet: wird additiv gezeichnet (die Farbe wird zum Hintergrund
    // addiert, das Bild wird also nur heller, Render.cpp).
    bool glow = false;
};

// Aufblitzen einer Explosion (Grafikeffekt "Treffer-Aufblitzen", Render.cpp:
// Lichtkugel und Punktlicht). Wie die Partikel nur im Einzelspieler und im Client.
struct Flash {
    Vector3 pos{};
    float life = 0.0f;     // Restzeit; life/maxLife = Helligkeit beim Abklingen
    float maxLife = 0.45f;
    float size = 1.0f;     // Größe der Explosion
};

// Kulisse: Krater, Felsen, Rover ... (nur Optik, keine Kollision).
struct Deco {
    int model = -1;
    Vector3 pos{};
    float yaw = 0.0f;
    float scale = 1.0f;
    float yScale = 0.0f; // 0 = gleich scale (für flache, große Krater)
};

// ---------------------------------------------------------------------------
// Kartenanimation (MapAnim.cpp): reine Kulisse ohne Einfluss aufs Spiel. Der
// Server legt keine Rover an; Einzelspieler und Mehrspieler-Client erzeugen
// alles selbst (eigener Zufallsgenerator World::animRng).
// ---------------------------------------------------------------------------
// Ein Punkt der Reifenspur eines Rovers. Zwischen zwei Punkten zeichnet
// Render.cpp je Radseite einen schmalen Streifen.
struct TrackPoint {
    float x = 0.0f, z = 0.0f;
    float sx = 0.0f, sz = 0.0f;   // Querrichtung (Länge 1): dort liegen links und rechts die Räder
    float t = 0.0f;               // Weltzeit, zu der der Punkt entstand (die Spur verblasst danach)
};

// Ein fahrendes Mondfahrzeug (Modell "rover"). Es fährt von Ziel zu Ziel um
// Hindernisse herum (World::UpdateMapAnim).
struct Rover {
    Vector3 pos{};
    float yaw = 0.0f;              // Fahrtrichtung (Nase/Fahrerhaus nach -z wie bei den Schiffen)
    float scale = 3.0f;
    float speed = 0.0f;            // aktuelle Geschwindigkeit (m/s)
    float topSpeed = 3.0f;
    Vector3 target{};              // nächstes Ziel
    float wait = 0.0f;             // Restzeit einer Pause (steht still)
    float legT = 0.0f;             // Sekunden seit dem letzten neuen Ziel (gegen Festfahren)
    std::deque<TrackPoint> track;  // Reifenspur, älteste Punkte vorne
};

// Hindernis für Rover: Kapsel (Strecke a-b mit Radius r) auf dem Boden; bei
// runden Hindernissen ist a = b.
struct RoverBlock {
    Vector2 a{}, b{};
    float r = 1.0f;
};

// ---------------------------------------------------------------------------
// Trupp zu Fuß (FPS-Modus, Trooper.cpp). Im Einzelspieler wählt der Spieler
// nach "Neues Spiel"/"Fortsetzen" die Rolle; als SG-Team geht er vom Command
// Center (src/CommandCenter.cpp) durch ein Stargate auf die Mondkarte
// (StartSgMission) und kehrt mit den Proben zurück.
// ---------------------------------------------------------------------------
// Rolle eines Spielers: Pilot (Schiff) oder Trupp (Figur zu Fuß).
enum class PlayerRole { Pilot = 0, Trooper = 1 };

// Eingaben für eine Figur zu Fuß, wie ShipInput für ein Schiff. Die
// Blickrichtung kommt fertig mit (Maus/rechter Stick, Controls.cpp).
struct TrooperInput {
    float forward = 0.0f;  // -1..1 (zurück .. vor)
    float strafe = 0.0f;   // -1 (links) .. 1 (rechts)
    float yaw = 0.0f;      // Blickrichtung wie Ship::yaw (0 = nach -z)
    float pitch = 0.0f;    // > 0 nach oben, < 0 nach unten
    bool fire = false;     // gedrückt halten = Dauerfeuer
    bool jump = false;
    bool sprint = false;
    bool reload = false;   // einmaliger Druck
    bool sample = false;   // gedrückt halten = Probe nehmen (an einem gelben Kristall)
    bool hold = false;     // Mehrspieler: keine neue Eingabe, Figur in diesem Schritt nicht bewegen
};

// KI-Figuren (Trooper::playerId == -1, Ai.cpp): Kameraden des SG-Teams
// folgen ihrem Spieler und kämpfen mit, Bodenpiraten streifen um gelbe
// Kristalle und greifen Figuren in Sichtweite an (aus der Deckung, siehe
// Ai.cpp), Zombies schlafen, bis sich etwas regt.
enum class TrooperKind { Mate = 0, Pirate = 1 };
enum class TrooperAiState { Follow = 0, Patrol = 1, Attack = 2, Retreat = 3, Cover = 4, Advance = 5, Search = 6, Flank = 7 };

// Eine Figur zu Fuß: Spieler (playerId >= 0), Kamerad oder Bodenpirat.
struct Trooper {
    int id = 0;                   // eindeutig (World::nextTrooperId)
    int playerId = -1;            // PlayerState::id, -1 = KI
    Faction faction = Faction::Player;
    Vector3 pos{};                // Fußpunkt; y = Höhe über dem Boden
    Vector3 vel{};
    float yaw = 0.0f, pitch = 0.0f;
    bool onGround = true;
    float hp = cfg::TROOPER_HP, maxHp = cfg::TROOPER_HP;
    int mag = cfg::TROOPER_MAG;   // Schuss im Magazin
    int ammo = cfg::TROOPER_AMMO; // Ersatzmunition
    float reloadT = 0.0f;         // > 0: lädt nach (Restzeit)
    float fireCd = 0.0f;
    bool trigger = false;         // Feuertaste im letzten Schritt gedrückt (Klicken beim Nachladen)
    float hitFlash = 0.0f;        // wie Ship::hitFlash
    float age = 0.0f;             // Sekunden seit dem Aussteigen (Tastenhilfe im HUD)
    int samples = 0;              // getragene Proben
    int sampleId = -1;            // Lagerstätte, an der gerade eine Probe entsteht (-1 = keine)
    float sampleT = 0.0f;         // Sekunden der laufenden Probe (fertig bei cfg::SAMPLE_TIME)
    bool down = false;            // gefallen (Schild auf 0); Spieler: Neustart nach TROOPER_RESPAWN
    float downT = 0.0f;           // Sekunden seit dem Fallen
    float calmT = 0.0f;           // Sekunden seit dem letzten Treffer (Schild lädt nach TROOPER_REGEN_DELAY)
    Vector3 home{};               // Spieler: Ausstiegspunkt; Pirat: Mitte seiner Streife
    float walked = 0.0f;          // zurückgelegter Weg in Metern (Laufanimation, Render.cpp)
    float formYaw = 0.0f;         // Spieler: Richtung seiner Formation (folgt der Laufrichtung, nicht dem Blick)
    // Nur KI-Figuren (Ai.cpp):
    TrooperKind kind = TrooperKind::Mate;
    TrooperAiState ai = TrooperAiState::Follow;
    TrooperInput input;           // Eingabe, die die KI für diesen Schritt berechnet hat
    int skin = 0;                 // Haut (Render.cpp): 0..3 militär (SG-Team), 4 Cyborg (Bodenpirat), 7..9 Zombie
    int team = 0;                 // Spielerfigur: Team ihres Spielers (PlayerState::sgTeam, 0 = allein oder KI)
    bool zombie = false;          // Pirat als Zombie (World::zombies): schießt nicht, schlägt aus der Nähe zu
    int leaderId = -1;            // Kamerad: Figur, der er folgt
    int slot = 0;                 // Kamerad: Platz in der Formation hinter ihr
    int group = -1;               // Pirat: Gruppe (Zählung World::nextPirateGroup)
    int targetId = -1;            // Gegnerfigur, auf die sie zielt (-1 = keine)
    bool seesTarget = false;      // freie Sichtlinie zum Ziel (bei der letzten Prüfung)
    Vector3 goal{};               // Pirat auf Streife: nächster Punkt
    float thinkT = 0.0f;          // Sekunden bis zur nächsten Zielsuche
    float waitT = 0.0f;           // Pirat: Pause an einem Streifenpunkt; Retreat: Restzeit
    float strafeT = 0.0f;         // Seitwärtsschritte im Kampf: Restzeit in eine Richtung
    float strafeDir = 1.0f;
    float stuckT = 0.0f;          // will laufen, kommt aber kaum voran (Hindernis)
    float detourT = 0.0f;         // > 0: weicht seitlich aus
    // Nur Bodenpiraten und Zombies (Ai.cpp):
    Vector3 cover{};              // Deckungspunkt (Cover, Advance, Retreat)
    bool hasCover = false;
    float coverT = 0.0f;          // Restzeit der laufenden Phase (verstecken, hervorschauen, hinlaufen)
    float coverCd = 0.0f;         // > 0: noch keine neue Deckung suchen
    bool peeking = false;         // schaut gerade aus der Deckung hervor
    Vector3 lastSeen{};           // letzte bekannte Position des Gegners (gesehen, gehört, alarmiert)
    float lastSeenT = 99.0f;      // Sekunden seit dieser Meldung
    float reactT = 0.0f;          // > 0: Reaktionszeit nach einem neuen Ziel, schießt noch nicht
    float aimT = 0.0f;            // Sekunden mit Sicht auf das Ziel (Treffsicherheit)
    float aimSpread = 1.0f;       // Faktor auf GROUND_PIRATE_SPREAD (FireTrooperBullet)
    int burst = 0;                // Schuss, die von der laufenden Salve noch übrig sind
    float burstT = 0.0f;          // > 0: Pause bis zur nächsten Salve
    float underFireT = 99.0f;     // Sekunden seit dem letzten Treffer oder knappen Fehlschuss
    bool awake = true;            // Zombie: false = schläft (reagiert erst bei Nähe, Schüssen, Sprinten)
    bool raider = false;          // Pirat einer Welle (Weltraumkarte): greift ohne Ziel die Raumstation an
};

// Hindernis für Figuren: Kapsel a-b mit Radius r auf dem Boden, oben flach
// in Höhe h. Bis TROOPER_STEP über den Füßen steigt die Figur hinauf, auf
// höhere kommt sie nur mit einem Sprung.
struct TrooperBlock {
    Vector2 a{}, b{};
    float r = 1.0f;
    float h = 1.0f;
};

// Weltraumkarte (Einsatzkarte mit dem Thema Weltraum): ein Deck als Rechteck,
// gedreht wie sein Kartenteil, Oberkante top. Nur hier stehen die Figuren
// (World::DeckTop), daneben ist das All.
struct DeckRect {
    Vector2 c{};                  // Mitte
    Vector2 u{1.0f, 0.0f};        // Richtung der ersten Seite (Länge 1), die zweite steht senkrecht dazu
    float hu = 0.5f, hv = 0.5f;   // halbe Seitenlängen
    float top = 0.0f;
};

// Weltraumkarte: eine Raumstation, die das Team gegen die Wellen verteidigt
// (Kreis mit Radius r um pos; alle Stationen der Karte teilen sich einen
// Zustand, World::stationHp).
struct SpaceStation {
    Vector3 pos{};
    float r = 1.0f;
    // Weltraumkarte der Piloten: Modell und Maßstab (Render.cpp zeichnet sie,
    // solange sie steht). Auf der Einsatzkarte ist sie ein Kartenteil: -1.
    int model = -1;
    float scale = 1.0f;
};

// Weltraumkarte der Piloten (Orbit.cpp): ein Asteroid, der langsam auf die
// Raumstation zufliegt. Er fliegt in Schiffshöhe (Treffer wie bei Schiffen
// nur in x/z, Radius r) und dreht sich dabei (nur Optik).
struct Asteroid {
    int id = 0;
    int model = -1;
    Vector3 pos{};
    Vector3 vel{};
    float r = 3.0f;              // Trefferradius (x/z)
    float scale = 1.0f;          // Maßstab des Modells
    float hp = 1.0f, maxHp = 1.0f;
    float yaw = 0.0f, spin = 0.0f;   // Drehung und Drehgeschwindigkeit (rad/s)
    float hitFlash = 0.0f;       // 1 beim Treffer, klingt ab
    bool dead = false;
    int mission = -1;            // Mission::id ("Asteroiden abfangen"), -1 = gewöhnlicher Asteroid
};

// Stargates (Trooper.cpp): Zustand der Tore aus der Deko (gate_simple,
// gate_complex). Nur SG-Teams benutzen sie, Schiffe fliegen einfach hindurch.
// Ablauf: Ruhe -> Anwahl (GATE_DIAL) -> offen -> schließt (GATE_CLOSE) -> Ruhe.
// Der Ring schwebt über dem Boden; davor steht eine Treppe (GateStairTop),
// über die die Figuren das Wurmloch erreichen.
enum class GateState { Idle = 0, Dialing = 1, Open = 2, Closing = 3 };

struct Stargate {
    Vector3 pos{};               // Fußpunkt (wie die Deko)
    float yaw = 0.0f;
    float scale = 6.0f;
    GateState state = GateState::Idle;
    float t = 0.0f;              // Sekunden im aktuellen Zustand
    bool toCommand = false;      // Verbindung: true = Rückkehr ins Command Center, false = Ankunft von dort
    int playerId = -1;           // Spieler, dessen Team das Tor gerade benutzt
    int team = 0;                // ... und sein Team (PlayerState::sgTeam, 0 = nur dieser Spieler)
    float awayT = 0.0f;          // offen zur Rückkehr: Sekunden ohne Teammitglied in der Nähe
};

// Aussehen eines Stargates in einem Bild (Render.cpp, Command Center):
// Leuchten des Rings, Größe der Wurmloch-Fläche und Stärke des hellen Kegels
// beim Öffnen, jeweils 0..1. GateLookAt rechnet es aus Zustand und Zeit darin.
struct GateLook {
    float glow = 0.0f;
    float open = 0.0f;
    float kawoosh = 0.0f;
};
GateLook GateLookAt(GateState state, float t);
// Richtung (Länge 1), in die das Wurmloch zeigt: dort steht die Treppe, dort
// kommt das Team heraus. Seitlich dazu GateRight.
Vector3 GateNormal(const Stargate& g);
Vector3 GateRight(const Stargate& g);
// Höhe der obersten Treppenstufe über dem Boden (0 = keine Treppe nötig)
float GateStairTop(const Stargate& g);
// Ankunftspunkt: oberste Stufe direkt vor dem Wurmloch
Vector3 GateExit(const Stargate& g);
// Steht eine Figur an p im Wurmloch (oberste Stufe, vor der Fläche)?
bool InGatePassage(const Stargate& g, Vector3 p);

// Ein beendeter Einsatz (Scoreboard im Command Center, Spielstand).
struct SgRecord {
    int number = 0;              // laufende Nummer (1 = erster Einsatz)
    bool success = false;        // durch das Stargate zurückgekehrt (sonst gescheitert)
    int samples = 0;             // zurückgebrachte Proben
    int pirates = 0;             // ausgeschaltete Bodenpiraten
    int points = 0;
    float seconds = 0.0f;        // Dauer
};

// Summe aller Einsätze eines Spielers (Scoreboard aller Spieler im
// Mehrspieler, gespeichert im Konto auf dem Server).
struct SgTotals {
    int points = 0;
    int samples = 0;             // zurückgebrachte Proben
    int pirates = 0;             // ausgeschaltete Bodenpiraten
    int returns = 0;             // Rückkehren durch das Stargate
    int downs = 0;               // so oft die eigene Figur gefallen ist
};

// Monorail-Strecke zwischen zwei Stationen (gerade, von Ende a nach Ende b).
// Auf jeder Strecke pendelt ein Zug (RailTrainPos).
struct StationRail {
    Vector3 a{}, b{};
    int from = 0, to = 0;          // Stationen (Index in World::stations) an den Enden a und b
    int cargo = 0;                 // Mittelwagen: 0 Personen, 1 Fracht, 2 Container
    float phase = 0.0f;            // Versatz im Fahrplan (Sekunden), damit nicht alle Züge gleichzeitig fahren
};

// Raketenstartplatz neben einer Station. Abwechselnd startet und landet eine
// Rakete (RocketAt).
struct RocketPad {
    Vector3 pos{};
    Vector3 out{};                 // waagerecht, Länge 1: von der Station weg; dorthin kippt die Rakete beim Aufstieg
    bool typeB = false;            // Bauteile der Rakete B statt A
    float stand = 25.0f;           // Sekunden auf dem Startplatz (20..30)
    float away = 25.0f;            // Sekunden unterwegs (20..30)
    float phase = 0.0f;            // Versatz im Ablauf (Sekunden)
};

// Lage einer Rakete zu einem Zeitpunkt (RocketAt).
struct RocketPose {
    bool visible = false;          // false = gerade unterwegs (nicht zu sehen)
    Vector3 pos{};                 // Fußpunkt der Rakete
    float tilt = 0.0f;             // Neigung in Richtung RocketPad::out (Bogenmaß)
    float size = 1.0f;             // 0..1: wird ganz oben kleiner, als flöge sie in die Ferne
    float thrust = 0.0f;           // 0..1: Triebwerksflamme
};

// Mitte des Zugs auf einer Strecke zur Weltzeit t: Abstand von StationRail::a
// in Metern; -1 = Strecke zu kurz für einen Zug. Der Zug hält an jedem Ende
// 10 Sekunden und fährt dann zur anderen Station.
float RailTrainPos(const StationRail& r, float t);
RocketPose RocketAt(const RocketPad& p, float t);

// Ein Bauteil einer Station (ein Modell aus dem Kenney-Kit).
struct StationPart {
    int model = -1;
    Vector3 offset{};      // Lage relativ zur Stationsmitte
    float yaw = 0.0f;
    float scale = 1.0f;
    int stage = 0;         // ab dieser Ausbaustufe sichtbar (nur Handelsstationen wachsen)
};

struct Turret {
    Vector3 offset{};      // Lage relativ zur Stationsmitte
    float yaw = 0.0f;      // aktuelle Blickrichtung (dreht sich langsam zum Ziel)
    float cd = 0.0f;       // Nachladezeit
    int stage = 0;         // ab dieser Ausbaustufe aktiv
    bool isDouble = true;  // nur Optik: Doppel- oder Einzelrohr
};

struct Station {
    std::string name;
    StationType type = StationType::Trade;
    Vector3 pos{};
    std::vector<StationPart> parts;
    std::vector<Turret> turrets;
};

// Eine Meldung oben im Bild ("Lagerstätte entdeckt!" ...).
struct Notice {
    std::string text;
    float time = 0.0f;     // Restzeit der Anzeige (4 s)
    Color color = WHITE;
    int count = 1;         // gleiche Meldung mehrmals hintereinander: "(3x)" statt dreier Zeilen
};

// Sichtbarer Effekt (nur Server): wird an die Clients geschickt, die daraus
// selbst Partikel erzeugen. Im Einzelspieler entstehen die Partikel direkt.
struct FxEvent {
    enum class Type { Explosion, Sparks };
    Type type = Type::Explosion;
    Vector3 pos{};
    float size = 1.0f;      // Explosion: Größe
    Color color = WHITE;    // Funken: Farbe
    int count = 0;          // Funken: Anzahl
};

// Ein Spieler hat das Spielziel erreicht (nur Server, für die Bestenliste)
struct GoalEvent {
    int playerId = -1;
    float seconds = 0.0f;   // gebrauchte Zeit für diese Runde
    int round = 1;          // 1 = mit neuem Schiff, >1 = mit behaltenen Aufrüstungen
};

// Ein eigenes Schiff, das gerade nicht geflogen wird (geparkt beim
// Raumschiffsverkäufer gekauft, an der Handelsstation im Tab "Schiff"
// wählbar). Jedes Schiff behält seine eigenen Aufrüstungen und seinen Schild.
struct OwnedShip {
    int type = cfg::SHIP_START;               // Index in World::settings.ships
    int upgrades[cfg::UP_COUNT] = {0, 0, 0, 0};
    float hp = -1.0f;                         // Schild beim Parken, -1 = voll
};

// ---------------------------------------------------------------------------
// Mini-Missionen (World.cpp, Abschnitt "Missionen"). An der Handelsstation
// (Tab "Missionen") nimmt ein Spieler ein Angebot an; die Mission gehört dann
// ihm allein. Jeder Spieler hat höchstens eine laufende Mission.
// Die letzten drei Arten gibt es nur auf der Weltraumkarte der Piloten
// (cfg::MissionDef::orbit, angenommen beim Raumschiffsverkäufer auf dem
// Trägerschiff): Rettungskapseln wie Personen, Asteroiden abfangen und
// Versorgungsfrachter wie der Konvoi, nur vom Trägerschiff zur Raumstation.
// Zahlenwerte: Index in cfg::MISSIONS und Teil des Netzwerkprotokolls.
// ---------------------------------------------------------------------------
enum class MissionType { Persons = 0, Pirates = 1, Convoy = 2, Capsules = 3, Asteroids = 4, Supply = 5, Container = 6 };

struct Mission {
    int id = 0;                   // eindeutig (World::nextMissionId)
    MissionType type = MissionType::Persons;
    int owner = -1;               // Spieler-ID; -1 = Angebot (noch nicht angenommen)
    int progress = 0;             // eingesammelte Personen/Kapseln, abgeschossene Piraten, zerstörte Asteroiden bzw. angekommene Frachter
    int goal = cfg::MISSION_GOAL;
    int alive = 0;                // Konvoi: Frachter noch unterwegs, Asteroiden: noch im Anflug (World::UpdateMissions)
    // Konvoi: Wegpunkte von der Start- zur Zielstation, aktueller Wegpunkt,
    // Zeit seit dem Abflug und schon gestartete Piratenwellen.
    // Asteroiden: t = Zeit seit dem ersten, waves = schon losgeschickte.
    std::vector<Vector3> route;
    int leg = 0;
    float t = 0.0f;
    int waves = 0;
    bool hold = false;            // Konvoi/Asteroiden warten (Auftraggeber angedockt oder ohne Schiff)
    // Container-Mission: leg 0 = Frachter abschießen, 1 = Container ankoppeln,
    // 2 = zum Trägerschiff schleppen
};

// Eine verirrte Person (Mission "Personen einsammeln") bzw. eine treibende
// Rettungskapsel (Weltraumkarte, "Rettungskapseln bergen"). Nur der Spieler,
// dem die Mission gehört, sieht und sammelt sie.
struct Person {
    int id = 0;
    int mission = -1;             // Mission::id
    int owner = -1;               // Spieler-ID
    Vector3 pos{};
    float yaw = 0.0f;
    int model = -1;
};

// Container der Container-Mission (Battle.cpp): treibt nach dem Abschuss des
// Frachters im All; angekoppelt hängt er hinter dem Schiff des Auftraggebers.
struct CargoPod {
    int id = 0;
    int mission = -1;             // Mission::id
    int owner = -1;               // Spieler-ID des Auftraggebers
    Vector3 pos{};
    float yaw = 0.0f;
    bool towed = false;           // angekoppelt
};

// Schlachtkarte (Battle.cpp): Großkampfschiff. Die Aliens haben vier
// leuchtende Schwachstellen (off = Lage relativ zur Mitte, schon gedreht),
// der Rumpf nimmt nur BATTLE_HULL_FACTOR des Schadens (an der nächsten
// Schwachstelle). Die verbündeten sind unverwundbar und fangen
// Alien-Geschosse ab. Beide schießen mit Geschützen auf Jäger der Gegenseite.
struct WeakPoint {
    Vector3 off{};
    float hp = 0.0f, maxHp = 0.0f;
    float hitFlash = 0.0f;
};
struct Capital {
    int id = 0;
    bool alien = false;
    int model = -1;
    float scale = 1.0f;
    Vector3 pos{};                // Modellursprung (Oberkante knapp unter der Flughöhe)
    float yaw = 0.0f;
    float r = 10.0f;              // ungefährer Radius (Minikarte, Abstand der Geschütze)
    float hx = 5.0f, hz = 5.0f;   // halbe Breite und Länge des Rumpfs (Treffer im gedrehten Rechteck)
    WeakPoint weak[cfg::BATTLE_WEAK_POINTS];
    float gunT = 0.0f;
    std::vector<std::pair<int, float>> damage;   // Schaden je Spieler-ID (Belohnung nach Anteil)
    int WeakLeft() const {
        int n = 0;
        for (const WeakPoint& w : weak) n += w.hp > 0.0f ? 1 : 0;
        return n;
    }
};

// Markierung auf der Minikarte für die laufende Mission des Spielers.
// kind: 0 = Person/Rettungskapsel/Container, 1 = Ziel (Pirat, Asteroid,
// Frachter), 2 = Konvoi-Frachter bzw. Ziel zum Abliefern.
struct MissionMarker {
    int kind = 0;
    Vector3 pos{};
};

// Entdecktes Alien-Mutterschiff (Weltraumkarte) für Minikarte und HUD des
// Spielers (World::UpdateBosses, im Mehrspieler vom Server).
struct BossMark {
    Vector3 pos{};
    float hp = 0.0f, maxHp = 0.0f;
};

// Ausgang einer Einzelspieler-Partie (der Mehrspieler kennt kein Spielende).
enum class Outcome { None, Dead, Won };

// ---------------------------------------------------------------------------
// Alles, was zu EINEM menschlichen Spieler gehört (Konto, Aufrüstungen,
// Scanner, Abbau, Andocken). Im Einzelspieler gibt es genau einen davon.
// Das Schiff selbst steht in World::ships (verbunden über shipId).
// Warum getrennt? Im Mehrspieler überlebt der Spieler sein Schiff: Nach
// einem Absturz gibt es kurz kein Schiff (shipId = -1), dann ein neues.
// ---------------------------------------------------------------------------
struct PlayerState {
    int id = 0;                  // Spieler-ID (Einzelspieler: 0)
    int shipId = -1;             // Ship::id des eigenen Schiffs, -1 = gerade keins (wartet auf neues)
    std::string name;
    ShipInput input;             // Eingaben für den nächsten Update-Schritt

    long long balance = cfg::START_BALANCE;   // Kontostand (Ziel: cfg::GOAL_POINTS)
    long long delivered = 0;     // selbst abgelieferte Ressourcen (Statistik)
    int lives = cfg::START_LIVES; // verbleibende Leben inkl. des aktuellen Schiffs (Mehrspieler: settings.lives)
    int upgrades[cfg::UP_COUNT] = {0, 0, 0, 0, 0};   // Stufe je cfg::Upgrade, 0..cfg::UPGRADE_MAX (des geflogenen Schiffs)
    int shipType = cfg::SHIP_START;              // Typ des geflogenen Schiffs (Index in World::settings.ships)
    std::vector<OwnedShip> hangar;               // weitere eigene Schiffe (je Typ höchstens eins)
    // Skilltree (Werft, World::BuySkill): gehört dem Piloten, gilt für jedes Schiff
    bool skillTree = false;                      // freigeschaltet (cfg::SKILLTREE_COST)
    int skills[cfg::SK_COUNT] = {0, 0, 0, 0, 0}; // Stufe je cfg::Skill, 0..cfg::SKILL_MAX
    // Combo-Kette (Fähigkeit SK_COMBO, World::ComboKill): Abschüsse in der
    // laufenden Kette und Sekunden seit dem letzten (Kette endet nach cfg::COMBO_WINDOW)
    int comboN = 0;
    float comboT = 0.0f;

    float scanEnergy = cfg::SCANNER_MAX_ENERGY;
    bool scanOn = false;
    float scanPulse = 0.0f;      // Sekunden seit dem Einschalten; daraus folgt der Radius des Scannerrings

    bool mining = false;
    float mineT = 0.0f;          // Sekunden des laufenden Abbaus (fertig bei cfg::MINING_TIME)
    int mineKind = 0;            // 1 = Lagerstätte, 2 = Wrack
    int mineId = -1;

    int dockedAt = -1;           // Index in World::stations, -1 = nicht angedockt
    int lastSale = 0;            // Erlös beim letzten Andocken (Anzeige im Stationsfenster)

    float playTime = 0.0f;       // Einzelspieler: Spielzeit. Mehrspieler: Zeit mit dem aktuellen Schiff
    float roundTime = 0.0f;      // Mehrspieler: Zeit in der aktuellen Zielrunde
    int round = 1;               // Mehrspieler: Zielrunde mit diesem Schiff (1 = neues Schiff)
    int kills = 0;
    int deaths = 0;
    int goals = 0;               // so oft das Ziel erreicht
    // Auf der Weltraumkarte schon einmal das Ziel erreicht (der Mond davor
    // sowieso): Kartenwechsel Mond <-> All an Handelsstation bzw.
    // Trägerschiff frei (Reiter "Karte"). Bleibt auch nach einem Absturz.
    bool orbitGoal = false;
    // Alien-Station (dritte Karte) einmal besiegt: Kartenwechsel zwischen
    // allen drei Karten frei. Vorher führt das Ziel auf der Weltraumkarte
    // zur Alien-Station, und von dort geht es erst nach dem Sieg zurück.
    bool alienGoal = false;
    // Schlachtkarte (vierte Karte) einmal gewonnen: Wechsel zu ihr und von
    // ihr weg frei. Vorher führt der erste Sieg über die Alien-Station dorthin.
    bool battleGoal = false;
    // Mehrspieler: alle Leben verbraucht, Fortschritt zurückgesetzt
    // (ResetProgress). Ein Pilot im All kommt dann zurück auf den Mond.
    bool progressLost = false;
    float respawnT = 0.0f;       // Mehrspieler: Sekunden bis zum neuen Schiff
    int revealRevision = 0;      // zählt hoch, wenn dieser Spieler eine Lagerstätte entdeckt

    std::vector<Notice> notices; // Meldungen für diesen Spieler
    std::vector<Notice> outbox;  // Server: neue Meldungen, die noch verschickt werden müssen

    int mission = -1;            // Mission::id der laufenden Mini-Mission, -1 = keine
    std::vector<MissionMarker> markers;   // Ziele dieser Mission für die Minikarte (World::UpdateMissions)
    std::vector<BossMark> bosses;         // entdeckte Alien-Mutterschiffe (World::UpdateBosses)
    // Funkspruch unten rechts (Clip und Untertitel): Missionstyp * 3 +
    // Phase (0 Start, 1 Ende, 2 Fehlschlag), cfg::CUE_NEWSTART/CUE_RETURN
    // (neues Spiel, Fortsetzen), CUE_ORBIT_NEWSTART/CUE_ORBIT_RETURN (dasselbe
    // auf der Weltraumkarte), -1 = keiner. cueT = Restzeit;
    // sie läuft nur, solange der Spieler nicht angedockt ist.
    int cue = -1;
    float cueT = 0.0f;

    // Trupp zu Fuß (Trooper.cpp): Rolle, eigene Figur (Trooper::id, -1 =
    // keine) und ihre Eingaben für den nächsten Update-Schritt. Rolle
    // SG-Team ohne Figur heißt: im Command Center.
    PlayerRole role = PlayerRole::Pilot;
    int trooperId = -1;
    TrooperInput trooperInput;
    // SG-Einsatz (Trooper.cpp)
    PlayerRole lastRole = PlayerRole::Pilot;   // Einzelspieler: Rolle beim Speichern (Vorauswahl der Rollenwahl)
    int sgMates = cfg::SG_MATES_MAX;  // im Command Center gewählte NPC-Kameraden
    int sgArrive = 0;            // Kameraden, die noch durch das Tor kommen
    float sgArriveT = 0.0f;      // Sekunden bis zum nächsten
    Vector3 sgArrivePos{};       // ... dort (Ankunftstor)
    float sgArriveYaw = 0.0f;
    int sgPirates = 0;           // im Einsatz ausgeschaltete Bodenpiraten (Spieler und Kameraden)
    float sgTime = 0.0f;         // Dauer des laufenden Einsatzes
    int sgEnded = 0;             // Einsatz gerade zu Ende: 1 zurückgekehrt, 2 gescheitert (das Command Center zeigt es und setzt es zurück)
    std::vector<SgRecord> sgLog; // eigene Einsätze, älteste zuerst (Scoreboard)
    SgTotals sgTotal;            // alle Einsätze zusammen (EndSgMission, DamageTrooper)
    // Mehrspieler: Team aus mehreren Spielern (GameServer). Im Einzelspieler
    // bleibt sgTeam 0, das Team ist dann nur der Spieler mit seinen Kameraden.
    int sgTeam = 0;              // Nummer des Teams (SG1, SG2 ...), 0 = allein
    std::vector<int> sgFollowers;// Anführer: Teammitglieder (Spieler-IDs), die nach ihm durch das Tor kommen
    int sgGate = -1;             // Ankunftstor des laufenden Einsatzes (Index in stargates)
};

class World {
public:
    // --- Lebenszyklus ----------------------------------------------------
    // Alle drei Start-Funktionen ersetzen die komplette Welt (*this = World{})
    // und ziehen danach die Zufallszahlen in fester Reihenfolge aus dem Seed.
    void NewGame(unsigned int seed, bool simulation);              // Einzelspieler
    void NewServerWorld(unsigned int seed, const GameSettings& s); // Server (noch ohne Spieler)
    void BuildMirror(unsigned int seed, const GameSettings& s);    // Mehrspieler-Client: nur Kulisse
    // Eigene Karte aus dem Karteneditor: ersetzt die Zufalls-Deko im Spielfeld
    // (der Felswall am Rand bleibt), sucht die Monorail-Kreise und lässt die
    // Rover der Karte fahren. Nach NewGame/BuildMirror aufrufen; zieht keine
    // Zufallszahlen aus rng (WorldGen.cpp).
    void ApplyMap(const GameMap& m);
    // Einsatzkarte als eigene Welt (FPS-Modus, Einzelspieler; WorldGen.cpp):
    // ersetzt die komplette Welt wie NewGame. Nur ein Spieler (Rolle SG-Team,
    // sein Schiff versteckt an ships[0], damit Me()/Player() gelten), keine
    // Stationen, keine Schiffe, kein Nachschub. Deko aus den Teilen der Karte,
    // das Stargate, gelbe Kristalle und die Gegner-Startplätze aus den
    // Markierungen. Danach StartSgMission wie auf der Mondkarte.
    void NewInstance(const GameMap& m, unsigned int seed);
    // Weltraumkarte der Piloten (Orbit.cpp, Einzelspieler): ersetzt die
    // komplette Welt wie NewGame. Kein Boden, keine Kristalle; in der Mitte
    // die Raumstation, im Süden das Trägerschiff mit Werft und
    // Raumschiffsverkäufer, dazu Piraten. Ein Spieler mit neuem Schiff vor
    // dem Trägerschiff; CarryPilot übernimmt danach seinen Fortschritt.
    // delivered = insgesamt abgeliefert (vom Mond, bestimmt die Stärke der Piraten).
    void NewOrbit(unsigned int seed, long long delivered);
    // Pilot kommt vom Mond (Ziel erreicht) bzw. wechselt die Karte:
    // Aufrüstungen, Schiffe, Leben und Statistik aus from übernehmen. Der
    // Kontostand beginnt bei 0, beim Kartenwechsel (keepBalance) bleibt er.
    void CarryPilot(PlayerState& ps, const PlayerState& from, bool keepBalance = false);
    // Alien-Station, dritte Karte der Piloten (AlienStation.cpp): ersetzt die
    // komplette Welt wie NewOrbit. Im Norden die Station der Aliens, im
    // Süden ein Trägerschiff (Reparatur und Kartenwechsel), dazu
    // Alien-Schiffe, die sich erholen, ein Teil davon getarnt.
    void NewAlien(unsigned int seed, long long delivered);
    // Schlachtkarte, vierte Karte der Piloten (Battle.cpp): ersetzt die
    // komplette Welt wie NewOrbit. Großes Feld, im Norden drei
    // Alien-Großkampfschiffe, im Süden zwei verbündete und das Trägerschiff
    // (Werft, Raumschiffsverkäufer), dazu Jäger beider Seiten.
    void NewBattle(unsigned int seed, long long delivered);
    // Karten der Piloten: 0 = Mond, 1 = Weltraumkarte, 2 = Alien-Station, 3 = Schlachtkarte
    int PilotMap() const { return battle ? 3 : alien ? 2 : orbit ? 1 : 0; }
    // Kartenwechsel auf die Karte target (PilotMap) frei? Angedockt an der
    // Handelsstation (Mond) bzw. an einem Trägerschiff (All). Mond <-> All
    // ab PlayerState::orbitGoal, die Alien-Station und der Weg von ihr
    // zurück ab PlayerState::alienGoal.
    bool CanSwitchMap(const PlayerState& ps, int target) const;
    // Darf diese Karte überhaupt gewählt werden (ohne Andocken)? Für den
    // Reiter "Karte" (Hud.cpp).
    static bool MapUnlocked(const PlayerState& ps, int from, int target);
    // Tarnschiff gerade (fast) unsichtbar? Dann zeigen Minikarte, Ringe und
    // Triebwerke es nicht, und die Geschütztürme sehen es nicht.
    static bool Cloaked(const Ship& s) { return s.cloak > 0.5f; }
    // Ein Zeitschritt der Spielregeln (Einzelspieler: einmal pro Bild mit dem
    // dt des Bildes; Server: fest 1/30 s). Danach liegen in sounds, fx, goals
    // und PlayerState::outbox neue Ereignisse, die der Aufrufer abarbeitet
    // und leert.
    void Update(float dt);                                         // Eingaben aus players[i].input
    void Update(float dt, const ShipInput& input) { Me().input = input; Update(dt); }   // Einzelspieler
    void UpdateAmbient(float dt);   // während angedockt (Einzelspieler): nur Effekte
    void UpdateCosmetics(float dt); // Mehrspieler-Client: Rauch, Abbau-Partikel aus dem Zustand erzeugen
    // Kartenanimation (MapAnim.cpp): Rover fahren und hinterlassen Spuren.
    // Aufgerufen von Update (nicht auf dem Server), UpdateAmbient und UpdateCosmetics.
    void UpdateMapAnim(float dt);
    // Rover aus der Deko (Modell "rover") neu anlegen, Hindernisse sammeln.
    // Nach jedem Austausch der Deko (GenerateTerrain, ApplyMap, Mehrspieler:
    // Wechsel zurück zur Standardkarte). Auf dem Server: keine Rover.
    void SpawnRovers();

    // --- Spieler -----------------------------------------------------------
    // Einzelspieler und Client: der eigene Spieler ist players[0], sein Schiff ships[0].
    // Auf dem Server gibt es kein "Ich": dort nie Me()/Player() und die
    // Kurzformen weiter unten benutzen, sondern immer mit PlayerState arbeiten.
    PlayerState& Me() { return players[0]; }
    const PlayerState& Me() const { return players[0]; }
    Ship& Player() { return ships[0]; }
    const Ship& Player() const { return ships[0]; }

    PlayerState* FindPlayer(int playerId);
    const PlayerState* FindPlayer(int playerId) const;
    Ship* PlayerShip(const PlayerState& ps);               // nullptr: gerade kein Schiff (oder schon aufgeschlagen, dead)
    const Ship* PlayerShip(const PlayerState& ps) const;
    PlayerState* OwnerOfShip(int shipId);   // Spieler, dem ein Schiff gehört (oder nullptr)

    // Server: Spieler hinzufügen (mit Schiff an einer Handelsstation) und entfernen.
    // Achtung: AddPlayer/RemovePlayer verändern den Vektor players. Zeiger und
    // Referenzen auf PlayerStates sind danach ungültig; neu mit FindPlayer suchen.
    PlayerState& AddPlayer(int playerId, const std::string& name);
    void RemovePlayer(int playerId);
    void SpawnPlayerShip(PlayerState& ps);
    void ResetProgress(PlayerState& ps);    // nach Absturz: Fortschritt von vorne
    // Startplatz eines neuen Spielerschiffs im Einzelspieler: vor der
    // Handelsstation in der Mitte, auf der Weltraumkarte vor dem Trägerschiff
    Vector3 StartPos() const;
    float StartYaw() const;

    // Suchen über die ID (nullptr, wenn es das Objekt nicht mehr gibt)
    Ship* FindShip(int id);
    const Ship* FindShip(int id) const;
    Deposit* FindDeposit(int id);
    Wreck* FindWreck(int id);

    // --- Aktionen an den Stationen -----------------------------------------
    void Dock(PlayerState& ps, int station);   // station = Index in stations; Handelsstation: Ladung wird verkauft
    void Undock(PlayerState& ps);
    int RepairCost(const PlayerState& ps) const;
    bool Repair(PlayerState& ps);              // false = nichts zu reparieren oder kein Geld
    int UpgradeCost(const PlayerState& ps, int type) const;  // -1 wenn maximal
    bool BuyUpgrade(PlayerState& ps, int type);
    // Schiffswerte aus Schiffstyp und Aufrüstungsstufen setzen. refill = Schild ganz auffüllen (neues Schiff).
    void ApplyUpgrades(PlayerState& ps, bool refill);
    // Raumschiffsverkäufer: Preis eines Schiffstyps (mit tradeIn abzüglich
    // TradeInValue, kann dann auch negativ sein = Gutschrift), -1 = nicht
    // kaufbar (schon im Besitz, nicht im Verkauf oder ungültig). BuyShip prüft
    // wie BuyUpgrade nicht, an welcher Station der Spieler angedockt ist.
    // Die Schiffstypen stehen in settings.ships (Mehrspieler: vom Server).
    bool OwnsShipType(const PlayerState& ps, int type) const;
    int TradeInValue(const PlayerState& ps) const;
    int ShipPrice(const PlayerState& ps, int type, bool tradeIn) const;
    bool BuyShip(PlayerState& ps, int type, bool tradeIn);
    // Handelsstation, Tab "Schiff": zu einem geparkten Schiff (hangar) wechseln.
    bool SwitchShip(PlayerState& ps, int type);
    float ScannerRadius(const PlayerState& ps) const;
    // Skilltree (Werft): Preis der nächsten Stufe einer Fähigkeit (cfg::Skill),
    // -1 = Maximum oder ungültig. SkillReady: Skilltree frei und Voraussetzung
    // (cfg::SKILL_NEEDS) erfüllt. Prüfen wie BuyUpgrade nicht die Station.
    int SkillCost(const PlayerState& ps, int skill) const;
    bool SkillReady(const PlayerState& ps, int skill) const;
    bool UnlockSkillTree(PlayerState& ps);     // false = schon frei oder kein Geld
    bool BuySkill(PlayerState& ps, int skill);
    // Wirkung der Fähigkeiten: Abbauzeit (Sammelmodul), Reichweite des
    // Traktorstrahls (0 = keiner), Faktor der laufenden Combo-Kette (1 = keine)
    float MiningTime(const PlayerState& ps) const;
    float TractorRange(const PlayerState& ps) const;
    float ComboFactor(const PlayerState& ps) const;
    void ComboKill(PlayerState& ps);           // Abschuss durch diesen Spieler: Kette verlängern (DamageShip)

    // --- Mini-Missionen (Abschnitt "Missionen" in World.cpp) -----------------
    int MissionSlots() const;   // so viele Missionen gleichzeitig (Angebote + laufende)
    // Gibt es die Missionsart auf dieser Karte? Mond bzw. Weltraumkarte nach
    // cfg::MissionDef::orbit, Schlachtkarte nur Rettungskapseln und Container.
    bool MissionOnMap(int type) const;
    Mission* FindMission(int id);
    const Mission* FindMission(int id) const;
    // Handelsstation, Tab "Missionen": ein Angebot dieser Art annehmen.
    // false = schon eine Mission, kein Schiff oder kein solches Angebot.
    // Prüft wie BuyUpgrade nicht, an welcher Station der Spieler angedockt ist.
    bool AcceptMission(PlayerState& ps, int type);
    // Laufende Mission abbrechen (Absturz, Abmelden): Das Angebot kommt zurück.
    void FailMission(PlayerState& ps, bool notify);

    // --- Trupp zu Fuß und Stargates (Trooper.cpp) ---------------------------
    // Rolle wechseln (Einzelspieler: Rollenwahl, Command Center,
    // Stationsfenster). SG-Team: dockt ab und versteckt das Schiff (es wartet
    // dort, niemand greift es an). Pilot: beendet einen laufenden Einsatz ohne
    // Wertung, das Schiff erscheint wieder, wo es stand.
    void SetRole(PlayerState& ps, PlayerRole role);
    // Stargates aus den Tor-Dekos anlegen (nur, solange es noch keine gibt).
    void BuildStargates();
    // Einsatz beginnen: Das Team kommt aus dem Command Center durch ein
    // zufälliges freies Stargate, der Spieler zuerst, dann mates
    // NPC-Kameraden nacheinander und danach die Mitspieler aus
    // ps.sgFollowers (Mehrspieler). false = kein Tor auf der Karte oder nicht
    // in der Rolle SG-Team. gate >= 0: durch dieses (schon offene) Tor, ohne
    // neue Bodenpiraten (ein Mitspieler kommt nach, UpdateStargates).
    bool StartSgMission(PlayerState& ps, int mates, int gate = -1);
    // Gehören die beiden zum selben Team (derselbe Spieler oder gleiches sgTeam)?
    static bool SameTeam(const PlayerState& a, const PlayerState& b) { return a.id == b.id || (a.sgTeam != 0 && a.sgTeam == b.sgTeam); }
    // Proben, die das Team des Spielers gerade trägt (alle Spielerfiguren des Teams)
    int TeamSamples(const PlayerState& ps) const;
    // Proben für die Rückkehr (settings.sampleGoal; auf einer Einsatzkarte
    // höchstens so viele, wie sie Fundstücke bzw. Kristallplätze hat)
    int SampleGoal() const;
    // Einsatzkarte mit Fundstücken (Deposit::item): Texte "Funde" statt "Proben"
    bool HasItems() const;
    // Ziel des Einsatzes erreicht (Rückkehr möglich): genug Proben, auf der
    // Weltraumkarte alle Wellen abgewehrt
    bool SgGoalReached(const PlayerState& ps) const;
    // Weltraumkarte: Oberkante des höchsten Decks unter p, auf das eine Figur
    // dort tritt (höchstens TROOPER_STEP über den Füßen); -1e9 = keins (All)
    float DeckTop(Vector3 p) const;
    bool OverDeck(Vector3 p) const { return DeckTop(p) > -1e8f; }
    // Steckt der Punkt in einem Deck (Bodengeschoss)?
    bool InDeck(Vector3 p) const;
    // Rückzugspunkt: nah am Stargate auf dem Trägerschiff (Schild und Munition)
    bool AtRestPoint(Vector3 p) const;
    // Spieler einer Figur: ihr eigener oder der ihres Anführers (Kamerad), sonst nullptr
    PlayerState* PlayerOfTrooper(const Trooper* t);
    // Einsatz beenden: Die Figuren des Teams verschwinden, der Spieler ist
    // wieder im Command Center (sgEnded). success = durch das Stargate
    // zurückgekehrt. record = false: kein Eintrag im Scoreboard (Speichern
    // mitten im Einsatz, Rollenwechsel).
    void EndSgMission(PlayerState& ps, bool success, bool record = true);
    Trooper* FindTrooper(int id);
    const Trooper* FindTrooper(int id) const;
    // Bewegung einer Figur aus ihren Eingaben, ohne Zufall (wie UpdateShipPhysics).
    void UpdateTrooperPhysics(Trooper& t, float dt, const TrooperInput& in);
    // Steckt der Punkt in einem Hindernis (Treffer eines Bodengeschosses)?
    bool TrooperBlocked(Vector3 p) const;
    // Freie Sichtlinie von a nach b (kein TrooperBlock dazwischen)?
    bool TrooperLineClear(Vector3 a, Vector3 b) const;
    // Nächstes Stargate zum Punkt p (Index in stargates), -1 = keins
    int NearestGate(Vector3 p) const;
    // Nächste gelbe Lagerstätte bis range (waagerecht) um p: ID oder -1
    int SampleTarget(Vector3 p, float range) const;

    // Kurzformen für den Einzelspieler (wirken auf den eigenen Spieler)
    void Dock(int station) { Dock(Me(), station); }
    void Undock() { Undock(Me()); }
    int RepairCost() const { return RepairCost(Me()); }
    bool Repair() { return Repair(Me()); }
    int UpgradeCost(int type) const { return UpgradeCost(Me(), type); }
    bool BuyUpgrade(int type) { return BuyUpgrade(Me(), type); }
    bool BuyShip(int type, bool tradeIn) { return BuyShip(Me(), type, tradeIn); }
    bool SwitchShip(int type) { return SwitchShip(Me(), type); }
    bool AcceptMission(int type) { return AcceptMission(Me(), type); }

    // --- Abfragen (HUD, KI, Server) ----------------------------------------
    int StationStage() const;          // Ausbaustufe der Handelsstationen 0..7 (aus totalDelivered)
    int NextStageThreshold() const;    // Punkte für die nächste Stufe, -1 = schon die höchste
    bool NearStation(const Ship& s, int station, float range) const;
    bool NearStation(int station, float range) const { return NearStation(Player(), station, range); }
    int NearestStation(Vector3 p, StationType type) const;   // Index oder -1
    int CountStations(StationType type) const;
    // Was würde Taste F jetzt bewirken? Reihenfolge: Station (andocken) vor
    // Wrack vor entdeckter Lagerstätte (abbauen).
    // 0 nichts, 1 Lagerstätte, 2 Wrack, 3 Handelsstation, 4 Werft, 5 Raumschiffsverkäufer,
    // 6 Person (Mission) (id = Lagerstätte/Wrack/Stationsindex/Person)
    // Personen haben Vorrang vor Wracks und Lagerstätten.
    int InteractTarget(const PlayerState& ps, int* kind, int* id) const;
    int InteractTarget(int* kind, int* id) const { return InteractTarget(Me(), kind, id); }
    bool PlayerAlive(const PlayerState& ps) const;
    bool PlayerAlive() const { return !Player().crashing && !Player().dead; }
    bool RevealedFor(const Deposit& d, const PlayerState& ps) const;   // hat dieser Spieler sie entdeckt?
    bool Targetable(const Ship& s) const;   // darf von Gegnern angegriffen werden

    // Meldung für einen Spieler (auf dem Server zusätzlich in seine outbox)
    void Notify(PlayerState& ps, const std::string& text, Color c = WHITE);
    void Notify(const std::string& text, Color c = WHITE) { Notify(Me(), text, c); }
    // Geräusch-Ereignis in sounds ablegen (siehe SoundEvents.hpp). delay in
    // Sekunden; forPlayer = -1 für alle in Hörweite, sonst nur dieser Spieler.
    void SoundAt(Sfx id, Vector3 pos, float volume = 1.0f, float delay = 0.0f, int forPlayer = -1,
                 int sourceShip = -1);

    // --- Rendering (nur Client, src/Render.cpp) --------------------------------
    // Camera3D ist eine raylib-Struktur (Kameraposition, Blickziel, Oben-Richtung,
    // Blickwinkel). Aufruf zwischen BeginMode3D(cam) und EndMode3D().
    void Draw(const Camera3D& cam) const;
    // Hintergrundfarbe des Bildes: Weltraum bzw. der Himmel der Einsatzkarte
    Color ClearColor() const;

    // --- Daten -------------------------------------------------------------
    unsigned int seed = 1;
    bool simulation = false;   // Einzelspieler-Autopilot (keine Meldungen)
    bool isServer = false;     // Mehrspieler-Regeln, keine Partikel (Server)
    bool isMirror = false;     // Mehrspieler-Client: Welt wird vom Server gefüllt
    // Einsatzkarte (NewInstance): eigene Welt nur für das SG-Team
    bool instance = false;
    float fieldHalf = cfg::WORLD_HALF;     // halbe Kantenlänge des Spielfelds (Einsatzkarte: GameMap::size / 2)
    MapTheme mapTheme = MapTheme::Village;    // Thema der Einsatzkarte (Render.cpp: Gras oder Bodensteine)
    MapGround mapGround = MapGround::Grass;   // Boden und Himmel der Einsatzkarte (Render.cpp)
    MapSky mapSky = MapSky::Day;
    std::vector<Vector3> enemySpots;       // Gegner-Startplätze der Einsatzkarte (SpawnPirateGroup)
    bool zombies = false;                  // Einsatzkarte mit Thema Friedhof: Zombies statt Bodenpiraten
    // Weltraumkarte (Thema Weltraum): kein Boden, nur Decks; Raumstation(en)
    // mit gemeinsamem Zustand; Gegnerwellen (UpdateWaves)
    bool space = false;
    std::vector<DeckRect> decks;
    std::vector<SpaceStation> spaceStations;
    float stationHp = 0.0f, stationMaxHp = 0.0f;   // 0 = keine Station auf der Karte
    int wave = 0;                  // laufende Welle (0 = noch keine)
    int wavesCleared = 0;          // abgewehrte Wellen (cfg::SPACE_WAVES = alle: Rückkehr)
    int waveLeft = 0;              // Gegner der laufenden Welle, die noch stehen
    float waveT = 0.0f;            // Sekunden bis zur nächsten Welle
    float stationAlarmT = 0.0f;    // Meldung "Station wird angegriffen" höchstens alle 10 s
    // Weltraumkarte der Piloten (NewOrbit, Orbit.cpp): die Raumstation in
    // spaceStations mit stationHp; Asteroiden fliegen auf sie zu
    bool orbit = false;
    std::vector<Asteroid> asteroids;
    float asteroidT = 0.0f;        // Sekunden bis zum nächsten Asteroiden
    float bossT = 0.0f;            // Sekunden bis zum nächsten Alien-Mutterschiff
    float stationDownT = 0.0f;     // > 0: Station explodiert, so lange bis zur neuen
    int stationVariant = 0;        // Modell der Station: 0 = station-a, 1 = station-b (wechselt nach jeder Explosion), 2 = Alien-Station
    // Alien-Station, dritte Karte der Piloten (NewAlien, AlienStation.cpp):
    // die Station der Aliens in spaceStations mit stationHp (Schild),
    // Restzeit bis zur Reparatur, Schaden je Spieler-ID (Belohnung nach
    // Anteil) und Takt der Stationsgeschütze. Gilt zusätzlich zu orbit.
    bool alien = false;
    float alienT = 0.0f;
    std::vector<std::pair<int, float>> alienDamage;
    float alienGunT = 0.0f;
    bool alienWon = false;   // Server: Station gerade besiegt (AlienStationDown), weiter zur Schlachtkarte
    // Schlachtkarte, vierte Karte der Piloten (NewBattle, Battle.cpp):
    // Großkampfschiffe beider Seiten, Container der Container-Mission,
    // Restzeit bis zur neuen Schlacht (> 0: gewonnen) und Takt der
    // verbündeten Jäger. Gilt zusätzlich zu orbit; fieldHalf = BATTLE_HALF.
    bool battle = false;
    std::vector<Capital> capitals;
    float battleDownT = 0.0f;
    float allySpawnT = 0.0f;
    std::vector<CargoPod> pods;   // Container-Mission (auch Weltraumkarte)
    GameSettings settings;     // Einzelspieler: Standardwerte; Server/Client: vom Server
    // Zufallsgenerator (Mersenne-Twister). Gleicher Seed -> gleiche Zahlenfolge.
    // Darauf beruht, dass Client und Server dieselbe Mondoberfläche erzeugen,
    // ohne sie zu übertragen.
    std::mt19937 rng;
    // Eigener Zufallsgenerator für die Kartenanimation (MapAnim.cpp). So
    // bleibt die Zahlenfolge von rng unverändert, egal wie viele Rover fahren.
    std::mt19937 animRng;

    std::vector<PlayerState> players;
    std::vector<Ship> ships;
    std::vector<Deposit> deposits;
    std::vector<Wreck> wrecks;
    std::vector<Bullet> bullets;
    std::vector<Particle> particles;
    std::vector<Flash> flashes;            // Explosionsblitze (nur Optik, wie particles)
    std::vector<Deco> decos;
    std::vector<MonorailLoop> monorails;   // geschlossene Monorail-Kreise der eigenen Karte (Render.cpp: Züge)
    // Kartenanimation (MapAnim.cpp). Die Rover stehen zusätzlich als Deko in
    // decos (Startplatz); Render.cpp zeichnet sie nur aus rovers.
    std::vector<Rover> rovers;
    std::vector<RoverBlock> roverBlocks;   // Hindernisse, um die die Rover herumfahren
    std::vector<Trooper> troopers;         // Figuren zu Fuß (Trupp)
    std::vector<TrooperBlock> trooperBlocks;   // Hindernisse der Figuren (BuildTrooperBlocks)
    std::vector<Stargate> stargates;       // Tore der SG-Teams (BuildStargates, aus der Deko)
    std::vector<StationRail> rails;        // Monorail zwischen den Stationen
    std::vector<RocketPad> pads;           // Raketenstartplätze, einer je Station
    std::string mapFile;                   // Einzelspieler: Datei der eigenen Karte (leer = Zufallskarte), für den Spielstand
    std::vector<Station> stations;   // erst alle Bauplätze in fester Reihenfolge (siehe WorldGen.cpp)
    std::vector<Mission> missions;   // Angebote und laufende Mini-Missionen
    std::vector<Person> persons;     // verirrte Personen (Mission "Personen einsammeln")

    long long totalDelivered = 0;   // insgesamt abgeliefert (alle Spieler) -> Ausbaustufe der Handelsstationen
    int lastStage = 0;              // zuletzt erreichte Ausbaustufe (erkennt "Station ist gewachsen")
    float stageAnim = 0.0f;         // 1 nach dem Wachsen, fällt auf 0: neue Teile "wachsen" heraus (Render.cpp)

    float shake = 0.0f;   // Bildschirmwackeln bei Treffern am eigenen Schiff, 0..1, klingt ab
    float time = 0.0f;    // Weltzeit in Sekunden (für das leichte Auf und Ab der Schiffe und Animationen)
    int nextId = 1;       // nächste freie ID; Schiffe, Lagerstätten und Wracks teilen sich den Zähler
    // Countdowns bis zum nächsten Nachschub (Sekunden). Die Startwerte geben
    // dem Spieler am Anfang etwas Ruhe, bevor neue Gegner/Händler erscheinen.
    float pirateSpawnT = 8.0f;
    float minerSpawnT = 20.0f;
    float depositSpawnT = 0.0f;
    int depositRevision = 0;   // zählt hoch, wenn sich Lagerstätten ändern (Server: neu verschicken)
    // Eigener Zähler für Missionen und Personen: nextId bleibt so im
    // Einzelspieler unverändert (die Schiffs-IDs steuern das Auf und Ab der
    // Schiffe und damit Treffer, siehe UpdateShipPhysics).
    int nextMissionId = 1;
    int nextTrooperId = 1;        // eigener Zähler für Figuren (aus demselben Grund)
    int nextPirateGroup = 1;      // Gruppen der Bodenpiraten (Trooper::group)
    float pirateGroupT = 0.0f;    // Sekunden bis zur nächsten neuen Gruppe (fehlt eine)
    float missionSpawnT = 0.0f;   // Sekunden bis zum nächsten neuen Missionsangebot

    Outcome outcome = Outcome::None;   // nur Einzelspieler
    float outcomeT = 0.0f;             // Sekunden seit Sieg/Absturz (Endbildschirm)
    bool wantAutosave = false;         // Einzelspieler: nach dem Andocken speichern (main.cpp)

    float drawRange = 115.0f;  // Sichtweite beim Zeichnen (Zuschauer: ganze Karte)

    // Ereignisse für main.cpp / den Server. Werden dort abgearbeitet und geleert.
    std::vector<SoundEvent> sounds;
    std::vector<FxEvent> fx;          // nur Server
    std::vector<GoalEvent> goals;     // nur Server

    // Modell-IDs (beim Start aufgelöst)
    struct Models {
        int player, pirateA, pirateB, elite, miner, cargoA, cargoB;
        int terrain;
        int crystalSmall, crystalA, crystalB;
        int astronautA, astronautB;
        int capsuleA, capsuleB;   // Rettungskapseln (Weltraumkarte)
    } mdl{};

    // --- interne Helfer ------------------------------------------------------
    // Zufallszahlen im Bereich a..b. JEDER Aufruf rückt die Zahlenfolge weiter.
    // Ein zusätzlicher oder weggelassener Aufruf verändert daher alles, was
    // danach kommt (siehe Kommentar am Anfang von World.cpp).
    float Rand(float a, float b) { return std::uniform_real_distribution<float>(a, b)(rng); }
    int RandInt(int a, int b) { return std::uniform_int_distribution<int>(a, b)(rng); }

    void ResolveModels();            // WorldGen.cpp: Modellnamen -> IDs (mdl)
    void GenerateTerrain();          // WorldGen.cpp
    void BuildStations();            // WorldGen.cpp
    // MapAnim.cpp: Monorail zwischen den Stationen und Raketenstartplätze
    // (Ende von BuildStations), mehr Geröll, Tore und Rover (Ende von GenerateTerrain)
    void BuildStationExtras();
    void AddTerrainLife();
    bool NearRail(Vector3 p, float margin) const;   // näher als margin an einer Strecke oder einem Startplatz?
    void PickRoverTarget(Rover& r);
    bool RoverPathClear(Vector2 a, Vector2 b) const;
    void SpawnDeposit(bool initial); // WorldGen.cpp
    // FPS-Modus: wird die Lagerstätte mit dieser ID gelb? (WorldGen.cpp; auch
    // für ältere Spielstände ohne Probe-Zustand, Save.cpp)
    bool StartsYellow(int depositId) const;
    int DepositTarget() const;       // gewünschte Anzahl Lagerstätten
    Vector3 RandomFreePos(float minDistStations, float minDistPlayer);   // WorldGen.cpp
    Ship MakeShip(ShipKind kind, Vector3 pos);
    void SpawnPirate();
    void SpawnMiner(bool atStation);

    void UpdatePlayer(PlayerState& ps, float dt);
    // Bewegung eines Schiffs aus seinen Eingaben. Ohne Zufall und ohne andere
    // Schiffe: Der Client benutzt genau diese Funktion für die Vorhersage
    // des eigenen Schiffs und kommt so zum selben Ergebnis wie der Server.
    void UpdateShipPhysics(Ship& s, float dt, const ShipInput& in);
    void UpdateAi(Ship& s, float dt);     // Ai.cpp
    void UpdateTurrets(float dt);
    void UpdateBullets(float dt);
    void UpdateParticles(float dt);
    void FireBullet(Ship& s);
    void DamageShip(Ship& s, float dmg, int attackerId, Faction attacker, int attackerPlayerId = -1);
    void PlayerShipLost(Ship& s);    // Server: Spielerschiff ist aufgeschlagen
    void GoalReached(PlayerState& ps);
    void Explosion(Vector3 pos, float size);           // Partikel, auf dem Server ein FxEvent
    void SpawnSparks(Vector3 pos, Color c, int n);     // Partikel, auf dem Server ein FxEvent
    void StartMining(PlayerState& ps, int kind, int id);
    void FinishMining(PlayerState& ps);
    // Missionen (World.cpp)
    void UpdateMissions(float dt);
    void UpdateConvoy(Ship& s, float dt);   // Ai.cpp: Frachter folgen der Route ihrer Mission
    void SpawnConvoyWave(Mission& m);
    void CollectPerson(PlayerState& ps, int personId);
    void MissionShipDown(const Ship& s);    // Missionsschiff abgeschossen (DamageShip)
    void EndMission(Mission& m, bool success, bool notify = true);
    void Cue(PlayerState& ps, MissionType t, int phase);
    // Trupp (Trooper.cpp)
    void BuildTrooperBlocks();             // aus Deko, Stationsteilen und Treppen der Stargates (StartSgMission)
    void UpdateTroopers(float dt);         // Bewegung, Nachladen, Schießen (Update)
    void UpdateStargates(float dt);        // Ankunft, Rückkehr, Zustände der Tore (UpdateTroopers)
    void FireTrooperBullet(Trooper& t);
    void DamageTrooper(Trooper& t, const Bullet& b);   // Treffer eines Bodengeschosses (UpdateBullets)
    void SpawnMate(const Trooper& leader, int slot, Vector3 pos, float yaw);   // NPC-Kamerad kommt durchs Tor
    // Gruppe weit genug vom Team, bei einem gelben Kristall; wave = Angreifer
    // einer Welle (Weltraumkarte) an einem beliebigen Gegner-Startplatz
    bool SpawnPirateGroup(Vector3 team, bool wave = false);
    void UpdatePirateGroups(float dt);                 // fehlende Gruppen nach GROUND_PIRATE_RESPAWN ersetzen
    void UpdateWaves(float dt);                        // Weltraumkarte: Wellen und Zustand der Station (statt UpdatePirateGroups)
    void DamageSpaceStation(float damage);             // Treffer eines Bodenpiraten an der Raumstation (UpdateBullets)
    // Weltraumkarte der Piloten (Orbit.cpp)
    void PlaceOrbitStation();                          // Station in der Mitte (neu), Strukturpunkte voll
    void UpdateOrbit(float dt);                        // Asteroiden, Einschläge, neue Station (Update)
    void SpawnAsteroid(int mission = -1);   // mission >= 0: kleinerer Asteroid der Mission "Asteroiden abfangen"
    void DamageAsteroid(Asteroid& a, float dmg, int attackerPlayerId);   // Treffer eines Spielergeschosses (UpdateBullets)
    void StationExplodes();                            // Strukturpunkte 0: alle Konten auf 0
    void OrbitBounty(PlayerState& ps, const Ship& s);  // Abschuss eines Piraten: Punkte, Ziel prüfen (DamageShip)
    void OrbitPay(PlayerState& ps, int points, const std::string& text);   // Punkte aufs Konto, Ziel prüfen
    void UpdateBosses(float dt);                       // Alien-Mutterschiffe: kommen, erholen sich, werden entdeckt
    void BossBounty(const Ship& s);                    // Mutterschiff zerstört: Belohnung nach Schadensanteil (DamageShip)
    void NextRound(PlayerState& ps);                   // Einzelspieler, Ziel bei freiem Kartenwechsel: neue Runde auf dieser Karte
    void AddCarrier(StationType type, const char* name, const char* hull, float x);   // Trägerschiff im Süden (NewOrbit, NewAlien)
    // Alien-Station (AlienStation.cpp)
    void PlaceAlienStation();                          // neue Station der Aliens, Schild voll, Zeit von vorn (auch Client)
    void UpdateAlien(float dt);                        // Zeit, Geschütze, neue Station, Erholung und Tarnung der Schiffe (Update)
    void FireAlienGun(const SpaceStation& st, const Ship& target);
    void DamageAlienStation(float dmg, int attackerPlayerId);   // Treffer eines Spielergeschosses (UpdateBullets)
    void AlienStationDown();                           // Schild 0: Belohnung nach Anteil, Karte geschafft
    void UpdateAlienShips(float dt, bool regen);       // Erholung (regen) und Tarnung der Alien-Schiffe (UpdateAlien, UpdateBattle)
    // Schlachtkarte (Battle.cpp)
    float CarrierZ() const;                            // Lage der Trägerschiffe im Süden (Weltraumkarte / Schlachtkarte)
    float WreckRestY() const { return battle ? cfg::BATTLE_WRECK_Y : 0.15f; }   // Höhe eines liegenden Wracks
    void PlaceCapitals(bool allies);                   // drei Alien-Großkampfschiffe (allies: auch die beiden verbündeten)
    void UpdateBattle(float dt);                       // Geschütze, verbündete Jäger, neue Schlacht (aus UpdateOrbit)
    void SpawnAlly();                                  // verbündeter Jäger an einem verbündeten Großkampfschiff
    void UpdateAlly(Ship& s, float dt);                // KI der verbündeten Jäger (Ai.cpp)
    void FireCapitalGun(const Capital& c, const Ship& target);
    bool HitCapital(Bullet& b);                        // Geschoss trifft ein Großkampfschiff? (UpdateBullets)
    void DamageWeakPoint(Capital& c, int k, float dmg, int attackerPlayerId);
    void CapitalDown(Capital& c);                      // alle Schwachstellen zerstört: Explosion, Belohnung nach Anteil
    void BattleWon();                                  // alle Alien-Großkampfschiffe zerstört
    void AddBattleWreck(Vector3 pos, int model, int amount);
    // Container-Mission (Battle.cpp)
    void StartContainerMission(Mission& m, Vector3 shipPos);
    void ContainerDrop(const Ship& freighter);        // Frachter abgeschossen: Container treibt (MissionShipDown)
    void CouplePod(PlayerState& ps, int podId);        // Taste F, InteractTarget kind 7
    void UpdateContainerMission(Mission& m, PlayerState& ps, float dt, std::vector<std::pair<int, bool>>& ended);
    void UpdateTrooperAi(Trooper& t, float dt);        // Eingabe einer KI-Figur (Ai.cpp)
    // Bodengegner (Ai.cpp): beschossen oder getroffen, Schuss gehört, Gruppe alarmieren
    void NoticeShooter(Trooper& t, int shooterId);
    void HearShot(const Trooper& shooter);
    void AlertGroup(const Trooper& t, Vector3 where, int targetId);
    // Deckung hinter einem Hindernis vor threat (Trooper.cpp; mode 0 nächste, 1 näher heran, 2 weit weg)
    bool FindCover(const Trooper& t, Vector3 threat, int mode, Vector3& out) const;
};

// Augenpunkt und Blickrichtung (Länge 1) einer Figur (Trooper.cpp)
Vector3 TrooperEye(const Trooper& t);
Vector3 TrooperAim(const Trooper& t);
// Platz eines Kameraden (slot 0..2) in der Formation hinter leader
Vector3 MateSlot(const Trooper& leader, int slot);
// Trifft die Strecke a-b (ein Schritt eines Geschosses) die Figur?
bool SegmentHitsTrooper(Vector3 a, Vector3 b, const Trooper& t);
// Fliegt sie waagerecht näher als dist an ihr vorbei (knapper Fehlschuss)?
bool SegmentNearTrooper(Vector3 a, Vector3 b, const Trooper& t, float dist);

// Autopilot für den Simulationsmodus (Ai.cpp), steuert den eigenen Spieler (players[0]).
// Wird auch für die Hintergrundwelt im Hauptmenü benutzt (main.cpp).
ShipInput AutopilotInput(World& w, float dt);
void AutopilotDockActions(World& w);   // angedockt: reparieren/aufrüsten
void ResetAutopilot();                 // interner Zustand des Autopiloten zurücksetzen (neue Partie)
