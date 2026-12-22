// ---------------------------------------------------------------------------
// Orbit.cpp – Weltraumkarte der Piloten (Teil der Klasse World, Deklarationen
// in World.hpp, Zahlenwerte in Config.hpp unter ORBIT_*).
//
// Wer auf dem Mond das Ziel erreicht (cfg::GOAL_POINTS), fliegt hier weiter:
//   - kein Boden, keine Kristalle und keine Händler; eigene Mini-Missionen
//     (Rettungskapseln, Asteroiden abfangen, Versorgungsfrachter; World.cpp
//     Abschnitt "Missionen"), angenommen beim Raumschiffsverkäufer;
//   - in der Mitte die Raumstation (station-a bzw. station-b) mit
//     Strukturpunkten (World::stationHp);
//   - im Süden zwei Trägerschiffe nebeneinander, eins mit der Werft, eins mit
//     dem Raumschiffsverkäufer (Andocken wie auf dem Mond, mit
//     Geschütztürmen; beim Verkäufer auch Reparatur und Schiffswechsel);
//   - Piraten: Nur ihre Abschüsse bringen Punkte (OrbitBounty);
//   - alle fünf Minuten ein Alien-Mutterschiff (höchstens vier): zehnfacher
//     Schild, Waffe Stufe 5, Belohnung nach Schadensanteil (UpdateBosses,
//     BossBounty);
//   - ab und an ein Asteroid, der langsam auf die Station zufliegt. Wer ihn
//     berührt, verliert Schild (ORBIT_ASTEROID_CONTACT). Trifft er die Station,
//     verliert sie Strukturpunkte. Bei 0 explodiert sie: Alle Piloten
//     auf der Karte haben Kontostand 0, nach cfg::ORBIT_STATION_RESPAWN kommt
//     eine neue Station (abwechselnd das andere Modell).
// Ziel: wieder cfg::GOAL_POINTS auf dem Konto. Danach geht es zur
// Alien-Station, der dritten Karte (AlienStation.cpp), solange sie noch nicht
// besiegt ist (PlayerState::alienGoal); sonst beginnt eine neue Runde auf
// dieser Karte. Ab dem ersten Ziel ist der Kartenwechsel Mond <-> All frei
// (PlayerState::orbitGoal): angedockt an der Handelsstation bzw. am
// Trägerschiff (Reiter "Karte"), mit demselben Kontostand; das Ziel auf dem
// Mond ist dann ebenfalls eine neue Runde dort.
//
// Aufrufer: main.cpp (NewOrbit und CarryPilot beim Sprung ins All), Save.cpp
// (NewOrbit beim Laden), World::Update (UpdateOrbit), World::UpdateBullets
// (DamageAsteroid), World::DamageShip (OrbitBounty, BossBounty).
// Gezeichnet wird in src/Render.cpp, das HUD steht in src/Hud.cpp.
// ---------------------------------------------------------------------------
#include "World.hpp"
#include "Models.hpp"
#include <algorithm>
#include <cmath>

namespace {
// Oberkante von Raumstation und Trägerschiff: knapp unter der Flughöhe, die
// Schiffe fliegen über sie hinweg (wie auf dem Mond gibt es keine Kollision).
// Gleicher Wert in AlienStation.cpp.
constexpr float DECK_Y = cfg::SHIP_ALTITUDE - 1.2f;
constexpr float CARRIER_SCALE = 50.0f;   // Trägerschiff: 50 m lang
constexpr float CARRIER_X = 35.0f;       // Trägerschiffe 35 m links und rechts der Mitte (20 m Lücke)

// Punkte mit Tausenderpunkten ("2.000") für die Meldungen
std::string Points(long long v) {
    std::string t = std::to_string(v);
    for (int i = static_cast<int>(t.size()) - 3; i > 0; i -= 3) t.insert(static_cast<size_t>(i), ".");
    return t;
}
} // namespace

