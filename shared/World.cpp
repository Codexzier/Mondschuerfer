// ---------------------------------------------------------------------------
// World.cpp: die Spielregeln von Mondschürfer (Bewegung, Scanner, Abbau,
// Kampf, Stationen, Mehrspieler-Regeln).
//
// Wer benutzt die Datei? Alle drei Programmteile über die Klasse World
// (Überblick und Datentypen in World.hpp):
//   - Einzelspieler (src/main.cpp): NewGame, Update, Dock/Repair/BuyUpgrade.
//   - Server (server/src/GameServer.cpp): NewServerWorld, AddPlayer/
//     RemovePlayer, 30-mal pro Sekunde Update(net::TICK_DT).
//   - Mehrspieler-Client (src/NetClient.cpp): BuildMirror, UpdateCosmetics,
//     UpdateShipPhysics (Vorhersage), Explosion/SpawnSparks/Notify.
// Der Aufbau der Welt steht in WorldGen.cpp, die KI in Ai.cpp, das Zeichnen
// in src/Render.cpp.
//
// Abhängigkeiten: World.hpp (mit Config.hpp, Util.hpp, SoundEvents.hpp,
// GameSettings.hpp) und die Vektor-Mathe aus raymath.h (Vector3Add, Lerp ...).
// raymath ist komplett im Header definiert, braucht also keine
// raylib-Bibliothek: Deshalb läuft diese Datei auch im Server ohne Grafik.
// (Models.hpp ist eingebunden, wird hier derzeit aber nicht gebraucht; die
// Modell-IDs löst WorldGen.cpp auf.)
//
// Ablauf eines Zeitschritts (Update):
//   Spieler (Eingaben, Scanner, Abbau) -> Figuren zu Fuß -> KI der anderen Schiffe -> abstürzende
//   Schiffe -> Schiffe auseinanderschieben -> Geschütztürme -> Geschosse ->
//   Partikel -> Wracks -> Aufräumen -> neue Lagerstätten/Gegner -> Meldungen.
// Ergebnis neben dem neuen Zustand: Ereignisse in sounds, fx, goals und
// PlayerState::outbox, die der Aufrufer verteilt und danach leert.
//
// Einzelspieler und Server unterscheiden sich nur an wenigen, mit
// "isServer" markierten Stellen: Partikel nur ohne Server (der Server meldet
// FxEvents), Spielende (outcome) nur im Einzelspieler, Neustart mit neuem
// Schiff und Zielrunden nur auf dem Server, Lagerstätten je Spieler
// entdeckt, Gegnerzahl aus den Server-Einstellungen, angedockte Schiffe
// geschützt.
//
// Wichtig für den Einzelspieler: Die Zufallszahlen (Rand/RandInt) werden in
// einer festen Reihenfolge gezogen. Gleicher Seed + gleiche Eingaben + gleiche
// Zeitschritte (dt) ergeben deshalb genau dasselbe Spiel (die Testläufe mit
// --screenshot rechnen deshalb mit festem dt). Beim Umbau für den Mehrspieler
// wurde darauf geachtet, diese Reihenfolge im Einzelspieler nicht zu
// verändern. An manchen Stellen wird deshalb eine Zufallszahl gezogen, die
// eigentlich nicht gebraucht wird, oder bewusst KEINE gezogen (siehe
// MakeShip, SpawnMiner). Einschränkung: Der Wechsel zwischen linker und
// rechter Kanone in FireBullet hängt an einem static-Zähler, der über
// mehrere Partien hinweg weiterläuft.
// ---------------------------------------------------------------------------
#include "World.hpp"
#include "Models.hpp"
#include <algorithm>
#include <cmath>

namespace {
// Gefahrenstufe der Piraten 0..5: je 18.000 insgesamt abgelieferte Punkte eine
// Stufe mehr (höchste Stufe ab 90.000). Höhere Stufe = mehr Schild, schneller,
// schießt öfter, mehr Beute im Wrack (MakeShip). So wächst die Gefahr mit dem
// Fortschritt. Im Mehrspieler zählt totalDelivered aller Spieler zusammen.
int PirateTier(long long delivered) { return static_cast<int>(std::min<long long>(5, delivered / 18000)); }
} // namespace

// ===========================================================================
// Neues Spiel
// ===========================================================================
// Einzelspieler: neue Partie. *this = World{} setzt ALLES auf Anfang
// (Listen, Zähler, Ereignisse), danach wird mit dem Seed neu aufgebaut.
// Die Reihenfolge ist wichtig: Die Stationen müssen vor der Mondoberfläche
// stehen (Felsen und Krater halten Abstand zu ihnen), und jeder Schritt
// verbraucht Zufallszahlen (siehe Dateikopf).
void World::NewGame(unsigned int newSeed, bool sim) {
    *this = World{};
    seed = newSeed;
    simulation = sim;
    rng.seed(seed);

    ResolveModels();
    BuildStations();
    GenerateTerrain();

    // Einzelspieler: genau ein Spieler mit ID 0, sein Schiff steht immer an ships[0]
    // (Me()/Player() verlassen sich darauf). Start 24 Einheiten vor der
    // Handelsstation in der Kartenmitte: außerhalb der Andockweite, aber im
    // Schutz ihrer Geschütztürme.
    players.push_back(PlayerState{});
    PlayerState& ps = players[0];
    Ship p = MakeShip(ShipKind::Player, {0.0f, cfg::SHIP_ALTITUDE, 24.0f});
    p.yaw = PI; // Blick nach Süden, weg von der Station
    p.playerId = ps.id;
    ships.push_back(p);
    ps.shipId = p.id;
    ApplyUpgrades(ps, true);

    // Erste Belegung der Karte. Der erste Händler startet an der Station,
    // die übrigen irgendwo draußen.
    for (int i = 0; i < cfg::DEPOSIT_COUNT; ++i) SpawnDeposit(true);
    for (int i = 0; i < cfg::PIRATES_BASE; ++i) SpawnPirate();
    for (int i = 0; i < cfg::MINERS_COUNT; ++i) SpawnMiner(i == 0);

    lastStage = StationStage();
    // Im Simulationsmodus (Autopilot, Menü-Hintergrund) liest niemand die
    // Meldungen; deshalb werden sie dort weggelassen.
    if (!simulation) {
        Notify("Willkommen, Pilot! Finde Kristalle mit dem Scanner [E].", Color{255, 200, 120, 255});
        Notify("Ziel: 100.000 Ressourcenpunkte auf dem Konto.", Color{200, 220, 255, 255});
    }
}

// Server: Welt ohne Spieler. Die Spieler kommen später über AddPlayer dazu.
// totalDelivered (auf dem Server gespeichert) und lastStage setzt
// GameServer::InitWorld direkt danach selbst.
void World::NewServerWorld(unsigned int newSeed, const GameSettings& s) {
    *this = World{};
    seed = newSeed;
    isServer = true;
    settings = s;
    Sanitize(settings);   // Werte in erlaubte Grenzen bringen (GameSettings.hpp)
    rng.seed(seed);

    ResolveModels();
    BuildStations();
    // Die Deko (decos) braucht der Server nicht, er zeichnet nichts. Der
    // Aufruf hält aber den Aufbau gleich wie im Client (BuildMirror) und im
    // Einzelspieler und kostet nur einmal beim Start etwas Zeit.
    GenerateTerrain();

    // Noch ohne Spieler: DepositTarget() ist hier cfg::DEPOSIT_COUNT. Weitere
    // Lagerstätten wachsen in Update nach, wenn Spieler dazukommen.
    for (int i = 0; i < DepositTarget(); ++i) SpawnDeposit(true);
    for (int i = 0; i < settings.enemyShips; ++i) SpawnPirate();
    for (int i = 0; i < cfg::MINERS_COUNT; ++i) SpawnMiner(i == 0);
    lastStage = StationStage();
}

// Mehrspieler-Client: nur die Kulisse. Seed und Einstellungen kommen vom
// Server (Welcome-Nachricht). Weil der Zufallsgenerator mit demselben Seed
// dieselbe Zahlenfolge liefert, entstehen hier dieselben Krater und Felsen
// wie beim Server, ohne dass sie übertragen werden müssen. Die Stationen
// hängen nur von den Einstellungen ab (BuildStations zieht keine
// Zufallszahlen), ihre Reihenfolge ist daher auf beiden Seiten gleich. Das
// ist wichtig, weil Server und Client Stationen über ihren Index ansprechen
// (PlayerState::dockedAt).
void World::BuildMirror(unsigned int newSeed, const GameSettings& s) {
    *this = World{};
    seed = newSeed;
    isMirror = true;
    settings = s;
    Sanitize(settings);
    rng.seed(seed);

    // Gleiche Reihenfolge wie beim Server: dadurch entsteht dieselbe Mondoberfläche
    ResolveModels();
    BuildStations();
    GenerateTerrain();

    // Platzhalter für den eigenen Spieler und sein Schiff (Index 0). Der Client
    // überschreibt beides mit den Daten vom Server. Zuschauer haben kein Schiff:
    // das Platzhalterschiff bleibt dann unsichtbar.
    players.push_back(PlayerState{});
    Ship dummy;
    dummy.id = -1;
    dummy.model = mdl.player;
    dummy.hidden = true;
    dummy.dead = true;
    ships.push_back(dummy);
}

// Neues Schiff mit den Grundwerten seiner Art. Wird noch NICHT in ships
// eingetragen (das macht der Aufrufer). Spielerschiffe bekommen ihre
// eigentlichen Werte danach aus den Aufrüstungen (ApplyUpgrades).
// Balancing der Gegner: Piraten werden mit der Gefahrenstufe (tier 0..5)
// stärker. Ein normaler Pirat hat anfangs 40 Schild (4 Treffer mit der
// Startwaffe), auf Stufe 5 dann 100. Elite-Piraten sind schneller als das
// Startschiff (18,5 gegen 16) und halten 10 Treffer aus. Händler sind
// langsam und schießen nur zurück, wenn man sie angreift.
Ship World::MakeShip(ShipKind kind, Vector3 pos) {
    Ship s;
    s.id = nextId++;
    s.kind = kind;
    s.pos = pos;
    s.pos.y = cfg::SHIP_ALTITUDE;
    // Auch beim Spielerschiff wird ein Zufallswinkel gezogen, obwohl der
    // Aufrufer ihn gleich überschreibt: So bleibt die Folge der
    // Zufallszahlen für alle Schiffsarten gleich (siehe Dateikopf).
    s.yaw = Rand(0, 2 * PI);
    const int tier = PirateTier(totalDelivered);
    switch (kind) {
        case ShipKind::Player:
            s.faction = Faction::Player;
            s.model = mdl.player;
            s.turnRate = cfg::PLAYER_TURN_RATE;
            break;
        case ShipKind::Pirate:
            s.faction = Faction::Pirate;
            s.model = Rand(0, 1) < 0.5f ? mdl.pirateA : mdl.pirateB;
            s.maxHp = s.hp = 40.0f + tier * 12.0f;
            s.maxSpeed = 14.5f + tier * 0.8f;
            s.turnRate = 2.3f;
            s.damage = cfg::PIRATE_DAMAGE;
            s.fireInterval = 0.95f - tier * 0.05f;
            // Beute im Wrack: 150..400 Punkte, je Stufe 80 mehr
            s.cargo = RandInt(15, 40) * 10 + tier * 80;
            s.cargoMax = s.cargo;
            break;
        case ShipKind::Elite:
            s.faction = Faction::Pirate;
            s.model = mdl.elite;
            s.maxHp = s.hp = 100.0f + tier * 18.0f;
            s.maxSpeed = 18.5f + tier * 0.6f;
            s.turnRate = 2.6f;
            s.damage = cfg::ELITE_DAMAGE;
            s.fireInterval = 0.6f;
            // Elite: 500..950 Punkte Beute, je Stufe 120 mehr
            s.cargo = RandInt(50, 95) * 10 + tier * 120;
            s.cargoMax = s.cargo;
            break;
        case ShipKind::Miner: {
            s.faction = Faction::Neutral;
            // Drei Modelle für Abwechslung (Schürfer oder einer von zwei Frachtern)
            int v = RandInt(0, 2);
            s.model = v == 0 ? mdl.miner : (v == 1 ? mdl.cargoA : mdl.cargoB);
            s.maxHp = s.hp = 70.0f;
            s.maxSpeed = 11.5f;
            s.turnRate = 2.0f;
            s.damage = 10.0f;
            s.fireInterval = 1.0f;
            s.cargoMax = RandInt(40, 90) * 10;   // so viel lädt der Händler, bevor er verkaufen fliegt
            s.ai = AiState::GoMine;
            break;
        }
        case ShipKind::Convoy:
            // Frachter der Mission "Konvoi verteidigen": langsam, ohne Waffen.
            // Faction::Player: Spielergeschosse treffen sie nicht, die
            // Geschütztürme schießen nicht auf sie, Piraten greifen sie an.
            s.faction = Faction::Player;
            s.model = RandInt(0, 1) == 0 ? mdl.cargoA : mdl.cargoB;
            s.maxHp = s.hp = cfg::CONVOY_HP;
            s.maxSpeed = cfg::CONVOY_SPEED;
            s.turnRate = 1.8f;
            s.cargo = s.cargoMax = 400;   // die Ware: landet bei einem Abschuss im Wrack
            break;
        case ShipKind::Boss:
            // Alien-Mutterschiff (nur Weltraumkarte, Orbit.cpp): Schild zehnmal
            // so hoch wie beim Elite-Piraten, gleich schnell, die Waffe wie die
            // Spielerwaffe auf Stufe 5. Punkte gibt es statt Beute (BossBounty).
            s.faction = Faction::Pirate;
            s.model = ModelId(cfg::ORBIT_BOSS_MODEL);
            s.maxHp = s.hp = (100.0f + tier * 18.0f) * cfg::ORBIT_BOSS_FACTOR;
            s.maxSpeed = 18.5f + tier * 0.6f;
            s.turnRate = 2.6f;
            s.damage = cfg::WEAPON_DAMAGE[cfg::UPGRADE_LEVELS];
            s.fireInterval = cfg::WEAPON_RATE[cfg::UPGRADE_LEVELS];
            break;
        case ShipKind::Ally:
            // Verbündeter Jäger der Schlachtkarte (Battle.cpp): so stark wie
            // ein Alien-Jäger, Faction::Player (Spieler treffen ihn nicht)
            s.faction = Faction::Player;
            s.model = ModelId("craft_racer");
            s.maxHp = s.hp = 50.0f + tier * 12.0f;
            s.maxSpeed = 15.0f + tier * 0.8f;
            s.turnRate = 2.4f;
            s.damage = cfg::PIRATE_DAMAGE;
            s.fireInterval = 0.85f;
            break;
        case ShipKind::Freighter:
            // Alien-Frachter der Container-Mission: langsam, ohne Waffen
            s.faction = Faction::Pirate;
            s.model = mdl.cargoB;
            s.maxHp = s.hp = cfg::CONTAINER_FREIGHTER_HP;
            s.maxSpeed = cfg::CONTAINER_FREIGHTER_SPEED;
            s.turnRate = 1.6f;
            break;
    }
    return s;
}

// Neuer Pirat irgendwo draußen: mindestens 25 Einheiten außerhalb der
// Schutzzonen der Stationen und (sobald es Schiffe gibt) 70 Einheiten weg von
// jedem Spielerschiff, damit niemand direkt neben sich einen Gegner
// "auftauchen" sieht. (RandomFreePos versucht das 200-mal; auf einer sehr
// vollen Karte nimmt es danach die letzte Position.)
// Die Chance auf einen Elite-Piraten wächst mit totalDelivered: 0 % am
// Anfang, höchstens 45 % (ab 31.500 Punkten).
// Alien-Station (AlienStation.cpp): Die Aliens starten an der Hülle ihrer
// Station (ohne Station irgendwo draußen), ein Anteil
// cfg::ALIEN_CLOAKER_SHARE sind Tarnschiffe (Typ 2, ShipKind::Elite).
// Schlachtkarte (Battle.cpp): ebenso, an einem der Alien-Großkampfschiffe.
void World::SpawnPirate() {
    Vector3 p{};
    std::vector<const Capital*> home;
    for (const Capital& c : capitals)
        if (c.alien) home.push_back(&c);
    if (alien && !spaceStations.empty()) {
        const SpaceStation& st = spaceStations[0];
        const float ang = Rand(0.0f, 2.0f * PI);
        p = {st.pos.x + sinf(ang) * (st.r + 6.0f), 0.0f, st.pos.z + cosf(ang) * (st.r + 6.0f)};
    } else if (battle && !home.empty()) {
        const Capital& c = *home[static_cast<size_t>(RandInt(0, static_cast<int>(home.size()) - 1))];
        const float ang = Rand(0.0f, 2.0f * PI);
        p = {c.pos.x + sinf(ang) * (c.r + 8.0f), 0.0f, c.pos.z + cosf(ang) * (c.r + 8.0f)};
    } else {
        p = RandomFreePos(cfg::STATION_SAFE_RADIUS + 25.0f, ships.empty() ? 0.0f : 70.0f);
    }
    float eliteChance = alien || battle ? cfg::ALIEN_CLOAKER_SHARE : std::clamp(static_cast<float>(totalDelivered) / 70000.0f, 0.0f, 0.45f);
    ShipKind k = Rand(0, 1) < eliteChance ? ShipKind::Elite : ShipKind::Pirate;
    Ship s = MakeShip(k, p);
    s.ai = AiState::Wander;
    s.waypoint = s.pos;
    ships.push_back(s);
}

