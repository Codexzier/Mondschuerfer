// ---------------------------------------------------------------------------
// Hud.cpp – HUD, Minikarte, Stationsfenster und Endbildschirme
// (Schnittstelle: Hud.hpp).
//
// Wofür ist die Datei da?
//   Sie zeichnet die 2D-Oberfläche über dem 3D-Bild der Welt. Alle Werte
//   (Kontostand, Schild, Lager, Meldungen ...) werden in jedem Frame frisch
//   aus der World gelesen; das HUD speichert selbst fast nichts (nur die
//   "Reserve" rechts oben, siehe SetHudRightReserve).
//
// Wer benutzt sie?
//   src/main.cpp (Einzelspieler, Pause, Simulation) und src/Multiplayer.cpp
//   (Mehrspieler). Im Mehrspieler ist die World eine vom Server gefüllte
//   Spiegelwelt (NetClient.cpp); der eigene Spieler steht dort genauso in
//   players[0] und das eigene Schiff in ships[0]. Deshalb funktioniert jede
//   Funktion hier unverändert in beiden Spielarten.
//
// Abhängigkeiten:
//   - shared/World.hpp (Daten), shared/Config.hpp (Balancing-Werte für
//     Anzeigen wie "Tempo 16 -> 19"), shared/Util.hpp (Dist2D, ForwardFromYaw).
//   - Ui.hpp: alle Bausteine (Text, Panel, Bar, Button) und Farben.
//   - Controls.hpp: Tastennamen passend zum zuletzt benutzten Gerät
//     ("[F] Andocken" bzw. "[Y] Andocken" / "[Dreieck] Andocken") und die
//     Zeilen der Tastenhilfe.
//   - ClientConfig.hpp: g_clientConfig.subtitles (Optionen: Untertitel der
//     Funksprüche an/aus) und enemyBars (HP-Balken über Gegnern zu Fuß).
//   - Audio.hpp: g_audio für den Ton "Abgelehnt" (Sfx::Denied), wenn etwas
//     zu teuer ist. Der Ton entsteht direkt hier im Client, auch im
//     Mehrspieler – es ist reine Bedien-Rückmeldung, der Server weiß davon nichts.
//   - Assets.hpp wird hier nicht direkt gebraucht (liefert nur nebenbei
//     raylib.h/raymath.h, die ohnehin über World.hpp kommen).
//   - raylib: 2D-Zeichnen (DrawRectangle..., DrawTriangle, Farbverläufe) und
//     GetWorldToScreen (3D-Weltpunkt -> Bildschirmpixel).
//
// Größen und Koordinaten:
//   Alle Maße sind für ein 1500 x 900 Pixel großes Fenster ausgelegt und
//   werden mit s = Scale() multipliziert (siehe Ui.cpp). "360 * s" heißt also
//   "360 Pixel bei Referenzgröße". Bildschirmkoordinaten: (0,0) links oben,
//   x nach rechts, y nach unten.
//
// Ablauf von DrawHud (Zeichenreihenfolge = was später kommt, liegt oben):
//   1. roter Warnrand (Treffer oder Schild < 30 %)
//   2. Stationsnamen bzw. Randpfeile
//   3. Statusfenster oben links
//   4. Minikarte oben rechts
//   5. Mission oben in der Mitte, Meldungen darunter
//   6. Kontext-Hinweis unten ("[F] Andocken ...", Abbau-Fortschritt)
//   7. Funkspruch (Mission, Start, Fortsetzen) unten rechts
//   8. Tastenhilfe unten links
// Zu Fuß (Trupp, Ego-Ansicht) zeichnet DrawHud stattdessen DrawTrooperHud:
// roter Warnrand, HP-Balken über den Gegnern, Fadenkreuz, Schild und
// Munition, Kameraden, Minikarte, Richtung zum Tor, Meldungen, "Gefallen",
// Tastenhilfe.
// ---------------------------------------------------------------------------
#include "Hud.hpp"
#include "Assets.hpp"
#include "Audio.hpp"
#include "ClientConfig.hpp"
#include "ClipPlayer.hpp"
#include "Controls.hpp"
#include "Ui.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <utility>

using namespace ui;

