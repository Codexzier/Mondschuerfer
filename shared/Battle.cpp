// ---------------------------------------------------------------------------
// Battle.cpp – Schlachtkarte, die vierte Karte der Piloten, und die
// Container-Mission (Teil der Klasse World, Deklarationen in World.hpp,
// Zahlenwerte in Config.hpp unter BATTLE_* und CONTAINER_*).
//
// Wer die Alien-Station zum ersten Mal besiegt (AlienStation.cpp), fliegt hier
// weiter:
//   - offenes Schlachtfeld, größer als die Weltraumkarte (fieldHalf =
//     cfg::BATTLE_HALF), kein Boden, keine Kristalle (World::orbit gilt auch
//     hier, dazu World::battle);
//   - im Norden drei Alien-Großkampfschiffe (Capital, Platzhalter
//     alien-mothership) mit je vier leuchtenden Schwachstellen. Treffer an
//     einer Schwachstelle zählen voll, Rumpftreffer nur mit
//     cfg::BATTLE_HULL_FACTOR (an der nächsten Schwachstelle). Jede zerstörte
//     Schwachstelle bringt dem Schützen cfg::BATTLE_WEAK_BOUNTY und
//     hinterlässt Trümmer; sind alle vier weg, explodiert das Schiff und
//     cfg::BATTLE_CAPITAL_BOUNTY wird nach Schadensanteil verteilt;
//   - im Süden zwei verbündete Großkampfschiffe (Platzhalter Trägerschiff,
//     unverwundbar, fangen Alien-Geschosse ab) und ganz unten das
//     Trägerschiff mit Werft und Raumschiffsverkäufer. Dort werden beim
//     Andocken die Trümmer aus dem Laderaum verkauft (World::Dock);
//   - Jäger beider Seiten: Aliens (Typ 1 und Tarnschiffe, SpawnPirate an
//     den Alien-Großkampfschiffen) und verbündete Jäger (ShipKind::Ally,
//     SpawnAlly, KI in Ai.cpp). Jedes abgeschossene Schiff hinterlässt
//     Trümmer (World::Update, AddBattleWreck), auch bei Abschüssen der
//     Verbündeten. Abschussprämien wie im All (OrbitBounty, mit Combo);
//   - Ziel: alle drei Alien-Großkampfschiffe zerstören, ohne Zeitlimit
//     (BattleWon, PlayerState::battleGoal: Kartenwechsel zu allen vier
//     Karten frei). Nach cfg::BATTLE_RESPAWN beginnt eine neue Schlacht.
//
// Container-Mission (Raumschiffsverkäufer, Weltraumkarte und Schlachtkarte,
// braucht die Traktor-Kupplung): ein Alien-Frachter (ShipKind::Freighter)
// mit Begleitschutz. Abgeschossen lässt er einen Container treiben
// (ContainerDrop), der mit [F] angekoppelt wird (CouplePod) und dann hinter
// dem Schiff hängt; das Schiff fliegt langsamer (Ship::towSpeed). Nahe einem
// Trägerschiff ist er abgeliefert (UpdateContainerMission).
//
// Aufrufer: main.cpp (NewBattle beim Sprung von der Alien-Station und beim
// Kartenwechsel), Save.cpp (NewBattle beim Laden), World::UpdateOrbit
// (UpdateBattle), World::UpdateBullets (HitCapital), World.cpp Abschnitt
// "Missionen" (Container-Mission). Gezeichnet wird in src/Render.cpp, das
// HUD steht in src/Hud.cpp.
// ---------------------------------------------------------------------------
#include "World.hpp"
#include "Models.hpp"
#include <algorithm>
#include <cmath>