// Neuer neutraler Händler: entweder direkt vor einer Handelsstation (als
// käme er gerade heraus) oder irgendwo draußen. Er beginnt mit der Suche
// nach einer Lagerstätte (AiState::GoMine, Ai.cpp).
void World::SpawnMiner(bool atStation) {
    Vector3 p{};
    if (atStation) {
        // Bei mehreren Handelsstationen eine zufällige wählen (bei einer: ohne Zufallszahl,
        // damit der Einzelspieler dieselbe Zufallsfolge behält)
        int trades = CountStations(StationType::Trade);
        int pick = trades > 1 ? RandInt(0, trades - 1) : 0;
        int idx = 0;
        for (int i = 0; i < static_cast<int>(stations.size()); ++i) {
            if (stations[i].type != StationType::Trade) continue;
            if (pick-- == 0) { idx = i; break; }
        }
        const Vector3 sp = stations[idx].pos;
        p = Vector3{sp.x + Rand(-12, 12), 0, sp.z + 16.0f};
    } else {
        p = RandomFreePos(30.0f, 30.0f);
    }
    Ship s = MakeShip(ShipKind::Miner, p);
    ships.push_back(s);
}

int World::DepositTarget() const {
    if (!isServer) return cfg::DEPOSIT_COUNT;
    // Mehr Spieler brauchen mehr Lagerstätten: 48 + 8 je weiterem Spieler,
    // höchstens 240 (Config.hpp, MP_DEPOSITS_*).
    int extra = std::max(0, static_cast<int>(players.size()) - 1) * cfg::MP_DEPOSITS_PER_PLAYER;
    return std::min(cfg::MP_DEPOSITS_MAX, cfg::DEPOSIT_COUNT + extra);
}

// ===========================================================================
// Spieler (Mehrspieler-Server)
//
// Die Such-Funktionen gehen die Listen einfach der Reihe nach durch. Bei
// höchstens 64 Spielern und rund hundert Schiffen ist das schnell genug
// und viel einfacher als eine zusätzliche Tabelle (ID -> Eintrag), die man
// bei jedem Einfügen/Löschen pflegen müsste.
// ===========================================================================
PlayerState* World::FindPlayer(int playerId) {
    for (auto& ps : players) if (ps.id == playerId) return &ps;
    return nullptr;
}

const PlayerState* World::FindPlayer(int playerId) const {
    for (const auto& ps : players) if (ps.id == playerId) return &ps;
    return nullptr;
}

Ship* World::PlayerShip(const PlayerState& ps) { return ps.shipId >= 0 ? FindShip(ps.shipId) : nullptr; }
const Ship* World::PlayerShip(const PlayerState& ps) const { return ps.shipId >= 0 ? FindShip(ps.shipId) : nullptr; }

PlayerState* World::OwnerOfShip(int shipId) {
    Ship* s = FindShip(shipId);
    if (!s || s->playerId < 0) return nullptr;
    return FindPlayer(s->playerId);
}

// Server: neuer Spieler mit frischem Schiff. Die ID vergibt der GameServer
// (1..30000, passt in die int16-Felder der Snapshots). Gespeicherten
// Fortschritt (Kontostand, Aufrüstungen ...) setzt GameServer::RestoreProgress
// anschließend in den zurückgegebenen PlayerState.
PlayerState& World::AddPlayer(int playerId, const std::string& name) {
    PlayerState ps;
    ps.id = playerId;
    ps.name = name;
    ps.lives = settings.lives;
    players.push_back(ps);
    // Referenz erst NACH push_back holen: push_back kann den Vektor in neuen
    // Speicher umziehen lassen, alte Referenzen wären dann ungültig.
    PlayerState& added = players.back();
    SpawnPlayerShip(added);
    return added;
}

// Server: Spieler abgemeldet. Sein Schiff verschwindet ohne Wrack und ohne
// Explosion (ein Abmelden mitten im Absturz wertet GameServer::LogoutPlayer
// vorher selbst als Absturz). Danach wird der Spieler aus allen
// "entdeckt"-Listen gestrichen, denn Spieler-IDs werden später neu vergeben.
void World::RemovePlayer(int playerId) {
    PlayerState* ps = FindPlayer(playerId);
    if (!ps) return;
    FailMission(*ps, false);   // laufende Mission: das Angebot kommt zurück
    EndSgMission(*ps, false, false);   // laufender Einsatz: Figur weg, das Tor geht an das Team
    const int shipId = ps->shipId;
    // Schiff sofort entfernen; Geschosse und KI-Ziele verweisen nur über die ID darauf.
    // remove_if + erase ist das übliche C++-Muster zum Löschen aus einem
    // Vektor: remove_if schiebt die zu behaltenden Einträge nach vorn,
    // erase schneidet den Rest ab.
    ships.erase(std::remove_if(ships.begin(), ships.end(), [&](const Ship& s) { return s.id == shipId && shipId >= 0; }),
                ships.end());
    for (auto& d : deposits) {
        auto& v = d.revealedFor;
        v.erase(std::remove(v.begin(), v.end(), playerId), v.end());
    }
    players.erase(std::remove_if(players.begin(), players.end(), [&](const PlayerState& p) { return p.id == playerId; }),
                  players.end());
}

// Server: neues Schiff für einen Spieler (beim Anmelden und nach einem
// Absturz). Es steht auf einem Kreis mit Radius cfg::MP_SPAWN_DISTANCE um
// eine zufällige Handelsstation, also im Schutz der Geschütztürme.
// ApplyUpgrades(ps, true) überträgt die Aufrüstungsstufen auf das Schiff und
// füllt den Schild.
void World::SpawnPlayerShip(PlayerState& ps) {
    // An einer zufälligen Handelsstation, mit Blick von der Station weg
    std::vector<int> trades;
    for (int i = 0; i < static_cast<int>(stations.size()); ++i)
        if (stations[i].type == StationType::Trade) trades.push_back(i);
    const Vector3 c = trades.empty() ? Vector3{0, 0, 0} : stations[trades[RandInt(0, static_cast<int>(trades.size()) - 1)]].pos;
    const float a = Rand(0, 2 * PI);
    Vector3 pos{c.x + cosf(a) * cfg::MP_SPAWN_DISTANCE, cfg::SHIP_ALTITUDE, c.z + sinf(a) * cfg::MP_SPAWN_DISTANCE};
    // Weltraumkarte der Piloten: vor dem Trägerschiff (nebeneinander), Blick zur Raumstation
    if (orbit) pos = Vector3Add(StartPos(), Vector3{Rand(-15.0f, 15.0f), 0.0f, Rand(-4.0f, 4.0f)});
    Ship s = MakeShip(ShipKind::Player, pos);
    s.yaw = orbit ? StartYaw() : YawTowards(c, pos);
    s.playerId = ps.id;
    s.hidden = ps.role == PlayerRole::Trooper;   // SG-Team: das Schiff wartet versteckt (SetRole)
    ships.push_back(s);
    ps.shipId = s.id;
    ps.respawnT = 0.0f;
    ApplyUpgrades(ps, true);
}

// Mehrspieler-Regel: Wer abstürzt, verliert Kontostand, Aufrüstungen und
// Runde; auch die Schiffszeit beginnt von vorn. Die Statistik (delivered,
// kills, deaths, goals) bleibt.
// Aufgerufen von PlayerShipLost und GameServer (Abmelden im Absturz).
void World::ResetProgress(PlayerState& ps) {
    ps.balance = cfg::START_BALANCE;
    for (int& u : ps.upgrades) u = 0;
    ps.skillTree = false;            // wie im Einzelspieler nach dem Spielende: Skilltree von vorn
    for (int& k : ps.skills) k = 0;
    ps.comboN = 0;
    ps.shipType = cfg::SHIP_START;   // auch gekaufte Schiffe sind weg
    ps.hangar.clear();
    ps.scanEnergy = cfg::SCANNER_MAX_ENERGY;
    ps.scanOn = false;
    ps.scanPulse = 0.0f;
    ps.mining = false;
    ps.mineT = 0.0f;
    ps.dockedAt = -1;
    ps.lastSale = 0;
    ps.playTime = 0.0f;
    ps.roundTime = 0.0f;
    ps.round = 1;
    ps.lives = settings.lives;
    ps.progressLost = true;
}

bool World::PlayerAlive(const PlayerState& ps) const {
    const Ship* s = PlayerShip(ps);
    return s && !s->crashing && !s->dead;
}

// Einzelspieler und Client kennen nur den eigenen Spieler: dort reicht das
// Feld revealed (der Client bekommt ohnehin nur die Lagerstätten, die er
// entdeckt hat). Der Server führt pro Lagerstätte eine Liste der Spieler.
bool World::RevealedFor(const Deposit& d, const PlayerState& ps) const {
    if (!isServer) return d.revealed;
    return std::find(d.revealedFor.begin(), d.revealedFor.end(), ps.id) != d.revealedFor.end();
}

// Darf ein Gegner dieses Schiff angreifen? Nicht, wenn es schon zerstört ist,
// abstürzt, unsichtbar in einer Station steht oder angedockt ist.
bool World::Targetable(const Ship& s) const {
    return !s.dead && !s.crashing && !s.hidden && !s.docked;
}

// ===========================================================================
// Hauptupdate
//
// Ein Zeitschritt der gesamten Spielwelt. dt = Länge des Schritts in
// Sekunden. Einzelspieler: dt des Bildes (höchstens 1/20 s, main.cpp),
// Server: immer net::TICK_DT = 1/30 s. Die Eingaben stehen vorher in
// players[i].input. Die Reihenfolge der Abschnitte steht im Dateikopf.
//
// Alle Bewegungen sind einfache Euler-Schritte: neue Position = Position +
// Geschwindigkeit * dt. Das ist ungenau bei großen dt, reicht für dieses
// Spiel aber völlig.
// ===========================================================================
void World::Update(float dt) {
    time += dt;
    // Spielzeiten: Einzelspieler zählt bis zum Spielende. Auf dem Server
    // zählt nur die Zeit mit lebendem Schiff (Schiffszeit und Rundenzeit für
    // die Bestenliste), nicht die Wartezeit auf ein neues Schiff.
    for (auto& ps : players) {
        if (!isServer) {
            if (outcome == Outcome::None) ps.playTime += dt;
        } else if (PlayerAlive(ps)) {
            ps.playTime += dt;
            ps.roundTime += dt;
        }
    }
    if (outcome != Outcome::None) outcomeT += dt;

    // Combo-Kette: endet COMBO_WINDOW Sekunden nach dem letzten Abschuss
    for (auto& ps : players) {
        if (ps.comboN <= 0) continue;
        ps.comboT += dt;
        if (ps.comboT > cfg::COMBO_WINDOW) ps.comboN = 0;
    }

    for (auto& ps : players) UpdatePlayer(ps, dt);
    UpdateTroopers(dt);   // Figuren zu Fuß (Trooper.cpp)
    if (orbit) UpdateOrbit(dt);   // Weltraumkarte der Piloten: Asteroiden und Raumstation (Orbit.cpp)

    // KI aller anderen Schiffe. Versteckte Schiffe überspringen, außer
    // Händlern, die in einer Station warten (ihr Aufenthalts-Timer muss
    // weiterlaufen, damit sie wieder herauskommen).
    for (size_t i = 0; i < ships.size(); ++i) {
        Ship& s = ships[i];
        if (s.kind == ShipKind::Player) continue;  // Spielerschiffe werden über ihre Eingaben gesteuert
        if (s.dead || s.crashing || (s.hidden && s.ai != AiState::Docked)) continue;
        UpdateAi(s, dt);
    }

    // Abstürzende Schiffe: Das Schiff wurde beim Schild 0 kurz nach oben
    // geworfen (DamageShip, vel.y = 1,5), fällt jetzt mit 11 Einheiten/s²
    // (kein echtes Mondschwerefeld, sondern so, dass es gut aussieht),
    // trudelt (crashSpin) und wird seitlich gebremst. Von der Flughöhe 3,2 bis
    // zum Aufschlag dauert das knapp 0,9 s.
    // Weltraumkarte: kein Boden und keine Schwerkraft. Das Schiff fliegt
    // geradeaus weiter (DamageShip), taumelt um alle Achsen (Render.cpp
    // leitet das Nicken aus bank ab) und explodiert nach ORBIT_TUMBLE_TIME.
    for (size_t i = 0; i < ships.size(); ++i) {
        Ship& s = ships[i];
        if (!s.crashing || s.dead) continue;
        s.crashT += dt;
        if (orbit) {
            s.pos = Vector3Add(s.pos, Vector3Scale(s.vel, dt));
            s.yaw += s.crashSpin * 0.4f * dt;
            s.bank += s.crashSpin * dt;
        } else {
            s.vel.y -= 11.0f * dt;
            s.vel.x *= (1.0f - 0.6f * dt);
            s.vel.z *= (1.0f - 0.6f * dt);
            s.pos = Vector3Add(s.pos, Vector3Scale(s.vel, dt));
            s.yaw += s.crashSpin * dt;
            s.bank += s.crashSpin * 0.6f * dt;
        }
        // Rauchspur: in etwa jedem dritten Schritt ein Teilchen, jedes vierte
        // davon als leuchtende Flamme. Der Server zieht hier KEINE
        // Zufallszahl (der Client erzeugt den Rauch in UpdateCosmetics selbst).
        if (!isServer && RandInt(0, 2) == 0) {
            Particle sm;
            sm.pos = s.pos;
            sm.vel = {Rand(-1, 1), Rand(1.0f, 2.5f), Rand(-1, 1)};
            sm.life = sm.maxLife = Rand(0.8f, 1.5f);
            sm.size = Rand(0.35f, 0.7f);
            sm.color = RandInt(0, 3) == 0 ? Color{255, 150, 40, 255} : Color{70, 72, 80, 255};
            sm.glow = sm.color.r > 200;
            particles.push_back(sm);
        }
        // Aufschlag (Schiffsmitte 0,45 über dem Boden) bzw. im All Ende des
        // Taumelns: große Explosion, dann Wrack bzw. Spielende.
        if (orbit ? s.crashT >= cfg::ORBIT_TUMBLE_TIME : s.pos.y <= 0.45f) {
            Explosion(orbit ? s.pos : Vector3{s.pos.x, 0.8f, s.pos.z}, s.kind == ShipKind::Player ? 2.0f : 1.4f);
            SoundAt(Sfx::CrashBoom, s.pos, s.kind == ShipKind::Player ? 1.0f : 0.8f);
            s.dead = true;
            PlayerState* sp = s.kind == ShipKind::Player && !isServer ? FindPlayer(s.playerId) : nullptr;
            if (sp && sp->lives > 1) {
                // Einzelspieler mit Leben übrig: neues Schiff am Startpunkt an
                // ships[0]; Kontostand und Aufrüstungen bleiben, die Ladung nicht.
                --sp->lives;
                ++sp->deaths;
                sp->mining = false;
                sp->scanOn = false;
                sp->dockedAt = -1;
                Ship n = MakeShip(ShipKind::Player, StartPos());
                n.yaw = StartYaw();
                n.playerId = sp->id;
                s = n;
                sp->shipId = n.id;
                ApplyUpgrades(*sp, true);
                Notify(*sp, Fmt("Leben verloren! Noch %d übrig.", sp->lives), Color{255, 170, 120, 255});
            } else if (s.kind == ShipKind::Player && !isServer) {
                // Einzelspieler: Spiel verloren. Kein Wrack; das Schiff bleibt
                // (unsichtbar) an ships[0], damit Player() gültig bleibt.
                if (sp) sp->lives = 0;
                s.hidden = true;
                outcome = Outcome::Dead;
                outcomeT = 0.0f;
            } else {
                // Gegner, Händler und (auf dem Server) Spielerschiffe hinterlassen
                // ein Wrack mit ihrer Ladung, mindestens 120 Punkte, auf
                // Zehner abgerundet. Abschießen lohnt sich also immer etwas.
                // Weltraumkarte: kein Wrack (es gibt dort nichts zu verkaufen,
                // Abschüsse bringen gleich Punkte, OrbitBounty).
                // Schlachtkarte: Trümmer je Schiffsart (Config.hpp, BATTLE_SALVAGE_*),
                // auch von Abschüssen der Verbündeten; verkauft am Trägerschiff.
                if (s.kind == ShipKind::Player) PlayerShipLost(s);
                if (battle) {
                    const int salvage = s.kind == ShipKind::Elite       ? cfg::BATTLE_SALVAGE_ELITE
                                        : s.kind == ShipKind::Ally      ? cfg::BATTLE_SALVAGE_ALLY
                                        : s.kind == ShipKind::Freighter ? cfg::BATTLE_SALVAGE_FREIGHTER
                                                                        : cfg::BATTLE_SALVAGE_PIRATE;
                    AddBattleWreck(s.pos, s.model, salvage);
                    continue;
                }
                if (orbit) continue;
                Wreck w;
                w.id = nextId++;
                w.pos = {s.pos.x, 0.15f, s.pos.z};
                w.yaw = s.yaw;
                w.tilt = Rand(-0.35f, 0.35f);
                w.model = s.model;
                w.amount = std::max(120, (s.cargo / 10) * 10);
                w.initial = w.amount;
                wrecks.push_back(w);
            }
        }
    }

    // Schiffe voneinander trennen: Kommen sich zwei Schiffe näher als 2,6,
    // werden beide je zur Hälfte auseinandergeschoben (keine echte
    // Kollision, nur "nicht ineinander fliegen"). Jedes Paar einmal prüfen
    // (j beginnt bei i + 1). Bei ~100 Schiffen sind das ~5000 Paare pro
    // Schritt, für den Server kein Problem.
    // Dieser Schritt steckt NICHT in UpdateShipPhysics: Die Vorhersage im
    // Client kennt ihn nicht, die kleine Abweichung gleicht NetClient aus.
    // Angedockte Spielerschiffe (Server) stehen still und werden nicht geschoben.
    for (size_t i = 0; i < ships.size(); ++i) {
        for (size_t j = i + 1; j < ships.size(); ++j) {
            Ship& a = ships[i];
            Ship& b = ships[j];
            if (a.dead || b.dead || a.hidden || b.hidden || a.crashing || b.crashing) continue;
            if (isServer && (a.docked || b.docked)) continue;
            // Rechnung auf dem Boden (x/z als Vector2): Richtung n von a nach b
            Vector2 d{b.pos.x - a.pos.x, b.pos.z - a.pos.z};
            float len = Vector2Length(d);
            const float minD = 2.6f;
            if (len < minD && len > 0.001f) {
                Vector2 n = Vector2Scale(d, 1.0f / len);
                float push = (minD - len) * 0.5f;
                a.pos.x -= n.x * push; a.pos.z -= n.y * push;
                b.pos.x += n.x * push; b.pos.z += n.y * push;
            }
        }
    }

    UpdateTurrets(dt);
    UpdateBullets(dt);
    UpdateParticles(dt);
    if (!isServer) UpdateMapAnim(dt);   // Rover (nur Kulisse, eigener Zufallsgenerator)

    // Wracks altern; die ersten 60 s steigt gelegentlich Rauch auf (im
    // Schnitt in jedem 31. Schritt ein Teilchen)
    // Ein Wrack, das kein Traktorstrahl mehr hält, sinkt wieder auf den
    // Boden (0,15 wie beim Aufschlag; Schlachtkarte: BATTLE_WRECK_Y). towed
    // setzt UpdatePlayer in jedem Schritt neu, deshalb wird es hier zurückgesetzt.
    const float restY = WreckRestY();
    for (auto& w : wrecks) {
        w.age += dt;
        if (!w.towed && w.pos.y > restY) w.pos.y = std::max(restY, w.pos.y - 3.0f * dt);
        w.towed = false;
        if (!isServer && RandInt(0, 30) == 0 && w.age < 60.0f) {
            Particle sm;
            sm.pos = Vector3Add(w.pos, {Rand(-0.6f, 0.6f), 0.6f, Rand(-0.6f, 0.6f)});
            sm.vel = {Rand(-0.3f, 0.3f), Rand(0.8f, 1.6f), Rand(-0.3f, 0.3f)};
            sm.life = sm.maxLife = Rand(1.5f, 2.5f);
            sm.size = Rand(0.3f, 0.6f);
            sm.color = {60, 62, 70, 255};
            particles.push_back(sm);
        }
    }

    // Aufräumen: erschöpfte Lagerstätten und Wracks. Wracks verschwinden
    // spätestens nach 300 s (5 min, Schlachtkarte BATTLE_WRECK_LIFE), damit
    // die Karte nicht vollläuft.
    // depositRevision zählt hoch: Der Server schickt die geänderte Liste.
    auto depEnd = std::remove_if(deposits.begin(), deposits.end(), [](const Deposit& d) { return d.amount <= 0; });
    int removedDeposits = static_cast<int>(deposits.end() - depEnd);
    deposits.erase(depEnd, deposits.end());
    if (removedDeposits > 0) ++depositRevision;
    const float wreckLife = battle ? cfg::BATTLE_WRECK_LIFE : 300.0f;
    wrecks.erase(std::remove_if(wrecks.begin(), wrecks.end(),
                                [wreckLife](const Wreck& w) { return w.amount <= 0 || w.age > wreckLife; }),
                 wrecks.end());

    // Neue Lagerstätten (im Mehrspieler schneller, je mehr Spieler da sind).
    // Abstand: cfg::DEPOSIT_RESPAWN (25 s) mal Zufall 0,6..1,2; auf dem
    // Server geteilt durch die halbe Spielerzahl (64 Spieler: im Mittel
    // alle 0,7 s, bis der Sollwert erreicht ist). In einer Einsatzkarte
    // (instance) gibt es keinen Nachschub, weder Kristalle noch Schiffe,
    // auf der Weltraumkarte der Piloten (orbit) keine Kristalle.
    if (!instance && !orbit && static_cast<int>(deposits.size()) < DepositTarget()) {
        depositSpawnT -= dt;
        if (depositSpawnT <= 0.0f) {
            SpawnDeposit(false);
            float interval = cfg::DEPOSIT_RESPAWN;
            if (isServer) interval /= std::max(1.0f, static_cast<float>(players.size()) * 0.5f);
            depositSpawnT = interval * Rand(0.6f, 1.2f);
        }
    }

    // Piraten nachschieben. Einzelspieler: mehr, je weiter das Spiel fortgeschritten ist
    // (4 + 1 je 12.000 abgelieferte Punkte, höchstens 11; Config.hpp).
    // Mehrspieler: feste Anzahl aus den Server-Einstellungen (Schwierigkeitsgrad).
    // Elite-Piraten zählen mit (gleiche Fraktion), Missionspiraten und
    // Alien-Mutterschiffe (eigener Takt, UpdateBosses) nicht.
    // Händler werden einzeln nachgeliefert, alle 25–40 s, bis wieder
    // cfg::MINERS_COUNT unterwegs sind.
    int pirates = 0, miners = 0;
    for (const auto& s : ships) {
        if (s.dead) continue;
        if (s.faction == Faction::Pirate && s.mission < 0 && s.kind != ShipKind::Boss) ++pirates;
        if (s.kind == ShipKind::Miner) ++miners;
    }
    // Weltraumkarte (Einzelspieler): feste Anzahl cfg::ORBIT_PIRATES,
    // Alien-Station cfg::ALIEN_PIRATES, Schlachtkarte cfg::BATTLE_ALIENS.
    int wantPirates = isServer ? settings.enemyShips
                      : battle ? cfg::BATTLE_ALIENS
                      : alien  ? cfg::ALIEN_PIRATES
                      : orbit  ? cfg::ORBIT_PIRATES
                               : std::min<int>(cfg::PIRATES_MAX, cfg::PIRATES_BASE + static_cast<int>(totalDelivered / 12000));
    pirateSpawnT -= dt;
    if (!instance && pirates < wantPirates && pirateSpawnT <= 0.0f) {
        SpawnPirate();
        pirateSpawnT = Rand(9.0f, 18.0f);   // nicht alle auf einmal: ein Pirat alle 9–18 s
        // Viele Piraten (Schwer) und Schlachtkarte: schneller auffüllen (alle 2,7–5,4 s)
        if ((isServer && wantPirates > 8) || battle) pirateSpawnT *= 0.3f;
    }
    minerSpawnT -= dt;
    if (!instance && !orbit && miners < cfg::MINERS_COUNT && minerSpawnT <= 0.0f) {
        SpawnMiner(true);
        minerSpawnT = Rand(25.0f, 40.0f);
    }

    if (!instance) UpdateMissions(dt);   // Mond und Weltraumkarte, je mit eigenen Missionsarten
    // Funksprüche laufen nur außerhalb der Station ab (der Startfunkspruch
    // kommt beim Annehmen, also angedockt: er soll nach dem Abdocken zu sehen
    // sein). Auf allen Karten, auch ohne Missionen (sonst bliebe einer stehen).
    for (auto& ps : players)
        if (ps.cueT > 0.0f && ps.dockedAt < 0) ps.cueT = std::max(0.0f, ps.cueT - dt);

    // Tote Schiffe entfernen. Einzelspieler: das Spielerschiff bleibt immer an Index 0.
    // Erst hier am Ende, damit während des Schritts kein Schiff aus der Liste
    // verschwindet, auf das gerade noch jemand zugreift.
    const size_t keep = isServer ? 0 : 1;
    if (ships.size() > keep) {
        ships.erase(std::remove_if(ships.begin() + static_cast<long>(keep), ships.end(),
                                   [](const Ship& s) { return s.dead; }),
                    ships.end());
    }

    // Mehrspieler: neues Schiff nach einem Absturz. PlayerShipLost hat
    // respawnT auf cfg::MP_RESPAWN_TIME (4 s) gesetzt; in der Zeit sieht der
    // Spieler noch die Explosion und sein Wrack.
    if (isServer) {
        for (auto& ps : players) {
            if (ps.shipId >= 0 && FindShip(ps.shipId)) continue;
            ps.shipId = -1;
            ps.respawnT -= dt;
            if (ps.respawnT <= 0.0f) {
                SpawnPlayerShip(ps);
                Notify(ps, Fmt("Neues Raumschiff! Verbleibende Leben: %d", ps.lives), Color{200, 220, 255, 255});
            }
        }
    }

    // Meldungen ablaufen lassen; Wachs-Animation der Station (1 -> 0 in
    // etwa 1,7 s); neu entdeckte Lagerstätten in 0,5 s einblenden.
    for (auto& ps : players) {
        for (auto& n : ps.notices) n.time -= dt;
        ps.notices.erase(std::remove_if(ps.notices.begin(), ps.notices.end(), [](const Notice& n) { return n.time <= 0; }),
                         ps.notices.end());
    }
    if (stageAnim > 0.0f) stageAnim = std::max(0.0f, stageAnim - dt * 0.6f);
    for (auto& d : deposits) if (d.revealed && d.revealT < 1.0f) d.revealT = std::min(1.0f, d.revealT + dt * 2.0f);
}