namespace {

// Rechte obere Ecke, die Randpfeile meiden (siehe SetHudRightReserve). 0 = Standard.
float g_rightReserveW = 0.0f;
float g_rightReserveBottom = 0.0f;
float g_leftReserve = 0.0f;           // SetHudLeftReserve (Chatfenster unten links)

// Eine Zeile des Statusfensters: Beschriftung links (grau), Wert rechts,
// darunter ein Balken mit dem Füllstand frac (0..1). Belegt 36 * s Pixel Höhe.
void StatBar(float x, float y, float w, const char* label, const std::string& value, float frac, Color col) {
    const float s = Scale();
    Text(label, x, y, 20 * s, MUTED);
    TextRight(value, x + w, y, 20 * s, TEXT);
    Bar({x, y + 24 * s, w, 12 * s}, frac, col);
}

// Name über einer Station. Liegt sie außerhalb des Bildes, zeigt ein Pfeil am
// Bildrand in ihre Richtung (nur für die nächste Station jeder Art: edgeArrow).
//
// GetWorldToScreen(punkt, kamera) rechnet einen 3D-Weltpunkt mit denselben
// Matrizen wie BeginMode3D (View- und Projektionsmatrix der Kamera) in
// Bildschirmpixel um. Das Ergebnis kann auch außerhalb des Fensters liegen
// (negativ oder größer als Breite/Höhe) – genau das nutzt der Randpfeil.
// Vorsicht: Für Punkte HINTER der Kamera (hinter ihrer Bildebene) liefert
// die Projektion gespiegelte Koordinaten, weil dabei durch einen negativen
// Wert geteilt wird. Mit der Spielkamera (30 hoch, 27 nach +z, Zoom 1)
// betrifft das Stationen, die mehr als etwa 50 Einheiten in +z-Richtung
// ("unten" im Bild) liegen. Für sie wird die Richtung des Randpfeils deshalb
// aus der Lage am Boden berechnet (ArrowDirection).
// Richtung (in Bildschirmkoordinaten, y nach unten) von der Bildmitte zu
// einem Weltpunkt, der nicht im Bild ist. Liegt er vor der Kamera, ist das
// einfach der projizierte Punkt minus Bildmitte. Liegt er dahinter, wäre die
// Projektion gespiegelt; dann zählt nur die Lage am Boden (x/z) relativ zum
// Kameraziel: "vorwärts" ist die Blickrichtung der Kamera am Boden (im Bild
// oben), "rechts" steht senkrecht dazu (im Bild rechts).
Vector2 ArrowDirection(const Camera3D& cam, Vector3 point, Vector2 projected, Vector2 center) {
    const Vector3 look = Vector3Subtract(cam.target, cam.position);
    const bool behind = Vector3DotProduct(Vector3Subtract(point, cam.position), look) <= 0.0f;
    if (!behind) return Vector2Subtract(projected, center);
    Vector2 fwd{look.x, look.z};
    if (Vector2Length(fwd) < 1e-4f) fwd = {0.0f, -1.0f};   // Kamera genau senkrecht: -z gilt als oben
    fwd = Vector2Normalize(fwd);
    const Vector2 right{-fwd.y, fwd.x};
    const Vector2 delta{point.x - cam.target.x, point.z - cam.target.z};
    // Bildschirm: x = Anteil nach rechts, y = Anteil nach hinten (y wächst nach unten)
    return {Vector2DotProduct(delta, right), -Vector2DotProduct(delta, fwd)};
}

// Farbe einer Stationsart (Namen, Randpfeile, Minikarte):
// Handel = Orange (ACCENT), Werft = Hellblau, Raumschiffsverkäufer = Lime-Grün
constexpr Color YARD_COLOR{120, 210, 255, 255};
constexpr Color DEALER_COLOR{150, 255, 90, 255};
Color StationColor(StationType t) {
    return t == StationType::Trade ? ACCENT : (t == StationType::Shipyard ? YARD_COLOR : DEALER_COLOR);
}

void StationLabel(const World& w, const Camera3D& cam, int idx, bool edgeArrow) {
    const float s = Scale();
    const Station& st = w.stations[idx];
    const bool trade = st.type == StationType::Trade;
    // Der Name steht 10 Einheiten über dem Stationsmittelpunkt, also etwa
    // über dem Dach der Station statt mitten im Modell.
    Vector3 top = Vector3Add(st.pos, {0, 10.0f, 0});
    Vector2 p = GetWorldToScreen(top, cam);
    const float W = static_cast<float>(GetScreenWidth()), H = static_cast<float>(GetScreenHeight());
    // Farben wie auf der Minikarte
    Color col = StationColor(st.type);
    // In Großbuchstaben. toupper wirkt nur auf einzelne Bytes, d. h. nur auf
    // ASCII; Umlaute (UTF-8, zwei Bytes) bleiben klein. Das unsigned-char-
    // Umwandeln ist nötig, weil toupper mit negativen char-Werten (Bytes über
    // 127) undefiniert ist.
    std::string upper = st.name;
    for (char& c : upper) c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
    // Handelsstationen wachsen gemeinsam mit allen Lieferungen (World::StationStage,
    // im Mehrspieler die Lieferungen ALLER Spieler) – darum steht die Stufe dabei.
    std::string name = trade ? TextFormat("%s  Stufe %d", upper.c_str(), w.StationStage()) : upper;
    float margin = 40 * s;
    // Zwei Prüfungen: Ist der Namenspunkt (über dem Dach) mit 40 px Abstand
    // zum Rand im Bild, oder wenigstens der Fußpunkt der Station? Steht die
    // Station am oberen Bildrand, liegt der Namenspunkt schon draußen, die
    // Station selbst ist aber zu sehen – dann soll kein Randpfeil erscheinen.
    Vector2 base = GetWorldToScreen(st.pos, cam);
    bool baseOnScreen = base.x > 0 && base.x < W && base.y > 0 && base.y < H;
    bool onScreen = p.x > margin && p.x < W - margin && p.y > margin && p.y < H - margin;
    if (onScreen || baseOnScreen) {
        // Name nicht über den oberen Rand rutschen lassen und nicht unter das
        // Statusfenster oben links (360 x 300 bei Position 16,16 -> mit Rand
        // ungefähr bis x = 400, y = 330).
        float ly = std::max(p.y, 50 * s);
        if (p.x < 400 * s && ly < 360 * s) ly = 360 * s;
        TextCentered(name, p.x, ly, 20 * s, col);
    } else if (edgeArrow) {
        // Randmarkierung in Richtung der Station.
        // Idee: Strahl von der Bildmitte c zum (unsichtbaren) Bildpunkt p.
        // Er wird so verkürzt (Faktor k), dass er genau auf einem Rechteck
        // endet, das 40 px innerhalb des Bildrands liegt. kx/ky sind die
        // Faktoren, mit denen der Strahl den linken/rechten bzw. oberen/unteren
        // Rand träfe; der kleinere davon wird zuerst erreicht.
        // max(1, ...) verhindert eine Division durch 0, wenn d genau
        // waagerecht oder senkrecht ist.
        Vector2 c{W * 0.5f, H * 0.5f};
        Vector2 d = ArrowDirection(cam, top, p, c);
        float kx = (W * 0.5f - margin) / std::max(1.0f, fabsf(d.x));
        float ky = (H * 0.5f - margin) / std::max(1.0f, fabsf(d.y));
        float k = std::min(kx, ky);
        Vector2 e = Vector2Add(c, Vector2Scale(d, k));
        if (e.x < 400 * s && e.y < 370 * s) e.y = 370 * s;              // nicht unter das Statusfenster
        // Rechts oben: Minikarte (230 px + Legende -> ca. 260 breit, 300 hoch)
        // oder im Mehrspieler zusätzlich das Panel "Beste Piloten".
        const float rw = g_rightReserveW > 0.0f ? g_rightReserveW : 260 * s;
        const float rb = g_rightReserveBottom > 0.0f ? g_rightReserveBottom : 300 * s;
        if (e.x > W - rw && e.y < rb) e.y = rb;                          // nicht unter die Minikarte
        // Pfeil als Dreieck: Spitze 14 px in Strahlrichtung, die beiden
        // hinteren Ecken bei +-2,5 rad (ca. +-143°) – ergibt eine schlanke
        // Pfeilspitze.
        float ang = atan2f(d.y, d.x);
        Vector2 tip{e.x + cosf(ang) * 14 * s, e.y + sinf(ang) * 14 * s};
        Vector2 l{e.x + cosf(ang + 2.5f) * 12 * s, e.y + sinf(ang + 2.5f) * 12 * s};
        Vector2 r{e.x + cosf(ang - 2.5f) * 12 * s, e.y + sinf(ang - 2.5f) * 12 * s};
        // raylib zeichnet ein Dreieck nur, wenn die Ecken gegen den
        // Uhrzeigersinn angegeben sind (die andere Seite gilt als "Rückseite"
        // und wird weggelassen). Welche Reihenfolge das hier ist, hängt vom
        // Winkel ab – also einfach beide Reihenfolgen zeichnen.
        DrawTriangle(tip, r, l, col);
        DrawTriangle(tip, l, r, col);
        // Entfernung am Boden (x/z, ohne Höhe) in Welteinheiten, als "m" angezeigt.
        // Der Text steht 34 px vom Pfeil Richtung Bildmitte, damit er nicht
        // über den Bildrand hinausragt.
        int dist = static_cast<int>(Dist2D(w.Player().pos, st.pos));
        std::string t = TextFormat("%s %d m", trade ? "Handel" : (st.type == StationType::Shipyard ? "Werft" : w.alien ? "Träger" : "Schiffe"), dist);
        Vector2 tp = Vector2Subtract(e, Vector2Scale(Vector2Normalize(d), 34 * s));
        TextCentered(t, tp.x, tp.y - 8 * s, 18 * s, col);
    }
}

// Minikarte ("Radar") oben rechts: die ganze Karte (-fieldHalf..+fieldHalf
// in x und z, meist WORLD_HALF, Schlachtkarte BATTLE_HALF) verkleinert auf
// 230 x 230 Pixel.
// Gezeigt werden: Stationen und Wracks immer, entdeckte Lagerstätten immer,
// andere Schiffe nur im Radarkreis von 90 Einheiten um das eigene Schiff,
// Ziele der eigenen Mission überall (pulsierend).
void Minimap(const World& w) {
    const float s = Scale();
    const float size = 230 * s;
    Rectangle r{GetScreenWidth() - size - 16 * s, 16 * s, size, size};
    Panel(r, Color{18, 22, 30, 215});
    // Weltposition -> Punkt auf der Karte. Welt-x wird Karten-x, Welt-z wird
    // Karten-y (die Höhe y spielt keine Rolle). -z liegt oben, so wie im
    // 3D-Bild: Die Kamera schaut immer von +z her auf das Schiff (sie dreht
    // nicht mit), "vorwärts" bei Drehwinkel 0 ist -z (ForwardFromYaw).
    const float half = w.fieldHalf;
    auto map = [&](Vector3 p) {
        return Vector2{r.x + (p.x + half) / (2 * half) * r.width, r.y + (p.z + half) / (2 * half) * r.height};
    };
    // Gitter 6 x 6 (jedes Feld 50 x 50 Welteinheiten), fast durchsichtig (Alpha 18)
    for (int i = 1; i < 6; ++i) {
        float x = r.x + r.width * i / 6.0f, y = r.y + r.height * i / 6.0f;
        DrawLineEx({x, r.y}, {x, r.y + r.height}, 1, Color{255, 255, 255, 18});
        DrawLineEx({r.x, y}, {r.x + r.width, y}, 1, Color{255, 255, 255, 18});
    }
    const Ship& p = w.Player();
    // Radarreichweite: Kreis mit 90 Welteinheiten Radius, umgerechnet in
    // Kartenpixel. Dieselbe Zahl steht unten als Filter für fremde Schiffe
    // (kein eigener cfg-Wert).
    Vector2 pp = map(p.pos);
    DrawCircleLinesV(pp, 90.0f / (2 * half) * r.width, Color{255, 255, 255, 35});

    // Lagerstätten nur, wenn der eigene Spieler sie entdeckt hat (Scanner).
    // Im Mehrspieler schickt der Server ohnehin nur die Lagerstätten, die
    // dieser Spieler sehen darf; NetClient setzt dort revealed = true.
    for (const auto& d : w.deposits) {
        if (!d.revealed) continue;
        Vector2 m = map(d.pos);
        DrawRectangleV({m.x - 2 * s, m.y - 2 * s}, {4 * s, 4 * s}, d.sample == Sample::Yellow ? Color{255, 225, 90, 255} : GOOD);
    }
    for (const auto& wr : w.wrecks) {
        Vector2 m = map(wr.pos);
        DrawRectangleV({m.x - 2 * s, m.y - 2 * s}, {4 * s, 4 * s}, Color{255, 170, 60, 255});
    }
    // Stationen: gefülltes Quadrat mit Rahmen, damit sie größer als alles andere wirken
    for (const Station& st : w.stations) {
        Vector2 m = map(st.pos);
        Color c = StationColor(st.type);
        DrawRectangleV({m.x - 5 * s, m.y - 5 * s}, {10 * s, 10 * s}, c);
        DrawRectangleLinesEx({m.x - 7 * s, m.y - 7 * s, 14 * s, 14 * s}, 1, c);
    }
    // Weltraumkarte der Piloten: Raumstation (Kreis in ihrer Größe, die
    // Alien-Station violett) und Asteroiden (orange, pulsierend, auch
    // außerhalb des Radarkreises)
    const float pulse = 0.5f + 0.5f * sinf(w.time * 5.0f);
    for (const SpaceStation& st : w.spaceStations)
        DrawCircleLinesV(map(st.pos), st.r / (2 * half) * r.width, w.alien ? Color{215, 140, 255, 220} : Color{110, 215, 225, 220});
    // Schlachtkarte: Großkampfschiffe (Kreis in ihrer Größe, Aliens violett
    // mit roten Punkten für die noch heilen Schwachstellen, Verbündete blau)
    for (const Capital& c : w.capitals) {
        if (c.alien && c.WeakLeft() == 0) continue;
        DrawCircleLinesV(map(c.pos), c.r / (2 * half) * r.width, c.alien ? Color{215, 140, 255, 220} : Color{110, 200, 255, 220});
        if (!c.alien) continue;
        for (const WeakPoint& wp : c.weak)
            if (wp.hp > 0.0f) DrawCircleV(map(Vector3Add(c.pos, wp.off)), 2.2f * s, Color{255, 90, 70, 255});
    }
    for (const Asteroid& a : w.asteroids) {
        if (a.dead) continue;
        const Vector2 m = map(a.pos);
        DrawCircleV(m, (5.0f + 3.0f * pulse) * s, Fade(Color{255, 150, 60, 255}, 0.25f + 0.25f * pulse));
        DrawCircleV(m, 3.2f * s, Color{255, 150, 60, 255});
    }
    for (const auto& sh : w.ships) {
        // Das eigene Schiff zeichnet unten der weiße Pfeil. (Früher wurde hier jedes
        // Spielerschiff übersprungen – im Mehrspieler fehlten dadurch die anderen
        // Spieler; im Einzelspieler gibt es nur das eigene, dort ändert sich nichts.)
        // Getarnte Alien-Schiffe (Alien-Station) fehlen auf dem Radar
        if (sh.dead || sh.hidden || &sh == &p || World::Cloaked(sh)) continue;
        if (Dist2D(sh.pos, p.pos) > 90.0f) continue;
        Vector2 m = map(sh.pos);
        // Rot: Piraten und Händler/Miner, die man angegriffen hat (sie wehren
        // sich). Grün: andere Spieler. Türkis: verbündete Jäger
        // (Schlachtkarte). Hellblau: friedliche Miner/Händler.
        Color c = (sh.faction == Faction::Pirate || sh.hostileToPlayer) ? BAD
                  : sh.kind == ShipKind::Player ? GOOD                  // andere Spieler (Mehrspieler)
                  : sh.kind == ShipKind::Ally   ? Color{80, 225, 205, 255}
                                                : Color{140, 200, 255, 255};
        DrawCircleV(m, 2.6f * s, c);
    }
    // Ziele der eigenen Mission, auch außerhalb des Radarkreises (Markierungen
    // aus World::UpdateMissions, im Mehrspieler vom Server): Personen gelb,
    // Piraten rot, Konvoi-Frachter grün. Sie pulsieren (Größe und Deckkraft),
    // damit man sie auf der großen Karte schnell findet.
    for (const MissionMarker& mk : w.Me().markers) {
        const Vector2 m = map(mk.pos);
        const Color c = mk.kind == 0 ? Color{255, 225, 60, 255} : (mk.kind == 1 ? BAD : Color{150, 255, 120, 255});
        DrawCircleV(m, (5.0f + 3.0f * pulse) * s, Fade(c, 0.25f + 0.25f * pulse));
        DrawCircleV(m, 3.0f * s, c);
    }
    // Entdeckte Alien-Mutterschiffe (Weltraumkarte, PlayerState::bosses):
    // überall, groß und violett pulsierend, bis sie zerstört sind
    for (const BossMark& b : w.Me().bosses) {
        const Vector2 m = map(b.pos);
        const Color c{215, 140, 255, 255};
        DrawCircleV(m, (7.0f + 3.0f * pulse) * s, Fade(c, 0.25f + 0.25f * pulse));
        DrawCircleLinesV(m, 8.0f * s, c);
        DrawCircleV(m, 4.0f * s, c);
    }
    // Eigenes Schiff als Pfeil in Flugrichtung. fd = Vorwärtsrichtung auf der
    // Karte (Welt-x/z), sd = fd um 90° gedreht (seitlich). Spitze 8 px nach
    // vorn, die beiden hinteren Ecken 5 px zurück und 5 px zur Seite.
    if (!p.dead && !p.hidden) {
        Vector3 f = ForwardFromYaw(p.yaw);
        Vector2 fd{f.x, f.z};
        Vector2 sd{-fd.y, fd.x};
        Vector2 tip = Vector2Add(pp, Vector2Scale(fd, 8 * s));
        Vector2 a = Vector2Add(pp, Vector2Add(Vector2Scale(fd, -5 * s), Vector2Scale(sd, 5 * s)));
        Vector2 b = Vector2Add(pp, Vector2Add(Vector2Scale(fd, -5 * s), Vector2Scale(sd, -5 * s)));
        // beide Eckenreihenfolgen, siehe StationLabel
        DrawTriangle(tip, a, b, WHITE);
        DrawTriangle(tip, b, a, WHITE);
    }
    Text("RADAR", r.x + 8 * s, r.y + 6 * s, 16 * s, MUTED);
    // Legende unter der Karte: 2 x 2 Einträge (i % 2 = Spalte, i / 2 = Zeile).
    // Andere Spieler (grün) und friedliche Schiffe (hellblau) stehen nicht darin.
    // Sie ist kein Panel; damit ein Klick darauf trotzdem kein Flugziel setzt
    // (Maussteuerung, Controls.cpp), wird ihre Fläche eigens angemeldet.
    BlockPointer({r.x, r.y + r.height, r.width, 50 * s});
    struct L { const char* t; Color c; } legend[4] = {{"Handel", ACCENT}, {"Werft", Color{120, 210, 255, 255}},
                                                   {"Kristall", GOOD}, {"Gegner", BAD}};
    for (int i = 0; i < 4; ++i) {
        float lx = r.x + (i % 2) * r.width * 0.5f + 4 * s;
        float ly = r.y + r.height + 8 * s + (i / 2) * 20 * s;
        DrawRectangleV({lx, ly + 3 * s}, {9 * s, 9 * s}, legend[i].c);
        Text(legend[i].t, lx + 14 * s, ly, 15 * s, MUTED);
    }
}

// Meldungen kommen aus der Spiellogik (shared/World.cpp) oder vom Server und
// nennen fest die Tasten der Tastatur, z. B. "Finde Kristalle mit dem Scanner
// [E].". Dort ändern wir nichts – Server und Einzelspieler teilen sich den
// Text. Stattdessen tauscht das HUD beim Zeichnen "[E]" und "[F]" gegen die
// Taste des gerade benutzten Geräts aus (KeyHint, z. B. "[B]" oder "[Kreis]").
// Mit Tastatur liefert KeyHint wieder "[E]" bzw. "[F]" – dann bleibt alles gleich.
std::string WithDeviceKeys(std::string t) {
    const std::pair<const char*, controls::Act> keys[] = {{"[E]", controls::Act::Scan}, {"[F]", controls::Act::Interact}};
    for (const auto& [key, act] : keys) {
        const std::string hint = controls::KeyHint(act);
        for (size_t at = t.find(key); at != std::string::npos; at = t.find(key, at + hint.size()))
            t.replace(at, strlen(key), hint);
    }
    return t;
}

// Fortschritt einer Mission als kurzer Text (HUD oben, Stationsfenster)
std::string MissionProgress(const Mission& m) {
    switch (m.type) {
        case MissionType::Persons:
            return m.progress >= m.goal ? std::string("Alle an Bord: zur Handelsstation!")
                                        : TextFormat("Personen %d / %d", m.progress, m.goal);
        case MissionType::Pirates: return TextFormat("Abschüsse %d / %d", m.progress, m.goal);
        case MissionType::Convoy:
        case MissionType::Supply: return TextFormat("Frachter unterwegs %d, angekommen %d", m.alive, m.progress);
        case MissionType::Capsules:
            return m.progress >= m.goal ? std::string("Alle an Bord: zum Trägerschiff!")
                                        : TextFormat("Kapseln %d / %d", m.progress, m.goal);
        case MissionType::Asteroids: return TextFormat("Abgefangen %d / %d", m.progress, m.goal);
        case MissionType::Container:
            return m.leg == 0 ? std::string("Alien-Frachter abschießen")
                   : m.leg == 1 ? std::string("Container ankoppeln")
                                : std::string("Container zum Trägerschiff schleppen!");
    }
    return std::string();
}

// Text in Zeilen zerlegen, die höchstens maxW Pixel breit sind (an
// Leerzeichen; ein einzelnes zu langes Wort bekommt seine eigene Zeile).
std::vector<std::string> WrapLines(const std::string& text, float maxW, float size) {
    std::vector<std::string> lines;
    std::string line, word;
    auto flush = [&]() {
        if (word.empty()) return;
        const std::string tryLine = line.empty() ? word : line + " " + word;
        if (!line.empty() && Width(tryLine, size) > maxW) {
            lines.push_back(line);
            line = word;
        } else {
            line = tryLine;
        }
        word.clear();
    };
    for (char c : text) {
        if (c == ' ') flush();
        else word += c;
    }
    flush();
    if (!line.empty()) lines.push_back(line);
    return lines;
}

// Meldungen oben in der Mitte (ab 15 % der Bildhöhe), Erklärung in DrawHud
// Roter Warnrand: Farbverläufe von allen vier Rändern nach innen (120 px
// breit, außen kräftig, innen durchsichtig). danger 1,0 = Alpha 150.
// DrawRectangleGradientV/H: senkrechter bzw. waagerechter Farbverlauf
// zwischen zwei Farben (hier gleiche Farbe, verschiedene Deckkraft).
void DrawDangerEdge(float danger) {
    if (danger <= 0.01f) return;
    const float W = static_cast<float>(GetScreenWidth()), H = static_cast<float>(GetScreenHeight());
    unsigned char a = static_cast<unsigned char>(std::min(1.0f, danger) * 150);
    float t = 120 * Scale();
    DrawRectangleGradientV(0, 0, static_cast<int>(W), static_cast<int>(t), Color{255, 40, 30, a}, Color{255, 40, 30, 0});
    DrawRectangleGradientV(0, static_cast<int>(H - t), static_cast<int>(W), static_cast<int>(t), Color{255, 40, 30, 0}, Color{255, 40, 30, a});
    DrawRectangleGradientH(0, 0, static_cast<int>(t), static_cast<int>(H), Color{255, 40, 30, a}, Color{255, 40, 30, 0});
    DrawRectangleGradientH(static_cast<int>(W - t), 0, static_cast<int>(t), static_cast<int>(H), Color{255, 40, 30, 0}, Color{255, 40, 30, a});
}

void DrawNotices(const PlayerState& me) {
    const float s = Scale();
    const float W = static_cast<float>(GetScreenWidth()), H = static_cast<float>(GetScreenHeight());
    float ny = H * 0.15f;
    for (const auto& n : me.notices) {
        float a = std::clamp(n.time / 0.6f, 0.0f, 1.0f);
        Color c = n.color;
        c.a = static_cast<unsigned char>(255 * a);
        std::string t = WithDeviceKeys(n.count > 1 ? n.text + TextFormat("  (%dx)", n.count) : n.text);
        float tw = Width(t, 24 * s);
        // dunkler Hintergrundstreifen, genau so breit wie der Text plus Rand
        DrawRectangle(static_cast<int>(W * 0.5f - tw * 0.5f - 12 * s), static_cast<int>(ny - 6 * s),
                      static_cast<int>(tw + 24 * s), static_cast<int>(36 * s), Color{15, 18, 26, static_cast<unsigned char>(170 * a)});
        TextCentered(t, W * 0.5f, ny, 24 * s, c);
        ny += 42 * s;
    }
}

} // namespace

void SetHudRightReserve(float width, float bottom) {
    g_rightReserveW = width;
    g_rightReserveBottom = bottom;
}

void SetHudLeftReserve(float height) { g_leftReserve = height; }

// Die Zeilen der Tastenhilfe liefert controls::HelpRows() (Controls.cpp) –
// je nach zuletzt benutztem Gerät die Tastatur/Maus-Belegung (9 Zeilen) oder
// die des Controllers (7 Zeilen, Xbox- oder PlayStation-Namen). Dort steht
// auch die Auswertung der Tasten; beides passt so immer zusammen.
// ControlsHeight rechnet mit derselben Zeilenzahl (aktives Gerät). DrawHud
// fragt sie, statt eine Zeilenzahl anzunehmen: Wechselt der Spieler das
// Gerät, passt sich die Hilfe unten links im nächsten Frame an.
// ControlsMaxHeight nimmt die längste Liste aller Geräte. Die Pausenmenüs
// rechnen damit, damit ihre Knöpfe beim Gerätewechsel nicht verrutschen.
float ControlsHeight(float size, bool foot) { return static_cast<float>(controls::HelpRows(foot).size()) * size * 1.35f; }
float ControlsMaxHeight(float size) { return static_cast<float>(controls::MaxHelpRows()) * size * 1.35f; }

// Spalte 2 beginnt hinter dem breitesten Tastennamen plus einer
// Schrifthöhe Abstand (gemessen mit Width, weil "Rechter Stick" breiter ist
// als "E").
void DrawControls(float x, float y, float size, bool foot) {
    const std::vector<controls::HelpRow> rows = controls::HelpRows(foot);
    float keyW = 0.0f;
    for (const auto& r : rows) keyW = std::max(keyW, Width(r.keys, size));
    for (size_t i = 0; i < rows.size(); ++i) {
        const float ry = y + static_cast<float>(i) * size * 1.35f;
        Text(rows[i].keys, x, ry, size, Color{255, 200, 140, 210});
        Text(rows[i].what, x + keyW + size, ry, size, Color{220, 225, 235, 200});
    }
}