Vector3 World::StartPos() const {
    return orbit ? Vector3{0.0f, cfg::SHIP_ALTITUDE, CarrierZ() - 26.0f} : Vector3{0.0f, cfg::SHIP_ALTITUDE, 24.0f};
}

// Mond: Blick nach Süden, weg von der Station; Weltraumkarte: nach Norden zur Station
float World::StartYaw() const { return orbit ? 0.0f : PI; }

void World::NewOrbit(unsigned int newSeed, long long delivered) {
    *this = World{};
    seed = newSeed;
    rng.seed(seed);
    orbit = true;
    // Insgesamt abgeliefert (vom Mond): bestimmt, wie stark die Piraten sind
    totalDelivered = delivered;
    ResolveModels();
    mdl.pirateA = mdl.pirateB = mdl.elite = ModelId(cfg::ORBIT_PIRATE_MODEL);

    // Zwei Trägerschiffe längs der x-Achse nebeneinander: im Westen die Werft
    // (carrier-a), im Osten der Raumschiffsverkäufer (carrier-b).
    AddCarrier(StationType::Shipyard, "Werft", "carrier/carrier-a", -CARRIER_X);
    AddCarrier(StationType::Dealer, "Raumschiffsverkäufer", "carrier/carrier-b", CARRIER_X);
    lastStage = StationStage();
    PlaceOrbitStation();

    // Ein Spieler mit neuem Schiff vor dem Trägerschiff (wie NewGame)
    players.push_back(PlayerState{});
    PlayerState& ps = players[0];
    Ship p = MakeShip(ShipKind::Player, StartPos());
    p.yaw = StartYaw();
    p.playerId = ps.id;
    ships.push_back(p);
    ps.shipId = p.id;
    ApplyUpgrades(ps, true);

    for (int i = 0; i < cfg::PIRATES_BASE; ++i) SpawnPirate();
    asteroidT = cfg::ORBIT_ASTEROID_FIRST;
    bossT = cfg::ORBIT_BOSS_INTERVAL;
    Notify(ps, "Willkommen im All! Beschütze die Raumstation vor Asteroiden.", Color{150, 230, 255, 255});
    Notify(ps, "Punkte gibt es nur für abgeschossene Piraten. Ziel: 100.000.", Color{200, 220, 255, 255});
}

// Trägerschiff im Süden bei x (NewOrbit, NewAlien, NewBattle): Der Rumpf ist ein
// Bauteil der Station; angedockt wird mitten auf dem Deck, mit zwei
// Geschütztürmen (Schutz am Rückzugspunkt). Die Station liegt in Deckhöhe
// (Render.cpp: Andockring auf dem Deck).
void World::AddCarrier(StationType type, const char* name, const char* hull, float x) {
    Station st;
    st.type = type;
    st.name = name;
    st.pos = {x, DECK_Y, CarrierZ()};
    const int carrier = ModelId(hull);
    st.parts.push_back({carrier, {0.0f, -ModelBounds(carrier).max.y * CARRIER_SCALE, 0.0f}, PI * 0.5f, CARRIER_SCALE, 0});
    st.turrets.push_back({{-6.0f, 0.0f, -4.0f}, 0.0f, 0.0f, 0, true});
    st.turrets.push_back({{6.0f, 0.0f, 4.0f}, PI, 0.0f, 0, false});
    stations.push_back(st);
}