// Einzelspieler, wenn die Welt "steht": angedockt (Stationsfenster offen),
// nach dem Sieg und beim Autopiloten in der Station (main.cpp). Nur Partikel,
// Meldungen und Animationen laufen weiter, damit das Bild nicht einfriert.
// Keine Zufallszahlen aus rng (die Rover nutzen animRng), kein Spielgeschehen.
void World::UpdateAmbient(float dt) {
    if (dt <= 0.0f) return;
    time += dt;
    UpdateParticles(dt);
    UpdateMapAnim(dt);
    for (auto& ps : players) {
        for (auto& n : ps.notices) n.time -= dt;
        ps.notices.erase(std::remove_if(ps.notices.begin(), ps.notices.end(), [](const Notice& n) { return n.time <= 0; }),
                         ps.notices.end());
    }
    if (stageAnim > 0.0f) stageAnim = std::max(0.0f, stageAnim - dt * 0.6f);
}

void World::UpdateCosmetics(float dt) {
    // Der Mehrspieler-Client simuliert die Welt nicht selbst. Rauch und Funken,
    // die im Einzelspieler nebenbei in Update() entstehen, erzeugt er hier aus
    // dem Zustand, den der Server geschickt hat.
    // Die Zufallszahlen hier betreffen nur die Optik; die Zahlenfolge des
    // Clients muss nach BuildMirror mit nichts mehr übereinstimmen.
    // Aufgerufen einmal pro Bild (NetClient), nachdem die Schiffe aus den
    // Snapshots aktualisiert wurden.
    for (const auto& s : ships) {
        if (!s.crashing || s.dead || s.hidden) continue;
        if (RandInt(0, 2) != 0) continue;
        Particle sm;
        sm.pos = s.pos;
        sm.vel = {Rand(-1, 1), Rand(1.0f, 2.5f), Rand(-1, 1)};
        sm.life = sm.maxLife = Rand(0.8f, 1.5f);
        sm.size = Rand(0.35f, 0.7f);
        sm.color = RandInt(0, 3) == 0 ? Color{255, 150, 40, 255} : Color{70, 72, 80, 255};
        sm.glow = sm.color.r > 200;
        particles.push_back(sm);
    }
    for (const auto& w : wrecks) {
        if (RandInt(0, 30) != 0 || w.age > 60.0f) continue;
        Particle sm;
        sm.pos = Vector3Add(w.pos, {Rand(-0.6f, 0.6f), 0.6f, Rand(-0.6f, 0.6f)});
        sm.vel = {Rand(-0.3f, 0.3f), Rand(0.8f, 1.6f), Rand(-0.3f, 0.3f)};
        sm.life = sm.maxLife = Rand(1.5f, 2.5f);
        sm.size = Rand(0.3f, 0.6f);
        sm.color = {60, 62, 70, 255};
        particles.push_back(sm);
    }
    // Eigener Abbaustrahl: grüne Teilchen fliegen von der Lagerstätte zum Schiff
    const PlayerState& me = Me();
    const Ship& p = Player();
    if (me.mining && !p.dead && !p.hidden && RandInt(0, 2) == 0) {
        Vector3 target{};
        bool ok = false;
        for (const auto& d : deposits) if (me.mineKind == 1 && d.id == me.mineId) { target = d.pos; ok = true; }
        for (const auto& w : wrecks) if (me.mineKind == 2 && w.id == me.mineId) { target = w.pos; ok = true; }
        if (ok) {
            Particle pt;
            Vector3 off{Rand(-0.8f, 0.8f), 0.5f, Rand(-0.8f, 0.8f)};
            pt.pos = Vector3Add(target, off);
            pt.vel = Vector3Scale(Vector3Subtract(p.pos, pt.pos), 1.6f);
            pt.life = pt.maxLife = 0.6f;
            pt.size = Rand(0.15f, 0.3f);
            pt.color = {90, 255, 170, 255};
            pt.glow = true;
            particles.push_back(pt);
        }
    }
    // Wrack-Alter zwischen zwei Snapshots weiterzählen (der Server schickt es
    // mit und überschreibt es damit regelmäßig). Gezogene Wracks gleiten zum
    // Stand vom Server (netPos, NetClient).
    const float glide = 1.0f - expf(-12.0f * dt);
    for (auto& w : wrecks) {
        w.age += dt;
        w.pos = Vector3Lerp(w.pos, w.netPos, glide);
    }
    // Combo-Kette zwischen zwei Snapshots weiterzählen (Anzeige oben links)
    for (auto& ps : players) if (ps.comboN > 0) ps.comboT += dt;
    UpdateParticles(dt);
    UpdateMapAnim(dt);
    for (auto& ps : players) {
        for (auto& n : ps.notices) n.time -= dt;
        ps.notices.erase(std::remove_if(ps.notices.begin(), ps.notices.end(), [](const Notice& n) { return n.time <= 0; }),
                         ps.notices.end());
    }
    if (stageAnim > 0.0f) stageAnim = std::max(0.0f, stageAnim - dt * 0.6f);
    for (auto& d : deposits) if (d.revealed && d.revealT < 1.0f) d.revealT = std::min(1.0f, d.revealT + dt * 2.0f);
}