// ===========================================================================
// HUD zu Fuß (Trupp, Ego-Ansicht)
// ===========================================================================
// Minikarte zu Fuß, an derselben Stelle und mit derselben Umrechnung wie
// Minimap (die ganze Karte; Einsatzkarte: ihr Spielfeld fieldHalf). Gezeigt
// werden: entdeckte Lagerstätten (gelbe Kristalle gelb), Stationen,
// Stargates (hellblau, das der Rückkehr pulsiert), die Figuren des eigenen
// Teams und Kameraden (Raute in Schildfarbe), andere Spieler (weiß) und
// Gegner im Radarkreis (zwei Sichtweiten der KI, rot), die eigene Figur als
// Pfeil in Blickrichtung.
static void TrooperMinimap(const World& w, const Trooper& t, int homeGate) {
    const float s = Scale();
    const float size = 230 * s;
    const Rectangle r{GetScreenWidth() - size - 16 * s, 16 * s, size, size};
    Panel(r, Color{18, 22, 30, 215});
    const float half = w.instance ? w.fieldHalf : cfg::WORLD_HALF;
    auto map = [&](Vector3 p) {
        return Vector2{r.x + (p.x + half) / (2 * half) * r.width, r.y + (p.z + half) / (2 * half) * r.height};
    };
    for (int i = 1; i < 6; ++i) {
        float x = r.x + r.width * i / 6.0f, y = r.y + r.height * i / 6.0f;
        DrawLineEx({x, r.y}, {x, r.y + r.height}, 1, Color{255, 255, 255, 18});
        DrawLineEx({r.x, y}, {r.x + r.width, y}, 1, Color{255, 255, 255, 18});
    }
    const float radar = 2.0f * cfg::TROOPER_SIGHT_CELLS * (w.instance ? mapgrid::MISSION_CELL : mapgrid::CELL);
    const Vector2 pp = map(t.pos);
    DrawCircleLinesV(pp, radar / (2 * half) * r.width, Color{255, 255, 255, 35});
    const Color yellow{255, 225, 90, 255}, gateCol{150, 210, 255, 255};
    for (const auto& d : w.deposits) {
        if (!d.revealed || (d.item && d.sample == Sample::Taken)) continue;   // aufgenommene Fundstücke sind weg
        const Vector2 m = map(d.pos);
        DrawRectangleV({m.x - 2 * s, m.y - 2 * s}, {4 * s, 4 * s}, d.sample == Sample::Yellow ? yellow : GOOD);
    }
    for (const Station& st : w.stations) {
        const Vector2 m = map(st.pos);
        DrawRectangleV({m.x - 4 * s, m.y - 4 * s}, {8 * s, 8 * s}, StationColor(st.type));
    }
    for (const SpaceStation& st : w.spaceStations)   // Weltraumkarte: die Raumstation, die das Team verteidigt
        DrawCircleLinesV(map(st.pos), st.r / (2 * half) * r.width, Color{110, 215, 225, 200});
    const float pulse = 0.5f + 0.5f * sinf(w.time * 5.0f);
    for (size_t i = 0; i < w.stargates.size(); ++i) {
        const Vector2 m = map(w.stargates[i].pos);
        if (static_cast<int>(i) == homeGate) DrawCircleV(m, (6.0f + 3.0f * pulse) * s, Fade(gateCol, 0.25f + 0.25f * pulse));
        DrawCircleLinesV(m, 5.0f * s, gateCol);
        DrawCircleLinesV(m, 4.0f * s, gateCol);
    }
    const PlayerState& me = w.Me();
    for (const Trooper& o : w.troopers) {
        if (o.id == t.id) continue;
        const Vector2 m = map(o.pos);
        if (!CheckCollisionPointRec(m, r)) continue;
        const bool mine = o.faction == t.faction &&
                          (o.leaderId == t.id || (o.playerId >= 0 && o.team != 0 && o.team == me.sgTeam));
        if (mine) {
            const float k = 3.5f * s;
            const Color c = o.down ? Fade(SHIELD, 0.4f) : SHIELD;
            DrawTriangle({m.x, m.y - k}, {m.x - k, m.y}, {m.x + k, m.y}, c);
            DrawTriangle({m.x - k, m.y}, {m.x, m.y + k}, {m.x + k, m.y}, c);
        } else if (o.faction == t.faction || o.playerId >= 0) {
            if (!o.down) DrawCircleV(m, 2.4f * s, TEXT);
        } else if (!o.down && Dist2D(o.pos, t.pos) <= radar) {
            DrawCircleV(m, 2.6f * s, BAD);
        }
    }
    if (!t.down) {
        const Vector3 f = ForwardFromYaw(t.yaw);
        const Vector2 fd{f.x, f.z};
        const Vector2 sd{-fd.y, fd.x};
        const Vector2 tip = Vector2Add(pp, Vector2Scale(fd, 8 * s));
        const Vector2 a = Vector2Add(pp, Vector2Add(Vector2Scale(fd, -5 * s), Vector2Scale(sd, 5 * s)));
        const Vector2 b = Vector2Add(pp, Vector2Add(Vector2Scale(fd, -5 * s), Vector2Scale(sd, -5 * s)));
        DrawTriangle(tip, a, b, WHITE);
        DrawTriangle(tip, b, a, WHITE);
    }
    Text("RADAR", r.x + 8 * s, r.y + 6 * s, 16 * s, MUTED);
    struct L { const char* t; Color c; } legend[4] = {{"Stargate", gateCol}, {"Kristall", yellow}, {"Team", SHIELD}, {"Gegner", BAD}};
    for (int i = 0; i < 4; ++i) {
        const float lx = r.x + (i % 2) * r.width * 0.5f + 4 * s;
        const float ly = r.y + r.height + 8 * s + (i / 2) * 20 * s;
        DrawRectangleV({lx, ly + 3 * s}, {9 * s, 9 * s}, legend[i].c);
        Text(legend[i].t, lx + 14 * s, ly, 15 * s, MUTED);
    }
}

// HP-Balken über den Gegnern (Optionen: g_clientConfig.enemyBars): nur vor
// der Kamera, bis zur dreifachen Sichtweite der KI und wenn kein Hindernis
// dazwischen ist (TrooperLineClear). Grün, ab der Hälfte orange, unter einem
// Viertel rot; mit der Entfernung etwas schmaler.
static void DrawEnemyBars(const World& w, const Trooper& t, const Camera3D& cam) {
    const float s = Scale();
    const float W = static_cast<float>(GetScreenWidth()), H = static_cast<float>(GetScreenHeight());
    const float range = 3.0f * cfg::TROOPER_SIGHT_CELLS * (w.instance ? mapgrid::MISSION_CELL : mapgrid::CELL);
    const Vector3 look = Vector3Subtract(cam.target, cam.position);
    for (const Trooper& o : w.troopers) {
        if (o.down || o.faction == t.faction || o.maxHp <= 0.0f) continue;
        const float d = Dist2D(o.pos, t.pos);
        if (d > range) continue;
        const Vector3 head{o.pos.x, o.pos.y + cfg::TROOPER_HEIGHT + 0.12f, o.pos.z};
        if (Vector3DotProduct(Vector3Subtract(head, cam.position), look) <= 0.0f) continue;
        if (!w.TrooperLineClear(cam.position, {o.pos.x, o.pos.y + cfg::TROOPER_HEIGHT * 0.8f, o.pos.z})) continue;
        const Vector2 p = GetWorldToScreen(head, cam);
        if (p.x < -60 || p.x > W + 60 || p.y < -30 || p.y > H + 30) continue;
        const float frac = std::clamp(o.hp / o.maxHp, 0.0f, 1.0f);
        const float bw = std::clamp(240.0f / std::max(d, 0.1f), 30.0f, 60.0f) * s, bh = 6 * s;
        const Rectangle bg{p.x - bw * 0.5f - 1 * s, p.y - bh - 1 * s, bw + 2 * s, bh + 2 * s};
        DrawRectangleRec(bg, Color{10, 12, 20, 170});
        const Color c = frac > 0.5f ? GOOD : frac > 0.25f ? ACCENT : BAD;
        DrawRectangleRec({bg.x + 1 * s, bg.y + 1 * s, bw * frac, bh}, c);
    }
}

// Fadenkreuz in der Bildmitte (grau beim Nachladen), oben links Schild,
// Munition (Magazin groß, Ersatz klein, beim Nachladen ein Balken) und
// getragene Proben, oben in der Mitte ein Pfeil zum nächsten Stargate mit
// Entfernung (Pfeil nach oben = geradeaus; wird eins für die Rückkehr
// angewählt, zu diesem) und darunter der Hinweis zur Rückkehr, unten in der Mitte die laufende
// Probe bzw. der Hinweis "[E] halten" an einem gelben Kristall. Die
// Tastenhilfe steht die ersten 60 s zu Fuß ganz da, danach wie im Schiff mit
// gehaltener Taste H. Oben rechts die Minikarte (TrooperMinimap), über den
// Gegnern ihre HP-Balken (DrawEnemyBars, abschaltbar).
static void DrawTrooperHud(const World& w, const Trooper& t, const Camera3D& cam, bool simulation) {
    const float s = Scale();
    const float W = static_cast<float>(GetScreenWidth()), H = static_cast<float>(GetScreenHeight());
    if (g_clientConfig.enemyBars) DrawEnemyBars(w, t, cam);

    // Warnrand wie im Schiff: Treffer (hitFlash) oder Schild unter 30 %
    float danger = t.hitFlash * 0.6f;
    if (!t.down && t.hp / t.maxHp < 0.3f) danger = std::max(danger, 0.25f + 0.2f * sinf(w.time * 6.0f));
    DrawDangerEdge(danger);

    const float cx = W * 0.5f, cy = H * 0.5f, gap = 6 * s, len = 10 * s, th = 2 * s;
    const Color cc = t.reloadT > 0.0f ? Color{160, 165, 175, 200} : Color{235, 240, 250, 230};
    DrawRectangleRec({cx - gap - len, cy - th * 0.5f, len, th}, cc);
    DrawRectangleRec({cx + gap, cy - th * 0.5f, len, th}, cc);
    DrawRectangleRec({cx - th * 0.5f, cy - gap - len, th, len}, cc);
    DrawRectangleRec({cx - th * 0.5f, cy + gap, th, len}, cc);
    DrawCircleV({cx, cy}, 1.5f * s, cc);

    const Color yellow{255, 225, 90, 255};
    Rectangle pr{16 * s, 16 * s, 300 * s, (w.space ? 250 : 200) * s};
    Panel(pr);
    float x = pr.x + 18 * s, y = pr.y + 14 * s, bw = pr.width - 36 * s;
    Text("SG-TEAM", x, y, 20 * s, MUTED);
    y += 30 * s;
    StatBar(x, y, bw, "SCHILD", TextFormat("%d / %d", static_cast<int>(ceilf(t.hp)), static_cast<int>(t.maxHp)), t.hp / t.maxHp,
            t.hp / t.maxHp < 0.3f ? BAD : SHIELD);
    y += 48 * s;
    Text("MUNITION", x, y, 18 * s, MUTED);
    if (t.reloadT > 0.0f) TextRight("LÄDT NACH", x + bw, y, 18 * s, Color{255, 200, 120, 255});
    y += 22 * s;
    Text(TextFormat("%d", t.mag), x, y, 36 * s, t.mag == 0 ? BAD : ACCENT);
    TextRight(TextFormat("/ %d", t.ammo), x + bw, y + 14 * s, 20 * s, t.ammo == 0 ? BAD : MUTED);
    if (t.reloadT > 0.0f) Bar({x, y + 42 * s, bw, 6 * s}, 1.0f - t.reloadT / cfg::TROOPER_RELOAD, Color{255, 200, 120, 255});
    y += 56 * s;
    const bool items = w.HasItems();   // Einsatzkarte mit Fundstücken statt Kristallplätzen
    if (w.space) {
        // Weltraumkarte: Zustand der Raumstation und die Wellen
        const float st = w.stationMaxHp > 0.0f ? w.stationHp / w.stationMaxHp : 0.0f;
        StatBar(x, y, bw, "RAUMSTATION", TextFormat("%.0f %%", 100.0f * st), st, st < 0.3f ? BAD : Color{110, 215, 225, 255});
        y += 48 * s;
        Text(TextFormat("WELLEN %d / %d", w.wavesCleared, cfg::SPACE_WAVES), x, y, 18 * s, MUTED);
        if (w.wavesCleared >= cfg::SPACE_WAVES) TextRight("alle abgewehrt", x + bw, y, 18 * s, GOOD);
        else if (w.waveLeft > 0) TextRight(TextFormat("Welle %d: %d Gegner", w.wave, w.waveLeft), x + bw, y, 18 * s, Color{255, 160, 90, 255});
        else TextRight(TextFormat("nächste in %.0f s", ceilf(w.waveT)), x + bw, y, 18 * s, yellow);
    } else {
        Text(items ? "FUNDE" : "PROBEN", x, y, 18 * s, MUTED);
        TextRight(TextFormat("%d / %d", t.samples, w.SampleGoal()), x + bw, y, 18 * s, yellow);
    }

    // Kameraden (NPC) unter dem Panel: Name und Schild, gefallene mit Restzeit
    // bis zur Rückkehr
    std::vector<const Trooper*> mates;
    for (const Trooper& m : w.troopers)
        if (m.playerId < 0 && m.kind == TrooperKind::Mate && m.leaderId == t.id) mates.push_back(&m);
    if (!mates.empty()) {
        const Rectangle mr{pr.x, pr.y + pr.height + 10 * s, pr.width, (44 + 26 * mates.size()) * s};
        Panel(mr);
        Text("SG1 · KAMERADEN", x, mr.y + 12 * s, 16 * s, MUTED);
        float my = mr.y + 38 * s;
        for (const Trooper* m : mates) {
            Text(TextFormat("SG1-%d", m->slot + 2), x, my, 18 * s, TEXT);
            const float bx = x + 80 * s, bwm = bw - 80 * s;
            if (m->down)
                TextRight(TextFormat("GEFALLEN  %.0f s", std::max(0.0f, cfg::MATE_RESPAWN - m->downT)), x + bw, my, 16 * s, BAD);
            else
                Bar({bx, my + 5 * s, bwm, 10 * s}, m->hp / m->maxHp, m->hp / m->maxHp < 0.3f ? BAD : SHIELD);
            my += 26 * s;
        }
    }

    if (t.sampleId >= 0) {
        const Rectangle hr{W * 0.5f - 300 * s, H - 110 * s, 600 * s, 80 * s};
        Panel(hr);
        TextCentered(TextFormat("%s ...  %.1f / %.0f s", items ? "FUNDSTÜCK WIRD GEBORGEN" : "PROBE WIRD GENOMMEN", t.sampleT,
                                cfg::SAMPLE_TIME),
                     W * 0.5f, hr.y + 12 * s, 22 * s, yellow);
        Bar({hr.x + 20 * s, hr.y + 44 * s, hr.width - 40 * s, 16 * s}, t.sampleT / cfg::SAMPLE_TIME, yellow);
    } else if (!t.down && w.AtRestPoint(t.pos)) {
        const char* hint = "Trägerschiff: Schild und Munition werden aufgefüllt";
        const float tw = Width(hint, 22 * s) + 40 * s;
        const Rectangle hr{W * 0.5f - tw * 0.5f, H - 90 * s, tw, 46 * s};
        Panel(hr);
        TextCentered(hint, W * 0.5f, hr.y + 12 * s, 22 * s, SHIELD);
    } else if (!t.down && w.SampleTarget(t.pos, cfg::SAMPLE_RANGE) >= 0) {
        const std::string hint = controls::KeyHint(controls::Act::Scan) + (items ? " halten: aufnehmen" : " halten: Probe nehmen");
        const float tw = Width(hint, 26 * s) + 40 * s;
        const Rectangle hr{W * 0.5f - tw * 0.5f, H - 90 * s, tw, 50 * s};
        Panel(hr);
        TextCentered(hint, W * 0.5f, hr.y + 13 * s, 26 * s, yellow);
    }

    // Stargate der eigenen Rückkehr bzw. der des Teams (angewählt oder
    // offen), sonst das nächste
    const PlayerState& me = w.Me();
    int gi = -1;
    for (size_t i = 0; i < w.stargates.size(); ++i) {
        const Stargate& g = w.stargates[i];
        if (g.toCommand && (g.playerId == me.id || (g.team != 0 && g.team == me.sgTeam)) &&
            (g.state == GateState::Dialing || g.state == GateState::Open))
            gi = static_cast<int>(i);
    }
    const bool homeGate = gi >= 0;
    TrooperMinimap(w, t, gi);
    if (!homeGate) gi = w.NearestGate(t.pos);
    if (gi >= 0) {
        const Stargate& sg = w.stargates[static_cast<size_t>(gi)];
        const Vector3 gate = sg.pos;
        const float rel = AngleDiff(t.yaw, YawTowards(t.pos, gate));   // > 0: Tor liegt links
        const Rectangle gr{W * 0.5f - 100 * s, 16 * s, 200 * s, 56 * s};
        Panel(gr);
        const Vector2 c{gr.x + 30 * s, gr.y + gr.height * 0.5f};
        const Vector2 dir{-sinf(rel), -cosf(rel)};
        const Vector2 side{-dir.y, dir.x};
        const Vector2 tip = Vector2Add(c, Vector2Scale(dir, 14 * s)), tail = Vector2Subtract(c, Vector2Scale(dir, 14 * s));
        const Color ac{150, 210, 255, 255};
        DrawLineEx(tail, tip, 3 * s, ac);
        DrawLineEx(tip, Vector2Add(Vector2Subtract(tip, Vector2Scale(dir, 8 * s)), Vector2Scale(side, 7 * s)), 3 * s, ac);
        DrawLineEx(tip, Vector2Subtract(Vector2Subtract(tip, Vector2Scale(dir, 8 * s)), Vector2Scale(side, 7 * s)), 3 * s, ac);
        Text("STARGATE", gr.x + 58 * s, gr.y + 8 * s, 16 * s, MUTED);
        Text(TextFormat("%.0f m", Dist2D(t.pos, gate)), gr.x + 58 * s, gr.y + 24 * s, 24 * s, ac);
        // Rückkehr: alle Proben beisammen -> zu einem Tor; angewählt; offen
        const float hy = gr.y + gr.height + 8 * s;
        if (homeGate && sg.state == GateState::Open)
            TextCentered("Stargate offen: die Treppe hinauf und hindurch", W * 0.5f, hy, 20 * s, GOOD);
        else if (homeGate)
            TextCentered("Stargate wird angewählt ...", W * 0.5f, hy, 20 * s, ac);
        else if (w.space && w.wavesCleared >= cfg::SPACE_WAVES)
            TextCentered(TextFormat("Alle Wellen abgewehrt: zum Stargate auf dem Trägerschiff (näher als %.0f m)", cfg::GATE_RETURN_RANGE),
                         W * 0.5f, hy, 20 * s, yellow);
        else if (!w.space && t.samples >= w.SampleGoal())
            TextCentered(TextFormat("Alle %s: zu einem Stargate (näher als %.0f m)", items ? "Funde" : "Proben", cfg::GATE_RETURN_RANGE),
                         W * 0.5f, hy, 20 * s, yellow);
    }

    DrawNotices(w.Me());

    if (t.down) {
        const Rectangle dr{W * 0.5f - 260 * s, H * 0.5f - 70 * s, 520 * s, 120 * s};
        Panel(dr);
        TextCentered("GEFALLEN", W * 0.5f, dr.y + 18 * s, 40 * s, BAD);
        // Steht kein Kamerad mehr (und kommt keiner mehr durch das Tor),
        // scheitert der Einsatz, wenn die Zeit um ist (Trooper.cpp).
        // Mehrspieler: Mitspieler des Teams zählen ebenso.
        const bool standing = me.sgArrive > 0 ||
                              std::any_of(mates.begin(), mates.end(), [](const Trooper* m) { return !m->down; }) ||
                              std::any_of(w.troopers.begin(), w.troopers.end(), [&](const Trooper& o) {
                                  return o.playerId >= 0 && o.id != t.id && o.team != 0 && o.team == me.sgTeam && !o.down;
                              });
        const float left = std::max(0.0f, ceilf(cfg::TROOPER_RESPAWN - t.downT));
        TextCentered(standing ? TextFormat("Zurück am Ankunftstor in %.0f s", left)
                              : TextFormat("Kein Kamerad steht mehr: Einsatz scheitert in %.0f s", left),
                     W * 0.5f, dr.y + 72 * s, 22 * s, standing ? TEXT : BAD);
    }

    if (!simulation) {
        const float lb = H - g_leftReserve;   // Mehrspieler: über dem Chatfenster
        if (t.age < 60.0f || (IsKeyDown(KEY_H) && !TextInputActive()))
            DrawControls(18 * s, lb - ControlsHeight(16 * s, true) - 16 * s, 16 * s, true);
        else if (controls::ActiveDevice() == controls::Device::KeyboardMouse)
            Text("[H] Steuerung anzeigen", 18 * s, lb - 30 * s, 16 * s, Color{200, 205, 215, 170});
        else
            Text("Steuerung: in der Pause " + controls::KeyHint(controls::Act::Pause), 18 * s, lb - 30 * s, 16 * s,
                 Color{200, 205, 215, 170});
    }
}