namespace {
// Oberkante der Großkampfschiffe knapp unter der Flughöhe wie in Orbit.cpp,
// die Jäger fliegen über sie hinweg
constexpr float DECK_Y = cfg::SHIP_ALTITUDE - 1.2f;
constexpr float CARRIER_X = 35.0f;   // Trägerschiffe links und rechts der Mitte (wie Orbit.cpp)

// Punkte mit Tausenderpunkten ("2.000") für die Meldungen
std::string Points(long long v) {
    std::string t = std::to_string(v);
    for (int i = static_cast<int>(t.size()) - 3; i > 0; i -= 3) t.insert(static_cast<size_t>(i), ".");
    return t;
}

// Schwachstelle in der Welt (in Flughöhe, dort fliegen die Geschosse)
Vector3 WeakPos(const Capital& c, const WeakPoint& w) {
    return {c.pos.x + w.off.x, cfg::SHIP_ALTITUDE, c.pos.z + w.off.z};
}

// Liegt p (x/z) im Rumpf, dem um yaw gedrehten Rechteck hx x hz?
bool InHull(const Capital& c, Vector3 p) {
    const float dx = p.x - c.pos.x, dz = p.z - c.pos.z;
    const float cs = cosf(c.yaw), sn = sinf(c.yaw);
    const float lx = dx * cs - dz * sn, lz = dx * sn + dz * cs;
    return fabsf(lx) < c.hx && fabsf(lz) < c.hz;
}
} // namespace

float World::CarrierZ() const { return battle ? cfg::BATTLE_CARRIER_Z : cfg::ORBIT_CARRIER_Z; }

void World::NewBattle(unsigned int newSeed, long long delivered) {
    *this = World{};
    seed = newSeed;
    rng.seed(seed);
    orbit = true;
    battle = true;
    fieldHalf = cfg::BATTLE_HALF;
    // Insgesamt abgeliefert (vom Mond): bestimmt, wie stark die Jäger sind
    totalDelivered = delivered;
    ResolveModels();
    mdl.pirateA = mdl.pirateB = ModelId(cfg::ORBIT_PIRATE_MODEL);
    mdl.elite = ModelId(cfg::ALIEN_CLOAKER_MODEL);

    // Das Trägerschiff ganz im Süden: Werft und Raumschiffsverkäufer (wie im All)
    AddCarrier(StationType::Shipyard, "Werft", "carrier/carrier-a", -CARRIER_X);
    AddCarrier(StationType::Dealer, "Raumschiffsverkäufer", "carrier/carrier-b", CARRIER_X);
    lastStage = StationStage();
    PlaceCapitals(true);

    // Ein Spieler mit neuem Schiff vor dem Trägerschiff (wie NewOrbit)
    players.push_back(PlayerState{});
    PlayerState& ps = players[0];
    Ship p = MakeShip(ShipKind::Player, StartPos());
    p.yaw = StartYaw();
    p.playerId = ps.id;
    ships.push_back(p);
    ps.shipId = p.id;
    ApplyUpgrades(ps, true);

    for (int i = 0; i < cfg::BATTLE_ALIENS; ++i) SpawnPirate();
    for (int i = 0; i < cfg::BATTLE_ALLIES; ++i) SpawnAlly();
    allySpawnT = 5.0f;
    Notify(ps, "Schlachtkarte! Zerstöre die drei Alien-Großkampfschiffe im Norden.", Color{215, 140, 255, 255});
    Notify(ps, "Triff ihre leuchtenden Schwachstellen. Trümmer verkaufst du am Trägerschiff.", Color{200, 220, 255, 255});
}