// ===========================================================================
// Spieler
// ===========================================================================
// Ein Schritt für einen menschlichen Spieler (oder den Autopiloten):
// Bewegung, Scanner, Waffe, Taste F und Abbau-Fortschritt. Die Eingaben
// kommen aus ps.input (Einzelspieler: Tastatur/Autopilot über
// Update(dt, input); Server: aus den Eingabepaketen des Clients).
// Geräusche, die nur dieser Spieler hören soll (Scanner, Abbau ...), bekommen
// forPlayer = ps.id; der Server schickt sie dann nur an ihn.
void World::UpdatePlayer(PlayerState& ps, float dt) {
    if (ps.dockedAt >= 0) return;   // angedockt: Schiff steht still (Einzelspieler ruft Update dann gar nicht auf)
    Ship* sp = PlayerShip(ps);
    if (!sp) return;
    Ship& p = *sp;
    if (p.dead || p.crashing || p.hidden) return;
    const ShipInput& in = ps.input;

    UpdateShipPhysics(p, dt, in);
    // Nachladezeit und Treffer-Aufblitzen (klingt in 1/3 s ab) herunterzählen.
    // Für KI-Schiffe passiert dasselbe in UpdateAi.
    p.fireCd -= dt;
    p.hitFlash = std::max(0.0f, p.hitFlash - dt * 3.0f);

    // --- Scanner ---------------------------------------------------------
    // E schaltet um. Einschalten nur mit mindestens 1 Energie, sonst würde
    // er sofort wieder ausgehen.
    if (in.scanToggle) {
        if (ps.scanOn) {
            ps.scanOn = false;
            SoundAt(Sfx::ScanOff, p.pos, 1.0f, 0.0f, ps.id);
        } else if (ps.scanEnergy >= 1.0f) {
            ps.scanOn = true;
            ps.scanPulse = 0.0f;
            SoundAt(Sfx::ScanOn, p.pos, 1.0f, 0.0f, ps.id);
            SoundAt(Sfx::ScanPing, p.pos, 1.0f, 0.15f, ps.id);
        } else if (!simulation) {
            Notify(ps, "Scanner-Energie zu niedrig", Color{255, 170, 120, 255});
            SoundAt(Sfx::Denied, p.pos, 1.0f, 0.0f, ps.id);
        }
    }
    if (ps.scanOn) {
        ps.scanEnergy -= cfg::SCANNER_DRAIN * dt;
        const float lastPulse = ps.scanPulse;
        ps.scanPulse += dt;
        // Jeder neue Scannerring gibt einen Ping. floor(scanPulse / Periode)
        // zählt die schon begonnenen Ringe; ändert sich die Zahl in diesem
        // Schritt, hat gerade ein neuer Ring begonnen.
        if (floorf(ps.scanPulse / cfg::SCANNER_PULSE_TIME) > floorf(lastPulse / cfg::SCANNER_PULSE_TIME))
            SoundAt(Sfx::ScanPing, p.pos, 1.0f, 0.0f, ps.id);
        // Aktueller Radius des Rings: wächst in jeder Periode (1,25 s)
        // gleichmäßig von 0 auf den Scannerradius des Schiffstyps. fmodf = Rest der Division,
        // also die Zeit seit Beginn des aktuellen Rings. Alles, was der Ring
        // erreicht, ist entdeckt. Render.cpp zeichnet den Ring mit derselben
        // Formel, damit Bild und Regel zusammenpassen.
        float ring = ScannerRadius(ps) * fmodf(ps.scanPulse, cfg::SCANNER_PULSE_TIME) / cfg::SCANNER_PULSE_TIME;
        int found = 0;
        for (auto& d : deposits) {
            if (!RevealedFor(d, ps) && Dist2D(d.pos, p.pos) <= ring) {
                if (isServer) {
                    // Server: nur für diesen Spieler aufdecken. revealRevision
                    // sagt dem GameServer, dass er ihm die Liste neu schicken muss.
                    d.revealedFor.push_back(ps.id);
                    ++ps.revealRevision;
                } else {
                    // Einzelspieler: aufdecken und die Einblend-Animation starten
                    d.revealed = true;
                    d.revealT = 0.0f;
                }
                ++found;
            }
        }
        if (found > 0) SoundAt(Sfx::Discover, p.pos, 1.0f, 0.0f, ps.id);
        if (found > 0 && !simulation)
            Notify(ps, found == 1 ? std::string("Lagerstätte entdeckt!") : Fmt("%d Lagerstätten entdeckt!", found),
                   Color{120, 255, 190, 255});
        if (ps.scanEnergy <= 0.0f) {
            ps.scanEnergy = 0.0f;
            ps.scanOn = false;
            SoundAt(Sfx::ScanEmpty, p.pos, 1.0f, 0.0f, ps.id);
            if (!simulation) Notify(ps, "Scanner abgeschaltet: Energie leer", Color{255, 170, 120, 255});
        }
    } else {
        ps.scanEnergy = std::min(cfg::SCANNER_MAX_ENERGY, ps.scanEnergy + cfg::SCANNER_REGEN * dt);
    }

    // --- Waffe -------------------------------------------------------------
    // Feuer gedrückt halten = Dauerfeuer im Takt von fireInterval (fireCd
    // wird oben jeden Schritt um dt kleiner).
    if (in.fire && p.fireCd <= 0.0f) {
        FireBullet(p);
        p.fireCd = p.fireInterval;
    }

    // --- Interaktion (F) ----------------------------------------------------
    // Eine Taste für alles: Läuft ein Abbau, bricht F ihn ab. Sonst entscheidet
    // InteractTarget, was in der Nähe ist: Station -> andocken, Person
    // (Mission) -> sofort einsammeln, Wrack oder entdeckte Lagerstätte ->
    // Abbau starten (wenn das Lager nicht voll ist).
    if (in.interact) {
        if (ps.mining) {
            ps.mining = false;
            SoundAt(Sfx::MineAbort, p.pos, 1.0f, 0.0f, ps.id);
            if (!simulation) Notify(ps, "Abbau abgebrochen", Color{255, 200, 150, 255});
        } else {
            int kind = 0, id = -1;
            InteractTarget(ps, &kind, &id);
            if (kind >= 3 && kind <= 5) {
                Dock(ps, id);
                return;   // angedockt: Rest dieses Schritts entfällt
            } else if (kind == 6) {
                CollectPerson(ps, id);
            } else if (kind == 7) {
                CouplePod(ps, id);
            } else if (kind == 1 || kind == 2) {
                if (p.cargo >= p.cargoMax) {
                    SoundAt(Sfx::CargoFull, p.pos, 1.0f, 0.0f, ps.id);
                    if (!simulation) Notify(ps, battle ? "Lager voll! Ab zum Trägerschiff." : "Lager voll! Ab zur Handelsstation.", Color{255, 200, 120, 255});
                } else {
                    StartMining(ps, kind, id);
                }
            }
        }
    }

    // --- Abbau-Fortschritt ----------------------------------------------------
    // Der Abbau läuft weiter, solange das Ziel noch existiert, nicht leer ist
    // (ein anderer Spieler oder Händler kann es leeren) und das Schiff in
    // Reichweite bleibt (mit 1,5 Einheiten Toleranz). Nach MiningTime
    // Sekunden (Sammelmodul im Skilltree) wird auf einen Schlag geladen
    // (FinishMining). Mit Traktorstrahl hängt ein Wrack hinter dem Schiff
    // und wird im Flug ausgeschlachtet; die Reichweite ist dann die des
    // Traktorstrahls.
    // Ship::mining wird jeden Schritt neu bestimmt (nur Server, siehe unten).
    p.mining = false;
    if (ps.mining) {
        Vector3 target{};
        bool valid = false;
        const float tractor = ps.mineKind == 2 ? TractorRange(ps) : 0.0f;
        if (ps.mineKind == 1) {
            if (Deposit* d = FindDeposit(ps.mineId)) { target = d->pos; valid = d->amount > 0; }
        } else if (Wreck* w = FindWreck(ps.mineId)) {
            if (tractor > 0.0f && w->amount > 0) {
                // Hinter das Heck ziehen (weich, damit es nicht springt) und anheben
                const Vector3 fwd = ForwardFromYaw(p.yaw);
                const float towY = battle ? cfg::BATTLE_WRECK_Y : cfg::TRACTOR_TOW_Y;   // im All bleibt es auf seiner Höhe
                const Vector3 tow{p.pos.x - fwd.x * cfg::TRACTOR_TOW_DIST, towY, p.pos.z - fwd.z * cfg::TRACTOR_TOW_DIST};
                const float k = 1.0f - expf(-4.0f * dt);
                w->pos = Vector3Lerp(w->pos, tow, k);
                w->towed = true;
            }
            target = w->pos;
            valid = w->amount > 0;
        }
        if (!valid) {
            ps.mining = false;
            SoundAt(Sfx::MineAbort, p.pos, 1.0f, 0.0f, ps.id);
            if (!simulation) Notify(ps, "Lagerstätte erschöpft", Color{255, 200, 150, 255});
        } else if (Dist2D(target, p.pos) > std::max(cfg::MINING_RANGE, tractor) + 1.5f) {
            ps.mining = false;
            SoundAt(Sfx::MineAbort, p.pos, 1.0f, 0.0f, ps.id);
            if (!simulation) Notify(ps, "Abbau abgebrochen: zu weit entfernt", Color{255, 200, 150, 255});
        } else {
            ps.mineT += dt;
            if (isServer) {
                // Damit andere Spieler den Abbaustrahl sehen
                p.mining = true;
                p.mineTarget = target;
            } else if (RandInt(0, 2) == 0) {
                // Einzelspieler: grüne Teilchen fliegen von der Lagerstätte zum
                // Schiff. Geschwindigkeit = Abstand * 1,6 bei 0,6 s Lebenszeit:
                // Sie kommen fast genau (96 %) am Schiff an und verschwinden dort.
                Particle pt;
                Vector3 off{Rand(-0.8f, 0.8f), 0.5f, Rand(-0.8f, 0.8f)};
                pt.pos = Vector3Add(target, off);
                Vector3 to = Vector3Subtract(p.pos, pt.pos);
                pt.vel = Vector3Scale(to, 1.6f);
                pt.life = pt.maxLife = 0.6f;
                pt.size = Rand(0.15f, 0.3f);
                pt.color = {90, 255, 170, 255};
                pt.glow = true;
                particles.push_back(pt);
            }
            if (ps.mineT >= MiningTime(ps)) FinishMining(ps);
        }
    }
}

// Flugmodell für ALLE Schiffe (Spieler, KI, und im Client die Vorhersage
// des eigenen Schiffs). Bewusst einfach und "arcadig", kein echtes
// Raumflug-Verhalten: Das Schiff gleitet nur wenig zur Seite und bremst von
// selbst ab, wenn man keinen Schub gibt.
//
// WICHTIG: Die Funktion benutzt keine Zufallszahlen und keine anderen
// Schiffe, nur das Schiff selbst, die Eingabe, die Stationen und time.
// Nur deshalb kann der Mehrspieler-Client sie mit denselben Eingaben
// nachrechnen und kommt (fast) zum selben Ergebnis wie der Server
// (NetClient.cpp, "Reconciliation"). Wer hier etwas ändert, muss Client und
// Server gemeinsam neu bauen.
void World::UpdateShipPhysics(Ship& s, float dt, const ShipInput& in) {
    // Drehen. Den Winkel im Bereich -PI..PI halten, damit er nicht endlos
    // wächst (große float-Zahlen werden ungenau).
    s.yaw += in.turn * s.turnRate * dt;
    if (s.yaw > PI) s.yaw -= 2 * PI;
    if (s.yaw < -PI) s.yaw += 2 * PI;
    // Schräglage: in Kurven bis 0,5 rad (knapp 30 Grad) zur Seite kippen
    // (nur Optik). Lerp(a, b, t) = a + (b - a) * t; mit t = 6 * dt jeden Schritt
    // nähert sich bank weich dem Zielwert (Rest halbiert sich in ~0,1 s).
    // std::min(1, ...) verhindert ein Überschießen bei großem dt.
    s.bank = Lerp(s.bank, -in.turn * 0.5f, std::min(1.0f, 6.0f * dt));

    // Schub entlang der Nase. Beschleunigung = 1,9 x Höchsttempo: Aus dem
    // Stand ist das Schiff nach knapp 0,6 s auf Höchstgeschwindigkeit.
    // Rückwärts (Bremsen) wirkt nur mit 70 % der Kraft.
    Vector3 fwd = ForwardFromYaw(s.yaw);
    const float accel = s.maxSpeed * 1.9f;
    if (in.thrust > 0.0f) s.vel = Vector3Add(s.vel, Vector3Scale(fwd, accel * in.thrust * dt));
    else if (in.thrust < 0.0f) s.vel = Vector3Add(s.vel, Vector3Scale(fwd, accel * 0.7f * in.thrust * dt));
    // side steht senkrecht zur Nase (fwd um 90 Grad gedreht) und zeigt nach
    // links. Seitlich fliegen: strafe +1 = rechts, also gegen side, mit
    // cfg::SHIP_STRAFE_FACTOR der Kraft des Hauptschubs.
    Vector3 side{fwd.z, 0.0f, -fwd.x};
    if (in.strafe != 0.0f) s.vel = Vector3Add(s.vel, Vector3Scale(side, -accel * cfg::SHIP_STRAFE_FACTOR * in.strafe * dt));

    // Luftwiderstand gibt es auf dem Mond nicht, als Spielregel aber schon:
    // Jeder Schritt multipliziert das Tempo mit (1 - drag * dt). Ohne Schub
    // (drag 1,4) ist nach 1 s noch etwa ein Viertel übrig, nach 2 s steht
    // das Schiff fast; mit Schub (auch seitlich) bremst es nur schwach (0,35).
    float drag = (in.thrust == 0.0f && in.strafe == 0.0f) ? 1.4f : 0.35f;
    s.vel = Vector3Scale(s.vel, 1.0f - std::min(1.0f, drag * dt));
    // Seitliches Driften dämpfen: Das Skalarprodukt vel·side ist der
    // seitliche Anteil der Geschwindigkeit; davon wird in jedem Schritt der
    // Anteil 2,6 * dt abgezogen (nach gut 0,25 s ist die Hälfte weg). So
    // "greift" das Schiff in Kurven ähnlich wie ein Auto und rutscht nur kurz.
    // Beim seitlichen Fliegen wird nicht gedämpft, nur auf
    // SHIP_STRAFE_FACTOR * Höchsttempo begrenzt.
    float lat = Vector3DotProduct(s.vel, side);
    if (in.strafe == 0.0f) {
        s.vel = Vector3Subtract(s.vel, Vector3Scale(side, lat * std::min(1.0f, 2.6f * dt)));
    } else {
        const float latMax = s.maxSpeed * cfg::SHIP_STRAFE_FACTOR;
        if (fabsf(lat) > latMax) s.vel = Vector3Subtract(s.vel, Vector3Scale(side, lat - copysignf(latMax, lat)));
    }
    s.vel.y = 0.0f;

    // Tempo begrenzen: vorwärts maxSpeed, rückwärts nur die Hälfte
    float fwdSpeed = Vector3DotProduct(s.vel, fwd);
    float speed = Vector3Length(s.vel);
    float limit = (fwdSpeed >= 0 ? s.maxSpeed : s.maxSpeed * 0.5f) * s.towSpeed;   // Container schleppen: langsamer
    if (speed > limit) s.vel = Vector3Scale(s.vel, limit / speed);

    s.pos = Vector3Add(s.pos, Vector3Scale(s.vel, dt));
    // Höhe: feste Flughöhe plus leichtes Auf und Ab (±0,12, Periode ~3,1 s).
    // Die ID als Phasenversatz sorgt dafür, dass nicht alle Schiffe im
    // Gleichtakt schaukeln. Reine Optik; der Client korrigiert die Höhe
    // deshalb bei der Vorhersage nicht (seine Uhr time weicht vom Server ab).
    s.pos.y = cfg::SHIP_ALTITUDE + sinf(time * 2.0f + static_cast<float>(s.id)) * 0.12f;
    s.thrustVisual = Lerp(s.thrustVisual, std::max(0.0f, in.thrust), std::min(1.0f, 8.0f * dt));

    // Grenze des Einsatzgebiets: am Rand anhalten, nur die Bewegung nach
    // außen wird gestrichen (am Rand entlangfliegen geht weiter).
    // fieldHalf: Schlachtkarte größer (BATTLE_HALF), sonst WORLD_HALF.
    const float lim = fieldHalf;
    if (s.pos.x < -lim) { s.pos.x = -lim; s.vel.x = std::max(0.0f, s.vel.x); }
    if (s.pos.x > lim) { s.pos.x = lim; s.vel.x = std::min(0.0f, s.vel.x); }
    if (s.pos.z < -lim) { s.pos.z = -lim; s.vel.z = std::max(0.0f, s.vel.z); }
    if (s.pos.z > lim) { s.pos.z = lim; s.vel.z = std::min(0.0f, s.vel.z); }
}

// ===========================================================================
// Interaktion, Abbau, Stationen
// ===========================================================================
// Abstände zu Stationen werden auf dem Boden (Dist2D) zur Stationsmitte
// gemessen; Stationen werden über ihren Index in stations angesprochen.
bool World::NearStation(const Ship& s, int station, float range) const {
    if (station < 0 || station >= static_cast<int>(stations.size())) return false;
    return Dist2D(s.pos, stations[station].pos) <= range;
}

int World::NearestStation(Vector3 p, StationType type) const {
    int best = -1;
    float bestD = 1e9f;
    for (int i = 0; i < static_cast<int>(stations.size()); ++i) {
        if (stations[i].type != type) continue;
        float d = Dist2D(p, stations[i].pos);
        if (d < bestD) { bestD = d; best = i; }
    }
    return best;
}

int World::CountStations(StationType type) const {
    int n = 0;
    for (const auto& st : stations) if (st.type == type) ++n;
    return n;
}

// Was ist für Taste F gerade in Reichweite? Ergebnis über die Zeiger kind/id
// (zusätzlich als Rückgabewert kind). Vorrang: Station (DOCK_RANGE) vor
// eigener Person (Mission) vor Wrack vor Lagerstätte (je die nächste in
// MINING_RANGE). Eine Person neben einem Kristall wird also zuerst
// eingesammelt. Container der Container-Mission (kind 7) kommen nach den Personen. Lagerstätten nur, wenn dieser Spieler sie schon entdeckt
// hat; Wracks sieht man immer.
// Das HUD zeigt mit derselben Funktion den passenden Hinweis ("[F] Andocken").
int World::InteractTarget(const PlayerState& ps, int* kind, int* id) const {
    *kind = 0;
    *id = -1;
    const Ship* sp = PlayerShip(ps);
    if (!sp) return 0;
    const Ship& p = *sp;
    for (int i = 0; i < static_cast<int>(stations.size()); ++i) {
        if (NearStation(p, i, cfg::DOCK_RANGE)) {
            *kind = stations[i].type == StationType::Trade ? 3 : (stations[i].type == StationType::Shipyard ? 4 : 5);
            *id = i;
            return *kind;
        }
    }
    float best = cfg::MINING_RANGE;
    for (const auto& pe : persons) {
        float d = Dist2D(pe.pos, p.pos);
        if (pe.owner == ps.id && d <= best) { best = d; *kind = 6; *id = pe.id; }
    }
    if (*kind == 6) return 6;
    // Container der eigenen Mission ankoppeln (Traktor-Kupplung, Reichweite
    // wie der Traktorstrahl)
    best = std::max(cfg::MINING_RANGE, TractorRange(ps));
    for (const auto& pod : pods) {
        float d = Dist2D(pod.pos, p.pos);
        if (pod.owner == ps.id && !pod.towed && d <= best) { best = d; *kind = 7; *id = pod.id; }
    }
    if (*kind == 7) return 7;
    best = cfg::MINING_RANGE;
    for (const auto& w : wrecks) {
        float d = Dist2D(w.pos, p.pos);
        if (d <= best && w.amount > 0) { best = d; *kind = 2; *id = w.id; }
    }
    if (*kind == 2) return 2;
    best = cfg::MINING_RANGE;
    for (const auto& d : deposits) {
        float dist = Dist2D(d.pos, p.pos);
        if (RevealedFor(d, ps) && dist <= best && d.amount > 0 && d.sample != Sample::Yellow) { best = dist; *kind = 1; *id = d.id; }
    }
    if (*kind == 1) return 1;
    // Traktorstrahl (Skilltree): Wracks auch weiter weg, aber erst nach
    // allem, was direkt neben dem Schiff liegt
    best = TractorRange(ps);
    for (const auto& w : wrecks) {
        float d = Dist2D(w.pos, p.pos);
        if (d <= best && w.amount > 0) { best = d; *kind = 2; *id = w.id; }
    }
    return *kind;
}

void World::StartMining(PlayerState& ps, int kind, int id) {
    ps.mining = true;
    ps.mineKind = kind;
    ps.mineId = id;
    ps.mineT = 0.0f;
    if (const Ship* p = PlayerShip(ps)) SoundAt(Sfx::MineStart, p->pos, 1.0f, 0.0f, ps.id);
    if (!simulation) Notify(ps, kind != 2 ? "Abbau gestartet ..." : TractorRange(ps) > 0.0f ? "Traktorstrahl: Wrack wird mitgezogen ..."
                                                                                           : "Wrack wird ausgeschlachtet ...",
                            Color{150, 255, 200, 255});
}