// Weltraumkarte der Piloten (World::orbit): oben in der Mitte der Zustand
// der Raumstation (Strukturpunkte, Abstand des nächsten Asteroiden oder Zeit
// bis zur neuen Station), über jedem Asteroiden im Bild sein Trefferbalken.
// Alien-Station (World::alien): ihr Schild und die verbleibende Zeit.
// Schlachtkarte (World::battle): die Alien-Großkampfschiffe je mit dem Rest
// ihrer Schwachstellen, im Bild über jeder Schwachstelle ihr Balken.
static void DrawBattleHud(const World& w, const Camera3D& cam) {
    const float s = Scale();
    const float W = static_cast<float>(GetScreenWidth()), H = static_cast<float>(GetScreenHeight());
    const Color alienCol{215, 140, 255, 255}, weakCol{255, 110, 80, 255};
    std::vector<const Capital*> foes;
    for (const Capital& c : w.capitals)
        if (c.alien && c.WeakLeft() > 0) foes.push_back(&c);
    for (const Capital* c : foes) {
        for (const WeakPoint& wp : c->weak) {
            if (wp.hp <= 0.0f) continue;
            const Vector3 top{c->pos.x + wp.off.x, cfg::SHIP_ALTITUDE + 2.5f, c->pos.z + wp.off.z};
            if (Vector3DotProduct(Vector3Subtract(top, cam.position), Vector3Subtract(cam.target, cam.position)) <= 0.0f) continue;
            const Vector2 p = GetWorldToScreen(top, cam);
            if (p.x < 0 || p.x > W || p.y < 0 || p.y > H) continue;
            const float bw = 70 * s;
            Bar({p.x - bw * 0.5f, p.y - 8 * s, bw, 6 * s}, wp.hp / wp.maxHp, weakCol);
        }
    }
    const Rectangle r{W * 0.5f - 230 * s, 16 * s, 460 * s, 76 * s};
    Panel(r);
    const float x = r.x + 18 * s, bw = r.width - 36 * s;
    float y = r.y + 10 * s;
    Text("ALIEN-GROSSKAMPFSCHIFFE", x, y, 18 * s, alienCol);
    if (foes.empty()) {
        TextRight("besiegt", x + bw, y, 18 * s, GOOD);
        y += 34 * s;
        TextCentered(TextFormat("Neue Schlacht in %.0f s", std::max(0.0f, ceilf(w.battleDownT))), W * 0.5f, y, 18 * s, MUTED);
        return;
    }
    TextRight(TextFormat("noch %d / %d", static_cast<int>(foes.size()), cfg::BATTLE_CAPITALS), x + bw, y, 18 * s, TEXT);
    y += 26 * s;
    // Je Schiff ein Balken (Summe der Schwachstellen), von West nach Ost
    const float gap = 10 * s, cw = (bw - gap * (cfg::BATTLE_CAPITALS - 1)) / cfg::BATTLE_CAPITALS;
    for (int i = 0; i < static_cast<int>(foes.size()) && i < cfg::BATTLE_CAPITALS; ++i) {
        float hp = 0.0f, maxHp = 0.0f;
        for (const WeakPoint& wp : foes[static_cast<size_t>(i)]->weak) { hp += wp.hp; maxHp += wp.maxHp; }
        const float bx = x + i * (cw + gap);
        Bar({bx, y, cw, 8 * s}, maxHp > 0.0f ? hp / maxHp : 0.0f, alienCol);
        TextCentered(TextFormat("%d Schwachstellen", foes[static_cast<size_t>(i)]->WeakLeft()), bx + cw * 0.5f, y + 12 * s, 15 * s, MUTED);
    }
}

static void DrawOrbitHud(const World& w, const Camera3D& cam) {
    if (w.battle) {
        DrawBattleHud(w, cam);
        return;
    }
    const float s = Scale();
    const float W = static_cast<float>(GetScreenWidth()), H = static_cast<float>(GetScreenHeight());
    const Color stationCol{110, 215, 225, 255}, rock{255, 150, 60, 255};
    for (const Asteroid& a : w.asteroids) {
        if (a.dead) continue;
        const Vector3 top{a.pos.x, cfg::SHIP_ALTITUDE + a.r + 1.0f, a.pos.z};
        if (Vector3DotProduct(Vector3Subtract(top, cam.position), Vector3Subtract(cam.target, cam.position)) <= 0.0f) continue;
        const Vector2 p = GetWorldToScreen(top, cam);
        if (p.x < 0 || p.x > W || p.y < 0 || p.y > H) continue;
        const float bw = 90 * s;
        TextCentered("ASTEROID", p.x, p.y - 30 * s, 18 * s, rock);
        Bar({p.x - bw * 0.5f, p.y - 8 * s, bw, 7 * s}, a.hp / a.maxHp, rock);
    }
    const Rectangle r{W * 0.5f - 230 * s, 16 * s, 460 * s, 76 * s};
    Panel(r);
    const float x = r.x + 18 * s, bw = r.width - 36 * s;
    float y = r.y + 10 * s;
    const bool up = !w.spaceStations.empty() && w.stationMaxHp > 0.0f;
    const float k = up ? w.stationHp / w.stationMaxHp : 0.0f;
    if (w.alien) {
        const Color alienCol{215, 140, 255, 255};
        Text("ALIEN-STATION", x, y, 18 * s, alienCol);
        TextRight(up ? TextFormat("Schild %d %%", static_cast<int>(ceilf(k * 100.0f))) : "besiegt", x + bw, y, 18 * s, up ? TEXT : GOOD);
        y += 24 * s;
        Bar({x, y, bw, 8 * s}, k, alienCol);
        y += 16 * s;
        if (!up) {
            TextCentered(TextFormat("Neue Alien-Station in %.0f s", std::max(0.0f, ceilf(w.stationDownT))), W * 0.5f, y, 18 * s, MUTED);
        } else {
            // Gesamtbedingung der Karte: in der Zeit besiegen, die letzte Minute blinkt rot
            const int t = static_cast<int>(ceilf(std::max(0.0f, w.alienT)));
            TextCentered(TextFormat("Besiegen in %d:%02d", t / 60, t % 60), W * 0.5f, y, 18 * s,
                         t <= 60 ? Fade(BAD, 0.6f + 0.4f * sinf(w.time * 6.0f)) : TEXT);
        }
        return;
    }
    Text("RAUMSTATION", x, y, 18 * s, MUTED);
    TextRight(up ? TextFormat("Struktur %d %%", static_cast<int>(ceilf(k * 100.0f))) : "zerstört", x + bw, y, 18 * s,
              k < 0.3f ? BAD : TEXT);
    y += 24 * s;
    Bar({x, y, bw, 8 * s}, k, k < 0.3f ? BAD : stationCol);
    y += 16 * s;
    if (!up) {
        TextCentered(TextFormat("Neue Station in %.0f s", std::max(0.0f, ceilf(w.stationDownT))), W * 0.5f, y, 18 * s, BAD);
        return;
    }
    // Nächster Asteroid: Abstand bis zum Einschlag an der Hülle (wie World::UpdateOrbit)
    const SpaceStation& st = w.spaceStations[0];
    float best = 1e9f;
    for (const Asteroid& a : w.asteroids)
        if (!a.dead) best = std::min(best, Dist2D(a.pos, st.pos) - st.r - a.r * 0.5f);
    if (best < 1e8f)
        TextCentered(TextFormat("Asteroid im Anflug: noch %d m bis zur Station", static_cast<int>(std::max(0.0f, best))), W * 0.5f, y,
                     18 * s, Fade(rock, 0.6f + 0.4f * sinf(w.time * 6.0f)));
    else
        TextCentered("Keine Asteroiden in Sicht", W * 0.5f, y, 18 * s, MUTED);
}

// Weltraumkarte: rechts unter der Minikarte (und ihrer Legende) der Schild
// jedes entdeckten Alien-Mutterschiffs mit Entfernung (PlayerState::bosses).
static void DrawBossHud(const World& w) {
    const PlayerState& me = w.Me();
    if (me.bosses.empty()) return;
    const float s = Scale();
    const float size = 230 * s;
    const float rowH = 46 * s;
    const Rectangle r{GetScreenWidth() - size - 16 * s, 16 * s + size + 58 * s, size, 14 * s + rowH * static_cast<float>(me.bosses.size())};
    Panel(r);
    const Color c{215, 140, 255, 255};
    const float x = r.x + 12 * s, bw = r.width - 24 * s;
    float y = r.y + 8 * s;
    const Ship& p = w.Player();
    for (const BossMark& b : me.bosses) {
        const float k = b.maxHp > 0.0f ? std::clamp(b.hp / b.maxHp, 0.0f, 1.0f) : 0.0f;
        Text("MUTTERSCHIFF", x, y, 16 * s, c);
        TextRight(TextFormat("%d m", static_cast<int>(Dist2D(p.pos, b.pos))), x + bw, y, 16 * s, MUTED);
        y += 20 * s;
        Bar({x, y, bw, 8 * s}, k, c);
        TextRight(TextFormat("%d / %d HP", static_cast<int>(ceilf(b.hp)), static_cast<int>(ceilf(b.maxHp))), x + bw, y + 9 * s, 13 * s, TEXT);
        y += rowH - 20 * s;
    }
}