void World::CarryPilot(PlayerState& ps, const PlayerState& from, bool keepBalance) {
    ps.name = from.name;
    // Ziel auf dieser Karte: wieder 100.000, der Kontostand beginnt bei 0
    // (Kartenwechsel: ein Konto für beide Karten)
    ps.balance = keepBalance ? from.balance : 0;
    ps.orbitGoal = from.orbitGoal;
    ps.alienGoal = from.alienGoal;
    ps.battleGoal = from.battleGoal;
    ps.delivered = from.delivered;
    ps.lives = from.lives;
    for (int u = 0; u < cfg::UP_COUNT; ++u) ps.upgrades[u] = from.upgrades[u];
    ps.shipType = from.shipType;
    ps.hangar = from.hangar;
    ps.skillTree = from.skillTree;   // Skilltree gehört dem Piloten
    for (int k = 0; k < cfg::SK_COUNT; ++k) ps.skills[k] = from.skills[k];
    ps.playTime = from.playTime;
    ps.kills = from.kills;
    ps.deaths = from.deaths;
    ps.goals = from.goals;
    ps.lastRole = from.lastRole;
    ps.sgMates = from.sgMates;
    ps.sgLog = from.sgLog;
    ps.sgTotal = from.sgTotal;
    ApplyUpgrades(ps, true);
}

void World::PlaceOrbitStation() {
    SpaceStation st;
    st.model = ModelId(stationVariant == 0 ? "station/station-a" : "station/station-b");
    st.scale = cfg::ORBIT_STATION_SCALE;
    const BoundingBox b = ModelBounds(st.model);
    st.pos = {0.0f, DECK_Y - b.max.y * st.scale, 0.0f};
    st.r = std::max(b.max.x - b.min.x, b.max.z - b.min.z) * 0.5f * st.scale;
    spaceStations.assign(1, st);
    stationHp = stationMaxHp = cfg::ORBIT_STATION_HP;
    stationDownT = 0.0f;
}

// Ein Schritt der Weltraumkarte (aus World::Update): Alien-Mutterschiffe,
// Asteroiden kommen und fliegen, Einschläge an der Station; nach einer
// Explosion die neue Station.
void World::UpdateOrbit(float dt) {
    if (battle) {
        UpdateBattle(dt);   // vierte Karte: Großkampfschiffe und Jäger beider Seiten (Battle.cpp)
        return;
    }
    if (alien) {
        UpdateAlien(dt);   // dritte Karte: keine Asteroiden, keine Mutterschiffe (AlienStation.cpp)
        return;
    }
    UpdateBosses(dt);
    if (stationDownT > 0.0f) {
        stationDownT -= dt;
        if (stationDownT <= 0.0f) {
            PlaceOrbitStation();
            asteroidT = cfg::ORBIT_ASTEROID_FIRST;
            for (PlayerState& ps : players) Notify(ps, "Eine neue Raumstation ist eingetroffen!", Color{150, 230, 255, 255});
        }
        return;   // ohne Station keine Asteroiden
    }
    if (spaceStations.empty()) return;
    const SpaceStation st = spaceStations[0];
    asteroidT -= dt;
    if (asteroidT <= 0.0f) {
        SpawnAsteroid();
        asteroidT = cfg::ORBIT_ASTEROID_INTERVAL * Rand(0.8f, 1.2f);
    }
    bool destroyed = false;
    for (Asteroid& a : asteroids) {
        if (a.dead) continue;
        a.pos = Vector3Add(a.pos, Vector3Scale(a.vel, dt));
        a.yaw += a.spin * dt;
        a.hitFlash = std::max(0.0f, a.hitFlash - dt * 3.0f);
        // Einschlag: Der Asteroid erreicht die Hülle (zur Hälfte überlappend)
        if (Dist2D(a.pos, st.pos) > st.r + a.r * 0.5f) continue;
        a.dead = true;
        Explosion({a.pos.x, cfg::SHIP_ALTITUDE, a.pos.z}, 2.5f);
        SoundAt(Sfx::CrashBoom, a.pos);
        // Missions-Asteroiden sind kleiner und richten weniger an
        stationHp = std::max(0.0f, stationHp - (a.mission >= 0 ? cfg::ORBIT_MISSION_ASTEROID_DAMAGE : cfg::ORBIT_ASTEROID_DAMAGE));
        if (stationHp <= 0.0f) {
            destroyed = true;
            break;
        }
        const int pct = static_cast<int>(ceilf(stationHp / stationMaxHp * 100.0f));
        for (PlayerState& ps : players)
            Notify(ps, Fmt("Asteroid eingeschlagen! Struktur der Station: %d %%", pct), Color{255, 110, 90, 255});
    }
    if (destroyed) StationExplodes();
    asteroids.erase(std::remove_if(asteroids.begin(), asteroids.end(), [](const Asteroid& a) { return a.dead; }), asteroids.end());
    // Berührt ein Spielerschiff einen Asteroiden (Schiff etwa 2 m breit),
    // verliert es je Sekunde ORBIT_ASTEROID_CONTACT seines vollen Schilds.
    for (Ship& s : ships) {
        if (s.kind != ShipKind::Player || s.dead || s.crashing || s.hidden || s.docked) continue;
        for (const Asteroid& a : asteroids) {
            if (Dist2D(s.pos, a.pos) > a.r + 1.0f) continue;
            DamageShip(s, s.maxHp * cfg::ORBIT_ASTEROID_CONTACT * dt, -1, Faction::Neutral, -1);
            break;
        }
    }
}