// Abbau fertig: so viel laden, wie ins Lager passt (höchstens der Rest der
// Lagerstätte bzw. des Wracks). Geänderte Lagerstätten-Mengen erhöhen
// depositRevision, damit der Server die Liste neu verschickt; Wracks stehen
// sowieso in jedem Snapshot.
void World::FinishMining(PlayerState& ps) {
    Ship* sp = PlayerShip(ps);
    ps.mining = false;
    if (!sp) return;
    Ship& p = *sp;
    int free = p.cargoMax - p.cargo;
    int* amount = nullptr;
    if (ps.mineKind == 1) { if (Deposit* d = FindDeposit(ps.mineId)) amount = &d->amount; }
    else if (Wreck* w = FindWreck(ps.mineId)) amount = &w->amount;
    if (!amount) return;
    int take = std::min(free, *amount);
    *amount -= take;
    p.cargo += take;
    if (ps.mineKind == 1) ++depositRevision;
    SoundAt(Sfx::MineDone, p.pos, 1.0f, 0.0f, ps.id);
    if (p.cargo >= p.cargoMax) SoundAt(Sfx::CargoFull, p.pos, 1.0f, 0.45f, ps.id);
    if (!simulation) {
        Notify(ps, Fmt("+%d Ressourcen geladen", take), Color{120, 255, 190, 255});
        if (p.cargo >= p.cargoMax) Notify(ps, battle ? "Lager voll! Ab zum Trägerschiff." : "Lager voll! Ab zur Handelsstation.", Color{255, 200, 120, 255});
    }
    SpawnSparks(p.pos, Color{120, 255, 190, 255}, 14);
}

// Höchste Stufe i, deren Schwelle cfg::STATION_THRESHOLDS[i] erreicht ist.
int World::StationStage() const {
    int stage = 0;
    for (int i = 0; i < cfg::STATION_STAGES; ++i)
        if (totalDelivered >= cfg::STATION_THRESHOLDS[i]) stage = i;
    return stage;
}

int World::NextStageThreshold() const {
    int st = StationStage();
    if (st + 1 >= cfg::STATION_STAGES) return -1;
    return cfg::STATION_THRESHOLDS[st + 1];
}

// Andocken (Taste F in DOCK_RANGE). Das Schiff steht danach still und ist
// geschützt. An einer Handelsstation wird sofort die ganze Ladung verkauft:
// 1 Einheit = 1 Punkt auf dem Konto. Danach wird geprüft, ob die Station
// gewachsen ist und ob das Spielziel erreicht ist.
// Einzelspieler: main.cpp öffnet jetzt das Stationsfenster und ruft Update
// nicht mehr auf, bis Undock. Server: Update läuft weiter, UpdatePlayer
// überspringt angedockte Spieler.
// Dock prüft den Abstand nicht selbst; das hat InteractTarget vorher getan.
void World::Dock(PlayerState& ps, int station) {
    Ship* sp = PlayerShip(ps);
    if (!sp || station < 0 || station >= static_cast<int>(stations.size())) return;
    Ship& p = *sp;
    ps.dockedAt = station;
    ps.mining = false;
    ps.scanOn = false;
    p.vel = {0, 0, 0};
    p.docked = true;
    p.mining = false;
    ps.lastSale = 0;
    SoundAt(Sfx::Dock, p.pos, 1.0f, 0.0f, ps.id);
    if (stations[station].type == StationType::Trade) {
        int sale = p.cargo;
        p.cargo = 0;
        ps.balance += sale;
        ps.delivered += sale;
        totalDelivered += sale;
        ps.lastSale = sale;
        // Mission "Personen einsammeln": Sind alle an Bord, werden sie hier
        // abgeliefert. Die Belohnung zählt schon für das Spielziel unten.
        if (Mission* m = FindMission(ps.mission))
            if (m->type == MissionType::Persons && m->progress >= m->goal) EndMission(*m, true);
        // Die Töne sind zeitlich gestaffelt (delay): erst Andocken, 0,35 s
        // später Verkauf, 0,8 s Stationsausbau, 1,3 s Siegesfanfare.
        if (sale > 0) SoundAt(Sfx::Sale, p.pos, 1.0f, 0.35f, ps.id);
        int stage = StationStage();
        if (stage > lastStage) {
            lastStage = stage;
            stageAnim = 1.0f;
            // Mehrspieler: SG-Teams unterwegs laufen um die neuen Stationsteile herum
            if (!troopers.empty()) BuildTrooperBlocks();
            SoundAt(Sfx::StationGrow, p.pos, 1.0f, 0.8f, ps.id);
            if (!simulation) Notify(ps, Fmt("Die Station wächst! Ausbaustufe %d", stage), Color{255, 210, 120, 255});
            // Funken an allen neuen Bauteilen aller Handelsstationen
            for (const auto& st : stations) {
                if (st.type != StationType::Trade) continue;
                for (const auto& part : st.parts)
                    if (part.stage == stage) SpawnSparks(Vector3Add(st.pos, Vector3Add(part.offset, {0, 1.5f, 0})), Color{255, 220, 120, 255}, 12);
            }
        }
        // Spielziel: Im Mehrspieler beginnt danach eine neue Runde, im
        // Einzelspieler ist die Partie gewonnen (weiter ins All). Ist der
        // Kartenwechsel schon frei, beginnt auch hier eine neue Runde.
        if (isServer) {
            if (ps.balance >= cfg::GOAL_POINTS) GoalReached(ps);
        } else if (ps.balance >= cfg::GOAL_POINTS && ps.orbitGoal && !simulation) {
            NextRound(ps);
        } else if (ps.balance >= cfg::GOAL_POINTS && outcome == Outcome::None) {
            outcome = Outcome::Won;
            outcomeT = 0.0f;
            SoundAt(Sfx::Victory, p.pos, 1.0f, 1.3f, ps.id);
        }
    }
    // Schlachtkarte: Trümmer aus dem Laderaum an beiden Trägerschiffen verkaufen
    if (battle && p.cargo > 0) {
        const int sale = p.cargo;
        p.cargo = 0;
        ps.balance += sale;
        ps.delivered += sale;
        ps.lastSale = sale;
        SoundAt(Sfx::Sale, p.pos, 1.0f, 0.35f, ps.id);
        if (!simulation) Notify(ps, Fmt("Trümmer verkauft: +%d Punkte", sale), Color{255, 210, 130, 255});
    }
    // Weltraumkarte: Rettungskapseln an einem der Trägerschiffe (Werft oder
    // Raumschiffsverkäufer) abliefern
    if (orbit) {
        if (Mission* m = FindMission(ps.mission))
            if (m->type == MissionType::Capsules && m->progress >= m->goal) EndMission(*m, true);
    }
    // Einzelspieler: nach jedem Andocken speichern (main.cpp). Der Server
    // speichert selbst und beachtet das Feld nicht.
    wantAutosave = !simulation;
}

void World::Undock(PlayerState& ps) {
    if (ps.dockedAt < 0) return;
    Ship* sp = PlayerShip(ps);
    const int station = ps.dockedAt;
    ps.dockedAt = -1;
    if (!sp) return;
    Ship& p = *sp;
    // Schiff zeigt beim Abdocken von der Station weg und bekommt einen
    // kleinen Schubs (6 Einheiten/s). Damit F nicht sofort wieder andockt,
    // ignoriert der Server danach kurz jede Interaktion (GameServer.cpp).
    p.yaw = YawTowards(stations[station].pos, p.pos);
    p.vel = Vector3Scale(ForwardFromYaw(p.yaw), 6.0f);
    p.docked = false;
    SoundAt(Sfx::Undock, p.pos, 1.0f, 0.0f, ps.id);
}

// Reparaturpreis für den fehlenden Schild (aufgerundet auf ganze Punkte).
// Repair/BuyUpgrade prüfen NICHT, an welcher Station der Spieler angedockt
// ist; das machen die Aufrufer (Stationsfenster: Hud.cpp/main.cpp bzw.
// GameServer::HandleDockAction): Reparatur an Handelsstationen, Aufrüsten an Werften.
int World::RepairCost(const PlayerState& ps) const {
    const Ship* p = PlayerShip(ps);
    if (!p) return 0;
    int missing = static_cast<int>(ceilf(p->maxHp - p->hp));
    return std::max(0, missing) * cfg::REPAIR_COST_PER_POINT;
}

bool World::Repair(PlayerState& ps) {
    Ship* sp = PlayerShip(ps);
    if (!sp) return false;
    Ship& p = *sp;
    int cost = RepairCost(ps);
    if (cost <= 0) return false;
    if (ps.balance >= cost) {
        ps.balance -= cost;
        p.hp = p.maxHp;
        SoundAt(Sfx::Repair, p.pos, 1.0f, 0.0f, ps.id);
        return true;
    }
    // Teilreparatur mit dem vorhandenen Geld
    int points = static_cast<int>(ps.balance / cfg::REPAIR_COST_PER_POINT);
    if (points <= 0) return false;
    ps.balance -= points * cfg::REPAIR_COST_PER_POINT;
    p.hp = std::min(p.maxHp, p.hp + points);
    SoundAt(Sfx::Repair, p.pos, 1.0f, 0.0f, ps.id);
    return true;
}

int World::UpgradeCost(const PlayerState& ps, int type) const {
    if (type < 0 || type >= cfg::UP_COUNT) return -1;
    if (ps.upgrades[type] >= ShipUpgradeMax(settings.Ship(ps.shipType), type)) return -1;
    return cfg::UPGRADE_COST[type][ps.upgrades[type]];
}

bool World::BuyUpgrade(PlayerState& ps, int type) {
    int cost = UpgradeCost(ps, type);
    if (cost < 0 || ps.balance < cost) return false;
    ps.balance -= cost;
    ps.upgrades[type]++;
    ApplyUpgrades(ps, false);
    if (const Ship* p = PlayerShip(ps)) SoundAt(Sfx::Upgrade, p->pos, 1.0f, 0.0f, ps.id);
    if (!simulation) {
        // Reihenfolge wie cfg::Upgrade (UP_SPEED, UP_ARMOR, UP_WEAPON, UP_CARGO, UP_GUNS)
        static const char* names[cfg::UP_COUNT] = {"Antrieb", "Panzerung", "Bewaffnung", "Lager", "Kanonen"};
        Notify(ps, Fmt("%s auf Stufe %d verbessert!", names[type], ps.upgrades[type]), Color{110, 240, 170, 255});
    }
    return true;
}

// Überträgt Schiffstyp und Aufrüstungsstufen auf die Werte und das Modell
// des Schiffs (Tabellen in Config.hpp, ShipSpeed/ShipArmor ... in
// GameSettings.hpp). refill = true: neues Schiff, Schild voll. Sonst bleibt ein
// Schaden erhalten; wird die Panzerung verbessert, wächst der aktuelle
// Schild um denselben Betrag wie das Maximum (der Kauf "repariert" also
// nicht, aber er schadet auch nicht). Wird das Maximum kleiner (der Betreiber
// hat den Schiffstyp geändert), sinkt der Schild höchstens auf das neue Maximum.
// Auch GameServer::RestoreProgress ruft das nach dem Laden eines Kontos auf.
void World::ApplyUpgrades(PlayerState& ps, bool refill) {
    Ship* sp = PlayerShip(ps);
    if (!sp) return;
    Ship& p = *sp;
    float oldMax = p.maxHp;
    // Typ begrenzen: er dient als Index (kommt auch aus Spielstand und Konto)
    ps.shipType = std::clamp(ps.shipType, 0, settings.ShipCount() - 1);
    const ShipType& t = settings.Ship(ps.shipType);
    p.model = ModelId(t.model);
    p.maxSpeed = ShipSpeed(t, ps.upgrades[cfg::UP_SPEED]);
    p.maxHp = ShipArmor(t, ps.upgrades[cfg::UP_ARMOR]);
    p.damage = ShipDamage(t, ps.upgrades[cfg::UP_WEAPON]);
    p.fireInterval = cfg::WEAPON_RATE[ps.upgrades[cfg::UP_WEAPON]];
    p.guns = ShipGuns(t, ps.upgrades[cfg::UP_GUNS]);
    p.cargoMax = ShipCargo(t, ps.upgrades[cfg::UP_CARGO]);
    if (refill) p.hp = p.maxHp;
    else if (p.maxHp > oldMax) p.hp += p.maxHp - oldMax;
    p.hp = std::min(p.hp, p.maxHp);
}

float World::ScannerRadius(const PlayerState& ps) const {
    return ShipScanner(settings.Ship(ps.shipType));
}

// ===========================================================================
// Skilltree (Werft). Die Stufen gehören dem Piloten (PlayerState::skills),
// nicht dem Schiff; Preise und Wirkung stehen in Config.hpp (SKILL_*).
// ===========================================================================
bool World::SkillReady(const PlayerState& ps, int skill) const {
    if (!ps.skillTree || skill < 0 || skill >= cfg::SK_COUNT) return false;
    const int need = cfg::SKILL_NEEDS[skill];
    return need < 0 || ps.skills[need] > 0;
}

int World::SkillCost(const PlayerState& ps, int skill) const {
    if (skill < 0 || skill >= cfg::SK_COUNT || ps.skills[skill] >= cfg::SKILL_MAX[skill]) return -1;
    return cfg::SKILL_COST[skill];
}

bool World::UnlockSkillTree(PlayerState& ps) {
    if (ps.skillTree || ps.balance < cfg::SKILLTREE_COST) return false;
    ps.balance -= cfg::SKILLTREE_COST;
    ps.skillTree = true;
    if (const Ship* p = PlayerShip(ps)) SoundAt(Sfx::Upgrade, p->pos, 1.0f, 0.0f, ps.id);
    if (!simulation) Notify(ps, "Skilltree freigeschaltet!", Color{110, 240, 170, 255});
    return true;
}

bool World::BuySkill(PlayerState& ps, int skill) {
    const int cost = SkillCost(ps, skill);
    if (cost < 0 || !SkillReady(ps, skill) || ps.balance < cost) return false;
    ps.balance -= cost;
    ps.skills[skill]++;
    if (const Ship* p = PlayerShip(ps)) SoundAt(Sfx::Upgrade, p->pos, 1.0f, 0.0f, ps.id);
    if (!simulation) {
        Notify(ps, cfg::SKILL_MAX[skill] == 1 ? Fmt("%s freigeschaltet!", cfg::SKILL_NAMES[skill])
                                              : Fmt("%s auf Stufe %d verbessert!", cfg::SKILL_NAMES[skill], ps.skills[skill]),
               Color{110, 240, 170, 255});
    }
    return true;
}

float World::MiningTime(const PlayerState& ps) const {
    const int lvl = std::clamp(ps.skills[cfg::SK_COLLECT], 0, cfg::SKILL_MAX[cfg::SK_COLLECT]);
    return cfg::MINING_TIME * (1.0f - cfg::SKILL_COLLECT_STEP * static_cast<float>(lvl));
}

float World::TractorRange(const PlayerState& ps) const {
    if (ps.skills[cfg::SK_TRACTOR] <= 0) return 0.0f;
    const int lvl = std::clamp(ps.skills[cfg::SK_TRACTOR_RANGE], 0, cfg::SKILL_MAX[cfg::SK_TRACTOR_RANGE]);
    return cfg::TRACTOR_RANGE * (1.0f + cfg::TRACTOR_RANGE_STEP * static_cast<float>(lvl));
}

// Faktor des NÄCHSTEN Abschusses gilt erst nach ComboKill: Der erste
// Abschuss einer Kette zählt x1, der zweite x1,25 usw. bis zum Höchstwert.
float World::ComboFactor(const PlayerState& ps) const {
    const int lvl = std::clamp(ps.skills[cfg::SK_COMBO], 0, cfg::SKILL_MAX[cfg::SK_COMBO]);
    if (lvl <= 0 || ps.comboN <= 1) return 1.0f;
    const float maxF = cfg::COMBO_MAX_BASE + cfg::COMBO_MAX_STEP * static_cast<float>(lvl - 1);
    return std::min(maxF, 1.0f + cfg::COMBO_STEP * static_cast<float>(ps.comboN - 1));
}

void World::ComboKill(PlayerState& ps) {
    if (ps.skills[cfg::SK_COMBO] <= 0) return;
    ps.comboN = (ps.comboN > 0 && ps.comboT <= cfg::COMBO_WINDOW) ? ps.comboN + 1 : 1;
    ps.comboT = 0.0f;
}

// ===========================================================================
// Raumschiffsverkäufer
// ===========================================================================
bool World::OwnsShipType(const PlayerState& ps, int type) const {
    if (ps.shipType == type) return true;
    for (const auto& o : ps.hangar)
        if (o.type == type) return true;
    return false;
}

// Gutschrift für das geflogene Schiff: TRADE_IN_PERCENT von Kaufpreis und
// allen bezahlten Aufrüstungen (UPGRADE_COST der erreichten Stufen).
int World::TradeInValue(const PlayerState& ps) const {
    long long value = settings.Ship(ps.shipType).cost;
    for (int u = 0; u < cfg::UP_COUNT; ++u)
        for (int l = 0; l < ps.upgrades[u] && l < cfg::UPGRADE_LEVELS; ++l) value += cfg::UPGRADE_COST[u][l];
    return static_cast<int>(value * cfg::TRADE_IN_PERCENT / 100);
}

int World::ShipPrice(const PlayerState& ps, int type, bool tradeIn) const {
    if (type < 0 || type >= settings.ShipCount() || !settings.Ship(type).forSale || OwnsShipType(ps, type)) return -1;
    return settings.Ship(type).cost - (tradeIn ? TradeInValue(ps) : 0);
}