// ===========================================================================
// HUD während des Fluges (Ablauf siehe Dateikopf)
// ===========================================================================
void DrawHud(const World& w, const Camera3D& cam, bool simulation) {
    const float s = Scale();
    const float W = static_cast<float>(GetScreenWidth()), H = static_cast<float>(GetScreenHeight());
    const Ship& p = w.Player();
    const PlayerState& me = w.Me();
    if (me.role == PlayerRole::Trooper) {
        if (const Trooper* t = w.FindTrooper(me.trooperId)) {
            DrawTrooperHud(w, *t, cam, simulation);
            return;
        }
    }

    // Treffer-/Warnrand: rote Farbverläufe von allen vier Rändern nach innen
    // (120 px breit, außen kräftig, innen durchsichtig).
    // - Treffer: Ship::hitFlash springt beim Treffer auf 1 und klingt in der
    //   Welt mit 3 pro Sekunde ab (~0,33 s). Mal 0,6 -> höchstens Alpha 90.
    // - Schild unter 30 %: pulsiert zwischen 0,05 und 0,45 (sin mit 6 rad/s,
    //   also knapp einmal pro Sekunde) – ein Dauer-Warnsignal.
    // Der stärkere der beiden Werte gewinnt (DrawDangerEdge).
    float danger = p.hitFlash * 0.6f;
    if (!p.crashing && !p.dead && p.hp / p.maxHp < 0.3f) danger = std::max(danger, 0.25f + 0.2f * sinf(w.time * 6.0f));
    DrawDangerEdge(danger);

    // Namen aller Stationen; Randpfeile nur für die jeweils nächste Handels-
    // station, die nächste Werft und den Raumschiffsverkäufer (sonst wäre der
    // Rand voller Pfeile).
    const int nearTrade = w.NearestStation(p.pos, StationType::Trade);
    const int nearYard = w.NearestStation(p.pos, StationType::Shipyard);
    const int nearDealer = w.NearestStation(p.pos, StationType::Dealer);
    for (int i = 0; i < static_cast<int>(w.stations.size()); ++i)
        StationLabel(w, cam, i, i == nearTrade || i == nearYard || i == nearDealer);

    // --- Statuspanel oben links ------------------------------------------------
    // 360 x 330 bei (16, 16). StationLabel (oben) und Multiplayer.cpp
    // (DrawShipNames) halten diesen Bereich frei – bei Größenänderungen dort
    // mit anpassen. y wandert von oben nach unten durch die Zeilen.
    Rectangle pr{16 * s, 16 * s, 360 * s, 330 * s};
    Panel(pr);
    float x = pr.x + 18 * s, y = pr.y + 14 * s, bw = pr.width - 36 * s;
    // Kontostand groß, rechts daneben das Spielziel (cfg::GOAL_POINTS = 100.000)
    Text("KONTOSTAND", x, y, 20 * s, MUTED);
    y += 24 * s;
    Text(Num(me.balance), x, y, 40 * s, ACCENT);
    TextRight("/ " + Num(cfg::GOAL_POINTS), x + bw, y + 16 * s, 20 * s, MUTED);
    y += 46 * s;
    Bar({x, y, bw, 8 * s}, static_cast<float>(me.balance) / cfg::GOAL_POINTS, ACCENT);
    y += 22 * s;
    // Schild: aufgerundet, damit "0" erst erscheint, wenn wirklich nichts mehr
    // übrig ist. Unter 30 % rot (gleiche Schwelle wie der Warnrand).
    StatBar(x, y, bw, "SCHILD", TextFormat("%d / %d", static_cast<int>(ceilf(p.hp)), static_cast<int>(p.maxHp)),
            p.hp / p.maxHp, p.hp / p.maxHp < 0.3f ? BAD : SHIELD);
    y += 48 * s;
    // Scanner: Die Energie ist zugleich die Restlaufzeit in Sekunden, weil sie
    // mit 1 pro Sekunde verbraucht und wieder aufgeladen wird (SCANNER_DRAIN/
    // SCANNER_REGEN = 1, max. 10). "bereit" erst bei (fast) voller Ladung;
    // die 0,01 fängt Rundungsfehler der Gleitkommarechnung ab.
    // TextFormat (raylib) ist wie sprintf, liefert aber einen Zeiger in einen
    // internen, rotierenden Puffer – daher sofort in std::string übernehmen.
    // KeyHint: "[E]", mit Controller "[B]" bzw. "[Kreis]" (Controls.hpp).
    std::string scanText = me.scanOn ? TextFormat("AKTIV  %.1f s", me.scanEnergy)
                                     : (me.scanEnergy >= cfg::SCANNER_MAX_ENERGY - 0.01f ? "bereit " + controls::KeyHint(controls::Act::Scan)
                                                                                         : TextFormat("lädt  %.1f s", me.scanEnergy));
    StatBar(x, y, bw, "SCANNER", scanText, me.scanEnergy / cfg::SCANNER_MAX_ENERGY,
            me.scanOn ? Color{120, 255, 210, 255} : SCAN);
    y += 48 * s;
    // Lager: grün, sobald es voll ist (Signal: "jetzt verkaufen"). max(1, ...)
    // schützt vor Division durch 0, falls cargoMax noch 0 ist (z. B. im
    // Mehrspieler, bevor der erste Snapshot das Schiff gefüllt hat).
    StatBar(x, y, bw, "LAGER", TextFormat("%s / %s", Num(p.cargo).c_str(), Num(p.cargoMax).c_str()),
            static_cast<float>(p.cargo) / std::max(1, p.cargoMax), p.cargo >= p.cargoMax ? GOOD : ACCENT);
    y += 50 * s;
    // Die Aufrüstungen stehen nur noch in der Werft (Skilltree). Hier:
    // Combo-Kette (Fähigkeit Combo-Multiplikator) mit dem Faktor für den
    // nächsten Abschuss und der Restzeit der Kette als Balken.
    if (me.skills[cfg::SK_COMBO] > 0) {
        // Faktor, den der nächste Abschuss bekäme (wie World::ComboFactor)
        const bool chain = me.comboN > 0 && me.comboT <= cfg::COMBO_WINDOW;
        const int lvl = std::min(me.skills[cfg::SK_COMBO], cfg::SKILL_MAX[cfg::SK_COMBO]);
        const float maxF = cfg::COMBO_MAX_BASE + cfg::COMBO_MAX_STEP * static_cast<float>(lvl - 1);
        const float f = chain ? std::min(maxF, 1.0f + cfg::COMBO_STEP * static_cast<float>(me.comboN)) : 1.0f;
        StatBar(x, y, bw, "COMBO", chain ? TextFormat("x%.2f  (%d in Folge)", f, me.comboN) : std::string("bereit"),
                chain ? 1.0f - me.comboT / cfg::COMBO_WINDOW : 0.0f, Color{255, 200, 90, 255});
    } else {
        Text("COMBO", x, y, 16 * s, MUTED);
        TextRight("in der Werft lernen", x + bw, y, 16 * s, MUTED);
    }
    // Traktorstrahl (Reichweite) und verbleibende Leben
    y += 38 * s;
    if (me.skills[cfg::SK_TRACTOR] > 0) Text(TextFormat("TRAKTOR  %.1f m", w.TractorRange(me)), x, y, 18 * s, TEXT);
    TextRight(TextFormat("LEBEN  %d", me.lives), x + bw, y, 18 * s, me.lives <= 1 ? BAD : TEXT);

    Minimap(w);
    if (w.orbit) {
        DrawOrbitHud(w, cam);
        DrawBossHud(w);
    }

    // --- Laufende Mission oben in der Mitte -------------------------------------------
    // Name und Fortschritt ("Personen 2 / 3", "Abschüsse 1 / 3" ...) in einem
    // schmalen Panel über den Meldungen (Weltraumkarte: unter dem Zustand der
    // Raumstation).
    if (const Mission* mi = w.FindMission(me.mission)) {
        const std::string t = std::string("MISSION  ") + cfg::MISSIONS[static_cast<int>(mi->type)].name + "    " + MissionProgress(*mi);
        const float tw = Width(t, 22 * s) + 40 * s;
        const Rectangle mr{W * 0.5f - tw * 0.5f, (w.orbit ? 100 : 16) * s, tw, 42 * s};
        Panel(mr);
        TextCentered(t, W * 0.5f, mr.y + 10 * s, 22 * s, Color{255, 230, 120, 255});
    }

    // --- Meldungen ---------------------------------------------------------------------
    // me.notices füllt World::Notify (im Mehrspieler kommen sie vom Server).
    // Jede Meldung lebt 4 s (Notice::time zählt in der Welt herunter), höchstens
    // 5 gleichzeitig; eine wiederholte gleiche Meldung zählt nur count hoch
    // ("(3x)") und beginnt ihre 4 s neu. Die letzten 0,6 s wird sie ausgeblendet:
    // Deckkraft a = time / 0,6, begrenzt auf 0..1.
    DrawNotices(me);

    // --- Kontext-Hinweis unten ---------------------------------------------------------
    // Sagt, was die Taste F gerade tun würde (mit Controller: Y bzw. Dreieck,
    // key = "[F]", "[Y]" oder "[Dreieck]"). Welches Ziel in Reichweite ist,
    // entscheidet dieselbe Funktion, die auch die Spiellogik benutzt
    // (World::InteractTarget) – Anzeige und Wirkung passen so immer zusammen.
    // kind: 0 nichts, 1 Lagerstätte, 2 Wrack, 3 Handelsstation, 4 Werft, 5 Raumschiffsverkäufer.
    if (p.crashing) {
        TextCentered("SCHIFF STÜRZT AB!", W * 0.5f, H * 0.42f, 50 * s, BAD);
    } else if (!p.dead && !p.hidden && me.dockedAt < 0) {
        std::string hint;
        Color hc = TEXT;
        int kind = 0, id = -1;
        w.InteractTarget(&kind, &id);
        Rectangle hr{W * 0.5f - 300 * s, H - 110 * s, 600 * s, 80 * s};
        const std::string key = controls::KeyHint(controls::Act::Interact);
        if (me.mining) {
            // Abbau läuft: Fortschrittsbalken über die Abbauzeit (5 s, mit
            // Sammelmodul kürzer); ein Wrack am Traktorstrahl wird mitgezogen
            Panel(hr);
            const float total = w.MiningTime(me);
            float f = me.mineT / total;
            const bool towing = me.mineKind == 2 && w.TractorRange(me) > 0.0f;
            TextCentered(TextFormat("%s  %.1f / %.2f s", towing ? "TRAKTORSTRAHL ZIEHT ..." : "ABBAU LÄUFT ...", me.mineT, total), W * 0.5f,
                         hr.y + 12 * s, 22 * s, GOOD);
            Bar({hr.x + 20 * s, hr.y + 44 * s, hr.width - 40 * s, 16 * s}, f, GOOD);
            TextRight(key + " abbrechen", hr.x + hr.width - 14 * s, hr.y + hr.height + 4 * s, 16 * s, MUTED);
        } else {
            const char* fullHint = w.orbit ? "Lager voll! Zum Trägerschiff fliegen." : "Lager voll! Zur Handelsstation fliegen.";
            if (kind == 3) hint = p.cargo > 0 ? key + TextFormat(" Andocken: Handelsstation  (%s verkaufen)", Num(p.cargo).c_str())
                                              : key + " Andocken: Handelsstation";
            else if (kind == 4) hint = key + " Andocken: Werft (Upgrades)";
            else if (kind == 5) hint = key + " Andocken: Raumschiffsverkäufer";
            else if (kind == 6) { hint = key + (w.orbit ? " Rettungskapsel bergen" : " Person einsammeln"); hc = Color{255, 230, 120, 255}; }
            else if (kind == 7) { hint = key + " Container ankoppeln"; hc = Color{255, 230, 120, 255}; }
            else if (kind == 1 || kind == 2) {
                // InteractTarget liefert nur die ID; die Restmenge suchen wir
                // in der passenden Liste (Lagerstätten bzw. Wracks).
                int amount = 0;
                if (kind == 1) { for (const auto& d : w.deposits) if (d.id == id) amount = d.amount; }
                else { for (const auto& wr : w.wrecks) if (wr.id == id) amount = wr.amount; }
                if (p.cargo >= p.cargoMax) { hint = fullHint; hc = Color{255, 200, 120, 255}; }
                else hint = key + TextFormat(" %s abbauen  (%s vorhanden)", kind == 1 ? "Kristalle" : "Wrack", Num(amount).c_str());
            } else if (p.cargo >= p.cargoMax) {
                hint = fullHint;
                hc = Color{255, 200, 120, 255};
            } else if (w.SampleTarget(p.pos, cfg::MINING_RANGE) >= 0) {
                // Gelbe Kristalle baut kein Schiff ab (FPS-Modus)
                hint = "Gelbe Kristalle: Erst muss ein SG-Team eine Probe nehmen.";
                hc = Color{255, 225, 90, 255};
            }
            // Schlachtkarte: Trümmer werden an beiden Trägerschiffen verkauft
            if ((kind == 4 || kind == 5) && w.battle && p.cargo > 0) hint += TextFormat("  (%s verkaufen)", Num(p.cargo).c_str());
            if (!hint.empty()) {
                // Panel passt sich der Textbreite an (20 px Rand je Seite)
                float tw = Width(hint, 26 * s) + 40 * s;
                Rectangle r{W * 0.5f - tw * 0.5f, H - 90 * s, tw, 50 * s};
                Panel(r);
                TextCentered(hint, W * 0.5f, r.y + 13 * s, 26 * s, hc);
            }
        }
    }

    // --- Funkspruch unten rechts ---------------------------------------------------------
    // Avatar-Clip (links, abgespielt von ClipPlayer) mit Untertitel (Mission:
    // Start, Ende, Fehlschlag; außerdem neues Spiel und Fortsetzen; Dateien
    // und Texte über cfg::CueInfo). Fehlt der Clip, steht nur der Untertitel
    // da. Sind die Untertitel in den Optionen aus, bleibt nur der Clip mit
    // Überschrift (ohne Clip dann gar nichts). Die Restzeit läuft nur außerhalb
    // der Station (World::Update), angedockt wird er nicht gezeigt. Die
    // letzten 0,6 s blendet er aus. Jede Karte zeigt nur ihre eigenen
    // Funksprüche (cfg::CueOnOrbit: Mond-Clips nicht im All und umgekehrt).
    const Texture2D* clip = g_clip.Frame(me.cue);
    const bool subs = g_clientConfig.subtitles;
    if (cfg::CueOnOrbit(me.cue) == w.orbit && me.cue >= 0 && me.cue < cfg::CUE_COUNT && me.cueT > 0.0f && me.dockedAt < 0 &&
        (clip || subs)) {
        const cfg::CueDef def = cfg::CueInfo(me.cue);
        const std::string title = std::string("FUNKSPRUCH  ") + def.name;
        const float a = std::clamp(me.cueT / 0.6f, 0.0f, 1.0f);
        const float vs = clip ? 160 * s : 0.0f;              // Kantenlänge des Clipbilds
        const float tx = clip ? vs + 32 * s : 16 * s;       // Textspalte, vom linken Rand
        const float bw2 = subs ? 430 * s + tx - 16 * s : tx + Width(title, 16 * s) + 16 * s;
        const std::vector<std::string> lines = subs ? WrapLines(def.subtitle, 430 * s - 32 * s, 20 * s) : std::vector<std::string>{};
        const float bh = std::max(52 * s + static_cast<float>(lines.size()) * 26 * s, clip ? vs + 32 * s : 0.0f);
        const Rectangle cr{W - bw2 - 16 * s, H - bh - 16 * s, bw2, bh};
        DrawRectangleRec(cr, Color{15, 18, 26, static_cast<unsigned char>(210 * a)});
        DrawRectangleLinesEx(cr, 1.0f, Fade(Color{255, 230, 120, 255}, 0.6f * a));
        if (clip) {
            const Rectangle vr{cr.x + 16 * s, cr.y + 16 * s, vs, vs};
            DrawTexturePro(*clip, Rectangle{0, 0, static_cast<float>(clip->width), static_cast<float>(clip->height)}, vr,
                           Vector2{0, 0}, 0.0f, Fade(WHITE, a));
            DrawRectangleLinesEx(vr, 1.0f, Fade(Color{255, 230, 120, 255}, 0.4f * a));
        }
        Text(title, cr.x + tx, cr.y + 12 * s, 16 * s, Fade(Color{255, 230, 120, 255}, a));
        for (size_t i = 0; i < lines.size(); ++i)
            Text(lines[i], cr.x + tx, cr.y + 40 * s + static_cast<float>(i) * 26 * s, 20 * s, Fade(TEXT, a));
    }

    // Tastenhilfe: in den ersten 90 s mit einem Schiff ganz, danach nur ein
    // kurzer Hinweis; mit gehaltener Taste H wieder ganz. Im Mehrspieler ist
    // playTime die Zeit mit dem aktuellen Schiff, nach einem Absturz erscheint
    // die Hilfe also wieder. y = Unterkante minus Höhe der Liste
    // (ControlsHeight, bei 16 px Schrift) minus 16 px Rand.
    // Mit Controller gibt es keine Taste H; der Hinweis nennt dann die Pause,
    // in der die Hilfe immer steht. Im Mehrspieler steht alles über dem
    // Chatfenster (lb = Unterkante), und H beim Tippen zählt nicht.
    if (!simulation) {
        const float lb = H - g_leftReserve;
        if (me.playTime < 90.0f || (IsKeyDown(KEY_H) && !TextInputActive()))
            DrawControls(18 * s, lb - ControlsHeight(16 * s) - 16 * s, 16 * s);
        else if (controls::ActiveDevice() == controls::Device::KeyboardMouse)
            Text("[H] Steuerung anzeigen", 18 * s, lb - 30 * s, 16 * s, Color{200, 205, 215, 170});
        else
            Text("Steuerung: in der Pause " + controls::KeyHint(controls::Act::Pause), 18 * s, lb - 30 * s, 16 * s,
                 Color{200, 205, 215, 170});
    }
}