// Drei Alien-Großkampfschiffe im Norden (links, Mitte, rechts), mit der Nase
// nach Süden, je vier Schwachstellen an den Ecken des Rumpfs. allies: dazu
// die beiden verbündeten im Süden (nur beim Anlegen der Karte; sie bleiben).
void World::PlaceCapitals(bool allies) {
    auto make = [&](bool isAlien, float x, float z, float yaw) {
        Capital c;
        c.id = nextId++;
        c.alien = isAlien;
        c.model = ModelId(isAlien ? cfg::BATTLE_ALIEN_MODEL : cfg::BATTLE_ALLY_MODEL);
        c.scale = isAlien ? cfg::BATTLE_ALIEN_SCALE : cfg::BATTLE_ALLY_SCALE;
        const BoundingBox b = ModelBounds(c.model);
        c.pos = {x, DECK_Y - b.max.y * c.scale, z};
        c.yaw = yaw;
        c.hx = (b.max.x - b.min.x) * 0.5f * c.scale * 0.9f;
        c.hz = (b.max.z - b.min.z) * 0.5f * c.scale * 0.9f;
        c.r = (c.hx + c.hz) * 0.5f / 0.9f;
        c.gunT = Rand(0.0f, cfg::BATTLE_GUN_INTERVAL);
        if (isAlien) {
            // Schwachstellen knapp innerhalb der Rumpfecken: Wer auf sie
            // zielt, trifft sie, bevor das Geschoss den Rumpf erreicht
            const float cs = cosf(yaw), sn = sinf(yaw);
            for (int k = 0; k < cfg::BATTLE_WEAK_POINTS; ++k) {
                const float lx = (k % 2 == 0 ? -1.0f : 1.0f) * c.hx * 0.85f;
                const float lz = (k < 2 ? -1.0f : 1.0f) * c.hz * 0.88f;
                c.weak[k].off = {lx * cs + lz * sn, 0.0f, -lx * sn + lz * cs};
                c.weak[k].hp = c.weak[k].maxHp = cfg::BATTLE_WEAK_HP;
            }
        }
        capitals.push_back(c);
    };
    capitals.erase(std::remove_if(capitals.begin(), capitals.end(), [](const Capital& c) { return c.alien; }), capitals.end());
    for (int i = 0; i < cfg::BATTLE_CAPITALS; ++i)
        make(true, static_cast<float>(i - 1) * cfg::BATTLE_ALIEN_X, cfg::BATTLE_ALIEN_Z, PI);
    if (allies) {
        make(false, -cfg::BATTLE_ALLY_X, cfg::BATTLE_ALLY_Z, 0.0f);
        make(false, cfg::BATTLE_ALLY_X, cfg::BATTLE_ALLY_Z, 0.0f);
    }
}

// Ein Schritt der Schlachtkarte (aus UpdateOrbit): Tarnung der Aliens,
// zerstörte Großkampfschiffe wegräumen, neue Schlacht nach dem Sieg,
// verbündete Jäger nachschieben, Geschütze der Großkampfschiffe.
void World::UpdateBattle(float dt) {
    UpdateAlienShips(dt, false);   // keine Erholung wie an der Alien-Station, nur Tarnung
    capitals.erase(std::remove_if(capitals.begin(), capitals.end(), [](const Capital& c) { return c.alien && c.WeakLeft() == 0; }),
                   capitals.end());
    for (Capital& c : capitals)
        for (WeakPoint& w : c.weak) w.hitFlash = std::max(0.0f, w.hitFlash - dt * 3.0f);

    if (battleDownT > 0.0f) {
        battleDownT -= dt;
        if (battleDownT <= 0.0f) {
            battleDownT = 0.0f;
            PlaceCapitals(false);
            for (PlayerState& ps : players)
                Notify(ps, "Neue Schlacht! Drei Alien-Großkampfschiffe sind im Norden aufgetaucht.", Color{215, 140, 255, 255});
        }
    }

    int allies = 0;
    for (const Ship& s : ships)
        if (s.kind == ShipKind::Ally && !s.dead) ++allies;
    allySpawnT -= dt;
    if (allies < cfg::BATTLE_ALLIES && allySpawnT <= 0.0f) {
        SpawnAlly();
        allySpawnT = Rand(3.0f, 6.0f);
    }

    // Geschütze: alle BATTLE_GUN_INTERVAL Sekunden je ein Schuss auf die
    // BATTLE_GUNS nächsten Jäger der Gegenseite in Reichweite (Abstand zur
    // Hülle). Die Verbündeten sehen keine getarnten Aliens.
    for (Capital& c : capitals) {
        c.gunT -= dt;
        if (c.gunT > 0.0f) continue;
        c.gunT = cfg::BATTLE_GUN_INTERVAL;
        std::vector<std::pair<float, int>> targets;   // Abstand, Index in ships
        for (int i = 0; i < static_cast<int>(ships.size()); ++i) {
            const Ship& s = ships[static_cast<size_t>(i)];
            if (!Targetable(s)) continue;
            if (c.alien ? s.faction != Faction::Player : (s.faction != Faction::Pirate || Cloaked(s))) continue;
            const float d = Dist2D(s.pos, c.pos) - c.r;
            if (d <= cfg::BATTLE_GUN_RANGE) targets.push_back({d, i});
        }
        std::sort(targets.begin(), targets.end());
        for (size_t k = 0; k < targets.size() && k < static_cast<size_t>(cfg::BATTLE_GUNS); ++k)
            FireCapitalGun(c, ships[static_cast<size_t>(targets[k].second)]);
    }
}

