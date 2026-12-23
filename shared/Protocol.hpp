#pragma once
// ---------------------------------------------------------------------------
// Netzwerkprotokoll zwischen Spiel (Client) und Server.
//
// Transport: ENet (UDP-basiert, https://github.com/lsalzman/enet). ENet stellt
// eine Verbindung her, erkennt Zeitüberschreitungen und bietet zwei Arten von
// Kanälen, die wir beide nutzen:
//   - CHANNEL_RELIABLE   (zuverlässig, Reihenfolge garantiert): Anmeldung,
//     Ereignisse, Spielerliste, Bestenliste, Lagerstätten, Stationsaktionen.
//   - CHANNEL_UNRELIABLE (unzuverlässig, nur neueste zählt): Eingaben des
//     Spielers und die Momentaufnahmen (Snapshots) der Welt. Geht ein Paket
//     verloren, ist das egal: das nächste kommt 1/15 Sekunde später.
//
// Jede Nachricht beginnt mit einem Byte MsgType, danach folgen die Daten in
// fester Reihenfolge. Zahlen werden "little endian" geschrieben (niedrigstes
// Byte zuerst), unabhängig vom Prozessor. Positionen und Winkel werden
// "quantisiert" (z. B. Position in Zentimetern als 16-Bit-Zahl), damit die
// Pakete klein bleiben.
//
// Sicherheit: Der Server darf keinem Paket trauen. Der Reader prüft deshalb
// bei jedem Lesen, ob noch genug Bytes da sind. Ist ein Paket zu kurz oder
// kaputt, liefert Decode false und der Server verwirft es.
//
// Ablauf einer Sitzung:
//   1. Client verbindet sich (ENet-Verbindungsdaten = PROTOCOL_VERSION).
//   2. Server schickt ServerInfo (Name, Spieler online, Einstellungen, Salz).
//      Solange der Client in der Lobby ist, alle 2 Sekunden erneut.
//   3a. Zuschauer: Client schickt Spectate -> Server antwortet Welcome.
//   3b. Spieler: Client schickt Register (neues Konto) oder LoginStart,
//       Server antwortet LoginChallenge, Client antwortet LoginProof
//       -> Server antwortet Welcome oder Error.
//   4. Im Spiel: Client schickt Input (30/s), DockAction, Chat (Nachricht),
//      ChatTyping (Chat-Eingabe offen/zu) und TeamAction (Rollenwahl,
//      SG-Teams im Command Center).
//      Server schickt Snapshot (15/s, Zuschauer 10/s), Events (bei Bedarf),
//      Deposits (wenn sich die sichtbaren Lagerstätten ändern),
//      Players (1/s), Highscores (bei Änderung), Settings (wenn der
//      Betreiber Einstellungen ohne Neuaufbau der Welt ändert, z. B. Schiffe)
//      ChatLine (Chat-Nachricht eines Spielers, an alle Spieler) und Teams
//      (SG-Teams, an Spieler in der Rolle SG-Team; vorher bei Bedarf
//      MissionMaps, die freigegebenen Einsatzkarten).
//      Nach jedem Welcome und beim Kartenwechsel: MapData (aktive Karte).
//      SG-Team auf einer Einsatzkarte: InstanceStart (eigene Welt des Teams)
//      und bei der Rückkehr InstanceEnd (wieder die Mondkarte).
//      Pilot mit 100.000 auf dem Konto: OrbitStart (Weltraumkarte der Piloten,
//      gemeinsame Welt aller, die dort sind); zurück zum Mond mit InstanceEnd.
//   Karte hochladen (Karteneditor): wie 3b LoginStart -> LoginChallenge, dann
//   MapUpload statt LoginProof -> Server antwortet MapUploadResult. Das meldet
//   nicht im Spiel an; der Client trennt danach die Verbindung.
//   Event-Editor (angemeldeter Spieler mit der Rolle Event Manager, Welcome::roles):
//   in der Rollenwahl EventOpen -> Server antwortet EventList (oder Error).
//   Danach EventEdit (Event speichern oder löschen) -> EventList mit dem Ergebnis.
// ---------------------------------------------------------------------------
#include "GameMap.hpp"
#include "GameSettings.hpp"
#include "MapEvents.hpp"
#include "SoundEvents.hpp"
#include "raylib.h"
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace net {

// ---------------------------------------------------------------------------
// Konstanten
// ---------------------------------------------------------------------------
// Version 2: Welcome enthält den Simulationsschritt (tick), siehe WelcomeMsg.
// Version 3: Schiffstypen (SnapMe::shipType/hangar, DockAction BuyShip/SwitchShip).
// Version 4: Upgrade Kanonen (5 Stufenwerte), Leben (SnapMe/PlayerEntry::lives, GameSettings::lives).
// Version 5: Mini-Missionen (SnapMe Mission/Angebote/Markierungen/Funkspruch,
//            DockAction AcceptMission, GameSettings::missions, ShipKind::Convoy).
// Version 6: Schiffstypen vom Server (GameSettings::ships, Nachricht Settings),
//            Kanonen bis 5, Modellvariante craft_racer.
// Version 7: Karten aus dem Karteneditor (MapUpload, MapUploadResult, MapData).
// Version 8: Chat (Chat, ChatTyping, ChatLine; SnapShip::chatting).
// Version 9: Sperren über die Verwaltungsseite (ErrorCode Banned, Kicked, RegistrationClosed).
// Version 10: Einsatzkarten (Karte mit Kartenart, Thema, Größe, Boden, Himmel; Höhe je Teil).
// Version 11: SG-Teams (TeamAction, Teams, Eingaben zu Fuß, SnapMe/SnapTrooper/SnapGate,
//             Bodengeschosse, gelbe Kristalle, Welcome::lastRole, Rolle in PlayerEntry).
// Version 12: Einsatzkarten im Mehrspieler (InstanceStart, InstanceEnd, MissionMaps,
//             TeamAction Target, TeamEntry::target, GameSettings::maxInstances).
// Version 13: Scoreboard aller Spieler, EventKind::TeamHome, GameSettings fpsMode,
//             yellowShare, sampleGoal, groundPirates und friendlyFire.
// Version 14: SnapTrooper::hp (HP-Balken über Gegnern), Sfx::DryFire.
// Version 15: Event-Editor im Spiel (Welcome::roles, EventOpen, EventEdit, EventList, ErrorCode NoPermission).
// Version 16: Fundstücke auf Einsatzkarten (Kartenteile marker_item_*, NetDeposit::variant ab 3).
// Version 17: Weltraumkarte (MapTheme::Space, Kartenteile für Decks, Raumstationen und
//             Trägerschiffe; SnapMeTrooper: Wellen und Zustand der Raumstation).
// Version 18: Weltraumkarte der Piloten (OrbitStart; Snapshot: Raumstation und Asteroiden;
//             DockAction SwitchMap und SnapMe::orbitGoal für den Kartenwechsel).
// Version 19: Alien-Mutterschiff (ShipKind::Boss, Modellvariante, SnapMe::bosses).
// Version 20: Alien-Station, dritte Karte der Piloten (OrbitStart::map, Snapshot::alienT,
//             SnapShip::cloak, SnapMe::alienGoal, DockAction SwitchMap mit Zielkarte).
// Version 21: Mini-Missionen auf der Weltraumkarte (MissionType 3–5, DockAction
//             AcceptMission beim Raumschiffsverkäufer im All) und eigene Funksprüche
//             dort (SnapMe::cue: neue Nummern ab cfg::CUE_NEWSTART).
// Version 22: eigener Chat im Command Center (ChatMsg/ChatLineMsg::channel).
// Version 23: Seitlich fliegen (InputRecord::strafe auch im Schiff).
// Version 24: Skilltree in der Werft (DockAction UnlockSkills/BuySkill, SnapMe::skillTree/
//             skills/comboN/comboT), Traktorstrahl (SnapWreck::y: gezogene Wracks schweben).
//             Missionsart Container (MissionType 6), daher verschieben sich die
//             allgemeinen Funksprüche (cfg::CUE_NEWSTART).
// Version 25: Schlachtkarte, vierte Karte der Piloten (OrbitStart::map 3, ShipKind
//             Ally/Freighter, Snapshot::battleDownT/capitals, SnapMe::battleGoal/
//             missionLeg, Trümmer der Schwachstellen als Modellvariante).
constexpr uint16_t PROTOCOL_VERSION = 25;
constexpr uint16_t DEFAULT_PORT = 7777;

constexpr int TICK_RATE = 30;                    // Simulationsschritte pro Sekunde (Server und Vorhersage)
constexpr float TICK_DT = 1.0f / TICK_RATE;
constexpr int SNAPSHOT_EVERY = 2;                // Spieler: jeder 2. Schritt -> 15 Snapshots/s
constexpr int SPECTATOR_SNAPSHOT_EVERY = 3;      // Zuschauer: 10 Snapshots/s
constexpr float INTERP_DELAY = 0.12f;            // Client zeigt fremde Schiffe 120 ms "in der Vergangenheit"

constexpr float AOI_SHIPS = 110.0f;
constexpr int MAX_HANGAR = 8;                    // höchstens so viele geparkte Schiffe in SnapMe (>= limits::MAX_SHIP_TYPES - 1)
constexpr int MAX_MARKERS = 16;                  // höchstens so viele Missions-Markierungen in SnapMe
constexpr float AOI_BULLETS = 75.0f;             // Sichtweite für Geschosse
constexpr float AOI_EVENTS = 120.0f;             // Hörweite/Sichtweite für Ereignisse
constexpr float AOI_TROOPERS = 110.0f;           // Sichtweite für Figuren zu Fuß (das eigene Team: immer)

constexpr int CHANNEL_RELIABLE = 0;
constexpr int CHANNEL_UNRELIABLE = 1;
constexpr int CHANNEL_COUNT = 2;

constexpr int MIN_NAME = 3;                      // Spielername: 3..16 Zeichen A-Z a-z 0-9 _ -
constexpr int MAX_NAME = 16;
constexpr int MIN_PASSWORD = 6;                  // prüft nur der Client (der Server sieht das Passwort nie)
constexpr uint32_t KDF_ITERATIONS = 20000;       // PBKDF2-Runden für den Anmeldeschlüssel
constexpr int MAX_INPUTS_PER_MSG = 4;            // Eingaben werden mehrfach geschickt (gegen Paketverlust)
constexpr int MAX_CHAT = 100;                    // Chat-Nachricht: höchstens so viele Zeichen

using Key32 = std::array<uint8_t, 32>;
using Bytes16 = std::array<uint8_t, 16>;

// ---------------------------------------------------------------------------
// Nachrichtentypen
// ---------------------------------------------------------------------------
enum class MsgType : uint8_t {
    // Client -> Server
    Spectate = 1,
    Register = 2,
    LoginStart = 3,
    LoginProof = 4,
    Input = 5,
    DockAction = 6,
    Leave = 7,
    MapUpload = 8,
    Chat = 9,
    ChatTyping = 10,
    TeamAction = 11,
    EventOpen = 12,
    EventEdit = 13,
    // Server -> Client
    ServerInfo = 100,
    Error = 101,
    LoginChallenge = 102,
    Welcome = 103,
    Snapshot = 104,
    Deposits = 105,
    Events = 106,
    Players = 107,
    Highscores = 108,
    Settings = 109,
    MapUploadResult = 110,
    MapData = 111,
    ChatLine = 112,
    Teams = 113,
    InstanceStart = 114,
    InstanceEnd = 115,
    MissionMaps = 116,
    Scoreboard = 117,
    EventList = 118,
    OrbitStart = 119,
};

enum class ErrorCode : uint8_t {
    None = 0,
    VersionMismatch = 1,
    ServerFull = 2,
    NameInvalid = 3,
    NameTaken = 4,
    WrongLogin = 5,
    AlreadyOnline = 6,
    TooManyAttempts = 7,
    SpectatorsFull = 8,
    BadRequest = 9,
    ServerShutdown = 10,
    Banned = 11,              // Konto oder Adresse gesperrt (Verwaltungsseite, Bereich "Sperren")
    Kicked = 12,              // vom Betreiber getrennt
    RegistrationClosed = 13,  // Server nimmt keine neuen Konten an (Spielparameter)
    NoPermission = 14,        // Konto fehlt die Rolle (z. B. Event Manager für den Event-Editor)
};

// Deutsche Beschreibung eines Fehlers (für die Anzeige im Spiel)
const char* ErrorText(ErrorCode c);

// Prüft einen Spielernamen (Länge und erlaubte Zeichen)
bool ValidPlayerName(const std::string& name);

// Chat: erlaubt sind die Zeichen, die die Schrift des Spiels kennt (32..126
// und 160..255, also auch ä, ö, ü, ß). ValidChatText prüft eine ganze
// Nachricht: gültiges UTF-8, nur solche Zeichen, 1..MAX_CHAT Zeichen und
// nicht nur Leerzeichen.
bool ChatChar(int codepoint);
bool ValidChatText(const std::string& text);

// Chat-Kanal: All = alle angemeldeten Spieler (Chatfenster im Flug und zu
// Fuß), Command = nur die Spieler, die gerade im Command Center sind
// (eigenes Chatfenster dort).
enum class ChatChannel : uint8_t { All = 0, Command = 1 };

// ---------------------------------------------------------------------------
// Schreiben und Lesen von Bytes
// ---------------------------------------------------------------------------
class Writer {
public:
    void U8(uint8_t v) { buf.push_back(v); }
    void I8(int8_t v) { U8(static_cast<uint8_t>(v)); }
    void U16(uint16_t v);
    void I16(int16_t v) { U16(static_cast<uint16_t>(v)); }
    void U32(uint32_t v);
    void I32(int32_t v) { U32(static_cast<uint32_t>(v)); }
    void I64(int64_t v);
    void F32(float v);
    void Str(const std::string& s);   // Länge (1 Byte, max 255) + Bytes
    void Bytes(const uint8_t* data, size_t n);

    std::vector<uint8_t> buf;
};

class Reader {
public:
    Reader(const uint8_t* data, size_t len) : data_(data), len_(len) {}
    uint8_t U8();
    int8_t I8() { return static_cast<int8_t>(U8()); }
    uint16_t U16();
    int16_t I16() { return static_cast<int16_t>(U16()); }
    uint32_t U32();
    int32_t I32() { return static_cast<int32_t>(U32()); }
    int64_t I64();
    float F32();                       // NaN/unendlich werden zu 0
    std::string Str();
    void Bytes(uint8_t* out, size_t n);

    bool ok() const { return ok_; }    // false, sobald einmal über das Ende gelesen wurde
    size_t Remaining() const { return len_ - pos_; }

private:
    bool Need(size_t n);
    const uint8_t* data_;
    size_t len_;
    size_t pos_ = 0;
    bool ok_ = true;
};

// Erstes Byte einer Nachricht (oder 0, wenn leer)
inline uint8_t PeekType(const uint8_t* data, size_t len) { return len > 0 ? data[0] : 0; }

// ---------------------------------------------------------------------------
// Quantisierung: Gleitkommazahlen <-> kleine Ganzzahlen
// ---------------------------------------------------------------------------
int16_t QPos(float v);            // Position in 2-cm-Schritten (±655 m)
float DPos(int16_t q);
int16_t QVel(float v);            // Geschwindigkeit in cm/s (±327 m/s)
float DVel(int16_t q);
uint16_t QAngle(float rad);       // Winkel 0..2π auf 0..65535
float DAngle(uint16_t q);         // Ergebnis -π..π
uint8_t QUnit(float v);           // 0..1 auf 0..255
float DUnit(uint8_t q);
uint8_t QHeight(float y);         // Höhe 0..12.75 in 5-cm-Schritten
float DHeight(uint8_t q);

// ---------------------------------------------------------------------------
// Client -> Server
// ---------------------------------------------------------------------------
struct RegisterMsg {
    std::string name;
    Key32 key{};                  // PBKDF2(Passwort, Salz); das Passwort selbst wird nie gesendet
};

struct LoginStartMsg {
    std::string name;
};

struct LoginProofMsg {
    Key32 proof{};                // HMAC(Schlüssel, Nonce + Name), siehe Crypto.hpp
};

// Eine Eingabe für einen Simulationsschritt. Tastendrücke (Scanner, Interaktion)
// werden als fortlaufende Zähler übertragen: Geht ein Paket verloren, sieht der
// Server am nächsten Zählerstand trotzdem, dass gedrückt wurde.
struct InputRecord {
    uint32_t seq = 0;             // fortlaufende Nummer
    float thrust = 0.0f;          // -1..1
    float turn = 0.0f;            // -1..1
    bool fire = false;
    uint8_t scanPresses = 0;      // Zähler (läuft bei 255 über)
    uint8_t interactPresses = 0;  // Zähler
    // Zu Fuß (Rolle SG-Team im Einsatz, foot = true): statt Schub und Drehung
    // die Eingaben der Figur (TrooperInput). Sprung und Nachladen gelten nur
    // für diesen einen Schritt; fire wie oben.
    bool foot = false;
    float forward = 0.0f, strafe = 0.0f;   // -1..1 (strafe auch im Schiff: seitlich fliegen)
    float yaw = 0.0f, pitch = 0.0f;        // Blickrichtung (Bogenmaß)
    bool jump = false, sprint = false, reload = false, sample = false;
};

// Werte auf die Stufen runden, in denen sie übertragen werden (Prozent,
// Winkelstufen). Der Client rechnet seine Vorhersage mit genau diesen Werten,
// damit Server und Client dasselbe Ergebnis bekommen.
void QuantizeInput(InputRecord& in);

struct InputMsg {
    std::vector<InputRecord> records;   // älteste zuerst, höchstens MAX_INPUTS_PER_MSG
};

// SwitchMap: Reiter "Karte", Wechsel zur Zielkarte param (0 Mond, 1 Weltraumkarte,
// 2 Alien-Station, 3 Schlachtkarte; World::CanSwitchMap). UnlockSkills: Skilltree freischalten
// (Werft), BuySkill: nächste Stufe der Fähigkeit param (cfg::Skill).
enum class DockActionType : uint8_t { Undock = 0, Repair = 1, BuyUpgrade = 2, BuyShip = 3, SwitchShip = 4, AcceptMission = 5, SwitchMap = 6,
                                      UnlockSkills = 7, BuySkill = 8 };

struct DockActionMsg {
    DockActionType action = DockActionType::Undock;
    // BuyUpgrade: Upgrade-Typ (cfg::Upgrade). BuyShip: Schiffstyp (Bit 0-6,
    // cfg::ShipTypeId), Bit 7 = altes Schiff in Zahlung geben. SwitchShip: Schiffstyp.
    // AcceptMission: Missionsart (MissionType).
    uint8_t param = 0;
};

// Karte hochladen (Karteneditor "An Server senden"). Kommt statt LoginProof
// nach LoginChallenge: Der Beweis gilt nur für dieses Hochladen, angemeldet
// wird nicht. Die Karte wird kompakt übertragen (Segment-Nummer statt
// Modellname, Position in cm), höchstens mapgrid::MAX_PIECES Teile = gut
// 54 KB, also unter der Paketgrenze des Servers (64 KB).
struct MapUploadMsg {
    Key32 proof{};                // wie LoginProofMsg::proof
    GameMap map;                  // ohne author (den setzt der Server)
};

// Event-Editor öffnen (EventOpen, ohne Inhalt, EncodeSimple): nur als
// angemeldeter Spieler, in der Rollenwahl. Hat das Konto die Rolle Event
// Manager, antwortet der Server mit EventList und nimmt ab dann EventEdit an
// (sonst Error NoPermission). Die Rollenwahl (TeamAction Role) schließt den
// Editor auf dem Server wieder.

// Event speichern oder löschen (nur bei offenem Editor, EventOpen). Der
// Server prüft alles wie beim Bereich "Events" der Verwaltungsseite und
// antwortet mit einer neuen EventList (ok/text = Ergebnis).
//   Save:   event.id 0 = neues Event, sonst wird es ersetzt; by und created
//           setzt der Server. Höchstens MAX_EVENT_MAPS Karten je Liste.
//   Delete: nur event.id zählt.
enum class EventEditType : uint8_t { Save = 0, Delete = 1 };

struct EventEditMsg {
    EventEditType action = EventEditType::Save;
    MapEvent event;
};

// Chat-Nachricht des Spielers (nur angemeldete Spieler). Der Server prüft
// den Text (ValidChatText) und schickt ihn als ChatLine an alle Spieler des
// Kanals, auch zurück an den Absender. Im Kanal Command darf nur schreiben,
// wer im Command Center ist.
struct ChatMsg {
    std::string text;             // UTF-8, ohne Spielername
    ChatChannel channel = ChatChannel::All;
};

// Chat-Eingabe geöffnet (true) oder geschlossen (false). Der Server zeigt
// das den anderen als Sprechblase am Schiff (SnapShip::chatting).
struct ChatTypingMsg {
    bool typing = false;
};

// SG-Teams (Mehrspieler): Rolle wählen und Teams im Command Center. Der
// Server prüft jede Aktion (GameServer::HandleTeamAction) und antwortet mit
// der neuen Teamliste (TeamsMsg) bzw. einer Meldung.
//   Role:   param 0 = Pilot, 1 = SG-Team. Direkt nach der Anmeldung frei,
//           danach als Pilot nur angedockt an einer Handelsstation, als
//           SG-Team nur im Command Center.
//   Create: neues Team gründen (SG-Nummer vergibt der Server).
//   Join:   param = SG-Nummer des Teams.
//   Leave:  Team verlassen.
//   Ready:  param 1 = bereit, 0 = nicht bereit.
//   Dial:   Gründer: Tor anwählen (alle anderen müssen bereit sein).
//   Abort:  laufenden Einsatz abbrechen (zurück ins Command Center).
//   Target: Gründer: Ziel wählen, param 0 = Mondkarte, k = Einsatzkarte
//           MissionMapsMsg::maps[k - 1]. Ändert es sich, ist niemand mehr bereit.
enum class TeamActionType : uint8_t { Role = 0, Create = 1, Join = 2, Leave = 3, Ready = 4, Dial = 5, Abort = 6, Target = 7 };

struct TeamActionMsg {
    TeamActionType action = TeamActionType::Role;
    uint8_t param = 0;
};

// ---------------------------------------------------------------------------
// Server -> Client
// ---------------------------------------------------------------------------
struct ServerInfoMsg {
    uint16_t version = PROTOCOL_VERSION;
    std::string serverName;
    uint8_t playersOnline = 0;
    uint8_t maxPlayers = 0;
    uint8_t spectators = 0;
    uint8_t maxSpectators = 0;
    GameSettings settings;
    Bytes16 realmSalt{};          // zufälliges Salz dieses Servers (für den Anmeldeschlüssel)
    int64_t totalDelivered = 0;
};

struct ErrorMsg {
    ErrorCode code = ErrorCode::None;
    std::string text;             // zusätzlicher Text (optional)
};

struct LoginChallengeMsg {
    Bytes16 nonce{};              // Zufallszahl, nur für diesen Anmeldeversuch gültig
};

enum class Role : uint8_t { Spectator = 1, Player = 2 };

// Antwort auf erfolgreiche Anmeldung/Zuschauen. Auch nach einem Welt-Neuaufbau
// (geänderte Einstellungen) erneut geschickt.
struct WelcomeMsg {
    Role role = Role::Spectator;
    int32_t playerId = -1;        // eigene Spieler-ID (Zuschauer: -1)
    uint32_t worldSeed = 0;       // Mondoberfläche: Client erzeugt sie mit demselben Seed
    GameSettings settings;
    int64_t totalDelivered = 0;
    float serverTime = 0.0f;
    // Simulationsschritt des Servers beim Welcome (wie SnapshotMsg::tick).
    // Der Client rechnet seine Zeitachse aus diesen ganzen Zahlen statt aus
    // serverTime: Ein float wird nach Tagen zu ungenau für die Interpolation,
    // ein Schrittzähler nie (NetClient::Impl::TickTime).
    uint32_t tick = 0;
    // Zuletzt gewählte Rolle (PlayerRole, aus dem Konto): Vorauswahl der
    // Rollenwahl nach der Anmeldung
    uint8_t lastRole = 0;
    // Kontorollen (AccountRoleBit, MapEvents.hpp): ROLE_EVENT_MANAGER zeigt
    // in der Rollenwahl den Knopf "Event einrichten"
    uint32_t roles = 0;
};

// Eigene Figur zu Fuß – genau genug für die Vorhersage (wie SnapMe beim Schiff)
struct SnapMeTrooper {
    int32_t id = -1;              // Trooper::id
    float x = 0, y = 0, z = 0;
    float vx = 0, vy = 0, vz = 0;
    float yaw = 0;                // Blickrichtung (bei der Ankunft vom Tor weg)
    bool onGround = true;
    bool down = false;
    float hp = 0, maxHp = 0;
    float hitFlash = 0;
    uint8_t mag = 0;
    uint16_t ammo = 0;
    float reloadT = 0, fireCd = 0;
    uint8_t samples = 0;          // Proben des ganzen Teams (World::TeamSamples): sie zählen für die Rückkehr
    int32_t sampleId = -1;        // Lagerstätte der laufenden Probe
    float sampleT = 0;
    float downT = 0;
    float age = 0;
    float sgTime = 0;             // Dauer des Einsatzes
    uint16_t sgPirates = 0;       // im Einsatz ausgeschaltete Bodenpiraten
    // Weltraumkarte (World::wave ...): Wellen und Zustand der Raumstation
    uint8_t wave = 0, wavesCleared = 0;
    uint16_t waveLeft = 0;
    float waveT = 0;
    float stationHp = 0;
};

// Eigener Zustand (nur für Spieler) – genau genug für die Vorhersage
struct SnapMe {
    int32_t shipId = -1;          // -1 = gerade kein Schiff (wartet auf neues)
    uint32_t ackSeq = 0;          // letzte vom Server verarbeitete Eingabe
    float x = 0, y = 0, z = 0;
    float vx = 0, vz = 0;
    float yaw = 0, bank = 0;
    float hp = 0, maxHp = 0;
    float hitFlash = 0;
    float thrustVisual = 0;
    bool crashing = false;
    int32_t cargo = 0, cargoMax = 0;
    int64_t balance = 0;
    uint8_t upgrades[cfg::UP_COUNT] = {0, 0, 0, 0, 0};
    uint8_t shipType = 0;         // Typ des geflogenen Schiffs (cfg::ShipTypeId)
    struct Parked {
        uint8_t type = 0;
        uint8_t upgrades[cfg::UP_COUNT] = {0, 0, 0, 0, 0};
    };
    std::vector<Parked> hangar;   // geparkte eigene Schiffe (Tab "Schiff"), höchstens MAX_HANGAR
    float scanEnergy = 0;
    bool scanOn = false;
    float scanPhase = 0;          // Fortschritt des aktuellen Scannerrings in Sekunden (0..PULSE_TIME)
    bool mining = false;
    bool orbitGoal = false;       // im All schon einmal 100.000: Kartenwechsel frei (PlayerState::orbitGoal)
    bool alienGoal = false;       // Alien-Station schon einmal besiegt (PlayerState::alienGoal)
    bool battleGoal = false;      // Schlacht schon einmal gewonnen (PlayerState::battleGoal)
    bool skillTree = false;       // Skilltree freigeschaltet (PlayerState::skillTree)
    uint8_t skills[cfg::SK_COUNT] = {0, 0, 0, 0, 0};   // Stufe je Fähigkeit (cfg::Skill)
    uint8_t comboN = 0;           // Combo-Kette: Abschüsse (PlayerState::comboN)
    float comboT = 0;             // ... Sekunden seit dem letzten
    uint8_t mineKind = 0;
    int32_t mineId = -1;
    float mineT = 0;
    int8_t dockedAt = -1;
    int32_t lastSale = 0;
    float shipTime = 0;           // Zeit mit diesem Schiff
    float roundTime = 0;          // Zeit in der aktuellen Zielrunde
    uint16_t round = 1;
    uint16_t kills = 0;
    float respawnT = 0;
    uint8_t lives = 0;            // verbleibende Leben
    // Mini-Missionen: eigene laufende Mission (-1 = keine) mit Fortschritt,
    // Ziel und (Konvoi) Frachtern unterwegs; Arten der offenen Angebote
    // (höchstens limits::MAX_MISSIONS); Markierungen für die Minikarte
    // (Personen, Ziele, Frachter; auch außerhalb der Sichtweite);
    // Funkspruch (PlayerState::cue, -1 = keiner) mit Restzeit.
    int8_t missionType = -1;
    uint8_t missionProgress = 0, missionGoal = 0, missionAlive = 0;
    uint8_t missionLeg = 0;       // Abschnitt (Mission::leg, Container: 0 Frachter, 1 ankoppeln, 2 schleppen)
    std::vector<uint8_t> offers;
    struct Marker {
        uint8_t kind = 0;         // MissionMarker::kind
        float x = 0, z = 0;
    };
    std::vector<Marker> markers;  // höchstens MAX_MARKERS
    // Entdeckte Alien-Mutterschiffe (PlayerState::bosses), höchstens cfg::ORBIT_BOSS_MAX
    struct Boss {
        float x = 0, z = 0;
        float hp = 0, maxHp = 0;
    };
    std::vector<Boss> bosses;
    int8_t cue = -1;
    float cueT = 0;
    // SG-Team: Rolle (PlayerRole), Team (SG-Nummer, 0 = keins) und die
    // eigene Figur, solange ein Einsatz läuft
    uint8_t role = 0;
    uint8_t sgTeam = 0;
    bool hasTrooper = false;
    SnapMeTrooper trooper;
};

struct SnapShip {
    uint32_t id = 0;
    uint8_t kind = 0;             // ShipKind
    uint8_t variant = 0;          // Modellvariante (ShipVariant)
    float x = 0, y = 0, z = 0;
    float yaw = 0, bank = 0;
    float hpFrac = 1;
    float thrustVisual = 0;
    float hitFlash = 0;
    bool crashing = false;
    bool hostile = false;         // Händler, der Spieler angreift
    bool mining = false;
    bool docked = false;
    float mineX = 0, mineZ = 0;   // Ziel des Abbaustrahls
    int16_t playerId = -1;        // >= 0: Schiff eines Spielers
    bool chatting = false;        // Spieler tippt gerade im Chat (Sprechblase)
    float cloak = 0;              // Tarnschiff der Alien-Station: 0 sichtbar .. 1 getarnt (Ship::cloak)
};

struct SnapBullet {
    float x = 0, y = 0, z = 0;
    float vx = 0, vz = 0;
    float vy = 0;                 // nur Bodengeschosse (Typ 4, 5)
    uint8_t type = 0;             // 0 Spieler, 1 Pirat, 2 Händler, 3 Geschützturm, 4 Figur SG-Team, 5 Bodenpirat
};

// Fremde Figur zu Fuß (Spieler eines SG-Teams oder Bodenpirat). Wird wie
// fremde Schiffe zeitversetzt interpoliert.
struct SnapTrooper {
    uint32_t id = 0;
    int16_t playerId = -1;        // >= 0: Figur eines Spielers
    uint8_t team = 0;             // SG-Nummer seines Teams (0 = KI oder allein)
    uint8_t skin = 0;             // Haut (Trooper::skin)
    float x = 0, y = 0, z = 0;
    float yaw = 0, pitch = 0;
    float hitFlash = 0;
    uint8_t hp = 255;             // Schild als Anteil (255 = voll), für den HP-Balken
    bool onGround = true;
    bool down = false;
    bool zombie = false;
    bool shooting = false;        // im Kampf (Animation "shoot" bzw. Schlag des Zombies)
    float downT = 0;              // nur gefallen: Sekunden seit dem Fallen
};

// Stargate, das gerade benutzt wird (ruhende werden nicht geschickt)
struct SnapGate {
    uint8_t index = 0;            // Index in World::stargates (gleiche Reihenfolge wie beim Server)
    uint8_t state = 0;            // GateState
    bool toCommand = false;
    float t = 0;                  // Sekunden im Zustand
    int16_t playerId = -1;
    uint8_t team = 0;
};

struct SnapWreck {
    uint32_t id = 0;
    float x = 0, y = 0.15f, z = 0;   // y: höher, solange ein Traktorstrahl es zieht
    float yaw = 0, tilt = 0;
    uint8_t variant = 0;
    uint16_t amount = 0, initial = 0;
    float age = 0;
};

// Asteroid auf der Weltraumkarte der Piloten (alle, es sind nur wenige)
struct SnapAsteroid {
    uint32_t id = 0;
    uint8_t variant = 0;          // 0 meteor, 1 meteor_detailed
    float x = 0, y = 0, z = 0;    // Mitte des Modells
    float vx = 0, vz = 0;
    float r = 0, scale = 1;       // Radius (Treffer, Einschlag) und Größe des Modells
    float yaw = 0, spin = 0;
    float hpFrac = 1;             // 0..1
    float hitFlash = 0;
};

// Alien-Großkampfschiff der Schlachtkarte (Capital). Lage und Schwachstellen
// legt der Client wie der Server an (World::PlaceCapitals); x sagt, welches
// der drei es ist. Zerstörte fehlen, die verbündeten werden nicht geschickt.
struct SnapCapital {
    float x = 0;
    float weakHp[cfg::BATTLE_WEAK_POINTS] = {};      // Schild der Schwachstellen 0..1
    float weakFlash[cfg::BATTLE_WEAK_POINTS] = {};   // Treffer-Aufleuchten 0..1
};

struct SnapshotMsg {
    uint32_t tick = 0;
    float serverTime = 0;
    int64_t totalDelivered = 0;
    uint8_t stationStage = 0;
    bool hasMe = false;
    SnapMe me;
    std::vector<SnapShip> ships;      // ohne das eigene Schiff
    std::vector<SnapBullet> bullets;
    std::vector<SnapWreck> wrecks;
    std::vector<SnapTrooper> troopers;  // ohne die eigene Figur
    std::vector<SnapGate> gates;
    // Weltraumkarte der Piloten (nur dort): Raumstation und Asteroiden
    bool hasOrbit = false;
    float stationHp = 0, stationMaxHp = 0;
    float stationDownT = 0;       // > 0: Station explodiert, neue in so vielen Sekunden
    uint8_t stationVariant = 0;   // 0 station-a, 1 station-b, 2 Alien-Station
    float alienT = 0;             // Alien-Station: verbleibende Zeit in Sekunden (World::alienT)
    std::vector<SnapAsteroid> asteroids;
    // Schlachtkarte: Restzeit bis zur neuen Schlacht (World::battleDownT) und
    // die Alien-Großkampfschiffe (höchstens cfg::BATTLE_CAPITALS)
    float battleDownT = 0;
    std::vector<SnapCapital> capitals;
};

struct NetDeposit {
    uint32_t id = 0;
    float x = 0, z = 0;
    float yaw = 0, scale = 1;
    uint8_t variant = 0;
    uint16_t amount = 0, initial = 0;
    uint8_t sample = 0;           // Sample: 0 grün, 1 gelb, 2 beprobt
};

// Alle Lagerstätten, die der Empfänger sehen darf (Spieler: selbst entdeckte
// und alle gelben bzw. beprobten, Zuschauer: alle). Ersetzt die vorige Liste
// vollständig.
struct DepositsMsg {
    std::vector<NetDeposit> deposits;
};

enum class EventKind : uint8_t {
    Sound = 0,        // sfx, Position, Lautstärke, Verzögerung, Quelle
    Explosion = 1,    // Position, Größe
    Sparks = 2,       // Position, Farbe, Anzahl
    Notice = 3,       // Text, Farbe (nur für den Empfänger)
    Goal = 4,         // Spieler hat das Ziel erreicht (an alle)
    StationGrow = 5,  // Handelsstationen wachsen (an alle)
    Respawned = 6,    // eigenes neues Schiff
    TeamHome = 7,     // ein SG-Team ist zurück (Teamname, Punkte; an alle)
};

struct NetEvent {
    EventKind kind = EventKind::Sound;
    Sfx sfx = Sfx::UiMove;
    float x = 0, y = 0, z = 0;
    float volume = 1, delay = 0;
    int32_t sourceShip = -1;
    float size = 1;
    Color color = WHITE;
    uint8_t count = 0;
    std::string text;             // Notice: Meldung, Goal: Spielername, TeamHome: Teamname
    int32_t playerId = -1;        // Goal
    int32_t points = 0;           // TeamHome: Punkte des Einsatzes (alle Mitglieder zusammen)
    float seconds = 0;            // Goal: gebrauchte Zeit
    uint16_t round = 1;           // Goal
    uint8_t stage = 0;            // StationGrow
};

struct EventsMsg {
    std::vector<NetEvent> events;
};

struct PlayerEntry {
    int32_t id = -1;
    std::string name;
    int32_t shipId = -1;
    int64_t balance = 0;
    uint16_t round = 1;
    float shipTime = 0;
    float roundTime = 0;
    uint8_t upgrades[cfg::UP_COUNT] = {0, 0, 0, 0, 0};
    bool alive = false;
    bool docked = false;
    uint16_t kills = 0;
    uint16_t goals = 0;
    uint8_t lives = 0;
    uint8_t role = 0;             // PlayerRole
    uint8_t team = 0;             // SG-Nummer (0 = keins)
    bool onFoot = false;          // Figur im Einsatz: steht bei x, z (Minikarte der Piloten)
    float x = 0, z = 0;
};

// Alle angemeldeten Spieler (für Namen über den Schiffen, Top 3 im HUD,
// Liste in der Zuschaueransicht)
struct PlayersMsg {
    int64_t totalDelivered = 0;
    uint8_t spectators = 0;
    uint8_t maxPlayers = 0;
    std::vector<PlayerEntry> players;
};

struct HighscoreEntry {
    std::string name;
    float seconds = 0;            // gebrauchte Zeit bis zum Ziel
    uint16_t round = 1;           // 1 = neues Schiff, >1 = mit behaltenen Aufrüstungen
    int64_t when = 0;             // Unix-Zeit
};

struct HighscoresMsg {
    std::vector<HighscoreEntry> entries;   // sortiert: kürzeste Zeit zuerst
};

// Geänderte Einstellungen ohne Neuaufbau der Welt (Schiffe, Gegnerzahl,
// Leben ...). Der Client übernimmt sie in seine Welt (World::settings).
struct SettingsMsg {
    GameSettings settings;
};

// Antwort auf MapUpload
struct MapUploadResultMsg {
    bool ok = false;
    std::string text;             // Meldung für den Spieler (Erfolg oder Grund der Ablehnung)
};

// Aktive Karte des Servers (auf der Verwaltungsseite gewählt). Nur Kulisse:
// Der Client setzt sie mit World::ApplyMap in seine Spiegelwelt.
// custom = false: Standardkarte (Zufalls-Deko aus dem Seed).
struct MapDataMsg {
    bool custom = false;
    GameMap map;                  // ohne author
};

// Eine Chat-Nachricht (Antwort auf ChatMsg, an alle angemeldeten Spieler
// bzw. im Kanal Command an alle im Command Center)
struct ChatLineMsg {
    int32_t playerId = -1;        // Absender
    std::string name;             // Spielername des Absenders
    std::string text;
    ChatChannel channel = ChatChannel::All;
};

// SG-Teams für das Command Center (an alle Spieler in der Rolle SG-Team, bei
// jeder Änderung und einmal pro Sekunde). Dazu das Ergebnis des eigenen
// letzten Einsatzes.
struct TeamMember {
    int32_t playerId = -1;
    std::string name;
    bool ready = false;
    bool out = false;             // gerade im Einsatz (Figur auf der Mondkarte)
};

struct TeamEntry {
    uint8_t number = 0;           // SG-Nummer
    uint8_t state = 0;            // 0 im Command Center, 1 Anwahl läuft, 2 im Einsatz
    uint8_t target = 0;           // Ziel: 0 = Mondkarte, k = MissionMapsMsg::maps[k - 1]
    float dialT = 0;              // Anwahl: Sekunden seit dem Start
    std::vector<TeamMember> members;   // Gründer zuerst (er wählt das Tor an), höchstens cfg::SG_TEAM_MAX
};

struct TeamsMsg {
    bool moonGate = false;        // steht auf der Mondkarte ein Stargate?
    std::vector<TeamEntry> teams;
    // Letzter eigener Einsatz (fresh = gerade beendet: das Command Center zeigt das Ergebnis)
    bool hasResult = false;
    bool fresh = false;
    bool success = false;
    uint16_t number = 0, samples = 0, pirates = 0;
    int32_t points = 0;
    float seconds = 0;
};

// Heute wählbare Einsatzkarten (freigegeben oder über ein Event, Verwaltungsseite),
// die Ziele im Command Center mit Vorschaubild. Vor dem ersten Teams und bei
// jeder Änderung; die Reihenfolge gilt für TeamAction Target und TeamEntry::target.
constexpr int MAX_MISSION_MAPS = 20;   // so viele auf einmal; der Server lässt nicht mehr dauerhaft freigeben
struct MissionMapsMsg {
    std::vector<GameMap> maps;    // ohne author
};

// Scoreboard aller Spieler des Servers (Command Center): Summe ihrer
// Einsätze, nach Punkten sortiert, die besten MAX_SCOREBOARD. An alle
// Spieler in der Rolle SG-Team, sobald sich etwas ändert.
constexpr int MAX_SCOREBOARD = 20;
struct ScoreEntry {
    int32_t playerId = -1;        // gerade angemeldet: Spieler-ID, sonst -1
    std::string name;
    int32_t points = 0;
    int32_t samples = 0;          // zurückgebrachte Proben
    int32_t pirates = 0;          // ausgeschaltete Bodenpiraten
    int32_t kills = 0;            // als Pilot abgeschossene Schiffe
    int32_t returns = 0;          // Rückkehren durch das Stargate
};
struct ScoreboardMsg {
    std::vector<ScoreEntry> entries;
};

// Event-Editor: alle Einsatzkarten des Servers und alle Events. Antwort auf
// EventOpen und auf jedes EventEdit; ändert ein anderer Event Manager oder
// die Verwaltungsseite etwas, bekommen alle offenen Editoren die neue Liste
// (dann ohne text). Passen nicht alle Events in die Nachricht (Grenze des
// Clients 1 MB), fehlen die am weitesten in der Zukunft (hidden).
struct EventMapEntry {
    std::string file;             // ServerMap::file (so stehen Karten in MapEvent::maps/locked)
    std::string name;
    std::string author;
    bool released = false;        // dauerhaft freigegeben (Verwaltungsseite)
};
struct EventListMsg {
    std::string today;            // heutiger Tag des Servers (JJJJ-MM-TT)
    std::vector<EventMapEntry> maps;   // nach Kartenname
    std::vector<MapEvent> events;      // nach Beginn sortiert
    uint16_t hidden = 0;          // so viele Events fehlen (nur auf der Verwaltungsseite zu sehen)
    int32_t savedId = 0;          // gerade gespeichertes Event (der Editor wählt es aus), 0 = keins
    bool ok = true;               // false: text ist eine Fehlermeldung
    std::string text;             // Ergebnis des letzten EventEdit ("" = keins)
};

// Das SG-Team geht auf eine Einsatzkarte: eigene Welt nur für das Team
// (World::NewInstance mit Seed und Karte). Snapshots bis einschließlich tick
// gehören noch zur Mondkarte (wie beim Welcome).
struct InstanceStartMsg {
    uint32_t tick = 0;
    uint32_t seed = 0;
    GameMap map;                  // ohne author
};

// Einsatz auf der Einsatzkarte vorbei (zurück, gescheitert oder
// abgebrochen): wieder die Mondkarte. Snapshots bis tick gehören noch zur
// Einsatzkarte.
struct InstanceEndMsg {
    uint32_t tick = 0;
};

// Ein Pilot fliegt auf der Weltraumkarte weiter (World::NewOrbit mit Seed),
// bei der Alien-Station (map 2, World::NewAlien) oder auf der Schlachtkarte
// (map 3, World::NewBattle): Snapshots bis
// einschließlich tick gehören noch zur vorigen Karte. Zurück zum Mond geht es
// mit InstanceEnd.
struct OrbitStartMsg {
    uint32_t tick = 0;
    uint32_t seed = 0;
    uint8_t map = 1;              // World::PilotMap: 1 Weltraumkarte, 2 Alien-Station, 3 Schlachtkarte
};

// ---------------------------------------------------------------------------
// Kodieren (inkl. Typ-Byte) und Dekodieren (Typ-Byte bereits gelesen)
// ---------------------------------------------------------------------------
std::vector<uint8_t> Encode(const RegisterMsg& m);
std::vector<uint8_t> Encode(const LoginStartMsg& m);
std::vector<uint8_t> Encode(const LoginProofMsg& m);
std::vector<uint8_t> Encode(const InputMsg& m);
std::vector<uint8_t> Encode(const DockActionMsg& m);
std::vector<uint8_t> Encode(const MapUploadMsg& m);
std::vector<uint8_t> Encode(const ChatMsg& m);
std::vector<uint8_t> Encode(const ChatTypingMsg& m);
std::vector<uint8_t> Encode(const TeamActionMsg& m);
std::vector<uint8_t> Encode(const EventEditMsg& m);
std::vector<uint8_t> EncodeSimple(MsgType t);   // Nachrichten ohne Inhalt (Spectate, Leave, EventOpen)
std::vector<uint8_t> Encode(const ServerInfoMsg& m);
std::vector<uint8_t> Encode(const ErrorMsg& m);
std::vector<uint8_t> Encode(const LoginChallengeMsg& m);
std::vector<uint8_t> Encode(const WelcomeMsg& m);
std::vector<uint8_t> Encode(const SnapshotMsg& m);
std::vector<uint8_t> Encode(const DepositsMsg& m);
std::vector<uint8_t> Encode(const EventsMsg& m);
std::vector<uint8_t> Encode(const PlayersMsg& m);
std::vector<uint8_t> Encode(const HighscoresMsg& m);
std::vector<uint8_t> Encode(const SettingsMsg& m);
std::vector<uint8_t> Encode(const MapUploadResultMsg& m);
std::vector<uint8_t> Encode(const MapDataMsg& m);
std::vector<uint8_t> Encode(const ChatLineMsg& m);
std::vector<uint8_t> Encode(const TeamsMsg& m);
std::vector<uint8_t> Encode(const MissionMapsMsg& m);
std::vector<uint8_t> Encode(const InstanceStartMsg& m);
std::vector<uint8_t> Encode(const InstanceEndMsg& m);
std::vector<uint8_t> Encode(const OrbitStartMsg& m);
std::vector<uint8_t> Encode(const ScoreboardMsg& m);
std::vector<uint8_t> Encode(const EventListMsg& m);

bool Decode(Reader& r, RegisterMsg& m);
bool Decode(Reader& r, LoginStartMsg& m);
bool Decode(Reader& r, LoginProofMsg& m);
bool Decode(Reader& r, InputMsg& m);
bool Decode(Reader& r, DockActionMsg& m);
bool Decode(Reader& r, MapUploadMsg& m);
bool Decode(Reader& r, ChatMsg& m);
bool Decode(Reader& r, ChatTypingMsg& m);
bool Decode(Reader& r, TeamActionMsg& m);
bool Decode(Reader& r, EventEditMsg& m);
bool Decode(Reader& r, ServerInfoMsg& m);
bool Decode(Reader& r, ErrorMsg& m);
bool Decode(Reader& r, LoginChallengeMsg& m);
bool Decode(Reader& r, WelcomeMsg& m);
bool Decode(Reader& r, SnapshotMsg& m);
bool Decode(Reader& r, DepositsMsg& m);
bool Decode(Reader& r, EventsMsg& m);
bool Decode(Reader& r, PlayersMsg& m);
bool Decode(Reader& r, HighscoresMsg& m);
bool Decode(Reader& r, SettingsMsg& m);
bool Decode(Reader& r, MapUploadResultMsg& m);
bool Decode(Reader& r, MapDataMsg& m);
bool Decode(Reader& r, ChatLineMsg& m);
bool Decode(Reader& r, TeamsMsg& m);
bool Decode(Reader& r, MissionMapsMsg& m);
bool Decode(Reader& r, InstanceStartMsg& m);
bool Decode(Reader& r, InstanceEndMsg& m);
bool Decode(Reader& r, OrbitStartMsg& m);
bool Decode(Reader& r, ScoreboardMsg& m);
bool Decode(Reader& r, EventListMsg& m);

// ---------------------------------------------------------------------------
// Modellvarianten: über das Netz werden kleine Nummern statt Modell-IDs geschickt
// ---------------------------------------------------------------------------
struct ModelIds {
    int player, pirateA, pirateB, elite, miner, cargoA, cargoB;
    int crystalSmall, crystalA, crystalB;
    // Alle Schiffsmodelle in fester Reihenfolge: die sieben oben, danach die
    // übrigen aus ShipModelNames (Spielerschiffe können jedes davon haben),
    // zuletzt die Modelle der Piraten im All (cfg::ORBIT_PIRATE_MODEL), des
    // Alien-Mutterschiffs (cfg::ORBIT_BOSS_MODEL) und der Trümmer einer
    // Schwachstelle (Schlachtkarte, nur als Wrack).
    std::vector<int> ships;
};
ModelIds DefaultModelIds();                           // dieselben Modelle wie World::ResolveModels
uint8_t ShipVariant(const ModelIds& m, int model);    // Index in m.ships
int ShipModel(const ModelIds& m, uint8_t variant);
// 0..2 Kristalle, ab 3 Fundstücke (3 + Stelle in MapItems())
uint8_t DepositVariant(const ModelIds& m, int model);
int DepositModel(const ModelIds& m, uint8_t variant);
bool DepositIsItem(uint8_t variant);

} // namespace net