// ===========================================================================
// Stationsfenster
// ===========================================================================
// Kurzbeschreibung eines Schiffs mit seinen Aufrüstungen (Tab "Schiff",
// Raumschiffsverkäufer). withGuns: zusätzlich die höchste Zahl an Kanonen
// (nur beim Raumschiffsverkäufer, im schmaleren Tab "Schiff" fehlt der Platz).
static std::string ShipStats(const ShipType& t, const int* up, bool withGuns) {
    int lvl[cfg::UP_COUNT];
    for (int u = 0; u < cfg::UP_COUNT; ++u) lvl[u] = std::clamp(up[u], 0, cfg::UPGRADE_LEVELS);
    std::string text = TextFormat("Tempo %.0f   Schild %.0f   Schaden %.0f   Lager %d   Scanner %.0f m", ShipSpeed(t, lvl[cfg::UP_SPEED]),
                                  ShipArmor(t, lvl[cfg::UP_ARMOR]), ShipDamage(t, lvl[cfg::UP_WEAPON]),
                                  ShipCargo(t, lvl[cfg::UP_CARGO]), ShipScanner(t));
    if (withGuns) text += TextFormat("   Kanonen bis %d", t.guns);
    return text;
}

// Karteireiter der Stationsfenster (wie im Optionsfenster): gewählter
// orange, sonst dunkel. Tab-Taste oder RB am Controller: nächster, LB:
// voriger. Zeichnet ab y und liefert die Höhe der Leiste samt Abstand.
static float DockTabs(const char* const* names, int count, int& tab, float x, float y, float bw, bool interactive) {
    const float s = Scale();
    if (tab >= count) tab = 0;
    if (interactive && (IsKeyPressed(KEY_TAB) || PadPressed(GAMEPAD_BUTTON_RIGHT_TRIGGER_1))) tab = (tab + 1) % count;
    if (interactive && PadPressed(GAMEPAD_BUTTON_LEFT_TRIGGER_1)) tab = (tab + count - 1) % count;
    const float tw = std::min(180 * s, (bw - (count - 1) * 10 * s) / count);
    for (int t = 0; t < count; ++t) {
        const Rectangle tr{x + t * (tw + 10 * s), y, tw, 40 * s};
        const bool hover = CheckCollisionPointRec(PointerPos(), tr);
        if (interactive && hover && PointerPressed()) tab = t;
        const bool current = t == tab;
        DrawRectangleRec(tr, current ? ACCENT : (hover ? PANEL_LIGHT : Color{15, 18, 24, 200}));
        if (!current) DrawRectangleLinesEx(tr, 1.0f, ACCENT_DIM);
        TextCentered(names[t], tr.x + tr.width * 0.5f, tr.y + 9 * s, 22 * s, current ? Color{26, 31, 41, 255} : TEXT, !current);
    }
    DrawRectangleRec({x, y + 40 * s, bw, std::max(2.0f, 3.0f * s)}, ACCENT);
    return 58 * s;
}

// Reiter "Karte": Wechsel zwischen Mond, Weltraumkarte und Alien-Station
// (World::CanSwitchMap). Mond <-> All: frei, sobald man auf beiden Karten je
// einmal 100.000 erreicht hat; zur Alien-Station und von ihr weg: frei, sobald
// man sie einmal besiegt hat; ebenso die Schlachtkarte nach dem ersten Sieg
// dort. Vorher steht hier, was noch fehlt. Kontostand, Aufrüstungen, Schiffe
// und Leben kommen mit. Je Zielkarte ein Knopf [1]-[3].
static void DrawMapTab(const World& w, const PlayerState& me, float x, float y, float bw, bool interactive, DockRequest& req) {
    const float s = Scale();
    const bool keyboard = controls::ActiveDevice() == controls::Device::KeyboardMouse;
    const int here = w.PilotMap();
    const char* const hereText[4] = {"Du bist auf der Mondkarte.", "Du bist auf der Weltraumkarte.", "Du bist bei der Alien-Station.",
                                     "Du bist auf der Schlachtkarte."};
    Text(hereText[here], x, y, 24 * s, TEXT);
    y += 38 * s;
    const char* info = "Mond und Weltraumkarte: frei, wenn du auf beiden je einmal 100.000 Punkte erreicht hast. "
                       "Alien-Station und Schlachtkarte: frei, wenn du sie einmal besiegt hast. Kontostand, Aufrüstungen, Schiffe und Leben kommen mit.";
    for (const std::string& line : WrapLines(info, bw, 18 * s)) {
        Text(line, x, y, 18 * s, MUTED);
        y += 24 * s;
    }
    y += 12 * s;
    // Mond geschafft: wer im All ist oder dort schon das Ziel hatte, sonst ein Ziel im Mehrspieler
    const bool moonDone = w.orbit || me.orbitGoal || me.goals > 0;
    const struct {
        const char* name;
        bool done;
        const char* doneText;
        const char* to;
    } maps[4] = {{"Mondkarte", moonDone, "100.000 erreicht", "Zur Mondkarte"},
                 {"Weltraumkarte", me.orbitGoal, "100.000 erreicht", "Zur Weltraumkarte"},
                 {"Alien-Station", me.alienGoal, "besiegt", "Zur Alien-Station"},
                 {"Schlachtkarte", me.battleGoal, "gewonnen", "Zur Schlachtkarte"}};
    for (const auto& m : maps) {
        Rectangle row{x, y, bw, 40 * s};
        DrawRectangleRec(row, Color{36, 42, 54, 220});
        Text(m.name, row.x + 16 * s, row.y + 8 * s, 22 * s, TEXT);
        TextRight(m.done ? m.doneText : "noch offen", row.x + row.width - 16 * s, row.y + 8 * s, 22 * s, m.done ? GOOD : MUTED);
        y += 46 * s;
    }
    y += 10 * s;
    // Drei Knöpfe nebeneinander: die anderen Karten
    const float third = (bw - 24 * s) / 3.0f;
    int slot = 0;
    for (int t = 0; t < 4; ++t) {
        if (t == here) continue;
        const bool can = w.CanSwitchMap(me, t);
        const std::string label = (keyboard ? TextFormat("[%d] ", slot + 1) : std::string()) + maps[t].to;
        bool hover = false;
        const bool click = Button({x + slot * (third + 12 * s), y, third, 50 * s}, label, 18 * s, false, can && interactive, &hover);
        const bool key = interactive && IsKeyPressed(static_cast<KeyboardKey>(KEY_ONE + slot));
        if (interactive && can && (click || key)) req.switchMap = t;
        else if (interactive && !can && (key || (hover && PointerPressed()))) g_audio.Play(Sfx::Denied);
        ++slot;
    }
}

// Schild und Knopf "Schild reparieren" (World::Repair): Handelsstation
// (Reiter "Station") und Raumschiffsverkäufer im All (Reiter "Schiff").
// Liefert die Höhe.
static float DrawRepair(const World& w, const PlayerState& me, float x, float y, float bw, bool interactive, DockRequest& req) {
    const float s = Scale();
    const bool keyboard = controls::ActiveDevice() == controls::Device::KeyboardMouse;
    const Ship& p = w.Player();
    Text("Schild", x, y, 24 * s, MUTED);
    TextRight(TextFormat("%d / %d", static_cast<int>(ceilf(p.hp)), static_cast<int>(p.maxHp)), x + bw, y, 24 * s, TEXT);
    y += 30 * s;
    Bar({x, y, bw, 12 * s}, p.hp / p.maxHp, SHIELD);
    y += 32 * s;

    // Reparatur kostet REPAIR_COST_PER_POINT (2) Punkte je fehlendem
    // Schildpunkt. Reicht das Geld nicht für alles, repariert
    // World::Repair so viel, wie bezahlbar ist. Darum genügt als
    // Bedingung "Geld für mindestens einen Schildpunkt".
    int cost = w.RepairCost(me);
    std::string rl = cost > 0 ? TextFormat("Schild reparieren  (%s Pkt.)%s", Num(cost).c_str(), keyboard ? "  [R]" : "") : "Schild ist voll";
    bool canRepair = cost > 0 && me.balance >= cfg::REPAIR_COST_PER_POINT;
    Rectangle rb{x, y, bw, 50 * s};
    // Klick auf einen gesperrten Knopf liefert bei Button() kein true;
    // repairHover sagt uns trotzdem, ob die Maus darauf war -> "Abgelehnt"-Ton.
    bool repairHover = false;
    if (Button(rb, rl, 22 * s, false, canRepair && interactive, &repairHover) || (interactive && canRepair && IsKeyPressed(KEY_R)))
        req.repair = true;
    else if (interactive && !canRepair && (IsKeyPressed(KEY_R) || (repairHover && PointerPressed())))
        g_audio.Play(Sfx::Denied);
    return 112 * s;
}

// Geflogenes Schiff und die geparkten (hangar) mit "Wechseln"
// (World::SwitchShip): Handelsstation (Reiter "Schiff") und
// Raumschiffsverkäufer im All (Reiter "Schiff", unter der Reparatur).
// parked = angezeigte geparkte Schiffe, rowPitch = Zeilenabstand (ohne Scale).
static void DrawShipSwitch(const World& w, const PlayerState& me, float x, float y, float bw, int parked, float rowPitch, bool interactive,
                           DockRequest& req) {
    const float s = Scale();
    const bool keyboard = controls::ActiveDevice() == controls::Device::KeyboardMouse;
    Text("Aktuelles Schiff", x, y, 20 * s, MUTED);
    y += 26 * s;
    Rectangle cur{x, y, bw, 70 * s};
    DrawRectangleRec(cur, Color{36, 42, 54, 220});
    DrawRectangleLinesEx(cur, 1.0f, ACCENT_DIM);
    Text(w.settings.Ship(me.shipType).name, cur.x + 16 * s, cur.y + 8 * s, 26 * s, TEXT);
    Text(ShipStats(w.settings.Ship(me.shipType), me.upgrades, false), cur.x + 16 * s, cur.y + 42 * s, 18 * s, MUTED);
    y += 84 * s;
    Text("Geparkte Schiffe", x, y, 20 * s, MUTED);
    y += 26 * s;
    if (me.hangar.empty()) {
        Text("Keine. Weitere Schiffe gibt es beim Raumschiffsverkäufer.", x, y, 18 * s, TEXT);
        y += 76 * s;
    }
    const bool compact = rowPitch < 80.0f;
    for (int i = 0; i < parked; ++i) {
        const OwnedShip& o = me.hangar[i];
        const int type = std::clamp(o.type, 0, w.settings.ShipCount() - 1);
        Rectangle row{x, y, bw, (rowPitch - 10.0f) * s};
        DrawRectangleRec(row, Color{36, 42, 54, 220});
        Text(w.settings.Ship(type).name, row.x + 16 * s, row.y + (compact ? 6 : 8) * s, (compact ? 24 : 26) * s, TEXT);
        Text(ShipStats(w.settings.Ship(type), o.upgrades, false), row.x + 16 * s, row.y + (compact ? 36 : 42) * s,
             (compact ? 17 : 18) * s, MUTED);
        std::string bl = keyboard ? TextFormat("[%d]  Wechseln", i + 1) : std::string("Wechseln");
        Rectangle b{row.x + row.width - 190 * s, row.y + (compact ? 8 : 12) * s, 174 * s, (compact ? 40 : 46) * s};
        if ((Button(b, bl, 22 * s, false, interactive) ||
             (interactive && IsKeyPressed(static_cast<KeyboardKey>(KEY_ONE + i)))))
            req.switchShip = type;
        y += rowPitch * s;
    }
}

// Reiter "Missionen" (Handelsstation; auf der Weltraumkarte beim
// Raumschiffsverkäufer): laufende Mission und offene Angebote
// (World::AcceptMission). Angebote derselben Art stehen in einer Zeile;
// angenommen wird über die Art. Es gibt nur Angebote der eigenen Karte.
static void DrawMissionsTab(const World& w, const PlayerState& me, float x, float y, float bw, bool interactive, DockRequest& req) {
    const float s = Scale();
    const bool keyboard = controls::ActiveDevice() == controls::Device::KeyboardMouse;
    const Mission* cur = w.FindMission(me.mission);
    if (cur) {
        const cfg::MissionDef& def = cfg::MISSIONS[static_cast<int>(cur->type)];
        Text("Laufende Mission", x, y, 20 * s, MUTED);
        y += 26 * s;
        Rectangle box{x, y, bw, 70 * s};
        DrawRectangleRec(box, Color{36, 42, 54, 220});
        DrawRectangleLinesEx(box, 1.0f, ACCENT_DIM);
        Text(def.name, box.x + 16 * s, box.y + 8 * s, 26 * s, Color{255, 230, 120, 255});
        Text(MissionProgress(*cur), box.x + 16 * s, box.y + 42 * s, 18 * s, TEXT);
        y += 84 * s;
    }
    Text("Angebote", x, y, 20 * s, MUTED);
    y += 26 * s;
    int count[cfg::MISSION_TYPE_COUNT] = {};
    int offers = 0;
    for (const Mission& m : w.missions)
        if (m.owner < 0) { ++count[static_cast<int>(m.type)]; ++offers; }
    if (offers == 0) {
        Text(w.settings.missions > 0 ? "Gerade keine Angebote. Neue kommen bald." : "Auf diesem Server gibt es keine Missionen.",
             x, y, 18 * s, TEXT);
    }
    int row = 0;
    for (int t = 0; t < cfg::MISSION_TYPE_COUNT; ++t) {
        if (count[t] == 0) continue;
        const cfg::MissionDef& def = cfg::MISSIONS[t];
        Rectangle rr{x, y, bw, 78 * s};
        DrawRectangleRec(rr, Color{36, 42, 54, 220});
        std::string name = def.name;
        if (count[t] > 1) name += TextFormat("  (%dx)", count[t]);
        Text(name, rr.x + 16 * s, rr.y + 8 * s, 24 * s, TEXT);
        const std::vector<std::string> lines = WrapLines(def.text, bw - 240 * s, 15 * s);
        for (size_t i = 0; i < lines.size() && i < 2; ++i)
            Text(lines[i], rr.x + 16 * s, rr.y + 38 * s + static_cast<float>(i) * 19 * s, 15 * s, MUTED);
        // Rechts: Belohnung und Knopf. Nur ohne laufende Mission annehmbar,
        // Container kapern erst mit der Traktor-Kupplung (Skilltree).
        TextRight("+" + Num(def.reward) + " Pkt.", rr.x + rr.width - 16 * s, rr.y + 8 * s, 20 * s, GOOD);
        const bool locked = t == static_cast<int>(MissionType::Container) && me.skills[cfg::SK_COUPLING] <= 0;
        const bool can = cur == nullptr && !locked;
        std::string bl = locked ? std::string("braucht Kupplung")
                                : keyboard ? TextFormat("[%d]  Annehmen", row + 1) : std::string("Annehmen");
        Rectangle b{rr.x + rr.width - 196 * s, rr.y + 36 * s, 180 * s, 38 * s};
        bool hover = false;
        const bool click = Button(b, bl, 20 * s, false, can && interactive, &hover);
        const bool key = interactive && IsKeyPressed(static_cast<KeyboardKey>(KEY_ONE + row));
        if (interactive && can && (click || key)) req.acceptMission = t;
        else if (interactive && !can && (key || (hover && PointerPressed()))) g_audio.Play(Sfx::Denied);
        y += 86 * s;
        ++row;
    }
}