// Verbündeter Jäger an einem verbündeten Großkampfschiff (ohne sie vor dem
// Trägerschiff)
void World::SpawnAlly() {
    std::vector<const Capital*> home;
    for (const Capital& c : capitals)
        if (!c.alien) home.push_back(&c);
    Vector3 p{Rand(-100.0f, 100.0f), 0.0f, CarrierZ() - 70.0f};
    if (!home.empty()) {
        const Capital& c = *home[static_cast<size_t>(RandInt(0, static_cast<int>(home.size()) - 1))];
        const float ang = Rand(0.0f, 2.0f * PI);
        p = {c.pos.x + sinf(ang) * (c.r + 8.0f), 0.0f, c.pos.z + cosf(ang) * (c.r + 8.0f)};
    }
    Ship s = MakeShip(ShipKind::Ally, p);
    s.ai = AiState::Wander;
    s.waypoint = s.pos;
    ships.push_back(s);
}

// Ein Schuss eines Großkampfschiffs von seiner Hülle aus, mit Vorhalt wie bei
// den Geschütztürmen. Aliens: ownerId -2 und Faction::Pirate (trifft wie ein
// Alien-Geschoss Spieler und Verbündete). Verbündete: ownerId -1 wie ein
// Geschützturm (trifft nur Aliens).
void World::FireCapitalGun(const Capital& c, const Ship& target) {
    const float d = std::max(0.001f, Dist2D(target.pos, c.pos));
    const Vector3 out{(target.pos.x - c.pos.x) / d, 0.0f, (target.pos.z - c.pos.z) / d};
    const Vector3 from{c.pos.x + out.x * c.r * 0.8f, cfg::SHIP_ALTITUDE, c.pos.z + out.z * c.r * 0.8f};
    const Vector3 lead = Vector3Add(target.pos, Vector3Scale(target.vel, Dist2D(from, target.pos) / cfg::BULLET_SPEED));
    Bullet b;
    b.pos = from;
    b.vel = Vector3Scale(ForwardFromYaw(YawTowards(from, lead) + Rand(-0.03f, 0.03f)), cfg::BULLET_SPEED);
    b.vel.y = 0.0f;
    b.life = (cfg::BATTLE_GUN_RANGE + c.r * 0.3f) / cfg::BULLET_SPEED + 0.2f;
    b.damage = cfg::BATTLE_GUN_DAMAGE;
    b.faction = c.alien ? Faction::Pirate : Faction::Player;
    b.ownerId = c.alien ? -2 : -1;
    bullets.push_back(b);
    SoundAt(Sfx::TurretShot, from);
}

// Trifft das Geschoss ein Großkampfschiff (aus UpdateBullets)? Die Aliens
// nehmen Geschosse von Spielern und Verbündeten: zuerst die Schwachstellen
// (voller Schaden), dann der Rumpf (Anteil an der nächsten Schwachstelle).
// Die verbündeten fangen Alien-Geschosse mit dem Rumpf ab. true = Geschoss weg.
bool World::HitCapital(Bullet& b) {
    for (Capital& c : capitals) {
        if (c.alien && c.WeakLeft() == 0) continue;   // zerstört, wird in UpdateBattle weggeräumt
        if (c.alien != (b.faction == Faction::Player)) continue;
        if (Dist2D(b.pos, c.pos) > c.hx + c.hz + cfg::BATTLE_WEAK_RADIUS) continue;   // schnell aussortieren
        if (c.alien) {
            for (int k = 0; k < cfg::BATTLE_WEAK_POINTS; ++k) {
                if (c.weak[k].hp <= 0.0f || Dist2D(b.pos, WeakPos(c, c.weak[k])) > cfg::BATTLE_WEAK_RADIUS) continue;
                b.life = 0.0f;
                SpawnSparks(b.pos, Color{255, 120, 90, 255}, 9);
                SoundAt(Sfx::HitMetal, b.pos);
                DamageWeakPoint(c, k, b.damage, b.ownerPlayer);
                return true;
            }
        }
        if (!InHull(c, b.pos)) continue;
        b.life = 0.0f;
        SpawnSparks(b.pos, c.alien ? Color{255, 200, 90, 255} : Color{255, 90, 80, 255}, 5);
        if (c.alien) {
            int best = -1;
            float bestD = 1e9f;
            for (int k = 0; k < cfg::BATTLE_WEAK_POINTS; ++k) {
                const float d = Dist2D(b.pos, WeakPos(c, c.weak[k]));
                if (c.weak[k].hp > 0.0f && d < bestD) { bestD = d; best = k; }
            }
            SoundAt(Sfx::HitMetal, b.pos);
            if (best >= 0) DamageWeakPoint(c, best, b.damage * cfg::BATTLE_HULL_FACTOR, b.ownerPlayer);
        }
        return true;
    }
    return false;
}