// Neues Schiff kaufen. tradeIn = altes Schiff in Zahlung geben (es ist dann
// weg), sonst wird es geparkt (hangar) und kann an der Handelsstation wieder
// gewählt werden. Das neue Schiff beginnt ohne Aufrüstungen und mit vollem
// Schild. Die Ladung wird umgeladen, soweit sie ins neue Lager passt.
bool World::BuyShip(PlayerState& ps, int type, bool tradeIn) {
    Ship* sp = PlayerShip(ps);
    if (!sp) return false;
    const int cost = ShipPrice(ps, type, tradeIn);
    if (type < 0 || type >= settings.ShipCount() || !settings.Ship(type).forSale || OwnsShipType(ps, type) || ps.balance < cost)
        return false;
    ps.balance -= cost;
    if (!tradeIn) {
        OwnedShip old;
        old.type = ps.shipType;
        for (int u = 0; u < cfg::UP_COUNT; ++u) old.upgrades[u] = ps.upgrades[u];
        old.hp = sp->hp;
        ps.hangar.push_back(old);
    }
    ps.shipType = type;
    for (int& u : ps.upgrades) u = 0;
    ApplyUpgrades(ps, true);
    sp->cargo = std::min(sp->cargo, sp->cargoMax);
    SoundAt(Sfx::Upgrade, sp->pos, 1.0f, 0.0f, ps.id);
    if (!simulation) Notify(ps, Fmt("Neues Schiff: %s", settings.Ship(type).name.c_str()), Color{150, 255, 90, 255});
    return true;
}

// Zum geparkten Schiff dieses Typs wechseln; das bisherige wird geparkt.
bool World::SwitchShip(PlayerState& ps, int type) {
    Ship* sp = PlayerShip(ps);
    if (!sp || type == ps.shipType) return false;
    auto it = std::find_if(ps.hangar.begin(), ps.hangar.end(), [&](const OwnedShip& o) { return o.type == type; });
    if (it == ps.hangar.end()) return false;
    OwnedShip next = *it;
    it->type = ps.shipType;
    for (int u = 0; u < cfg::UP_COUNT; ++u) it->upgrades[u] = ps.upgrades[u];
    it->hp = sp->hp;
    ps.shipType = next.type;
    for (int u = 0; u < cfg::UP_COUNT; ++u) ps.upgrades[u] = std::clamp(next.upgrades[u], 0, cfg::UPGRADE_MAX[u]);
    ApplyUpgrades(ps, true);
    if (next.hp > 0.0f) sp->hp = std::min(next.hp, sp->maxHp);
    sp->cargo = std::min(sp->cargo, sp->cargoMax);
    SoundAt(Sfx::Upgrade, sp->pos, 1.0f, 0.0f, ps.id);
    if (!simulation) Notify(ps, Fmt("Schiff gewechselt: %s", settings.Ship(next.type).name.c_str()), Color{150, 255, 90, 255});
    return true;
}

void World::GoalReached(PlayerState& ps) {
    // Mehrspieler: Ziel erreicht -> Eintrag in die Bestenliste, dann beginnt das
    // Ziel von vorn. Das Schiff behält seine Aufrüstungen (nächste Runde).
    goals.push_back({ps.id, ps.roundTime, ps.round});
    ++ps.goals;
    Notify(ps, Fmt("ZIEL ERREICHT! Runde %d geschafft.", ps.round), Color{110, 240, 170, 255});
    Notify(ps, "Neue Runde: Dein Schiff behält seine Aufrüstungen.", Color{200, 220, 255, 255});
    if (const Ship* p = PlayerShip(ps)) SoundAt(Sfx::Victory, p->pos, 1.0f, 1.3f, ps.id);
    ps.balance = 0;
    ps.round++;
    ps.roundTime = 0.0f;
}

void World::PlayerShipLost(Ship& s) {
    // Mehrspieler: Das Schiff ist aufgeschlagen. Der Spieler bekommt nach kurzer
    // Zeit ein neues Schiff und fängt mit seinem Fortschritt von vorne an.
    PlayerState* ps = FindPlayer(s.playerId);
    if (!ps) return;
    ++ps->deaths;
    if (ps->lives > 1) {
        // Noch Leben übrig: Kontostand und Aufrüstungen bleiben.
        --ps->lives;
        ps->mining = false;
        ps->scanOn = false;
        ps->dockedAt = -1;
        Notify(*ps, Fmt("Leben verloren! Noch %d übrig.", ps->lives), Color{255, 170, 120, 255});
    } else {
        ResetProgress(*ps);   // setzt auch die Leben zurück
        Notify(*ps, "Alle Leben verbraucht: Dein Fortschritt beginnt von vorn.", Color{255, 110, 90, 255});
    }
    ps->respawnT = cfg::MP_RESPAWN_TIME;
    ps->shipId = -1;
}

// ===========================================================================
// Missionen
//
// Mini-Missionen gibt es im Einzelspieler und auf dem Server. Der Client
// bekommt Angebote, die eigene Mission, Markierungen und den Funkspruch mit
// jedem Snapshot (SnapMe) und baut daraus missions/persons nach.
// Neue Angebote entstehen ohne Zufall (immer die Art, die gerade am
// seltensten auf der Karte ist). Ohne angenommene Mission bleibt die
// Zufallsfolge des Einzelspielers dadurch unverändert (siehe Dateikopf);
// gewürfelt wird erst beim Annehmen (Orte, Ziel des Konvois).
// ===========================================================================
namespace {
// Liegt p in der Schutzzone einer Station (wie InsideSafeZone in Ai.cpp)?
bool NearAnyStation(const std::vector<Station>& stations, Vector3 p, float r) {
    for (const auto& st : stations)
        if (Dist2D(p, st.pos) < r) return true;
    return false;
}

// Punkt auf der Karte halten (mit Abstand zum Rand; half = halbe Kantenlänge)
Vector3 ClampToMap(Vector3 p, float margin, float half = cfg::WORLD_HALF) {
    const float lim = half - margin;
    return {Clamp(p.x, -lim, lim), 0.0f, Clamp(p.z, -lim, lim)};
}
} // namespace

bool World::MissionOnMap(int type) const {
    if (type < 0 || type >= cfg::MISSION_TYPE_COUNT) return false;
    const MissionType t = static_cast<MissionType>(type);
    if (t == MissionType::Container && isServer) return false;   // Container gibt es vorerst nur im Einzelspieler
    if (battle) return t == MissionType::Capsules || t == MissionType::Container;
    return cfg::MISSIONS[type].orbit == orbit;
}

int World::MissionSlots() const {
    if (simulation) return 0;   // Autopilot und Menü-Hintergrund spielen keine Missionen
    return settings.missions;   // Einzelspieler: Standardwert cfg::MISSION_SLOTS
}

Mission* World::FindMission(int id) {
    for (auto& m : missions) if (m.id == id) return &m;
    return nullptr;
}
const Mission* World::FindMission(int id) const {
    for (const auto& m : missions) if (m.id == id) return &m;
    return nullptr;
}

// Funkspruch unten rechts (Hud.cpp). Phasen ohne Untertitel zeigen nichts.
void World::Cue(PlayerState& ps, MissionType t, int phase) {
    const int k = static_cast<int>(t);
    if (cfg::MISSIONS[k].subtitle[phase][0] == '\0') return;
    ps.cue = k * 3 + phase;
    ps.cueT = cfg::CUE_TIME;
}

// Angebot annehmen. Je nach Art entstehen sofort die Personen, die drei
// Missionspiraten oder der Konvoi (drei Frachter an der Station, an der
// angenommen wurde).
bool World::AcceptMission(PlayerState& ps, int type) {
    const Ship* sp = PlayerShip(ps);
    if (!sp || ps.mission >= 0 || !MissionOnMap(type)) return false;
    // Asteroiden und Versorgungsfrachter brauchen die Raumstation (nach einer
    // Explosion kommt bald eine neue)
    const MissionType mt = static_cast<MissionType>(type);
    if ((mt == MissionType::Asteroids || mt == MissionType::Supply) && spaceStations.empty()) {
        Notify(ps, "Ohne Raumstation geht das nicht. Warte auf die neue Station.", Color{255, 140, 110, 255});
        return false;
    }
    // Container kapern braucht die Traktor-Kupplung (Skilltree)
    if (mt == MissionType::Container && ps.skills[cfg::SK_COUPLING] <= 0) {
        Notify(ps, "Dafür brauchst du die Traktor-Kupplung (Werft, Reiter Ressourcen).", Color{255, 140, 110, 255});
        return false;
    }
    // Position merken: push_back in ships (unten) kann sp ungültig machen.
    const Vector3 shipPos = sp->pos;
    auto it = std::find_if(missions.begin(), missions.end(),
                           [&](const Mission& m) { return m.owner < 0 && static_cast<int>(m.type) == type; });
    if (it == missions.end()) return false;
    Mission& m = *it;
    m.owner = ps.id;
    m.progress = 0;
    m.goal = cfg::MISSION_GOAL;
    ps.mission = m.id;
    switch (m.type) {
        case MissionType::Persons:
        case MissionType::Capsules: {
            // Die Personen stehen beieinander (bis 40 Einheiten um einen
            // Treffpunkt), weit weg von Stationen und vom Spieler. Die
            // Rettungskapseln treiben ebenso, aber nicht über der Raumstation
            // (die steht nicht in stations).
            Vector3 c = RandomFreePos(cfg::STATION_SAFE_RADIUS + 40.0f, 60.0f);
            for (int k = 0; k < 20 && !spaceStations.empty() && Dist2D(c, spaceStations[0].pos) < spaceStations[0].r + 70.0f; ++k)
                c = RandomFreePos(cfg::STATION_SAFE_RADIUS + 40.0f, 60.0f);
            const bool capsule = m.type == MissionType::Capsules;
            for (int i = 0; i < m.goal; ++i) {
                Person pe;
                pe.id = nextMissionId++;
                pe.mission = m.id;
                pe.owner = ps.id;
                pe.pos = ClampToMap({c.x + Rand(-40, 40), 0.0f, c.z + Rand(-40, 40)}, 10.0f, fieldHalf);
                pe.yaw = Rand(0, 2 * PI);
                pe.model = capsule ? (i % 2 == 0 ? mdl.capsuleA : mdl.capsuleB) : (i % 2 == 0 ? mdl.astronautA : mdl.astronautB);
                persons.push_back(pe);
            }
            break;
        }
        case MissionType::Asteroids:
            // Die Asteroiden kommen erst nach dem Abdocken (UpdateMissions)
            m.t = 0.0f;
            m.waves = 0;
            m.alive = 0;
            break;
        case MissionType::Pirates: {
            // Drei eigene Piraten (auch wenn der Server keine Gegner hat) in
            // einem Gebiet bis 30 Einheiten um einen Ort weit weg vom Spieler.
            const Vector3 c = RandomFreePos(cfg::STATION_SAFE_RADIUS + 40.0f, 80.0f);
            for (int i = 0; i < m.goal; ++i) {
                Ship s = MakeShip(ShipKind::Pirate, ClampToMap({c.x + Rand(-30, 30), 0.0f, c.z + Rand(-30, 30)}, 10.0f));
                s.ai = AiState::Wander;
                s.waypoint = s.pos;
                s.mission = m.id;
                ships.push_back(s);
            }
            break;
        }
        case MissionType::Convoy:
        case MissionType::Supply: {
            // Start: die Handelsstation, an der angenommen wurde; Ziel: eine
            // zufällige andere Station. Versorgungsfrachter (Weltraumkarte):
            // vom Trägerschiff des Raumschiffsverkäufers zur Raumstation.
            const int from = ps.dockedAt >= 0 ? ps.dockedAt
                                              : std::max(0, NearestStation(shipPos, orbit ? StationType::Dealer : StationType::Trade));
            const Vector3 a = stations[from].pos;
            Vector3 b{};
            if (m.type == MissionType::Supply) {
                b = {spaceStations[0].pos.x, 0.0f, spaceStations[0].pos.z};
            } else {
                std::vector<int> others;
                for (int i = 0; i < static_cast<int>(stations.size()); ++i)
                    if (i != from) others.push_back(i);
                const int to = others.empty() ? from : others[RandInt(0, static_cast<int>(others.size()) - 1)];
                b = stations[to].pos;
            }
            // Umweg: beide Stationen um CONVOY_DETOUR zur Seite versetzt
            // (a -> a' -> b' -> b). Gewählt wird die Seite, die auf der Karte
            // bleibt und weniger Schutzzonen berührt, sonst zufällig.
            Vector3 dir = Vector3Subtract(b, a);
            dir = Vector3Length(dir) > 0.1f ? Vector3Normalize(dir) : Vector3{1, 0, 0};
            const Vector3 n{-dir.z, 0.0f, dir.x};
            auto badness = [&](float sgn) {
                int bad = 0;
                for (Vector3 q : {a, b}) {
                    const Vector3 p = Vector3Add(q, Vector3Scale(n, sgn * cfg::CONVOY_DETOUR));
                    if (fabsf(p.x) > cfg::WORLD_HALF - 20.0f || fabsf(p.z) > cfg::WORLD_HALF - 20.0f) bad += 10;
                    if (NearAnyStation(stations, p, cfg::STATION_SAFE_RADIUS + 10.0f)) ++bad;
                }
                return bad;
            };
            const int left = badness(1.0f), right = badness(-1.0f);
            const float sgn = left < right ? 1.0f : (right < left ? -1.0f : (Rand(0, 1) < 0.5f ? 1.0f : -1.0f));
            const Vector3 off = Vector3Scale(n, sgn * cfg::CONVOY_DETOUR);
            m.route = {ClampToMap(Vector3Add(a, off), 20.0f), ClampToMap(Vector3Add(b, off), 20.0f), b};
            m.alive = m.goal;
            m.leg = 0;
            m.t = 0.0f;
            m.waves = 0;
            // Die Frachter stehen nebeneinander 18 Einheiten vor der Station,
            // mit der Nase zum ersten Wegpunkt.
            const Vector3 out = Vector3Normalize(Vector3Subtract(m.route[0], a));
            const Vector3 side{-out.z, 0.0f, out.x};
            for (int i = 0; i < m.goal; ++i) {
                const Vector3 p = Vector3Add(Vector3Add(a, Vector3Scale(out, 18.0f)), Vector3Scale(side, (i - 1) * 5.0f));
                Ship s = MakeShip(ShipKind::Convoy, p);
                s.yaw = YawTowards(a, m.route[0]);
                s.mission = m.id;
                ships.push_back(s);
            }
            break;
        }
        case MissionType::Container:
            m.goal = 1;
            StartContainerMission(m, shipPos);
            break;
    }
    Notify(ps, Fmt("Mission angenommen: %s", cfg::MISSIONS[type].name), Color{255, 230, 120, 255});
    Cue(ps, m.type, 0);
    SoundAt(Sfx::Upgrade, shipPos, 1.0f, 0.0f, ps.id);
    return true;
}

void World::FailMission(PlayerState& ps, bool notify) {
    Mission* m = FindMission(ps.mission);
    if (m && m->owner == ps.id) EndMission(*m, false, notify);
    ps.mission = -1;
    ps.markers.clear();
}

// Mission beendet. Erfüllt: Belohnung sofort aufs Konto (Weltraumkarte: über
// OrbitPay, das auch das Ziel prüft), die Mission verschwindet und nach
// cfg::MISSION_RESPAWN kommt ein neues Angebot.
// Gescheitert: Sie wird wieder zum Angebot. Übrige Missionsschiffe (Piraten,
// Frachter) ziehen ab, d. h. sie verschwinden ohne Wrack, Personen,
// Rettungskapseln und Missions-Asteroiden ebenso. So bleiben auch auf einem
// Server ohne Gegner keine Piraten zurück. Die Asteroiden werden nur als tot
// markiert (UpdateOrbit räumt sie weg), damit keine Schleife über
// asteroids ins Leere läuft.
// Achtung: m ist danach ungültig (missions wird verändert).
void World::EndMission(Mission& m, bool success, bool notify) {
    const int id = m.id;
    const MissionType type = m.type;
    const cfg::MissionDef& def = cfg::MISSIONS[static_cast<int>(type)];
    for (auto& s : ships) {
        if (s.mission != id) continue;
        s.mission = -1;
        if (!s.crashing) {
            s.dead = true;
            s.hidden = true;
        }
    }
    persons.erase(std::remove_if(persons.begin(), persons.end(), [&](const Person& pe) { return pe.mission == id; }),
                  persons.end());
    pods.erase(std::remove_if(pods.begin(), pods.end(), [&](const CargoPod& pod) { return pod.mission == id; }), pods.end());
    for (Asteroid& a : asteroids) {
        if (a.mission != id) continue;
        a.mission = -1;
        a.dead = true;
    }
    if (PlayerState* ps = FindPlayer(m.owner)) {
        ps->mission = -1;
        ps->markers.clear();
        if (Ship* own = PlayerShip(*ps)) own->towSpeed = 1.0f;   // Container abgekoppelt
        if (success) {
            Cue(*ps, type, 1);
            if (const Ship* p = PlayerShip(*ps)) SoundAt(Sfx::Sale, p->pos, 1.0f, 0.2f, ps->id);
            if (orbit) {
                OrbitPay(*ps, def.reward, Fmt("MISSION ERFÜLLT: %s  +%d Punkte", def.name, def.reward));
            } else {
                ps->balance += def.reward;
                Notify(*ps, Fmt("MISSION ERFÜLLT: %s  +%d Punkte", def.name, def.reward), Color{110, 240, 170, 255});
            }
        } else if (notify) {
            Notify(*ps, Fmt("MISSION GESCHEITERT: %s", def.name), Color{255, 110, 90, 255});
            Cue(*ps, type, 2);
            if (const Ship* p = PlayerShip(*ps)) SoundAt(Sfx::Denied, p->pos, 1.0f, 0.0f, ps->id);
        }
    }
    if (success) {
        missions.erase(std::remove_if(missions.begin(), missions.end(), [&](const Mission& x) { return x.id == id; }),
                       missions.end());
        missionSpawnT = cfg::MISSION_RESPAWN;
    } else {
        m = Mission{};
        m.id = id;
        m.type = type;
    }
}