// Werft, Reiter "Ressourcen" (resources = true: Sammelmodul, Traktorstrahl,
// Reichweite, Kupplung) bzw. "Geschick" (Combo-Multiplikator): Fähigkeiten
// des Piloten (World::BuySkill), je eine Zeile mit Stufenkästchen, Wirkung
// und Kaufknopf [1]-[4]. Solange der Skilltree nicht frei ist, steht hier
// nur der Knopf zum Freischalten [1].
static void DrawSkillTab(const World& w, const PlayerState& me, bool resources, float x, float y, float bw, bool interactive,
                         DockRequest& req) {
    const float s = Scale();
    const bool keyboard = controls::ActiveDevice() == controls::Device::KeyboardMouse;
    Text("Fähigkeiten gehören dir als Pilot und gelten für jedes deiner Schiffe.", x, y, 18 * s, MUTED);
    y += 34 * s;
    if (!me.skillTree) {
        Rectangle row{x, y, bw, 74 * s};
        DrawRectangleRec(row, Color{36, 42, 54, 220});
        Text("Skilltree freischalten", row.x + 16 * s, row.y + 10 * s, 26 * s, TEXT);
        Text("Öffnet die Äste Ressourcen abbauen und Piloten-Geschick.", row.x + 16 * s, row.y + 44 * s, 18 * s, MUTED);
        const bool afford = me.balance >= cfg::SKILLTREE_COST;
        const std::string bl = keyboard ? "[1]  " + Num(cfg::SKILLTREE_COST) + " Pkt." : Num(cfg::SKILLTREE_COST) + " Pkt.";
        Rectangle b{row.x + row.width - 230 * s, row.y + 14 * s, 214 * s, 50 * s};
        bool hover = false;
        const bool click = Button(b, bl, 22 * s, false, afford && interactive, &hover);
        const bool key = IsKeyPressed(KEY_ONE);
        if (interactive && afford && (click || key)) req.unlockSkills = true;
        else if (interactive && !afford && (key || (hover && PointerPressed()))) g_audio.Play(Sfx::Denied);
        return;
    }
    static const int resourceSkills[] = {cfg::SK_COLLECT, cfg::SK_TRACTOR, cfg::SK_TRACTOR_RANGE, cfg::SK_COUPLING};
    static const int pilotSkills[] = {cfg::SK_COMBO};
    const int* list = resources ? resourceSkills : pilotSkills;
    const int count = resources ? 4 : 1;
    for (int i = 0; i < count; ++i) {
        const int k = list[i];
        const int lvl = me.skills[k];
        const int maxLvl = cfg::SKILL_MAX[k];
        const bool maxed = lvl >= maxLvl;
        const bool ready = w.SkillReady(me, k);
        // Wirkung: aktuell -> nächste Stufe (Werte aus Config.hpp, wie in World.cpp)
        std::string desc;
        switch (k) {
            case cfg::SK_COLLECT: {
                const float now = cfg::MINING_TIME * (1.0f - cfg::SKILL_COLLECT_STEP * static_cast<float>(lvl));
                const float next = cfg::MINING_TIME * (1.0f - cfg::SKILL_COLLECT_STEP * static_cast<float>(lvl + 1));
                desc = maxed ? TextFormat("Abbauzeit %.2f s", now) : TextFormat("Abbauzeit %.2f s  ->  %.2f s", now, next);
                break;
            }
            case cfg::SK_TRACTOR:
                desc = maxed ? TextFormat("Wracks bis %.1f m im Flug mitziehen", w.TractorRange(me))
                             : TextFormat("Wracks bis %.0f m im Flug mitziehen", cfg::TRACTOR_RANGE);
                break;
            case cfg::SK_TRACTOR_RANGE: {
                const float now = cfg::TRACTOR_RANGE * (1.0f + cfg::TRACTOR_RANGE_STEP * static_cast<float>(lvl));
                const float next = cfg::TRACTOR_RANGE * (1.0f + cfg::TRACTOR_RANGE_STEP * static_cast<float>(lvl + 1));
                desc = maxed ? TextFormat("Reichweite %.1f m", now) : TextFormat("Reichweite %.1f m  ->  %.1f m", now, next);
                break;
            }
            case cfg::SK_COUPLING:
                desc = "Container ankoppeln: schaltet Container-Missionen frei";
                break;
            default: {
                const float next = cfg::COMBO_MAX_BASE + cfg::COMBO_MAX_STEP * static_cast<float>(lvl);
                const float now = next - cfg::COMBO_MAX_STEP;
                desc = maxed ? TextFormat("Abschüsse in %.0f s: bis x%.1f", cfg::COMBO_WINDOW, now)
                       : lvl == 0 ? TextFormat("Abschüsse in %.0f s: Prämie bis x%.1f", cfg::COMBO_WINDOW, next)
                                  : TextFormat("Abschüsse in %.0f s: bis x%.1f  ->  x%.1f", cfg::COMBO_WINDOW, now, next);
                break;
            }
        }
        Rectangle row{x, y, bw, 74 * s};
        DrawRectangleRec(row, Color{36, 42, 54, 220});
        Text(cfg::SKILL_NAMES[k], row.x + 16 * s, row.y + 10 * s, 26 * s, ready || lvl > 0 ? TEXT : MUTED);
        // Stufenkästchen; bei zehn Stufen schmaler, damit sie vor die Wirkung passen
        const float pitch = maxLvl > 5 ? 13.0f : 22.0f;
        for (int b = 0; b < maxLvl; ++b) {
            Color c = b < lvl ? ACCENT : Color{70, 76, 90, 255};
            DrawRectangle(static_cast<int>(row.x + 16 * s + b * pitch * s), static_cast<int>(row.y + 46 * s),
                          static_cast<int>((pitch - 4.0f) * s), static_cast<int>(10 * s), c);
        }
        Text(desc, row.x + 160 * s, row.y + 44 * s, 18 * s, MUTED);
        const int cost = w.SkillCost(me, k);
        const bool afford = ready && cost >= 0 && me.balance >= cost;
        std::string bl;
        if (maxed) bl = maxLvl == 1 ? "AKTIV" : "MAXIMUM";
        else if (!ready) bl = std::string("braucht ") + cfg::SKILL_NAMES[cfg::SKILL_NEEDS[k]];
        else bl = keyboard ? TextFormat("[%d]  %s Pkt.", i + 1, Num(cost).c_str()) : Num(cost) + " Pkt.";
        Rectangle b{row.x + row.width - 230 * s, row.y + 14 * s, 214 * s, 50 * s};
        bool hover = false;
        const bool click = Button(b, bl, ready ? 22 * s : 16 * s, false, afford && interactive, &hover);
        const bool key = IsKeyPressed(static_cast<KeyboardKey>(KEY_ONE + i));
        if (interactive && afford && (click || key)) req.buySkill = k;
        else if (interactive && !afford && !maxed && (key || (hover && PointerPressed()))) g_audio.Play(Sfx::Denied);
        y += 82 * s;
    }
}