// Schaden an einer Schwachstelle. Der Schaden der Spieler zählt für die
// Belohnung des Großkampfschiffs (höchstens der Rest der Schwachstelle).
// Zerstört: Explosion, Trümmer, BATTLE_WEAK_BOUNTY für den Schützen (ohne
// Combo); die letzte zerstört das ganze Schiff (CapitalDown).
void World::DamageWeakPoint(Capital& c, int k, float dmg, int attackerPlayerId) {
    WeakPoint& w = c.weak[k];
    if (w.hp <= 0.0f) return;
    if (attackerPlayerId >= 0) {
        const float done = std::min(dmg, w.hp);
        auto it = std::find_if(c.damage.begin(), c.damage.end(), [&](const auto& e) { return e.first == attackerPlayerId; });
        if (it != c.damage.end()) it->second += done;
        else c.damage.push_back({attackerPlayerId, done});
    }
    w.hp -= dmg;
    w.hitFlash = 1.0f;
    if (w.hp > 0.0f) return;
    w.hp = 0.0f;
    const Vector3 at = WeakPos(c, w);
    Explosion(at, 2.2f);
    SoundAt(Sfx::ShipExplode, at);
    AddBattleWreck(at, ModelId("meteor_half"), cfg::BATTLE_SALVAGE_WEAK);
    const int left = c.WeakLeft();
    for (PlayerState& ps : players) {
        if (ps.id == attackerPlayerId)
            OrbitPay(ps, cfg::BATTLE_WEAK_BOUNTY, Fmt("Schwachstelle zerstört! +%s Punkte  (noch %d an diesem Schiff)",
                                                      Points(cfg::BATTLE_WEAK_BOUNTY).c_str(), left));
        else
            Notify(ps, Fmt("Eine Schwachstelle wurde zerstört (noch %d an diesem Schiff).", left), Color{255, 210, 130, 255});
    }
    if (left == 0) CapitalDown(c);
}

// Alle Schwachstellen zerstört: große Explosion, das Schiff ist weg
// (UpdateBattle räumt es im nächsten Schritt weg). BATTLE_CAPITAL_BOUNTY nach
// Anteil am Schaden (wie BossBounty, Orbit.cpp). Das letzte Alien-Schiff
// gewinnt die Schlacht.
void World::CapitalDown(Capital& c) {
    for (int k = 0; k < 8; ++k) {
        const float ang = k * (PI / 4.0f) + Rand(-0.3f, 0.3f), d = c.r * Rand(0.2f, 0.9f);
        Explosion({c.pos.x + sinf(ang) * d, DECK_Y, c.pos.z + cosf(ang) * d}, 3.0f);
    }
    Explosion({c.pos.x, DECK_Y, c.pos.z}, 4.0f);
    shake = 1.0f;
    float total = 0.0f;
    for (const auto& [id, dmg] : c.damage)
        if (FindPlayer(id)) total += dmg;
    int left = 0;
    for (const Capital& o : capitals)
        if (o.alien && o.WeakLeft() > 0) ++left;
    for (PlayerState& ps : players) {
        float mine = 0.0f;
        for (const auto& [id, dmg] : c.damage)
            if (id == ps.id) mine = dmg;
        if (total > 0.0f && mine > 0.0f) {
            const int pct = static_cast<int>(lroundf(mine / total * 100.0f));
            const int points = static_cast<int>(lroundf(cfg::BATTLE_CAPITAL_BOUNTY * mine / total));
            OrbitPay(ps, points, Fmt("Alien-Großkampfschiff zerstört! Dein Anteil %d %%: +%s Punkte", pct, Points(points).c_str()));
        } else {
            Notify(ps, "Ein Alien-Großkampfschiff wurde zerstört!", Color{215, 140, 255, 255});
        }
        if (left > 0) Notify(ps, Fmt("Noch %d Alien-Großkampfschiff%s.", left, left == 1 ? "" : "e"), Color{200, 220, 255, 255});
        if (const Ship* sp = PlayerShip(ps)) SoundAt(Sfx::CrashBoom, sp->pos, 1.0f, 0.0f, ps.id);
    }
    c.damage.clear();
    if (left == 0) BattleWon();
}