// Neuer Asteroid in ORBIT_ASTEROID_DIST um die Station, aus einer zufälligen
// Richtung; er fliegt geradewegs auf ihre Mitte zu. Alle Piloten bekommen
// eine Warnung mit der Himmelsrichtung. mission >= 0: Asteroid der Mission
// "Asteroiden abfangen" (kleiner, weniger Treffer, die Warnung bekommt nur
// der Auftraggeber).
void World::SpawnAsteroid(int mission) {
    if (spaceStations.empty()) return;
    const SpaceStation& st = spaceStations[0];
    Asteroid a;
    a.id = nextId++;
    a.mission = mission;
    a.model = ModelId(RandInt(0, 1) == 0 ? "meteor" : "meteor_detailed");
    a.scale = (mission >= 0 ? cfg::ORBIT_MISSION_ASTEROID_SIZE : cfg::ORBIT_ASTEROID_SIZE) * Rand(0.85f, 1.15f);
    const BoundingBox b = ModelBounds(a.model);
    a.r = std::max(b.max.x - b.min.x, b.max.z - b.min.z) * 0.5f * a.scale;
    // Winkel 0 = Süden (+z), PI / 2 = Osten (+x); Mitte des Modells in Flughöhe
    const float ang = Rand(-PI, PI);
    a.pos = {st.pos.x + sinf(ang) * cfg::ORBIT_ASTEROID_DIST, cfg::SHIP_ALTITUDE - 0.5f * b.max.y * a.scale,
             st.pos.z + cosf(ang) * cfg::ORBIT_ASTEROID_DIST};
    a.vel = {-sinf(ang) * cfg::ORBIT_ASTEROID_SPEED, 0.0f, -cosf(ang) * cfg::ORBIT_ASTEROID_SPEED};
    a.yaw = Rand(0.0f, 2.0f * PI);
    a.spin = Rand(-0.6f, 0.6f);
    a.hp = a.maxHp = mission >= 0 ? cfg::ORBIT_MISSION_ASTEROID_HP : cfg::ORBIT_ASTEROID_HP;
    asteroids.push_back(a);
    static const char* const kDirs[8] = {"Süden", "Südosten", "Osten", "Nordosten", "Norden", "Nordwesten", "Westen", "Südwesten"};
    const int dir = (static_cast<int>(lroundf(ang / (PI / 4.0f))) + 8) % 8;
    const Mission* m = mission >= 0 ? FindMission(mission) : nullptr;
    for (PlayerState& ps : players) {
        if (mission >= 0 && (!m || m->owner != ps.id)) continue;
        Notify(ps, Fmt(m ? "Missions-Asteroid im Anflug aus %s! Fang ihn ab." : "Asteroid im Anflug aus %s! Zerstöre ihn vor dem Einschlag.", kDirs[dir]),
               Color{255, 170, 90, 255});
        if (const Ship* sp = PlayerShip(ps)) SoundAt(Sfx::LowShield, sp->pos, 1.0f, 0.0f, ps.id);
    }
}