// Wird jedes Frame gezeichnet, solange der Spieler angedockt ist. Es liest nur
// die World und gibt zurück, was der Spieler angeklickt bzw. gedrückt hat
// (DockRequest). Ob eine Aktion möglich ist (genug Punkte?), prüft es nur für
// die Anzeige (Knopf grau, Ton "Abgelehnt"); die verbindliche Prüfung macht
// World::Repair/BuyUpgrade – im Mehrspieler auf dem Server, der dafür den
// eigenen, echten Kontostand benutzt.
// Bedienung: Maus auf die Knöpfe oder Tasten R (Reparieren), 1-5 (Aufrüsten
// bzw. Fähigkeit kaufen, Schiff kaufen, mit Umschalt in Zahlung geben), 1-3
// (Schiff wechseln bzw. Mission annehmen), Tab (Karteireiter), F oder ESC (Abdocken). Controller: Zeiger mit dem linken Stick, A klickt;
// Y (wie F) oder B (wie ESC) docken ab. Die Tasten R und 1-4 stehen nur bei
// Tastaturbenutzung auf den Knöpfen.
// teamButton: an der Handelsstation neben "Abdocken" der Knopf "Als SG-Team
// spielen" (nur Einzelspieler, siehe Hud.hpp).
DockRequest DrawDockPanel(const World& w, bool interactive, bool teamButton) {
    const float s = Scale();
    const float W = static_cast<float>(GetScreenWidth()), H = static_cast<float>(GetScreenHeight());
    // Ganzen Bildschirm leicht abdunkeln (Alpha 120 von 255), damit das
    // Fenster sich von der weiterlaufenden Welt abhebt.
    DrawRectangle(0, 0, static_cast<int>(W), static_cast<int>(H), Color{8, 10, 16, 120});
    const PlayerState& me = w.Me();
    DockRequest req;
    const bool keyboard = controls::ActiveDevice() == controls::Device::KeyboardMouse;
    const std::string undockLabel = "Abdocken  " + controls::KeyHint(controls::Act::Interact);
    // Absicherung gegen einen ungültigen Stationsindex (dockedAt kommt im
    // Mehrspieler vom Server). Die Abdunkelung oben ist dann trotzdem schon
    // gezeichnet.
    if (me.dockedAt < 0 || me.dockedAt >= static_cast<int>(w.stations.size())) return req;
    const Station& station = w.stations[me.dockedAt];

    // Karteireiter der Handelsstation: 0 = "Station", 1 = "Schiff",
    // 2 = "Missionen". Wurde das Fenster im letzten Frame nicht gezeichnet
    // (neu angedockt), beginnt es wieder mit "Station".
    static int dockTab = 0;
    static unsigned lastFrame = 0;
    if (FrameIndex() > lastFrame + 1) dockTab = 0;
    lastFrame = FrameIndex();

    if (station.type == StationType::Trade) {
        // --- Handelsstation: Verkauf (passiert schon beim Andocken),
        //     Kontostand, Stationsausbau, Reparatur, Abdocken ------------------
        // Mehr als drei geparkte Schiffe (Tab "Schiff"): Zeilen etwas enger
        // und das Fenster höher, damit alle hineinpassen (höchstens
        // limits::MAX_SHIP_TYPES - 1 = 7 geparkte).
        const int parked = std::min(static_cast<int>(me.hangar.size()), w.settings.ShipCount() - 1);
        const float rowPitch = parked <= 3 ? 80.0f : 72.0f;
        const float panelH = std::max(600.0f, 360.0f + parked * rowPitch);
        Rectangle r{W * 0.5f - 330 * s, H * 0.5f - panelH * 0.5f * s, 660 * s, panelH * s};
        Panel(r);
        float x = r.x + 30 * s, y = r.y + 24 * s, bw = r.width - 60 * s;
        std::string title = station.name;
        for (char& c : title) c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
        Text(title, x, y, 40 * s, ACCENT);
        y += 50 * s;

        // Karteireiter: Station, Schiff, Missionen, Karte (Wechsel Mond <-> All)
        const char* tabNames[4] = {"Station", "Schiff", "Missionen", "Karte"};
        y += DockTabs(tabNames, 4, dockTab, x, y, bw, interactive);

        if (dockTab == 0) {
            // Stufen 0..7, also "von 7" (STATION_STAGES = 8)
            Text(TextFormat("Ausbaustufe %d von %d", w.StationStage(), cfg::STATION_STAGES - 1), x, y, 20 * s, MUTED);
            y += 34 * s;
            // lastSale: Erlös des Verkaufs bei diesem Andocken (World::Dock)
            Text("Ladung verkauft", x, y, 24 * s, MUTED);
            TextRight("+" + Num(me.lastSale), x + bw, y, 24 * s, me.lastSale > 0 ? GOOD : TEXT);
            y += 38 * s;
            Text("Kontostand", x, y, 24 * s, MUTED);
            TextRight(Num(me.balance) + " / " + Num(cfg::GOAL_POINTS), x + bw, y, 24 * s, TEXT);
            y += 32 * s;
            Bar({x, y, bw, 12 * s}, static_cast<float>(me.balance) / cfg::GOAL_POINTS, ACCENT);
            y += 34 * s;

            // Stationsausbau: Fortschritt innerhalb der aktuellen Stufe, also von
            // der Schwelle der aktuellen Stufe (cur) bis zur nächsten (next), z. B.
            // Stufe 2: 5.000 -> 12.000 (cfg::STATION_THRESHOLDS). next = -1 heißt
            // "letzte Stufe erreicht".
            int stage = w.StationStage();
            int next = w.NextStageThreshold();
            Text("Stationsausbau (abgelieferte Ressourcen)", x, y, 20 * s, MUTED);
            y += 26 * s;
            if (next > 0) {
                int cur = cfg::STATION_THRESHOLDS[stage];
                float f = static_cast<float>(w.totalDelivered - cur) / static_cast<float>(next - cur);
                Bar({x, y, bw, 12 * s}, f, Color{255, 210, 120, 255});
                y += 18 * s;
                Text(TextFormat("%s / %s bis Stufe %d", Num(w.totalDelivered).c_str(), Num(next).c_str(), stage + 1), x, y, 18 * s, TEXT);
            } else {
                Bar({x, y, bw, 12 * s}, 1.0f, Color{255, 210, 120, 255});
                y += 18 * s;
                Text("Die Station ist vollständig ausgebaut!", x, y, 18 * s, GOOD);
            }
            y += 40 * s;

            DrawRepair(w, me, x, y, bw, interactive, req);
        } else if (dockTab == 1) {
            // --- Tab "Schiff": geflogenes Schiff und die geparkten (hangar),
            //     zu denen man wechseln kann (World::SwitchShip) ----------------
            DrawShipSwitch(w, me, x, y, bw, parked, rowPitch, interactive, req);
        } else if (dockTab == 3) {
            DrawMapTab(w, me, x, y, bw, interactive, req);
        } else {
            DrawMissionsTab(w, me, x, y, bw, interactive, req);
        }
        // "Abdocken" steht immer unten im Fenster und ist per Tastatur
        // vorausgewählt (focused = true), daher hervorgehoben. Mit teamButton
        // teilt es sich die Zeile mit "Als SG-Team spielen".
        const float tw = teamButton ? (bw - 12 * s) * 0.5f : bw;
        Rectangle ub{x, r.y + r.height - 74 * s, tw, 50 * s};
        if (Button(ub, undockLabel, 22 * s, true, interactive)) req.undock = true;
        if (teamButton && Button({x + tw + 12 * s, ub.y, tw, ub.height}, "Als SG-Team spielen", 20 * s, false, interactive))
            req.toTeam = true;
    } else if (station.type == StationType::Dealer && w.alien) {
        // --- Trägerschiff der Alien-Station: nur Reparatur (Reiter "Schiff")
        //     und Kartenwechsel (Reiter "Karte"), kein Kauf und kein
        //     Schiffswechsel ---------------------------------------------------
        const float panelH = 600.0f;
        Rectangle r{W * 0.5f - 330 * s, H * 0.5f - panelH * 0.5f * s, 660 * s, panelH * s};
        Panel(r);
        float x = r.x + 30 * s, y = r.y + 24 * s, bw = r.width - 60 * s;
        Text("TRÄGERSCHIFF", x, y, 40 * s, DEALER_COLOR);
        TextRight("Kontostand  " + Num(me.balance), x + bw, y + 10 * s, 24 * s, ACCENT);
        y += 46 * s;
        const char* tabNames[2] = {"Schiff", "Karte"};
        y += DockTabs(tabNames, 2, dockTab, x, y, bw, interactive);
        if (dockTab == 0) DrawRepair(w, me, x, y, bw, interactive, req);
        else DrawMapTab(w, me, x, y, bw, interactive, req);
        Rectangle ub{x, r.y + r.height - 74 * s, bw, 50 * s};
        if (Button(ub, undockLabel, 22 * s, true, interactive)) req.undock = true;
    } else if (station.type == StationType::Dealer) {
        // --- Raumschiffsverkäufer: alle Schiffstypen, die man noch nicht
        //     besitzt, kaufen (altes Schiff parken) oder mit Inzahlunggabe
        //     des geflogenen Schiffs (World::BuyShip) -------------------------
        // Nur Schiffe im Verkauf und eigene. Ab fünf Zeilen etwas enger und
        // das Fenster höher (höchstens limits::MAX_SHIP_TYPES = 8 Zeilen).
        std::vector<int> listed;
        for (int t = 0; t < w.settings.ShipCount(); ++t)
            if (w.settings.Ship(t).forSale || w.OwnsShipType(me, t)) listed.push_back(t);
        const int rows = static_cast<int>(listed.size());
        const float rowPitch = rows <= 4 ? 98.0f : 84.0f;
        const float statsY = rows <= 4 ? 50.0f : 40.0f, buttonH = rows <= 4 ? 36.0f : 30.0f;
        // Auf dem Trägerschiff (Weltraumkarte) zusätzlich die Reiter Schiffe |
        // Schiff (Reparatur und Wechsel, dort gibt es keine Handelsstation) |
        // Missionen | Karte. Das Fenster ist so hoch, dass jeder Reiter hineinpasst.
        const float tabsH = w.orbit ? 58.0f : 0.0f;
        const int parked = std::min(static_cast<int>(me.hangar.size()), w.settings.ShipCount() - 1);
        const float parkedPitch = parked <= 3 ? 80.0f : 72.0f;
        const float shipTabH = w.orbit ? 494.0f + std::max(76.0f, parked * parkedPitch) : 0.0f;
        const float panelH = std::max(std::max(580.0f, 188.0f + rows * rowPitch) + tabsH, shipTabH);
        Rectangle r{W * 0.5f - 420 * s, H * 0.5f - panelH * 0.5f * s, 840 * s, panelH * s};
        Panel(r);
        float x = r.x + 30 * s, y = r.y + 24 * s, bw = r.width - 60 * s;
        std::string title = station.name;
        for (char& c : title) c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
        Text(title, x, y, 40 * s, DEALER_COLOR);
        TextRight("Kontostand  " + Num(me.balance), x + bw, y + 10 * s, 24 * s, ACCENT);
        y += 46 * s;
        if (w.orbit) {
            const char* tabNames[4] = {"Schiffe", "Schiff", "Missionen", "Karte"};
            y += DockTabs(tabNames, 4, dockTab, x, y, bw, interactive);
        }
        if (w.orbit && dockTab > 0) {
            if (dockTab == 1) {
                y += DrawRepair(w, me, x, y, bw, interactive, req) + 24 * s;
                DrawShipSwitch(w, me, x, y, bw, parked, parkedPitch, interactive, req);
            } else if (dockTab == 2) {
                DrawMissionsTab(w, me, x, y, bw, interactive, req);
            } else {
                DrawMapTab(w, me, x, y, bw, interactive, req);
            }
            Rectangle ub{x, r.y + r.height - 74 * s, bw, 50 * s};
            if (Button(ub, undockLabel, 22 * s, true, interactive)) req.undock = true;
        } else {
            Text(TextFormat("Kaufen: altes Schiff wird geparkt.  In Zahlung: +%s Pkt. für das alte Schiff.",
                            Num(w.TradeInValue(me)).c_str()),
                 x, y, 18 * s, MUTED);
            y += 34 * s;
            const bool shift = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
            for (int k = 0; k < rows; ++k) {
                const int t = listed[k];
                Rectangle row{x, y, bw, (rowPitch - 10.0f) * s};
                DrawRectangleRec(row, Color{36, 42, 54, 220});
                const int zero[cfg::UP_COUNT] = {0, 0, 0, 0};
                Text(w.settings.Ship(t).name, row.x + 16 * s, row.y + 10 * s, 26 * s, TEXT);
                Text(ShipStats(w.settings.Ship(t), zero, true), row.x + 16 * s, row.y + statsY * s, 18 * s, MUTED);
                const bool owned = w.OwnsShipType(me, t);
                if (owned) {
                    TextRight(t == me.shipType ? "Wird geflogen" : "Im Besitz", row.x + row.width - 20 * s, row.y + 12 * s, 22 * s, GOOD);
                } else {
                    // Zwei Knöpfe: Kaufen und In Zahlung geben. Der Preis mit
                    // Inzahlunggabe kann negativ sein (Gutschrift).
                    const int price = w.ShipPrice(me, t, false);
                    const int tradePrice = w.ShipPrice(me, t, true);
                    const bool canBuy = me.balance >= price;
                    const bool canTrade = me.balance >= tradePrice;
                    const bool keyHit = IsKeyPressed(static_cast<KeyboardKey>(KEY_ONE + k));
                    std::string bl = (keyboard ? TextFormat("[%d] ", k + 1) : std::string()) + "Kaufen " + Num(price);
                    std::string tl = (keyboard ? TextFormat("[Umschalt+%d] ", k + 1) : std::string()) + "In Zahlung " +
                                     Num(std::max(0, tradePrice));
                    // Knöpfe rechts in der oberen Zeile, die Werte stehen darunter
                    Rectangle b1{row.x + row.width - 486 * s, row.y + 8 * s, 200 * s, buttonH * s};
                    Rectangle b2{row.x + row.width - 276 * s, row.y + 8 * s, 260 * s, buttonH * s};
                    bool hover1 = false, hover2 = false;
                    bool click1 = Button(b1, bl, 18 * s, false, canBuy && interactive, &hover1);
                    bool click2 = Button(b2, tl, 18 * s, false, canTrade && interactive, &hover2);
                    if (interactive && canBuy && (click1 || (keyHit && !shift))) {
                        req.buyShip = t;
                    } else if (interactive && canTrade && (click2 || (keyHit && shift))) {
                        req.buyShip = t;
                        req.tradeIn = true;
                    } else if (interactive && (keyHit || ((hover1 || hover2) && PointerPressed()))) {
                        g_audio.Play(Sfx::Denied);
                    }
                }
                y += rowPitch * s;
            }
            Rectangle ub{x, r.y + r.height - 74 * s, bw, 50 * s};
            if (Button(ub, undockLabel, 22 * s, true, interactive)) req.undock = true;
        }
    } else {
        // --- Werft = Skilltree. Reiter "Schiff": fünf Aufrüstungen des
        //     geflogenen Schiffs (bleiben beim Schiff), je eine Zeile mit
        //     Stufenkästchen, Wirkung (aktuell -> nächste Stufe) und Kaufknopf.
        //     Reiter "Ressourcen" und "Geschick": Fähigkeiten des Piloten
        //     (DrawSkillTab). Auf dem Trägerschiff (Weltraumkarte) zusätzlich
        //     der Reiter "Karte". -------------------------------------------
        const float panelH = 672.0f;
        Rectangle r{W * 0.5f - 400 * s, H * 0.5f - panelH * 0.5f * s, 800 * s, panelH * s};
        Panel(r);
        float x = r.x + 30 * s, y = r.y + 24 * s, bw = r.width - 60 * s;
        std::string title = station.name;
        for (char& c : title) c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
        Text(title, x, y, 40 * s, Color{120, 210, 255, 255});
        TextRight("Kontostand  " + Num(me.balance), x + bw, y + 10 * s, 24 * s, ACCENT);
        y += 46 * s;
        const char* tabNames[4] = {"Schiff", "Ressourcen", "Geschick", "Karte"};
        y += DockTabs(tabNames, w.orbit ? 4 : 3, dockTab, x, y, bw, interactive);
        if (dockTab == 3) {
            DrawMapTab(w, me, x, y, bw, interactive, req);
        } else if (dockTab == 1 || dockTab == 2) {
            DrawSkillTab(w, me, dockTab == 1, x, y, bw, interactive, req);
        } else {
            Text("Aufrüstungen für dieses Schiff. Sie bleiben beim Schiff, auch wenn du wechselst.", x, y, 18 * s, MUTED);
            y += 34 * s;

            // t läuft in der Reihenfolge von cfg::Upgrade (Antrieb, Panzerung,
            // Bewaffnung, Lager, Kanonen). Die Werte-Tabellen in Config.hpp haben je
            // UPGRADE_LEVELS + 1 Einträge (Index 0 = Startwert), daher ist
            // [lvl + 1] gültig, solange die Stufe nicht maximal ist.
            // Die Werte hängen vom Schiffstyp ab (ShipSpeed ... in GameSettings.hpp),
            // die höchste Kanonen-Stufe auch (ShipUpgradeMax).
            const char* names[cfg::UP_COUNT] = {"Antrieb", "Panzerung", "Bewaffnung", "Lager", "Kanonen"};
            const ShipType& st = w.settings.Ship(me.shipType);
            for (int t = 0; t < cfg::UP_COUNT; ++t) {
                int lvl = me.upgrades[t];
                const int maxLvl = ShipUpgradeMax(st, t);
                bool maxed = lvl >= maxLvl;
                std::string desc;
                switch (t) {
                    case cfg::UP_SPEED:
                        desc = maxed ? TextFormat("Tempo %.0f", ShipSpeed(st, lvl))
                                     : TextFormat("Tempo %.0f  ->  %.0f", ShipSpeed(st, lvl), ShipSpeed(st, lvl + 1));
                        break;
                    case cfg::UP_ARMOR:
                        desc = maxed ? TextFormat("Schild %.0f", ShipArmor(st, lvl))
                                     : TextFormat("Schild %.0f  ->  %.0f", ShipArmor(st, lvl), ShipArmor(st, lvl + 1));
                        break;
                    case cfg::UP_WEAPON:
                        // WEAPON_RATE ist die Pause zwischen zwei Schüssen in
                        // Sekunden; 1 / Pause = Schüsse pro Sekunde.
                        desc = maxed ? TextFormat("Schaden %.0f, %.1f Schuss/s", ShipDamage(st, lvl), 1.0f / cfg::WEAPON_RATE[lvl])
                                     : TextFormat("Schaden %.0f -> %.0f,  %.1f -> %.1f Schuss/s", ShipDamage(st, lvl),
                                                  ShipDamage(st, lvl + 1), 1.0f / cfg::WEAPON_RATE[lvl], 1.0f / cfg::WEAPON_RATE[lvl + 1]);
                        break;
                    case cfg::UP_GUNS:
                        desc = maxed ? TextFormat("%d Schüsse gleichzeitig", ShipGuns(st, lvl))
                                     : TextFormat("%d  ->  %d Schüsse gleichzeitig", ShipGuns(st, lvl), ShipGuns(st, lvl + 1));
                        break;
                    default:
                        desc = maxed ? TextFormat("Kapazität %d", ShipCargo(st, lvl))
                                     : TextFormat("Kapazität %d  ->  %d", ShipCargo(st, lvl), ShipCargo(st, lvl + 1));
                        break;
                }
                Rectangle row{x, y, bw, 74 * s};
                DrawRectangleRec(row, Color{36, 42, 54, 220});
                Text(names[t], row.x + 16 * s, row.y + 10 * s, 26 * s, TEXT);
                for (int k = 0; k < maxLvl; ++k) {
                    Color c = k < lvl ? ACCENT : Color{70, 76, 90, 255};
                    DrawRectangle(static_cast<int>(row.x + 16 * s + k * 22 * s), static_cast<int>(row.y + 46 * s),
                                  static_cast<int>(18 * s), static_cast<int>(10 * s), c);
                }
                Text(desc, row.x + 150 * s, row.y + 44 * s, 18 * s, MUTED);
                // UpgradeCost liefert -1 bei maximaler Stufe -> afford = false.
                int cost = w.UpgradeCost(me, t);
                bool afford = cost >= 0 && me.balance >= cost;
                std::string bl = maxed ? std::string("MAXIMUM")
                                       : keyboard ? TextFormat("[%d]  %s Pkt.", t + 1, Num(cost).c_str()) : Num(cost) + " Pkt.";
                Rectangle b{row.x + row.width - 230 * s, row.y + 14 * s, 214 * s, 50 * s};
                bool buyHover = false;
                bool click = Button(b, bl, 22 * s, false, afford && interactive, &buyHover);
                // Zifferntasten 1-5: In raylibs KeyboardKey liegen KEY_ONE..KEY_FIVE
                // direkt hintereinander (ASCII '1'..'5'), daher KEY_ONE + t.
                bool keyBuy = IsKeyPressed(static_cast<KeyboardKey>(KEY_ONE + t));
                if (interactive && afford && (click || keyBuy)) {
                    req.buy = t;
                } else if (interactive && !afford && (keyBuy || (buyHover && PointerPressed()))) {
                    g_audio.Play(Sfx::Denied);
                }
                y += 82 * s;
            }
        }
        Rectangle ub{x, r.y + r.height - 74 * s, bw, 50 * s};
        if (Button(ub, undockLabel, 22 * s, true, interactive)) req.undock = true;
    }

    // F (dieselbe Taste wie zum Andocken) oder ESC verlassen die Station;
    // am Controller Y (dieselbe Taste wie zum Andocken) oder B bzw. die
    // Menü-Taste (BackPressed, wie ESC). Deshalb müssen die Aufrufer
    // interactive in den ersten Frames nach dem Andocken auf false lassen
    // (siehe Hud.hpp).
    if (interactive && (IsKeyPressed(KEY_F) || BackPressed() || PadPressed(GAMEPAD_BUTTON_RIGHT_FACE_UP))) req.undock = true;
    return req;
}

// ===========================================================================
// Endbildschirme
// ===========================================================================
// Gemeinsamer Aufbau für Niederlage und Sieg (nur Einzelspieler, siehe
// Hud.hpp): Titel, Untertitel, Statistik, Knopf (meist "Zum Hauptmenü").
// Liefert true, wenn der Spieler den Knopf gewählt hat.
static bool EndScreen(const World& w, const char* title, const char* sub, Color tc, const char* button = "Zum Hauptmenü") {
    const float s = Scale();
    const float W = static_cast<float>(GetScreenWidth()), H = static_cast<float>(GetScreenHeight());
    DrawRectangle(0, 0, static_cast<int>(W), static_cast<int>(H), Color{8, 10, 16, 160});
    Rectangle r{W * 0.5f - 340 * s, H * 0.5f - 230 * s, 680 * s, 460 * s};
    Panel(r);
    TextCentered(title, W * 0.5f, r.y + 30 * s, 50 * s, tc);
    TextCentered(sub, W * 0.5f, r.y + 96 * s, 22 * s, MUTED);
    float x = r.x + 60 * s, y = r.y + 150 * s, bw = r.width - 120 * s;
    // Hilfsfunktion für eine Statistikzeile "Bezeichnung ...... Wert"; sie
    // schiebt y (per Referenz eingefangen, [&]) jeweils eine Zeile weiter.
    auto row = [&](const char* k, const std::string& v) {
        Text(k, x, y, 24 * s, MUTED);
        TextRight(v, x + bw, y, 24 * s, TEXT);
        y += 38 * s;
    };
    row("Kontostand", Num(w.Me().balance));
    row("Insgesamt abgeliefert", Num(w.totalDelivered));
    row("Stationsstufe", TextFormat("%d / %d", w.StationStage(), cfg::STATION_STAGES - 1));
    row("Abschüsse", std::to_string(w.Me().kills));
    row("Spielzeit", Time(w.Me().playTime));
    Rectangle b{W * 0.5f - 170 * s, r.y + r.height - 76 * s, 340 * s, 52 * s};
    bool go = Button(b, button, 24 * s, true);
    // Tastatur erst nach 1 s: Wer beim Sieg/Absturz gerade Enter oder ESC
    // drückt, soll den Bildschirm nicht versehentlich sofort schließen.
    // Controller: A (der einzige Knopf hier) oder B wie ESC.
    if (w.outcomeT > 1.0f && (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER) || BackPressed() ||
                              PadPressed(GAMEPAD_BUTTON_RIGHT_FACE_DOWN)))
        go = true;
    return go;
}

bool DrawGameOver(const World& w) {
    return EndScreen(w, "SCHIFF ZERSTÖRT", "Dein Schiff wurde abgeschossen. Das Spiel ist zu Ende.", BAD);
}

// Die Zahl im Untertitel ist fest eingetragen und muss zu cfg::GOAL_POINTS passen.
bool DrawVictory(const World& w, bool toOrbit) {
    if (toOrbit && w.alien)
        return EndScreen(w, "STATION BESIEGT!", "Die Alien-Station ist zerstört! Jetzt geht es zur Schlachtkarte.", GOOD, "Weiter zur Schlachtkarte");
    if (toOrbit && w.orbit)
        return EndScreen(w, "ZIEL ERREICHT!", "100.000 Punkte im All! Jetzt geht es zur Alien-Station.", GOOD, "Weiter zur Alien-Station");
    if (toOrbit)
        return EndScreen(w, "ZIEL ERREICHT!", "100.000 Ressourcenpunkte! Jetzt geht es ins All.", GOOD, "Weiter ins All");
    return EndScreen(w, "ZIEL ERREICHT!", "Du hast 100.000 Ressourcenpunkte erwirtschaftet.", GOOD);
}