// Alle Alien-Großkampfschiffe zerstört: Die Schlacht ist für alle Piloten
// auf der Karte gewonnen (battleGoal: Kartenwechsel zu allen vier Karten
// frei). Nach BATTLE_RESPAWN kommt eine neue Schlacht. Einzelspieler: gleich
// speichern (main.cpp).
void World::BattleWon() {
    battleDownT = cfg::BATTLE_RESPAWN;
    for (PlayerState& ps : players) {
        ++ps.goals;
        Notify(ps, "SCHLACHT GEWONNEN! Alle Alien-Großkampfschiffe sind zerstört.", Color{110, 240, 170, 255});
        if (!ps.battleGoal) {
            ps.battleGoal = true;
            Notify(ps, "Karte geschafft! Am Trägerschiff kannst du jetzt zwischen allen vier Karten wechseln.", Color{110, 240, 170, 255});
        }
        Notify(ps, Fmt("Eine neue Schlacht beginnt in %.0f Sekunden.", cfg::BATTLE_RESPAWN), Color{200, 220, 255, 255});
        if (const Ship* sp = PlayerShip(ps)) SoundAt(Sfx::Victory, sp->pos, 1.0f, 0.6f, ps.id);
    }
    wantAutosave = !isServer && !simulation;
}

// Trümmer im All: liegen in BATTLE_WRECK_Y, werden wie ein Wrack abgebaut
// (mit Traktorstrahl im Flug, World::UpdatePlayer)
void World::AddBattleWreck(Vector3 pos, int model, int amount) {
    Wreck w;
    w.id = nextId++;
    w.pos = {pos.x, cfg::BATTLE_WRECK_Y, pos.z};
    w.yaw = Rand(0.0f, 2.0f * PI);
    w.tilt = Rand(-0.35f, 0.35f);
    w.model = model;
    w.amount = amount;
    w.initial = amount;
    wrecks.push_back(w);
}

// ===========================================================================
// Container-Mission
// ===========================================================================
// Angenommen (AcceptMission): ein Alien-Frachter mit CONTAINER_ESCORTS
// Begleitern weit weg vom Spieler, auf der Schlachtkarte auf der Seite der
// Aliens. Die Begleiter halten sich beim Frachter (Ai.cpp).
void World::StartContainerMission(Mission& m, Vector3 shipPos) {
    Vector3 c{};
    if (battle) {
        c = {Rand(-300.0f, 300.0f), 0.0f, Rand(-200.0f, -60.0f)};
    } else {
        c = RandomFreePos(cfg::STATION_SAFE_RADIUS + 60.0f, 120.0f);
        for (int k = 0; k < 20 && !spaceStations.empty() && Dist2D(c, spaceStations[0].pos) < spaceStations[0].r + 40.0f; ++k)
            c = RandomFreePos(cfg::STATION_SAFE_RADIUS + 60.0f, 120.0f);
    }
    Ship f = MakeShip(ShipKind::Freighter, c);
    f.yaw = YawTowards(c, shipPos);
    f.ai = AiState::Wander;
    f.waypoint = c;
    f.mission = m.id;
    ships.push_back(f);
    for (int i = 0; i < cfg::CONTAINER_ESCORTS; ++i) {
        const float ang = static_cast<float>(i) * (2.0f * PI / cfg::CONTAINER_ESCORTS);
        Ship e = MakeShip(ShipKind::Pirate, {c.x + sinf(ang) * 9.0f, 0.0f, c.z + cosf(ang) * 9.0f});
        e.ai = AiState::Wander;
        e.waypoint = e.pos;
        e.mission = m.id;
        ships.push_back(e);
    }
    m.leg = 0;
    m.alive = 1;
}