// Person bzw. Rettungskapsel einsammeln (Taste F, InteractTarget kind 6):
// sofort, ohne Abbauzeit, sie belegt kein Lager.
void World::CollectPerson(PlayerState& ps, int personId) {
    auto it = std::find_if(persons.begin(), persons.end(), [&](const Person& pe) { return pe.id == personId && pe.owner == ps.id; });
    if (it == persons.end()) return;
    const Vector3 pos = it->pos;
    Mission* m = FindMission(it->mission);
    persons.erase(it);
    SoundAt(Sfx::Discover, pos, 1.0f, 0.0f, ps.id);
    SpawnSparks({pos.x, 1.0f, pos.z}, Color{255, 230, 90, 255}, 14);
    if (!m) return;
    ++m->progress;
    const bool capsule = m->type == MissionType::Capsules;
    if (m->progress >= m->goal)
        Notify(ps, capsule ? "Alle Rettungskapseln an Bord! Bring sie zu einem Trägerschiff." : "Alle Personen an Bord! Bring sie zu einer Handelsstation.",
               Color{255, 230, 120, 255});
    else
        Notify(ps, Fmt(capsule ? "Rettungskapsel geborgen (%d/%d)" : "Person eingesammelt (%d/%d)", m->progress, m->goal), Color{255, 230, 120, 255});
}

// Ein Missionsschiff wurde abgeschossen (Schild 0, DamageShip). Piraten der
// Mission "Piraten abschießen" zählen, egal wer sie erwischt hat.
void World::MissionShipDown(const Ship& s) {
    Mission* m = FindMission(s.mission);
    if (!m) return;
    PlayerState* ps = FindPlayer(m->owner);
    if (m->type == MissionType::Pirates && s.faction == Faction::Pirate) {
        ++m->progress;
        if (ps && m->progress < m->goal)
            Notify(*ps, Fmt("Missionspirat abgeschossen (%d/%d)", m->progress, m->goal), Color{255, 210, 130, 255});
    } else if (m->type == MissionType::Container && s.kind == ShipKind::Freighter) {
        ContainerDrop(s);
    } else if (s.kind == ShipKind::Convoy && ps) {
        Notify(*ps, m->type == MissionType::Supply ? "Ein Versorgungsfrachter wurde zerstört!" : "Ein Frachter des Konvois wurde zerstört!",
               Color{255, 140, 110, 255});
    }
}

// Piratenwelle gegen den Konvoi: zwei Piraten 55 Einheiten vor dem Konvoi
// (Richtung nächster Wegpunkt), etwas zur Seite versetzt. Liegt der Ort in
// einer Schutzzone, kommen sie von hinten. Sie greifen sofort einen Frachter an.
void World::SpawnConvoyWave(Mission& m) {
    Vector3 c{};
    int n = 0, target = -1;
    for (const auto& s : ships) {
        if (s.mission != m.id || s.kind != ShipKind::Convoy || s.dead || s.crashing) continue;
        c = Vector3Add(c, s.pos);
        ++n;
        target = s.id;
    }
    ++m.waves;
    if (n == 0) return;
    c = Vector3Scale(c, 1.0f / static_cast<float>(n));
    Vector3 dir = Vector3Subtract(m.route[std::min<int>(m.leg, static_cast<int>(m.route.size()) - 1)], c);
    dir.y = 0.0f;
    dir = Vector3Length(dir) > 0.1f ? Vector3Normalize(dir) : Vector3{0, 0, -1};
    const Vector3 side{-dir.z, 0.0f, dir.x};
    for (int i = 0; i < 2; ++i) {
        const Vector3 jitter = Vector3Scale(side, Rand(-25, 25));
        Vector3 p = ClampToMap(Vector3Add(Vector3Add(c, Vector3Scale(dir, 55.0f)), jitter), 10.0f);
        if (NearAnyStation(stations, p, cfg::STATION_SAFE_RADIUS + 6.0f))
            p = ClampToMap(Vector3Add(Vector3Subtract(c, Vector3Scale(dir, 55.0f)), jitter), 10.0f);
        Ship s = MakeShip(ShipKind::Pirate, p);
        s.mission = m.id;
        s.ai = AiState::Attack;
        s.targetShip = target;
        s.aggroT = 30.0f;
        s.yaw = YawTowards(p, c);
        ships.push_back(s);
    }
    if (PlayerState* ps = FindPlayer(m.owner))
        Notify(*ps, m.type == MissionType::Supply ? "Piraten greifen die Versorgungsfrachter an!" : "Piraten greifen den Konvoi an!",
               Color{255, 140, 110, 255});
}

// Ein Schritt für alle Missionen (aus Update): Angebote auffüllen, laufende
// Missionen prüfen (erfüllt? gescheitert?), Markierungen für die Minikarte
// sammeln, Konvoi weiterleiten und Piratenwellen starten, Funksprüche ablaufen lassen.
void World::UpdateMissions(float dt) {
    // Angebote: zu viele (Einstellung verkleinert) -> überzählige Angebote
    // streichen; zu wenige -> neue, sobald die Wartezeit um ist.
    const int slots = MissionSlots();
    for (int i = static_cast<int>(missions.size()) - 1; i >= 0 && static_cast<int>(missions.size()) > slots; --i)
        if (missions[i].owner < 0) missions.erase(missions.begin() + i);
    missionSpawnT = std::max(-1.0f, missionSpawnT - dt);
    while (static_cast<int>(missions.size()) < slots && missionSpawnT <= 0.0f) {
        // nur Arten dieser Karte (MissionOnMap)
        int count[cfg::MISSION_TYPE_COUNT] = {};
        for (const auto& m : missions) ++count[static_cast<int>(m.type)];
        int type = -1;
        for (int t = 0; t < cfg::MISSION_TYPE_COUNT; ++t)
            if (MissionOnMap(t) && (type < 0 || count[t] < count[type])) type = t;
        if (type < 0) break;
        Mission m;
        m.id = nextMissionId++;
        m.type = static_cast<MissionType>(type);
        missions.push_back(m);
    }

    // Laufende Missionen. Beendet wird erst nach der Schleife (EndMission
    // verändert missions).
    std::vector<std::pair<int, bool>> ended;   // (Mission-ID, erfüllt?)
    for (auto& m : missions) {
        if (m.owner < 0) continue;
        PlayerState* ps = FindPlayer(m.owner);
        if (!ps) { ended.push_back({m.id, false}); continue; }   // Absicherung; RemovePlayer gibt sie schon frei
        ps->markers.clear();
        switch (m.type) {
            case MissionType::Persons:
            case MissionType::Capsules:
                for (const auto& pe : persons)
                    if (pe.mission == m.id) ps->markers.push_back({0, pe.pos});
                break;
            case MissionType::Asteroids: {
                // Die Asteroiden kommen nacheinander, solange der Auftraggeber
                // unterwegs ist (wie der Konvoi). Zerstörte zählt DamageAsteroid
                // mit (progress). Fehlt einer, der weder zerstört noch unterwegs
                // ist, hat er die Station getroffen (oder sie ist explodiert).
                const bool go = ps->dockedAt < 0 && PlayerAlive(*ps);
                m.hold = !go;
                int alive = 0;
                for (const Asteroid& a : asteroids) {
                    if (a.mission != m.id || a.dead) continue;
                    ++alive;
                    ps->markers.push_back({1, a.pos});
                }
                m.alive = alive;
                if (m.progress >= m.goal) {
                    ended.push_back({m.id, true});
                    break;
                }
                if (m.waves > m.progress + alive || spaceStations.empty()) {
                    ended.push_back({m.id, false});
                    break;
                }
                if (go) {
                    m.t += dt;
                    if (m.waves < m.goal && m.t >= static_cast<float>(m.waves) * cfg::ORBIT_MISSION_ASTEROID_GAP) {
                        SpawnAsteroid(m.id);
                        ++m.waves;
                    }
                }
                break;
            }
            case MissionType::Pirates: {
                int alive = 0;
                for (const auto& s : ships) {
                    if (s.mission != m.id || s.dead || s.crashing) continue;
                    ++alive;
                    ps->markers.push_back({1, s.pos});
                }
                if (m.progress >= m.goal) ended.push_back({m.id, true});
                else if (alive + m.progress < m.goal) {
                    // Absicherung: fehlt ein Missionspirat (z. B. vom Server
                    // entfernt), kommt ein neuer irgendwo draußen.
                    Ship s = MakeShip(ShipKind::Pirate, RandomFreePos(cfg::STATION_SAFE_RADIUS + 25.0f, 70.0f));
                    s.ai = AiState::Wander;
                    s.waypoint = s.pos;
                    s.mission = m.id;
                    ships.push_back(s);
                }
                break;
            }
            case MissionType::Convoy:
            case MissionType::Supply: {
                // Der Konvoi wartet, solange sein Auftraggeber angedockt ist
                // oder kein Schiff hat (Mehrspieler: läuft die Welt weiter).
                const bool go = ps->dockedAt < 0 && PlayerAlive(*ps);
                m.hold = !go;
                Vector3 c{};
                int alive = 0;
                for (const auto& s : ships) {
                    if (s.mission != m.id || s.dead || s.crashing) continue;
                    ps->markers.push_back({s.kind == ShipKind::Convoy ? 2 : 1, s.pos});
                    if (s.kind != ShipKind::Convoy) continue;
                    c = Vector3Add(c, s.pos);
                    ++alive;
                }
                m.alive = alive;
                if (alive == 0) {
                    // Alle angekommen oder zerstört: erfüllt, wenn wenigstens einer durchkam
                    ended.push_back({m.id, m.progress > 0});
                    break;
                }
                // Nächster Wegpunkt, sobald die Mitte des Konvois nah genug ist
                c = Vector3Scale(c, 1.0f / static_cast<float>(alive));
                if (m.leg < static_cast<int>(m.route.size()) - 1 && Dist2D(c, m.route[m.leg]) < 8.0f) ++m.leg;
                if (go) {
                    m.t += dt;
                    if (m.waves < 2 && m.t >= cfg::CONVOY_WAVES[m.waves]) SpawnConvoyWave(m);
                }
                break;
            }
            case MissionType::Container:
                UpdateContainerMission(m, *ps, dt, ended);   // Battle.cpp
                break;
        }
    }
    for (const auto& [id, success] : ended)
        if (Mission* m = FindMission(id)) EndMission(*m, success);
}

// ===========================================================================
// Kampf
// ===========================================================================
// Ein Schuss nach vorn. Spieler schießen genau geradeaus, KI-Schiffe streuen
// um bis zu ±0,045 rad (±2,6 Grad), damit sie nicht jeden Schuss treffen.
// Das Geschoss startet 1,5 vor der Schiffsmitte, abwechselnd aus der linken
// und rechten Kanone (±0,55 zur Seite), fliegt waagerecht und übernimmt 40 %
// der Schiffsgeschwindigkeit.
void World::FireBullet(Ship& s) {
    // Tarnschiff (Alien-Station): Wer schießt, ist kurz zu sehen
    if ((alien || battle) && s.kind == ShipKind::Elite) s.decloakT = cfg::ALIEN_DECLOAK_TIME;
    Vector3 fwd = ForwardFromYaw(s.yaw);
    float spread = s.kind == ShipKind::Player ? 0.0f : Rand(-0.045f, 0.045f);
    Vector3 side{fwd.z, 0.0f, -fwd.x};
    // Links/rechts im Wechsel. Achtung: static = EIN Zähler für alle Schiffe
    // und alle World-Objekte, der auch über NewGame hinweg weiterläuft. Bei
    // mehreren Schiffen wechseln die Seiten daher nicht streng pro Schiff.
    static int toggle = 0;
    toggle ^= 1;
    // Mehrere Kanonen (Upgrade): alle schießen gleichzeitig. Je Kanone ein
    // seitlicher Versatz und ein Winkel in Grad (gleiches Vorzeichen = nach
    // außen): 2 parallel, 3 = Mitte und ±GUN_ANGLE_INNER, 4 = zwei parallel
    // und ±GUN_ANGLE_INNER, 5 = Mitte, ±GUN_ANGLE_INNER und ±GUN_ANGLE_OUTER.
    // Mit einer Kanone wie bisher abwechselnd links und rechts.
    struct Gun {
        float side, angle;
    };
    constexpr float in = cfg::GUN_ANGLE_INNER, out = cfg::GUN_ANGLE_OUTER;
    static constexpr Gun LAYOUT[cfg::MAX_GUNS][cfg::MAX_GUNS] = {
        {{0.0f, 0.0f}},
        {{-0.55f, 0.0f}, {0.55f, 0.0f}},
        {{0.0f, 0.0f}, {-0.55f, -in}, {0.55f, in}},
        {{-0.55f, 0.0f}, {0.55f, 0.0f}, {-1.1f, -in}, {1.1f, in}},
        {{0.0f, 0.0f}, {-0.55f, -in}, {0.55f, in}, {-1.1f, -out}, {1.1f, out}},
    };
    const int n = std::clamp(s.guns, 1, cfg::MAX_GUNS);
    for (int i = 0; i < n; ++i) {
        const Gun& g = LAYOUT[n - 1][i];
        const float sideOffset = n == 1 ? (toggle ? 0.55f : -0.55f) : g.side;
        Vector3 dir = ForwardFromYaw(s.yaw + spread + g.angle * DEG2RAD);
        Bullet b;
        b.pos = Vector3Add(s.pos, Vector3Add(Vector3Scale(fwd, 1.5f), Vector3Scale(side, sideOffset)));
        b.pos.y = s.pos.y + 0.25f;
        b.vel = Vector3Add(Vector3Scale(dir, cfg::BULLET_SPEED), Vector3Scale(s.vel, 0.4f));
        b.vel.y = 0.0f;
        b.life = cfg::BULLET_LIFE;
        b.damage = s.damage;
        b.faction = s.faction;
        b.ownerId = s.id;
        b.ownerPlayer = s.playerId;
        bullets.push_back(b);
    }
    // sourceShip = s.id: Der Server schickt den Ton eines Spielerschusses
    // nicht an den Schützen selbst; dessen Client spielt ihn schon beim
    // Tastendruck ab (Vorhersage).
    SoundAt(s.kind == ShipKind::Player ? Sfx::PlayerShot : Sfx::EnemyShot, s.pos, 1.0f, 0.0f, -1, s.id);
}

// Geschütztürme der Stationen: schießen nur auf Piraten (nicht auf
// Händler, auch nicht auf wütende). Handelsstationen bekommen mit jeder
// Ausbaustufe weitere Türme (Turret::stage), Werften haben immer nur ihre
// Grundausstattung.
void World::UpdateTurrets(float dt) {
    for (auto& st : stations) {
        int stage = st.type == StationType::Trade ? StationStage() : 0;
        for (auto& tu : st.turrets) {
            if (tu.stage > stage) continue;
            tu.cd -= dt;
            Vector3 wp = Vector3Add(st.pos, tu.offset);
            Ship* best = nullptr;
            float bestD = cfg::TURRET_RANGE;
            for (auto& s : ships) {
                if (s.dead || s.crashing || s.hidden || s.faction != Faction::Pirate || Cloaked(s)) continue;
                float d = Dist2D(s.pos, wp);
                if (d < bestD) { bestD = d; best = &s; }
            }
            if (!best) continue;
            // Vorhalt: dorthin zielen, wo der Pirat sein wird, wenn das
            // Geschoss ankommt (Flugzeit = Abstand / Geschossgeschwindigkeit).
            // Der Turm dreht sich höchstens 4 rad/s und schießt erst, wenn er
            // bis auf 0,15 rad (~9 Grad) ausgerichtet ist.
            Vector3 lead = Vector3Add(best->pos, Vector3Scale(best->vel, bestD / cfg::BULLET_SPEED));
            float want = YawTowards(wp, lead);
            float diff = AngleDiff(tu.yaw, want);
            tu.yaw += Clamp(diff, -4.0f * dt, 4.0f * dt);
            if (tu.cd <= 0.0f && fabsf(diff) < 0.15f) {
                // Turm: knapp 2 Schuss pro Sekunde, 14 Schaden (ein normaler
                // Pirat der Stufe 0 ist nach 3 Treffern erledigt).
                tu.cd = 0.55f;
                Bullet b;
                // Abschuss aus Rohrhöhe 1,4 schräg nach oben zum Schiff (als
                // einzige Geschosse nicht waagerecht), 1,2 vor dem Turm.
                b.pos = {wp.x, 1.4f, wp.z};
                Vector3 dir = Vector3Normalize(Vector3Subtract({lead.x, best->pos.y, lead.z}, b.pos));
                b.pos = Vector3Add(b.pos, Vector3Scale(dir, 1.2f));
                b.vel = Vector3Scale(dir, cfg::BULLET_SPEED);
                b.life = cfg::TURRET_RANGE / cfg::BULLET_SPEED + 0.2f;   // reicht etwas über die Turmreichweite hinaus
                b.damage = 14.0f;
                b.faction = Faction::Neutral;
                b.ownerId = -1;
                bullets.push_back(b);
                SoundAt(Sfx::TurretShot, wp);
            }
        }
    }
}