void World::DamageAsteroid(Asteroid& a, float dmg, int attackerPlayerId) {
    if (a.dead) return;
    a.hp -= dmg;
    a.hitFlash = 1.0f;
    if (a.hp > 0.0f) return;
    a.dead = true;
    Explosion({a.pos.x, cfg::SHIP_ALTITUDE, a.pos.z}, 2.0f);
    SoundAt(Sfx::ShipExplode, a.pos);
    // Missions-Asteroid: zählt für die Mission, egal wer ihn erwischt hat
    // (erfüllt wird sie in UpdateMissions)
    Mission* m = a.mission >= 0 ? FindMission(a.mission) : nullptr;
    if (m) ++m->progress;
    for (PlayerState& ps : players) {
        if (m && ps.id == m->owner) {
            if (m->progress < m->goal) Notify(ps, Fmt("Missions-Asteroid zerstört (%d/%d)", m->progress, m->goal), Color{150, 255, 170, 255});
            continue;
        }
        Notify(ps, ps.id == attackerPlayerId ? "Asteroid zerstört! Die Station ist in Sicherheit." : "Ein Asteroid wurde zerstört.",
               Color{150, 255, 170, 255});
    }
}

// Strukturpunkte 0: große Explosion, die Station ist weg (keine Asteroiden
// mehr, bis die neue da ist), und alle Piloten auf der Karte verlieren ihren
// Kontostand.
void World::StationExplodes() {
    if (spaceStations.empty()) return;
    const SpaceStation st = spaceStations[0];
    for (int k = 0; k < 8; ++k) {
        const float ang = k * (PI / 4.0f) + Rand(-0.3f, 0.3f), d = st.r * Rand(0.2f, 0.9f);
        Explosion({st.pos.x + sinf(ang) * d, DECK_Y, st.pos.z + cosf(ang) * d}, 3.0f);
    }
    Explosion({st.pos.x, DECK_Y, st.pos.z}, 4.0f);
    spaceStations.clear();
    asteroids.clear();
    stationHp = 0.0f;
    stationDownT = cfg::ORBIT_STATION_RESPAWN;
    stationVariant ^= 1;
    shake = 1.0f;
    for (PlayerState& ps : players) {
        ps.balance = 0;
        if (const Ship* sp = PlayerShip(ps)) {
            SoundAt(Sfx::CrashBoom, sp->pos, 1.0f, 0.0f, ps.id);
            SoundAt(Sfx::ShipExplode, sp->pos, 1.0f, 0.5f, ps.id);
        }
        Notify(ps, "Die Raumstation ist explodiert! Alle Kontostände stehen auf 0.", Color{255, 90, 80, 255});
        Notify(ps, Fmt("Eine neue Raumstation kommt in %.0f Sekunden.", cfg::ORBIT_STATION_RESPAWN), Color{200, 220, 255, 255});
    }
}