// Frachter abgeschossen (MissionShipDown, egal von wem): Sein Container
// treibt an der Stelle.
void World::ContainerDrop(const Ship& freighter) {
    Mission* m = FindMission(freighter.mission);
    if (!m) return;
    CargoPod pod;
    pod.id = nextMissionId++;
    pod.mission = m->id;
    pod.owner = m->owner;
    pod.pos = {freighter.pos.x, cfg::BATTLE_WRECK_Y, freighter.pos.z};
    pod.yaw = freighter.yaw;
    pods.push_back(pod);
    m->leg = 1;
    m->alive = 0;
    if (PlayerState* ps = FindPlayer(m->owner))
        Notify(*ps, "Frachter zerstört! Flieg zum Container und koppel ihn an [F].", Color{255, 230, 120, 255});
}

// Taste F am Container der eigenen Mission (InteractTarget kind 7)
void World::CouplePod(PlayerState& ps, int podId) {
    auto it = std::find_if(pods.begin(), pods.end(), [&](const CargoPod& p) { return p.id == podId && p.owner == ps.id; });
    if (it == pods.end() || it->towed) return;
    it->towed = true;
    if (Mission* m = FindMission(it->mission)) m->leg = 2;
    SoundAt(Sfx::Discover, it->pos, 1.0f, 0.0f, ps.id);
    SpawnSparks(it->pos, Color{120, 200, 255, 255}, 14);
    Notify(ps, "Container angekoppelt! Schlepp ihn zu einem Trägerschiff.", Color{255, 230, 120, 255});
}

// Ein Schritt der Container-Mission (aus UpdateMissions): Markierungen,
// Container hinter dem Schiff herziehen (Schiff langsamer), abliefern nahe
// einem Trägerschiff. Fehlt der Frachter, ohne dass ein Container treibt,
// ist die Mission gescheitert.
void World::UpdateContainerMission(Mission& m, PlayerState& ps, float dt, std::vector<std::pair<int, bool>>& ended) {
    if (m.leg == 0) {
        bool alive = false;
        for (const Ship& s : ships) {
            if (s.mission != m.id || s.dead || s.crashing) continue;
            if (s.kind == ShipKind::Freighter) alive = true;
            ps.markers.push_back({1, s.pos});
        }
        if (!alive) ended.push_back({m.id, false});
        return;
    }
    auto it = std::find_if(pods.begin(), pods.end(), [&](const CargoPod& p) { return p.mission == m.id; });
    if (it == pods.end()) {
        ended.push_back({m.id, false});
        return;
    }
    CargoPod& pod = *it;
    Ship* own = PlayerShip(ps);
    if (!pod.towed || !own || own->dead || own->crashing) {
        ps.markers.push_back({0, pod.pos});
        return;
    }
    own->towSpeed = cfg::CONTAINER_TOW_SPEED;
    const Vector3 fwd = ForwardFromYaw(own->yaw);
    const Vector3 tow{own->pos.x - fwd.x * cfg::CONTAINER_TOW_DIST, cfg::BATTLE_WRECK_Y, own->pos.z - fwd.z * cfg::CONTAINER_TOW_DIST};
    pod.pos = Vector3Lerp(pod.pos, tow, 1.0f - expf(-4.0f * dt));
    pod.yaw = own->yaw;
    // Ziel: das nächste Trägerschiff (Werft oder Raumschiffsverkäufer)
    int best = -1;
    float bestD = 1e9f;
    for (int i = 0; i < static_cast<int>(stations.size()); ++i) {
        const float d = Dist2D(stations[static_cast<size_t>(i)].pos, own->pos);
        if (d < bestD) { bestD = d; best = i; }
    }
    if (best < 0) return;
    ps.markers.push_back({2, stations[static_cast<size_t>(best)].pos});
    if (bestD <= cfg::CONTAINER_DELIVER_RANGE) {
        m.progress = 1;
        ended.push_back({m.id, true});
    }
}