// Geschosse bewegen und Treffer prüfen. Geprüft wird nur die Position am
// Ende jedes Schritts. Das reicht, solange ein Geschoss pro Schritt weniger
// weit fliegt als der Trefferdurchmesser (2 * 1,7 = 3,4): Server 55/30 ≈ 1,8,
// Einzelspieler höchstens 55/20 = 2,75 (main.cpp begrenzt dt auf 1/20 s).
// Ein Geschoss trifft höchstens ein Schiff (break) und verschwindet dann.
void World::UpdateBullets(float dt) {
    for (auto& b : bullets) {
        b.pos = Vector3Add(b.pos, Vector3Scale(b.vel, dt));
        b.life -= dt;
        if (b.life <= 0) continue;
        // Geschoss einer Figur: trifft Figuren der anderen Fraktion (geprüft
        // wird die Strecke dieses Schritts, sonst flöge es mit über 1 m je
        // Schritt durch die schmale Figur hindurch), endet am Boden oder an
        // einem Hindernis (Funken). Schiffe trifft es nicht.
        // Friendly Fire (Server-Einstellung): auch Figuren anderer SG-Teams,
        // das eigene Team nie.
        if (b.ground) {
            const Vector3 from = Vector3Subtract(b.pos, Vector3Scale(b.vel, dt));
            PlayerState* shooter = nullptr;
            bool shooterKnown = false;
            auto otherTeam = [&](const Trooper& t) {
                if (!settings.friendlyFire || b.faction != Faction::Player) return false;
                if (!shooterKnown) {
                    shooter = PlayerOfTrooper(FindTrooper(b.ownerTrooper));
                    shooterKnown = true;
                }
                const PlayerState* victim = PlayerOfTrooper(&t);
                return shooter && victim && !SameTeam(*shooter, *victim);
            };
            for (auto& t : troopers) {
                if (t.down || t.id == b.ownerTrooper || (t.faction == b.faction && !otherTeam(t)) ||
                    !SegmentHitsTrooper(from, b.pos, t))
                    continue;
                b.life = 0.0f;
                SpawnSparks(b.pos, b.faction == Faction::Player ? Color{255, 200, 90, 255} : Color{255, 90, 80, 255}, 5);
                DamageTrooper(t, b);
                break;
            }
            if (b.life <= 0.0f) continue;
            // Knapp vorbei: KI-Figuren der anderen Seite merken, dass auf sie
            // geschossen wird (Ai.cpp, NoticeShooter: in Deckung gehen)
            for (auto& t : troopers)
                if (t.playerId < 0 && !t.down && t.faction != b.faction && SegmentNearTrooper(from, b.pos, t, 1.0f))
                    NoticeShooter(t, b.ownerTrooper);
            // Weltraumkarte: kein Boden, nur Decks; Treffer der Bodenpiraten an
            // der Raumstation ziehen von ihrem Zustand ab
            if (space ? InDeck(b.pos) || TrooperBlocked(b.pos) : b.pos.y <= 0.0f || TrooperBlocked(b.pos)) {
                if (space && b.faction == Faction::Pirate)
                    for (const SpaceStation& st : spaceStations)
                        if (Dist2D(st.pos, b.pos) < st.r + 0.5f) {
                            DamageSpaceStation(b.damage);
                            break;
                        }
                b.life = 0.0f;
                SpawnSparks({b.pos.x, std::max(b.pos.y, 0.05f), b.pos.z}, Color{255, 200, 90, 255}, 4);
            }
            continue;
        }
        for (auto& s : ships) {
            if (s.dead || s.crashing || s.hidden || s.id == b.ownerId) continue;
            if (isServer && s.docked) continue;   // angedockte Spieler sind geschützt
            // Wer darf wen treffen? Spieler treffen keine Spieler (kein
            // Beschuss untereinander im Mehrspieler), Piraten keine Piraten.
            // Neutrale Geschosse stammen von einem wütenden Händler: Sie
            // treffen alle außer anderen Händlern.
            bool canHit;
            if (b.ownerId == -1) canHit = s.faction == Faction::Pirate;              // Geschützturm
            else if (b.faction == Faction::Player) canHit = s.faction != Faction::Player;
            else if (b.faction == Faction::Pirate) canHit = s.faction != Faction::Pirate;
            else canHit = s.faction != Faction::Neutral;                              // wütender Händler
            if (!canHit) continue;
            if (Vector3Distance(b.pos, s.pos) < cfg::SHIP_HIT_RADIUS) {
                b.life = 0.0f;
                SpawnSparks(b.pos, b.faction == Faction::Player ? Color{255, 200, 90, 255} : Color{255, 90, 80, 255}, 7);
                SoundAt(Sfx::HitMetal, b.pos);
                if (s.kind == ShipKind::Player) SoundAt(Sfx::ShieldHit, s.pos);
                DamageShip(s, b.damage, b.ownerId, b.faction, b.ownerPlayer);
                break;
            }
        }
        // Schlachtkarte: Großkampfschiffe (Schwachstellen, Rumpf; Battle.cpp)
        if (b.life > 0.0f && battle && HitCapital(b)) continue;
        // Weltraumkarte: Geschosse der Spieler treffen auch Asteroiden (in x/z)
        if (b.life <= 0.0f || b.faction != Faction::Player || b.ownerId < 0) continue;
        for (Asteroid& a : asteroids) {
            if (a.dead || Dist2D(b.pos, a.pos) > a.r) continue;
            b.life = 0.0f;
            SpawnSparks(b.pos, Color{255, 200, 90, 255}, 7);
            SoundAt(Sfx::HitMetal, b.pos);
            DamageAsteroid(a, b.damage, b.ownerPlayer);
            break;
        }
        // Alien-Station: Geschosse der Spieler treffen ihre Hülle (in x/z)
        if (b.life <= 0.0f || !alien || spaceStations.empty() || Dist2D(b.pos, spaceStations[0].pos) > spaceStations[0].r) continue;
        b.life = 0.0f;
        SpawnSparks(b.pos, Color{255, 200, 90, 255}, 7);
        SoundAt(Sfx::HitMetal, b.pos);
        DamageAlienStation(b.damage, b.ownerPlayer);
    }
    bullets.erase(std::remove_if(bullets.begin(), bullets.end(), [](const Bullet& b) { return b.life <= 0; }),
                  bullets.end());
}

// Schaden anwenden und darauf reagieren. attackerId = Schiff des Schützen
// (-1 = Geschützturm), attackerPlayerId = Spieler des Schützen (für Meldung
// und Abschusszähler).
// Reaktionen: Spielerschiff -> Bild wackelt (Einzelspieler; im Mehrspieler
// erkennt NetClient den Treffer selbst). Händler, vom Spieler beschossen ->
// wehrt sich 25 s lang und bleibt dauerhaft "feindlich" markiert (rot in
// HUD und Bild, im Mehrspieler für alle Spieler). Händler,
// von Piraten beschossen -> flieht 8 s. Pirat -> greift den Schützen an
// (10 s lang auch über größere Entfernung, Ai.cpp). Turmtreffer lösen keine
// Verfolgung aus.
void World::DamageShip(Ship& s, float dmg, int attackerId, Faction attacker, int attackerPlayerId) {
    if (s.crashing || s.dead) return;
    // Alien-Mutterschiff: Jeder Treffer hält die Erholung auf; der Schaden
    // der Spieler zählt für die Belohnung (höchstens der restliche Schild)
    if (s.kind == ShipKind::Boss) {
        s.calmT = 0.0f;
        if (attackerPlayerId >= 0) {
            const float done = std::min(dmg, s.hp);
            auto it = std::find_if(s.bossDamage.begin(), s.bossDamage.end(), [&](const auto& e) { return e.first == attackerPlayerId; });
            if (it != s.bossDamage.end()) it->second += done;
            else s.bossDamage.push_back({attackerPlayerId, done});
        }
    }
    // Alien-Schiffe: Jeder Treffer hält die Erholung auf und macht ein
    // Tarnschiff kurz sichtbar (AlienStation.cpp)
    if ((alien || battle) && s.faction == Faction::Pirate) {
        s.calmT = 0.0f;
        if (s.kind == ShipKind::Elite) s.decloakT = std::max(s.decloakT, cfg::ALIEN_DECLOAK_HIT);
    }
    s.hp -= dmg;
    s.hitFlash = 1.0f;

    PlayerState* attackerPlayer = attackerPlayerId >= 0 ? FindPlayer(attackerPlayerId) : nullptr;

    if (s.kind == ShipKind::Player) {
        if (!isServer) shake = std::min(1.0f, shake + 0.45f);
    } else if (s.faction == Faction::Neutral) {
        if (attacker == Faction::Player && attackerId >= 0) {
            if (!s.hostileToPlayer && !simulation && attackerPlayer)
                Notify(*attackerPlayer, "Ein Händler wehrt sich gegen deinen Angriff!", Color{255, 220, 120, 255});
            s.hostileToPlayer = true;
            s.ai = AiState::Attack;
            s.targetShip = attackerId;
            s.aggroT = 25.0f;
            s.mining = false;
        } else if (attacker == Faction::Pirate) {
            s.ai = AiState::Flee;
            s.aiTimer = 8.0f;
            s.mining = false;
        }
    } else if ((s.faction == Faction::Pirate || s.kind == ShipKind::Ally) && attackerId >= 0) {
        // Piraten und verbündete Jäger (Schlachtkarte) greifen den Schützen an
        s.ai = AiState::Attack;
        s.targetShip = attackerId;
        s.aggroT = 10.0f;
    }

    // Schild weg: Absturz beginnen (weiter geht es in Update, "Abstürzende
    // Schiffe"). Kleine Explosion jetzt, große beim Aufschlag. Das Schiff
    // wird leicht angehoben (vel.y = 1,5) und trudelt in zufälliger Richtung.
    // Im All taumelt es stattdessen in seiner Flugrichtung geradeaus weiter,
    // mindestens mit ORBIT_TUMBLE_SPEED.
    if (s.hp <= 0.0f) {
        s.hp = 0.0f;
        s.crashing = true;
        s.crashT = 0.0f;
        s.crashSpin = Rand(0, 1) < 0.5f ? Rand(-5.0f, -3.0f) : Rand(3.0f, 5.0f);
        if (orbit) {
            const float speed = sqrtf(s.vel.x * s.vel.x + s.vel.z * s.vel.z);
            const Vector3 dir = speed > 0.5f ? Vector3{s.vel.x / speed, 0.0f, s.vel.z / speed} : ForwardFromYaw(s.yaw);
            s.vel = Vector3Scale(dir, std::max(speed, cfg::ORBIT_TUMBLE_SPEED));
        } else {
            s.vel.y = 1.5f;
        }
        s.mining = false;
        Explosion(s.pos, 0.7f);
        SoundAt(Sfx::ShipExplode, s.pos);
        if (s.mission >= 0) MissionShipDown(s);
        // Mutterschiff: Belohnung für alle Beteiligten, auch wenn ein
        // Geschützturm den letzten Treffer setzt
        if (s.kind == ShipKind::Boss) BossBounty(s);
        if (s.kind == ShipKind::Player) {
            if (PlayerState* ps = FindPlayer(s.playerId)) {
                ps->mining = false;
                ps->scanOn = false;
                Notify(*ps, orbit ? "Schild zerstört! Dein Schiff taumelt und explodiert gleich!" : "Schild zerstört! Dein Schiff stürzt ab!",
                       Color{255, 110, 90, 255});
                FailMission(*ps, true);   // Absturz: laufende Mission scheitert
            }
        } else if (attacker == Faction::Player && attackerId >= 0 && attackerPlayer) {
            ++attackerPlayer->kills;
            ComboKill(*attackerPlayer);
            // Weltraumkarte: Punkte gleich aufs Konto statt eines Wracks
            if (orbit) {
                if (s.faction == Faction::Pirate && s.kind != ShipKind::Boss && s.kind != ShipKind::Freighter) OrbitBounty(*attackerPlayer, s);
            } else if (!simulation) {
                Notify(*attackerPlayer, s.faction == Faction::Pirate ? "Pirat abgeschossen! Wrack kann abgebaut werden."
                                                                     : "Händler abgeschossen. Wrack kann abgebaut werden.",
                       Color{255, 210, 130, 255});
            }
        }
    }
}

// ===========================================================================
// Effekte
// ===========================================================================
// Explosion aus drei Teilen: Feuerbälle (leuchtend, 26 je Größe), Trümmer
// (grau, fallen mit gravity 14 zu Boden, 12 je Größe) und ein kurzer heller
// Blitz (0,25 s). size skaliert Anzahl, Tempo und Größe.
// Im Mehrspieler-Client wird diese Funktion für die FxEvents des Servers
// aufgerufen (NetClient.cpp) und erzeugt dort die Partikel.
void World::Explosion(Vector3 pos, float size) {
    if (isServer) {
        // Der Server erzeugt keine Partikel, er meldet die Explosion nur an die Clients
        FxEvent e;
        e.type = FxEvent::Type::Explosion;
        e.pos = pos;
        e.size = size;
        fx.push_back(e);
        return;
    }
    for (int i = 0; i < static_cast<int>(26 * size); ++i) {
        Particle p;
        p.pos = pos;
        Vector3 dir = Vector3Normalize({Rand(-1, 1), Rand(-0.3f, 1.0f), Rand(-1, 1)});
        p.vel = Vector3Scale(dir, Rand(3.0f, 10.0f) * size);
        p.life = p.maxLife = Rand(0.4f, 0.9f);
        p.size = Rand(0.35f, 0.8f) * size;
        int c = RandInt(0, 2);
        p.color = c == 0 ? Color{255, 230, 140, 255} : (c == 1 ? Color{255, 150, 50, 255} : Color{255, 90, 40, 255});
        p.glow = true;
        particles.push_back(p);
    }
    for (int i = 0; i < static_cast<int>(12 * size); ++i) {
        Particle p;
        p.pos = pos;
        p.vel = {Rand(-6, 6), Rand(2, 9), Rand(-6, 6)};
        p.life = p.maxLife = Rand(0.8f, 1.6f);
        p.size = Rand(0.15f, 0.35f);
        p.color = RandInt(0, 1) ? Color{200, 205, 215, 255} : Color{70, 76, 86, 255};
        p.gravity = 14.0f;
        particles.push_back(p);
    }
    Particle flash;
    flash.pos = pos;
    flash.life = flash.maxLife = 0.25f;
    flash.size = 3.0f * size;
    flash.color = {255, 240, 200, 255};
    flash.glow = true;
    particles.push_back(flash);
    // Licht der Explosion (ohne Zufallszahlen, die Folge von rng bleibt gleich)
    Flash light;
    light.pos = pos;
    light.life = light.maxLife;
    light.size = size;
    flashes.push_back(light);
}

// n kurzlebige Funken (0,2–0,45 s) in Farbe c, z. B. bei Treffern, beim
// Abbau und beim Stationsausbau. Server: nur ein FxEvent.
void World::SpawnSparks(Vector3 pos, Color c, int n) {
    if (isServer) {
        FxEvent e;
        e.type = FxEvent::Type::Sparks;
        e.pos = pos;
        e.color = c;
        e.count = n;
        fx.push_back(e);
        return;
    }
    for (int i = 0; i < n; ++i) {
        Particle p;
        p.pos = pos;
        p.vel = {Rand(-5, 5), Rand(-1, 5), Rand(-5, 5)};
        p.life = p.maxLife = Rand(0.2f, 0.45f);
        p.size = Rand(0.1f, 0.22f);
        p.color = c;
        p.glow = true;
        particles.push_back(p);
    }
}

// Partikel bewegen und altern lassen. Trümmer (gravity > 0) bleiben knapp
// über dem Boden liegen und werden dabei stark abgebremst.
void World::UpdateParticles(float dt) {
    for (auto& p : particles) {
        p.vel.y -= p.gravity * dt;
        p.pos = Vector3Add(p.pos, Vector3Scale(p.vel, dt));
        if (p.gravity > 0 && p.pos.y < 0.1f) { p.pos.y = 0.1f; p.vel = Vector3Scale(p.vel, 0.3f); }
        p.life -= dt;
    }
    particles.erase(std::remove_if(particles.begin(), particles.end(), [](const Particle& p) { return p.life <= 0; }),
                    particles.end());
    // Notbremse für die Bildrate: Bei sehr vielen Partikeln (große Schlacht)
    // die 1000 ältesten auf einmal löschen (vorne in der Liste stehen die ältesten).
    if (particles.size() > 4000) particles.erase(particles.begin(), particles.begin() + 1000);
    for (auto& f : flashes) f.life -= dt;
    flashes.erase(std::remove_if(flashes.begin(), flashes.end(), [](const Flash& f) { return f.life <= 0; }), flashes.end());
    shake = std::max(0.0f, shake - dt * 2.5f);   // Wackeln klingt in 0,4 s von 1 auf 0 ab
}

// Meldung anzeigen (4 s). Gleiche Meldung noch sichtbar -> nur Zähler
// erhöhen und Zeit auffrischen ("(3x)" im HUD). Höchstens 5 Meldungen,
// die älteste fällt heraus. Auf dem Server landet jede Meldung zusätzlich in
// ps.outbox; GameServer schickt sie nach dem Schritt an den Client, der sie
// dort wieder mit Notify anzeigt.
void World::Notify(PlayerState& ps, const std::string& text, Color c) {
    if (isServer) ps.outbox.push_back({text, 4.0f, c, 1});   // der Server verschickt die Meldung
    for (auto& n : ps.notices) {
        if (n.text == text) { n.time = 4.0f; n.count++; return; }
    }
    ps.notices.push_back({text, 4.0f, c, 1});
    if (ps.notices.size() > 5) ps.notices.erase(ps.notices.begin());
}

// Nur ein Eintrag in sounds; abgespielt (Einzelspieler, main.cpp/Audio.cpp)
// bzw. verschickt (Server) wird später.
void World::SoundAt(Sfx id, Vector3 pos, float volume, float delay, int forPlayer, int sourceShip) {
    SoundEvent e;
    e.id = id;
    e.pos = pos;
    e.volume = volume;
    e.delay = delay;
    e.forPlayer = forPlayer;
    e.sourceShip = sourceShip;
    sounds.push_back(e);
}

// ===========================================================================
// Suchen
// Über die ID statt über den Index, weil sich Indizes beim Löschen
// verschieben (siehe World.hpp). Tote Schiffe gelten als "nicht gefunden".
// ===========================================================================
Ship* World::FindShip(int id) {
    for (auto& s : ships) if (s.id == id && !s.dead) return &s;
    return nullptr;
}
const Ship* World::FindShip(int id) const {
    for (const auto& s : ships) if (s.id == id && !s.dead) return &s;
    return nullptr;
}
Deposit* World::FindDeposit(int id) {
    for (auto& d : deposits) if (d.id == id) return &d;
    return nullptr;
}
Wreck* World::FindWreck(int id) {
    for (auto& w : wrecks) if (w.id == id) return &w;
    return nullptr;
}