// Alien-Mutterschiffe (aus UpdateOrbit): alle ORBIT_BOSS_INTERVAL Sekunden
// eins, solange weniger als ORBIT_BOSS_MAX da sind; die Zeit läuft nur, wenn
// Piloten auf der Karte sind. Nach ORBIT_BOSS_REGEN_DELAY ohne Treffer erholt
// sich der Schild; ist er wieder voll, zählt der bisherige Schaden nicht mehr.
// Wer eins im Radarkreis hat, hat es entdeckt: Es steht für ihn bis zur
// Zerstörung auf der Minikarte und mit seinem Schild im HUD
// (PlayerState::bosses, im Mehrspieler im Snapshot).
void World::UpdateBosses(float dt) {
    int count = 0;
    for (const Ship& s : ships)
        if (s.kind == ShipKind::Boss && !s.dead) ++count;
    if (!players.empty()) bossT -= dt;
    if (bossT <= 0.0f) {
        bossT = cfg::ORBIT_BOSS_INTERVAL;
        if (count < cfg::ORBIT_BOSS_MAX) {
            Ship s = MakeShip(ShipKind::Boss, RandomFreePos(cfg::STATION_SAFE_RADIUS + 25.0f, 70.0f));
            s.ai = AiState::Wander;
            s.waypoint = s.pos;
            ships.push_back(s);
            for (PlayerState& ps : players)
                Notify(ps, "Ein Alien-Mutterschiff ist aufgetaucht! Halte im Radar Ausschau.", Color{215, 140, 255, 255});
        }
    }
    for (PlayerState& ps : players) ps.bosses.clear();
    for (Ship& s : ships) {
        if (s.kind != ShipKind::Boss || s.dead || s.crashing) continue;
        s.calmT += dt;
        if (s.calmT >= cfg::ORBIT_BOSS_REGEN_DELAY && s.hp < s.maxHp) {
            s.hp = std::min(s.maxHp, s.hp + s.maxHp / cfg::ORBIT_BOSS_REGEN_TIME * dt);
            if (s.hp >= s.maxHp) s.bossDamage.clear();
        }
        for (PlayerState& ps : players) {
            if (std::find(s.seenBy.begin(), s.seenBy.end(), ps.id) == s.seenBy.end()) {
                const Ship* own = PlayerShip(ps);
                if (!own || own->dead || own->hidden || Dist2D(own->pos, s.pos) > cfg::ORBIT_BOSS_SIGHT) continue;
                s.seenBy.push_back(ps.id);
                Notify(ps, "Alien-Mutterschiff entdeckt! Es bleibt auf der Minikarte, bis es zerstört ist.", Color{215, 140, 255, 255});
            }
            ps.bosses.push_back({s.pos, s.hp, s.maxHp});
        }
    }
}

// Mutterschiff zerstört (aus DamageShip): ORBIT_BOSS_BOUNTY wird nach dem
// Schaden aufgeteilt, den jeder Spieler (noch auf der Karte) angerichtet hat:
// Anteil = Belohnung * eigener Schaden / Schaden aller. Mit gleicher Waffe
// ist das dasselbe wie Belohnung / alle Treffer * eigene Treffer.
void World::BossBounty(const Ship& s) {
    float total = 0.0f;
    for (const auto& [id, dmg] : s.bossDamage)
        if (FindPlayer(id)) total += dmg;
    for (PlayerState& ps : players) {
        float mine = 0.0f;
        for (const auto& [id, dmg] : s.bossDamage)
            if (id == ps.id) mine = dmg;
        if (total <= 0.0f || mine <= 0.0f) {
            Notify(ps, "Ein Alien-Mutterschiff wurde zerstört.", Color{215, 140, 255, 255});
            continue;
        }
        const int pct = static_cast<int>(lroundf(mine / total * 100.0f));
        const int points = static_cast<int>(lroundf(cfg::ORBIT_BOSS_BOUNTY * mine / total));
        OrbitPay(ps, points, Fmt("Alien-Mutterschiff zerstört! Dein Anteil %d %%: +%s Punkte", pct, Points(points).c_str()));
    }
}

// Kartenwechsel von from nach target (PilotMap: 0 Mond, 1 All, 2 Alien-Station,
// 3 Schlachtkarte): Mond <-> All ab dem ersten Ziel im All; zur
// Alien-Station und von ihr weg erst, wenn sie einmal besiegt ist
// (Gesamtbedingung der Karte); ebenso zur Schlachtkarte und von ihr weg
// erst nach dem ersten Sieg dort.
bool World::MapUnlocked(const PlayerState& ps, int from, int target) {
    if (target == from || target < 0 || target > 3) return false;
    if (from == 3 || target == 3) return ps.battleGoal;
    if (from == 2 || target == 2) return ps.alienGoal;
    return ps.orbitGoal;
}

bool World::CanSwitchMap(const PlayerState& ps, int target) const {
    if (!MapUnlocked(ps, PilotMap(), target) || ps.dockedAt < 0 || ps.dockedAt >= static_cast<int>(stations.size())) return false;
    const StationType t = stations[static_cast<size_t>(ps.dockedAt)].type;
    return orbit ? t == StationType::Shipyard || t == StationType::Dealer : t == StationType::Trade;
}

// Abschuss eines Piraten durch einen Spieler: Punkte aufs Konto. Ist das
// Ziel erreicht, beginnt eine neue Runde auf dieser Karte (im Mehrspieler
// mit Eintrag in die Bestenliste, World::GoalReached). Beim ersten Mal wird
// der Kartenwechsel frei.
void World::OrbitBounty(PlayerState& ps, const Ship& s) {
    const bool elite = s.kind == ShipKind::Elite;
    const char* name = alien || battle ? (elite ? "Tarnschiff" : "Alien-Jäger") : (elite ? "Elite-Pirat" : "Pirat");
    // Combo-Multiplikator (Skilltree, ComboKill lief schon in DamageShip):
    // Prämie mal Faktor, auf Zehner gerundet
    const float combo = ComboFactor(ps);
    const int bounty = static_cast<int>(lroundf(static_cast<float>(elite ? cfg::ORBIT_BOUNTY_ELITE : cfg::ORBIT_BOUNTY_PIRATE) * combo / 10.0f)) * 10;
    const std::string comboText = combo > 1.001f ? Fmt("  (Combo x%.2f)", combo) : std::string();
    OrbitPay(ps, bounty, Fmt("%s abgeschossen! +%s Punkte%s", name, Points(bounty).c_str(), comboText.c_str()));
}

// Punkte aufs Konto (Abschuss, Anteil am Mutterschiff) mit Meldung; danach
// das Ziel prüfen. Auf der Alien-Station zählt nur der Sieg über die
// Station (AlienStationDown), auf der Schlachtkarte nur der Sieg über die
// Großkampfschiffe (BattleWon), nicht der Kontostand.
// Einzelspieler: Ist die Alien-Station noch nicht besiegt, endet die Runde
// wie auf dem Mond mit dem Siegesbildschirm ("Weiter zur Alien-Station",
// main.cpp). Im Mehrspieler schickt der Server den Spieler dorthin.
void World::OrbitPay(PlayerState& ps, int points, const std::string& text) {
    ps.balance += points;
    Notify(ps, text, Color{255, 210, 130, 255});
    if (alien || battle || ps.balance < cfg::GOAL_POINTS) return;
    if (!ps.orbitGoal) {
        ps.orbitGoal = true;
        Notify(ps, "Kartenwechsel frei: Mond und All im Reiter Karte (Handelsstation, Trägerschiff).", Color{150, 230, 255, 255});
    }
    if (isServer) {
        GoalReached(ps);
    } else if (!ps.alienGoal && !simulation) {
        if (outcome == Outcome::None) {
            outcome = Outcome::Won;
            outcomeT = 0.0f;
            if (const Ship* sp = PlayerShip(ps)) SoundAt(Sfx::Victory, sp->pos, 1.0f, 0.4f, ps.id);
        }
    } else {
        NextRound(ps);
    }
}

// Einzelspieler: Ziel erreicht auf der Weltraumkarte oder, bei freiem
// Kartenwechsel, auf dem Mond. Statt Siegesbildschirm eine neue Runde auf
// derselben Karte.
void World::NextRound(PlayerState& ps) {
    ++ps.goals;
    Notify(ps, "ZIEL ERREICHT! Neue Runde: Dein Kontostand beginnt wieder bei 0.", Color{110, 240, 170, 255});
    if (const Ship* sp = PlayerShip(ps)) SoundAt(Sfx::Victory, sp->pos, 1.0f, 0.4f, ps.id);
    ps.balance = 0;
}
