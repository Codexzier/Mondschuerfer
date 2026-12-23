// ---------------------------------------------------------------------------
// Accounts.cpp – Speichern und Laden der Serverdaten (siehe Accounts.hpp).
//
// Aufbau dieser Datei:
//   1. Hilfsfunktionen für Dateien: atomar schreiben, zeilenweise lesen.
//   2. Hilfsfunktionen für Text <-> Zahl, unabhängig von Spracheinstellungen
//      (ein deutsches System würde sonst "3,5" statt "3.5" schreiben und die
//      Datei wäre auf einem anderen System nicht mehr lesbar).
//   3. Die Klasse Accounts: Laden, Konten, Bestenliste, Serverdaten,
//      Einstellungen, Karten, Sperren.
//
// Threads: Alle öffentlichen Funktionen laufen im Spiel-Thread. Nur das
// eigentliche Schreiben der Dateien (WriteFileAtomic, inkl. fsync) erledigt
// ein eigener Schreib-Thread (WriterLoop), damit langsame Datenträger das
// Spiel nicht ausbremsen. Gespeichert wird beim Abmelden, nach Ziel/Absturz
// und alle 30 Sekunden.
// ---------------------------------------------------------------------------
#include "Accounts.hpp"
#include "Crypto.hpp"
#include "Util.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <locale>
#include <sstream>
#include <system_error>
#include <utility>

// fsync gibt es nur auf POSIX-Systemen (Linux, macOS). Unter Windows
// verzichten wir darauf; das atomare Umbenennen schützt trotzdem vor halb
// geschriebenen Dateien bei einem Absturz des Programms.
#if !defined(_WIN32)
#include <fcntl.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

constexpr const char* ACCOUNTS_FILE = "accounts.txt";
constexpr const char* HIGHSCORES_FILE = "highscores.txt";
constexpr const char* SERVER_FILE = "server.txt";
constexpr const char* SETTINGS_FILE = "settings.txt";
constexpr const char* SHIPS_FILE = "ships.txt";
constexpr const char* BANS_FILE = "bans.txt";
constexpr const char* EVENTS_FILE = "events.txt";
constexpr const char* LOGS_DIR = "logs";
constexpr const char* BALANCE_LOG_FILE = "kontostand.csv";   // in LOGS_DIR, WebServer.cpp liest sie (kBalanceLogName)
constexpr const char* MAPS_DIR = "karten";
constexpr const char* MAP_EXT = ".karte";

// Pfad als Text für Meldungen (UTF-8; in C++17 liefert u8string() einen std::string)
std::string PathText(const fs::path& p) { return p.u8string(); }

// ===========================================================================
// 1. Dateien
// ===========================================================================

#if !defined(_WIN32)
// Bittet das Betriebssystem, den Inhalt einer Datei (oder bei einem Ordner:
// den Verzeichniseintrag, also das Umbenennen) wirklich auf den Datenträger zu
// schreiben. Ohne das könnte nach einem Stromausfall trotz Umbenennen eine
// leere Datei übrig bleiben, weil der Inhalt noch im Zwischenspeicher lag.
void SyncPath(const fs::path& p) {
    const int fd = ::open(p.c_str(), O_RDONLY);
    if (fd < 0) return;
    (void)::fsync(fd);
    ::close(fd);
}
#endif

// Schreibt content "atomar" nach target:
//   1. in target.tmp schreiben (nur für den Besitzer lesbar),
//   2. auf den Datenträger zwingen (fsync),
//   3. target.tmp in target umbenennen.
// Das Umbenennen ist unter Linux ein einziger, unteilbarer Schritt: Wer die
// Datei liest, sieht entweder die alte oder die neue Fassung, nie eine halbe.
bool WriteFileAtomic(const fs::path& target, const std::string& content, std::string& error) {
    fs::path tmp = target;
    tmp += ".tmp";
    std::error_code ec;
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            error = "Datei kann nicht geschrieben werden: " + PathText(tmp);
            return false;
        }
        // Rechte sofort einschränken, BEVOR Inhalt hineinkommt (Linux: 0600).
        // Fehler sind hier nicht schlimm (z. B. Windows/FAT kennen das nicht).
        fs::permissions(tmp, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ec);
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        out.flush();
        if (!out) {
            error = "Fehler beim Schreiben (Datenträger voll?): " + PathText(tmp);
            out.close();
            fs::remove(tmp, ec);
            return false;
        }
    }
#if !defined(_WIN32)
    SyncPath(tmp);
#else
    // Unter Windows (MinGW) überschreibt rename eine vorhandene Datei nicht.
    // Deshalb vorher löschen. Geht genau dazwischen etwas schief, liegt die
    // neue Fassung noch als *.tmp vor; ReadLines() nimmt sie dann.
    fs::remove(target, ec);
    ec.clear();
#endif
    fs::rename(tmp, target, ec);
    if (ec) {
        error = "Umbenennen fehlgeschlagen (" + ec.message() + "): " + PathText(tmp);
        return false;
    }
#if !defined(_WIN32)
    SyncPath(target.parent_path());
#endif
    return true;
}

// Hängt text an eine Datei an (Lastprotokoll); eine neue oder leere Datei
// beginnt mit header. Ohne fsync und ohne Umbenennen: Geht bei einem
// Stromausfall die letzte Zeile verloren, ist das bei einem Protokoll egal.
bool AppendToFile(const fs::path& p, const std::string& header, const std::string& text, std::string& error) {
    std::error_code ec;
    const bool fresh = !fs::exists(p, ec) || fs::file_size(p, ec) == 0;
    std::ofstream out(p, std::ios::binary | std::ios::app);
    if (!out) {
        error = "Datei kann nicht geschrieben werden: " + PathText(p);
        return false;
    }
    if (fresh) out << header;
    out << text;
    out.flush();
    if (!out) {
        error = "Schreibfehler (Datenträger voll?): " + PathText(p);
        return false;
    }
    return true;
}

// Löscht in dir alle Dateien last-JJJJ-MM-TT.csv mit einem Tag vor "before"
// (JJJJ-MM-TT: Texte in dieser Form lassen sich einfach vergleichen).
void PruneLoadLogs(const fs::path& dir, const std::string& before) {
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        const std::string name = entry.path().filename().u8string();
        if (name.size() != 19 || name.rfind("last-", 0) != 0 || name.substr(15) != ".csv") continue;
        if (name.substr(5, 10) < before) fs::remove(entry.path(), ec);
    }
}

enum class ReadResult { Ok, Missing, Error };

// Liest eine Textdatei zeilenweise (ohne Zeilenende, auch Windows-"\r\n").
// Fehlt die Datei, aber es gibt noch eine *.tmp (Abbruch beim Speichern unter
// Windows, siehe oben), wird diese gelesen.
ReadResult ReadLines(const fs::path& p, std::vector<std::string>& lines, std::string& error) {
    lines.clear();
    std::error_code ec;
    fs::path source = p;
    if (!fs::exists(source, ec)) {
        fs::path tmp = p;
        tmp += ".tmp";
        if (!fs::exists(tmp, ec)) return ReadResult::Missing;
        std::cerr << "Hinweis: " << PathText(p) << " fehlt, verwende " << PathText(tmp) << "\n";
        source = tmp;
    }
    std::ifstream in(source, std::ios::binary);
    if (!in) {
        error = "Datei kann nicht gelesen werden (Zugriffsrechte?): " + PathText(source);
        return ReadResult::Error;
    }
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
    }
    if (in.bad()) {
        error = "Lesefehler: " + PathText(source);
        return ReadResult::Error;
    }
    return ReadResult::Ok;
}

// Wurden beim Lesen kaputte Zeilen übersprungen, wären sie nach dem nächsten
// Speichern endgültig weg. Deshalb vorher eine Kopie der Originaldatei
// anlegen (z. B. "accounts.txt.defekt-1760000000"), damit man von Hand
// retten kann, was zu retten ist.
void BackupDamagedFile(const fs::path& p) {
    std::error_code ec;
    fs::path backup = p;
    backup += ".defekt-" + std::to_string(static_cast<long long>(std::time(nullptr)));
    fs::copy_file(p, backup, fs::copy_options::overwrite_existing, ec);
    if (!ec) {
        fs::permissions(backup, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ec);
        std::cerr << "         Kopie der Originaldatei: " << PathText(backup) << "\n";
    }
}

// Leere Zeilen und Kommentare ('#') werden überall übersprungen
bool IsCommentOrEmpty(const std::string& line) {
    for (char c : line) {
        if (c == ' ' || c == '\t') continue;
        return c == '#';
    }
    return true;
}

// ===========================================================================
// 2. Text <-> Zahl
// ===========================================================================

// Zerlegt "a=1 b=2 c=x" in Paare. Werte dürfen keine Leerzeichen enthalten
// (Spielernamen und Hex-Schlüssel enthalten nie welche).
std::vector<std::pair<std::string, std::string>> SplitFields(const std::string& line) {
    std::vector<std::pair<std::string, std::string>> out;
    std::istringstream is(line);
    std::string token;
    while (is >> token) {
        const size_t eq = token.find('=');
        if (eq == std::string::npos || eq == 0) continue;
        out.emplace_back(token.substr(0, eq), token.substr(eq + 1));
    }
    return out;
}

// Ganzzahl mit std::from_chars: unabhängig von der Spracheinstellung, ohne
// Ausnahmen, und der GANZE Text muss eine Zahl sein ("12abc" -> Fehler).
bool ParseI64(const std::string& s, long long& out) {
    if (s.empty()) return false;
    long long v = 0;
    const char* first = s.data();
    const char* last = s.data() + s.size();
    auto res = std::from_chars(first, last, v);
    if (res.ec != std::errc() || res.ptr != last) return false;
    out = v;
    return true;
}

bool ParseInt(const std::string& s, int& out, int lo, int hi) {
    long long v = 0;
    if (!ParseI64(s, v)) return false;
    out = static_cast<int>(std::clamp<long long>(v, lo, hi));
    return true;
}

// Kommazahl: über einen Stream mit der "klassischen" C-Spracheinstellung, damit
// immer der Punkt als Dezimaltrenner gilt. NaN/unendlich werden abgelehnt.
bool ParseDouble(const std::string& s, double& out) {
    if (s.empty()) return false;
    std::istringstream is(s);
    is.imbue(std::locale::classic());
    double v = 0.0;
    is >> v;
    // fail(): keine Zahl. !eof(): hinter der Zahl steht noch etwas ("1.5abc").
    if (is.fail() || !is.eof() || !std::isfinite(v)) return false;
    out = v;
    return true;
}

std::string NumText(double v) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::fixed << std::setprecision(3) << (std::isfinite(v) ? v : 0.0);
    return os.str();
}

// Zeitangaben aus Dateien begrenzen (kaputte Werte wie 1e300 abfangen):
// höchstens 100 Jahre in Sekunden.
double ClampSeconds(double v) { return std::clamp(v, 0.0, 100.0 * 365.0 * 24.0 * 3600.0); }

// Sortierung der Bestenliste: kürzeste Zeit zuerst, bei Gleichstand der ältere Eintrag
bool HighscoreLess(const HighscoreRecord& a, const HighscoreRecord& b) {
    if (a.seconds != b.seconds) return a.seconds < b.seconds;
    return a.when < b.when;
}

// Eine Zeile aus bans.txt, Aufbau siehe SaveBans. false = beschädigt.
bool ParseBanLine(const std::string& line, Ban& b) {
    if (line.rfind("ban=", 0) != 0) return false;
    std::string part[5];
    size_t start = 4;
    int n = 0;
    while (n < 4) {
        const size_t bar = line.find('|', start);
        if (bar == std::string::npos) return false;
        part[n++] = line.substr(start, bar - start);
        start = bar + 1;
    }
    part[4] = line.substr(start);   // Grund am Ende: darf selbst "|" enthalten
    long long until = 0, created = 0;
    if (!ParseI64(part[1], until) || until < 0 || !ParseI64(part[2], created) || created < 0) return false;
    b.until = until;
    b.created = created;
    if (part[0] == "ip") {
        b.isIp = true;
        if (!ParseIpRange(part[3], b.net, b.prefix) || IpRangeProtected(b.net, b.prefix)) return false;
        b.target = IpRangeText(b.net, b.prefix);
    } else if (part[0] == "konto") {
        if (!net::ValidPlayerName(part[3])) return false;
        b.target = part[3];
    } else {
        return false;
    }
    // Der Grund wird im Spiel angezeigt: nur Zeichen, die die Schrift kennt
    b.reason = part[4].empty() || net::ValidChatText(part[4]) ? part[4] : std::string();
    return true;
}

// "a,b,c" -> {"a", "b", "c"} (leere Teile fallen weg)
std::vector<std::string> SplitList(const std::string& value) {
    std::vector<std::string> out;
    for (size_t a = 0; a <= value.size();) {
        const size_t b = std::min(value.find(',', a), value.size());
        if (b > a) out.push_back(value.substr(a, b - a));
        a = b + 1;
    }
    return out;
}

std::string JoinList(const std::vector<std::string>& list) {
    std::string out;
    for (const std::string& v : list) out += (out.empty() ? "" : ",") + v;
    return out;
}

// Name eines Events: wird im Spiel angezeigt, also nur Zeichen der Schrift
// (net::ValidChatText), höchstens MAX_EVENT_NAME Zeichen.
bool ValidEventName(const std::string& name) {
    size_t chars = 0;
    for (unsigned char c : name)
        if ((c & 0xC0) != 0x80) ++chars;   // Folgebytes von UTF-8 nicht mitzählen
    return chars <= static_cast<size_t>(MAX_EVENT_NAME) && net::ValidChatText(name);
}

// Eine Zeile aus events.txt, Aufbau siehe SaveEvents. false = beschädigt.
// Ob die Karten noch da sind, prüft Load danach.
bool ParseEventLine(const std::string& line, MapEvent& e) {
    if (line.rfind("event=", 0) != 0) return false;
    std::string part[8];
    size_t start = 6;
    int n = 0;
    while (n < 7) {
        const size_t bar = line.find('|', start);
        if (bar == std::string::npos) return false;
        part[n++] = line.substr(start, bar - start);
        start = bar + 1;
    }
    part[7] = line.substr(start);   // Name am Ende: darf selbst "|" enthalten
    long long id = 0, created = 0;
    if (!ParseI64(part[0], id) || id <= 0 || id > 1000000000LL || !ParseI64(part[6], created) || created < 0) return false;
    if (!ValidEventDay(part[1]) || !ValidEventDay(part[2]) || part[2] < part[1] || !ValidEventName(part[7])) return false;
    e.id = static_cast<int>(id);
    e.from = part[1];
    e.to = part[2];
    e.maps = SplitList(part[3]);
    e.locked = SplitList(part[4]);
    e.by = part[5];
    e.created = created;
    e.name = part[7];
    return true;
}

bool EventLess(const MapEvent& a, const MapEvent& b) {
    if (a.from != b.from) return a.from < b.from;
    return a.id < b.id;
}

} // namespace

// ===========================================================================
// 3. Accounts
// ===========================================================================
Accounts::Accounts(std::string dataDir) : dir_(std::move(dataDir)) {
    // Auch ohne Datenordner (Benchmark) braucht der Server ein Salz
    crypto::RandomBytes(realmSalt_.data(), realmSalt_.size());
}

Accounts::~Accounts() {
    // Schreib-Thread bitten aufzuhören. Er erledigt vorher noch alle
    // ausstehenden Aufträge (siehe WriterLoop), es geht also nichts verloren.
    {
        std::lock_guard<std::mutex> lock(writeMutex_);
        stopWriter_ = true;
    }
    writeCv_.notify_all();
    if (writer_.joinable()) writer_.join();
}

// ---------------------------------------------------------------------------
// Schreib-Thread
// ---------------------------------------------------------------------------
void Accounts::QueueWrite(const std::string& path, std::string content, bool remove, const char* what) {
    std::lock_guard<std::mutex> lock(writeMutex_);
    // Pro Datei nur der neueste Auftrag: ein älterer, noch nicht geschriebener
    // Stand wird einfach ersetzt (er wäre sowieso sofort überschrieben worden).
    WriteJob& job = pendingWrites_[path];
    job = WriteJob{};
    job.content = std::move(content);
    job.remove = remove;
    job.what = what;
    if (!writer_.joinable()) writer_ = std::thread(&Accounts::WriterLoop, this);
    writeCv_.notify_one();
}

// Läuft im Schreib-Thread. Die Sperre (writeMutex_) wird nur zum Abholen
// eines Auftrags gehalten, nicht während des Schreibens: so muss der
// Spiel-Thread beim nächsten QueueWrite nie auf die Festplatte warten.
void Accounts::WriterLoop() {
    std::unique_lock<std::mutex> lock(writeMutex_);
    while (true) {
        writeCv_.wait(lock, [&] { return stopWriter_ || !pendingWrites_.empty(); });
        if (pendingWrites_.empty()) {
            if (stopWriter_) break;
            continue;
        }
        auto it = pendingWrites_.begin();
        const std::string path = it->first;
        WriteJob job = std::move(it->second);
        pendingWrites_.erase(it);
        writerBusy_ = true;
        lock.unlock();

        bool ok = true;
        std::string error;
        if (job.remove) {
            std::error_code ec;
            fs::remove(path, ec);
            fs::path tmp = path;
            tmp += ".tmp";
            fs::remove(tmp, ec);
        } else if (job.pruneLogs) {
            PruneLoadLogs(path, job.content);
        } else if (job.append) {
            ok = AppendToFile(path, job.header, job.content, error);
            if (!ok) std::cerr << "FEHLER beim Speichern (" << job.what << "): " << error << std::endl;
        } else {
            ok = WriteFileAtomic(path, job.content, error);
            if (!ok) std::cerr << "FEHLER beim Speichern (" << job.what << "): " << error << std::endl;
        }

        lock.lock();
        writerBusy_ = false;
        if (!ok) ++writeErrors_;
        if (pendingWrites_.empty()) idleCv_.notify_all();
    }
}

bool Accounts::Flush() {
    std::unique_lock<std::mutex> lock(writeMutex_);
    idleCv_.wait(lock, [&] { return pendingWrites_.empty() && !writerBusy_; });
    const bool ok = writeErrors_ == 0;
    writeErrors_ = 0;
    return ok;
}

std::string Accounts::PathOf(const char* file) const { return (fs::path(dir_) / file).string(); }

std::string Accounts::MapPath(const std::string& file) const { return (fs::path(dir_) / MAPS_DIR / (file + MAP_EXT)).string(); }

bool Accounts::Load(std::string& error) {
    if (dir_.empty()) return true;   // nur im Arbeitsspeicher

    // --- Ordner anlegen ------------------------------------------------------
    std::error_code ec;
    const fs::path dir(dir_);
    const bool existed = fs::exists(dir, ec);
    if (!existed) {
        fs::create_directories(dir, ec);
        if (ec) {
            error = "Datenordner kann nicht angelegt werden (" + ec.message() + "): " + PathText(dir);
            return false;
        }
        // Neu angelegter Ordner: nur der Besitzer darf hinein (Linux: 0700).
        // Einen vorhandenen Ordner (z. B. Docker-Volume) lassen wir, wie er ist.
        fs::permissions(dir, fs::perms::owner_all, fs::perm_options::replace, ec);
    } else if (!fs::is_directory(dir, ec)) {
        error = "Datenordner ist kein Verzeichnis: " + PathText(dir);
        return false;
    }

    std::vector<std::string> lines;

    // --- server.txt: Salz, Seed, abgelieferte Ressourcen ----------------------
    bool haveSalt = false;
    std::vector<std::string> released;   // freigegebene Einsatzkarten (unten gegen die vorhandenen Karten geprüft)
    ReadResult rr = ReadLines(PathOf(SERVER_FILE), lines, error);
    if (rr == ReadResult::Error) return false;
    for (const auto& line : lines) {
        if (IsCommentOrEmpty(line)) continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq), value = line.substr(eq + 1);
        long long v = 0;
        if (key == "realmSalt") {
            haveSalt = crypto::FromHex(value, realmSalt_.data(), realmSalt_.size());
        } else if (key == "worldSeed" && ParseI64(value, v) && v >= 0 && v <= 0xFFFFFFFFLL) {
            SetWorldSeed(static_cast<uint32_t>(v));
        } else if (key == "totalDelivered" && ParseI64(value, v)) {
            SetTotalDelivered(v);
        } else if (key == "activeMap") {
            activeMap_ = value;   // wird unten gegen die vorhandenen Karten geprüft
        } else if (key == "releasedMaps") {
            for (size_t a = 0; a <= value.size();) {
                const size_t b = std::min(value.find(',', a), value.size());
                if (b > a) released.push_back(value.substr(a, b - a));
                a = b + 1;
            }
        }
    }
    if (!haveSalt) crypto::RandomBytes(realmSalt_.data(), realmSalt_.size());

    // --- accounts.txt -----------------------------------------------------------
    rr = ReadLines(PathOf(ACCOUNTS_FILE), lines, error);
    if (rr == ReadResult::Error) return false;
    int skipped = 0;
    for (const auto& line : lines) {
        if (IsCommentOrEmpty(line)) continue;
        Account a;
        bool hasName = false, hasKey = false;
        for (const auto& [k, v] : SplitFields(line)) {
            long long i = 0;
            double d = 0.0;
            PlayerProgress& p = a.progress;
            if (k == "name") { a.name = v; hasName = net::ValidPlayerName(v); }
            else if (k == "key") hasKey = crypto::FromHex(v, a.key.data(), a.key.size());
            else if (k == "created" && ParseI64(v, i)) a.created = i;
            else if (k == "lastLogin" && ParseI64(v, i)) a.lastLogin = i;
            else if (k == "totalLogin" && ParseDouble(v, d)) a.totalLoginSeconds = ClampSeconds(d);
            else if (k == "maps") a.mapUpload = v == "1";
            else if (k == "roles") {
                for (const std::string& key : SplitList(v))   // unbekannte Rollen (neuere Version) fallen weg
                    if (const AccountRoleInfo* r = FindAccountRole(key)) a.roles |= r->bit;
            }
            else if (k == "balance" && ParseI64(v, i)) p.balance = std::max(0LL, i);
            else if (k == "delivered" && ParseI64(v, i)) p.delivered = std::max(0LL, i);
            else if (k == "cargo") ParseInt(v, p.cargo, 0, 1000000);
            else if (k == "hp" && ParseDouble(v, d)) p.hp = static_cast<float>(std::clamp(d, -1.0, 100000.0));
            else if (k == "shipTime" && ParseDouble(v, d)) p.shipTime = ClampSeconds(d);
            else if (k == "roundTime" && ParseDouble(v, d)) p.roundTime = ClampSeconds(d);
            else if (k == "round") ParseInt(v, p.round, 1, 1000000);
            else if (k == "kills") ParseInt(v, p.kills, 0, 1000000000);
            else if (k == "deaths") ParseInt(v, p.deaths, 0, 1000000000);
            else if (k == "goals") ParseInt(v, p.goals, 0, 1000000000);
            else if (k == "role") ParseInt(v, p.role, 0, 1);
            else if (k == "sgPoints") ParseInt(v, p.sgPoints, 0, 1000000000);
            else if (k == "sgSamples") ParseInt(v, p.sgSamples, 0, 1000000000);
            else if (k == "sgPirates") ParseInt(v, p.sgPirates, 0, 1000000000);
            else if (k == "sgReturns") ParseInt(v, p.sgReturns, 0, 1000000000);
            else if (k == "sgDowns") ParseInt(v, p.sgDowns, 0, 1000000000);
            else if (k == "lives") ParseInt(v, p.lives, 1, limits::MAX_LIVES);
            else if (k == "orbit") p.orbit = v == "3" ? 3 : v == "2" ? 2 : v == "1" ? 1 : 0;
            else if (k == "orbitGoal") p.orbitGoal = v == "1";
            else if (k == "alienGoal") p.alienGoal = v == "1";
            else if (k == "battleGoal") p.battleGoal = v == "1";
            else if (k == "skillTree") p.skillTree = v == "1";
            else if (k == "skills") {
                // "3,1,0,0,2" -> Stufe je Fähigkeit (cfg::Skill), auf 0..SKILL_MAX begrenzt
                std::istringstream is(v);
                std::string part;
                for (int sk = 0; sk < cfg::SK_COUNT && std::getline(is, part, ','); ++sk)
                    ParseInt(part, p.skills[sk], 0, cfg::SKILL_MAX[sk]);
            }
            else if (k == "upgrades") {
                // "1,2,0,3" -> vier Stufen, jeweils auf 0..UPGRADE_LEVELS begrenzt
                std::istringstream is(v);
                std::string part;
                for (int u = 0; u < cfg::UP_COUNT && std::getline(is, part, ','); ++u)
                    ParseInt(part, p.upgrades[u], 0, cfg::UPGRADE_MAX[u]);
            }
            else if (k == "ship") ParseInt(v, p.shipType, 0, limits::MAX_SHIP_TYPES - 1);
            else if (k == "hangar") {
                // "Typ:u,u,u,u:Schild;Typ:..." -> geparkte Schiffe
                std::istringstream is(v);
                std::string entry;
                while (std::getline(is, entry, ';') && p.hangar.size() < static_cast<size_t>(limits::MAX_SHIP_TYPES)) {
                    std::istringstream es(entry);
                    std::string part[3];
                    int n = 0;
                    while (n < 3 && std::getline(es, part[n], ':')) ++n;
                    PlayerProgress::Parked h;
                    if (n != 3 || !ParseInt(part[0], h.type, 0, limits::MAX_SHIP_TYPES - 1)) continue;
                    std::istringstream us(part[1]);
                    std::string u;
                    for (int i = 0; i < cfg::UP_COUNT && std::getline(us, u, ','); ++i) ParseInt(u, h.upgrades[i], 0, cfg::UPGRADE_MAX[i]);
                    if (ParseDouble(part[2], d)) h.hp = static_cast<float>(std::clamp(d, -1.0, 100000.0));
                    p.hangar.push_back(h);
                }
            }
            else if (k == "pos") {
                // "x,z,yaw,seed". Nur übernehmen, wenn alle vier Teile gültig
                // sind; ob der Ort in der Karte liegt, prüft RestoreProgress.
                std::istringstream is(v);
                std::string part[4];
                double x = 0, z = 0, yaw = 0;
                long long seed = 0;
                int n = 0;
                while (n < 4 && std::getline(is, part[n], ',')) ++n;
                if (n == 4 && ParseDouble(part[0], x) && ParseDouble(part[1], z) && ParseDouble(part[2], yaw) &&
                    ParseI64(part[3], seed) && seed >= 0 && seed <= 0xFFFFFFFFLL) {
                    p.hasPos = true;
                    p.posX = static_cast<float>(x);
                    p.posZ = static_cast<float>(z);
                    p.yaw = static_cast<float>(yaw);
                    p.posSeed = static_cast<uint32_t>(seed);
                }
            }
            // unbekannte Felder (z. B. aus einer neueren Version) werden ignoriert
        }
        // Ohne gültigen Namen und Schlüssel ist das Konto unbrauchbar: überspringen
        if (!hasName || !hasKey) { ++skipped; continue; }
        const std::string lower = ToLowerAscii(a.name);
        if (accounts_.count(lower)) { ++skipped; continue; }   // doppelter Name: erster gewinnt
        accounts_.emplace(lower, std::move(a));
    }
    if (skipped > 0) {
        std::cerr << "Warnung: " << skipped << " beschädigte oder doppelte Zeile(n) in " << ACCOUNTS_FILE << " übersprungen\n";
        BackupDamagedFile(PathOf(ACCOUNTS_FILE));
    }
    if (!haveSalt && !accounts_.empty()) {
        // Ohne das alte Salz passen die gespeicherten Schlüssel nicht mehr:
        // die Spieler können sich nicht mehr anmelden. Laut melden!
        std::cerr << "WARNUNG: " << SERVER_FILE << " fehlt oder ist beschädigt, es gibt aber " << accounts_.size()
                  << " Konten. Es wurde ein NEUES Server-Salz erzeugt – bestehende Spieler können sich\n"
                     "         erst wieder anmelden, wenn die alte server.txt (Sicherung) zurückgespielt wird.\n";
    }

    // --- highscores.txt -----------------------------------------------------------
    rr = ReadLines(PathOf(HIGHSCORES_FILE), lines, error);
    if (rr == ReadResult::Error) return false;
    skipped = 0;
    for (const auto& line : lines) {
        if (IsCommentOrEmpty(line)) continue;
        HighscoreRecord h;
        bool okName = false, okSeconds = false;
        for (const auto& [k, v] : SplitFields(line)) {
            long long i = 0;
            double d = 0.0;
            if (k == "name") { h.name = v; okName = net::ValidPlayerName(v); }
            else if (k == "seconds" && ParseDouble(v, d) && d >= 0.0) { h.seconds = ClampSeconds(d); okSeconds = true; }
            else if (k == "round") ParseInt(v, h.round, 1, 65535);
            else if (k == "when" && ParseI64(v, i)) h.when = i;
        }
        if (!okName || !okSeconds) { ++skipped; continue; }
        highscores_.push_back(std::move(h));
    }
    if (skipped > 0) {
        std::cerr << "Warnung: " << skipped << " beschädigte Zeile(n) in " << HIGHSCORES_FILE << " übersprungen\n";
        BackupDamagedFile(PathOf(HIGHSCORES_FILE));
    }
    std::stable_sort(highscores_.begin(), highscores_.end(), HighscoreLess);
    if (highscores_.size() > MAX_HIGHSCORES_STORED) highscores_.resize(MAX_HIGHSCORES_STORED);

    // --- karten/: hochgeladene Karten ------------------------------------------------
    const fs::path mapDir = dir / MAPS_DIR;
    fs::create_directories(mapDir, ec);
    if (ec) {
        error = "Kartenordner kann nicht angelegt werden (" + ec.message() + "): " + PathText(mapDir);
        return false;
    }
    for (const auto& entry : fs::directory_iterator(mapDir, ec)) {
        if (!entry.is_regular_file(ec) || entry.path().extension() != MAP_EXT) continue;
        std::ifstream in(entry.path(), std::ios::binary);
        std::ostringstream text;
        text << in.rdbuf();
        ServerMap sm;
        sm.file = entry.path().stem().u8string();
        if (!in || !MapFromText(text.str(), sm.map) || sm.map.author.empty()) {
            std::cerr << "Warnung: Karte " << PathText(entry.path()) << " ist beschädigt und wird übersprungen\n";
            continue;
        }
        sm.loops = static_cast<int>(FindMonorailLoops(sm.map.pieces).size());
        maps_.push_back(std::move(sm));
    }
    std::sort(maps_.begin(), maps_.end(), [](const ServerMap& a, const ServerMap& b) { return a.map.name < b.map.name; });
    if (!activeMap_.empty() && !FindMap(activeMap_)) {
        std::cerr << "Warnung: aktive Karte \"" << activeMap_ << "\" fehlt, verwende die Standardkarte\n";
        activeMap_.clear();
    } else if (const ServerMap* sm = activeMap_.empty() ? nullptr : FindMap(activeMap_); sm && sm->map.kind == MapKind::Mission) {
        std::cerr << "Warnung: aktive Karte \"" << activeMap_ << "\" ist eine Einsatzkarte, verwende die Standardkarte\n";
        activeMap_.clear();
    }
    for (const std::string& f : released) SetMapReleased(f, true);   // fehlende Karten: einfach weglassen

    // --- events.txt: Einsatzkarten für einzelne Tage -------------------------------------
    rr = ReadLines(PathOf(EVENTS_FILE), lines, error);
    if (rr == ReadResult::Error) return false;
    skipped = 0;
    for (const auto& line : lines) {
        if (IsCommentOrEmpty(line)) continue;
        MapEvent e;
        if (!ParseEventLine(line, e) || events_.size() >= MAX_EVENTS || FindEvent(e.id)) { ++skipped; continue; }
        // Nur Einsatzkarten, die es noch gibt (gelöschte fallen einfach weg)
        for (std::vector<std::string>* list : {&e.maps, &e.locked}) {
            list->erase(std::remove_if(list->begin(), list->end(), [&](const std::string& f) {
                            const ServerMap* sm = FindMap(f);
                            return !sm || sm->map.kind != MapKind::Mission;
                        }), list->end());
            if (list->size() > static_cast<size_t>(MAX_EVENT_MAPS)) list->resize(MAX_EVENT_MAPS);
        }
        nextEventId_ = std::max(nextEventId_, e.id + 1);
        events_.push_back(std::move(e));
    }
    if (skipped > 0) {
        std::cerr << "Warnung: " << skipped << " beschädigte Zeile(n) in " << EVENTS_FILE << " übersprungen\n";
        BackupDamagedFile(PathOf(EVENTS_FILE));
    }
    std::sort(events_.begin(), events_.end(), EventLess);

    // --- logs/: Lastprotokoll --------------------------------------------------------------
    fs::create_directories(dir / LOGS_DIR, ec);
    if (ec) {
        error = "Ordner für das Lastprotokoll kann nicht angelegt werden (" + ec.message() + "): " + PathText(dir / LOGS_DIR);
        return false;
    }

    // --- bans.txt: Sperren ------------------------------------------------------------
    rr = ReadLines(PathOf(BANS_FILE), lines, error);
    if (rr == ReadResult::Error) return false;
    skipped = 0;
    for (const auto& line : lines) {
        if (IsCommentOrEmpty(line)) continue;
        Ban b;
        if (!ParseBanLine(line, b) || bans_.size() >= MAX_BANS) { ++skipped; continue; }
        bans_.push_back(std::move(b));
    }
    if (skipped > 0) {
        std::cerr << "Warnung: " << skipped << " beschädigte Zeile(n) in " << BANS_FILE << " übersprungen\n";
        BackupDamagedFile(PathOf(BANS_FILE));
    }

    // server.txt immer einmal schreiben: legt beim ersten Start das Salz ab und
    // prüft gleich, ob der Ordner beschreibbar ist (sonst lieber gar nicht starten,
    // als stundenlang zu spielen und dann nichts speichern zu können).
    SaveServerData();
    if (!Flush()) {
        error = "Datenordner ist nicht beschreibbar: " + PathText(dir);
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Konten
// ---------------------------------------------------------------------------
Account* Accounts::Find(const std::string& name) {
    auto it = accounts_.find(ToLowerAscii(name));
    return it == accounts_.end() ? nullptr : &it->second;
}

const Account* Accounts::Find(const std::string& name) const {
    auto it = accounts_.find(ToLowerAscii(name));
    return it == accounts_.end() ? nullptr : &it->second;
}

Account* Accounts::Create(const std::string& name, const net::Key32& key, int64_t now) {
    const std::string lower = ToLowerAscii(name);
    if (accounts_.count(lower) || Count() >= MAX_ACCOUNTS) return nullptr;
    Account a;
    a.name = name;
    a.key = key;
    a.created = now;
    a.lastLogin = now;
    // std::map: Zeiger auf Elemente bleiben gültig, auch wenn später weitere
    // Konten eingefügt werden. GameServer darf sich den Zeiger also merken.
    return &accounts_.emplace(lower, std::move(a)).first->second;
}

void Accounts::SaveAccounts() {
    if (dir_.empty()) return;
    std::string out;
    out.reserve(accounts_.size() * 260 + 512);
    out += "# Mondschürfer – Spielerkonten. Bitte nur bei gestopptem Server bearbeiten!\n";
    out += "# Eine Zeile pro Konto. key = Anmeldeschlüssel (aus Passwort + Server-Salz abgeleitet, hex).\n";
    out += "# Das Passwort selbst kennt der Server nicht. Wer diese Datei hat, kann sich aber als\n";
    out += "# jeder Spieler anmelden: Datei geheim halten.\n";
    for (const auto& entry : accounts_) {
        const Account& a = entry.second;
        const PlayerProgress& p = a.progress;
        out += "name=" + a.name;
        out += " key=" + crypto::ToHex(a.key.data(), a.key.size());
        out += " created=" + std::to_string(a.created);
        out += " lastLogin=" + std::to_string(a.lastLogin);
        out += " totalLogin=" + NumText(a.totalLoginSeconds);
        if (a.mapUpload) out += " maps=1";
        if (a.roles != 0) {
            std::vector<std::string> keys;
            for (const AccountRoleInfo& r : ACCOUNT_ROLES)
                if (a.roles & r.bit) keys.push_back(r.key);
            out += " roles=" + JoinList(keys);
        }
        out += " balance=" + std::to_string(p.balance);
        out += " delivered=" + std::to_string(p.delivered);
        out += " upgrades=";
        for (int u = 0; u < cfg::UP_COUNT; ++u) out += (u ? "," : "") + std::to_string(p.upgrades[u]);
        out += " ship=" + std::to_string(p.shipType);
        if (!p.hangar.empty()) {
            out += " hangar=";
            for (size_t i = 0; i < p.hangar.size(); ++i) {
                const auto& h = p.hangar[i];
                out += (i ? ";" : "") + std::to_string(h.type) + ":";
                for (int u = 0; u < cfg::UP_COUNT; ++u) out += (u ? "," : "") + std::to_string(h.upgrades[u]);
                out += ":" + NumText(h.hp);
            }
        }
        out += " lives=" + std::to_string(p.lives);
        out += " cargo=" + std::to_string(p.cargo);
        out += " hp=" + NumText(p.hp);
        out += " shipTime=" + NumText(p.shipTime);
        out += " roundTime=" + NumText(p.roundTime);
        out += " round=" + std::to_string(p.round);
        out += " kills=" + std::to_string(p.kills);
        out += " deaths=" + std::to_string(p.deaths);
        out += " goals=" + std::to_string(p.goals);
        out += " role=" + std::to_string(p.role);
        out += " sgPoints=" + std::to_string(p.sgPoints) + " sgSamples=" + std::to_string(p.sgSamples) +
               " sgPirates=" + std::to_string(p.sgPirates) + " sgReturns=" + std::to_string(p.sgReturns) +
               " sgDowns=" + std::to_string(p.sgDowns);
        if (p.hasPos)
            out += " pos=" + NumText(p.posX) + "," + NumText(p.posZ) + "," + NumText(p.yaw) + "," + std::to_string(p.posSeed);
        if (p.orbit > 0) out += " orbit=" + std::to_string(std::clamp(p.orbit, 1, 3));
        if (p.orbitGoal) out += " orbitGoal=1";
        if (p.alienGoal) out += " alienGoal=1";
        if (p.battleGoal) out += " battleGoal=1";
        if (p.skillTree) {
            out += " skillTree=1 skills=";
            for (int sk = 0; sk < cfg::SK_COUNT; ++sk) out += (sk ? "," : "") + std::to_string(p.skills[sk]);
        }
        out += "\n";
    }
    QueueWrite(PathOf(ACCOUNTS_FILE), std::move(out), false, "Konten");
}

// ---------------------------------------------------------------------------
// Bestenliste
// ---------------------------------------------------------------------------
void Accounts::AddHighscore(const HighscoreRecord& r) {
    // Sortiert einfügen: hinter allen Einträgen, die schneller oder gleich
    // schnell waren (upper_bound), damit ältere Gleichstände vorne bleiben.
    auto pos = std::upper_bound(highscores_.begin(), highscores_.end(), r, HighscoreLess);
    highscores_.insert(pos, r);
    if (highscores_.size() > MAX_HIGHSCORES_STORED) highscores_.pop_back();   // langsamsten verwerfen
}

std::vector<HighscoreRecord> Accounts::TopHighscores(size_t n) const {
    const size_t count = std::min(n, highscores_.size());
    return std::vector<HighscoreRecord>(highscores_.begin(), highscores_.begin() + static_cast<long>(count));
}

void Accounts::SaveHighscores() {
    if (dir_.empty()) return;
    std::string out = "# Mondschürfer – Bestenliste (alle erreichten Ziele, kürzeste Zeit zuerst)\n";
    out += "# round > 1: Ziel mit einem Schiff erreicht, das seine Aufrüstungen behalten hat\n";
    for (const auto& h : highscores_) {
        out += "name=" + h.name + " seconds=" + NumText(h.seconds) + " round=" + std::to_string(h.round) +
               " when=" + std::to_string(h.when) + "\n";
    }
    QueueWrite(PathOf(HIGHSCORES_FILE), std::move(out), false, "Bestenliste");
}

// ---------------------------------------------------------------------------
// Serverdaten
// ---------------------------------------------------------------------------
void Accounts::SaveServerData() {
    if (dir_.empty()) return;
    std::string out = "# Mondschürfer – Serverdaten. NICHT löschen: ohne realmSalt passen die\n";
    out += "# gespeicherten Anmeldeschlüssel nicht mehr und niemand kann sich anmelden.\n";
    out += "realmSalt=" + crypto::ToHex(realmSalt_.data(), realmSalt_.size()) + "\n";
    if (hasWorldSeed_) out += "worldSeed=" + std::to_string(worldSeed_) + "\n";
    out += "totalDelivered=" + std::to_string(totalDelivered_) + "\n";
    if (!activeMap_.empty()) out += "activeMap=" + activeMap_ + "\n";
    // Freigegebene Einsatzkarten, durch Komma getrennt (Dateinamen enthalten keins, MapFileStem)
    std::string released;
    for (const ServerMap& sm : maps_)
        if (sm.released) released += (released.empty() ? "" : ",") + sm.file;
    if (!released.empty()) out += "releasedMaps=" + released + "\n";
    QueueWrite(PathOf(SERVER_FILE), std::move(out), false, "Serverdaten");
}

// ---------------------------------------------------------------------------
// Einstellungen
// ---------------------------------------------------------------------------
bool Accounts::LoadSettings(GameSettings& inOut) const {
    if (dir_.empty()) return false;
    std::vector<std::string> lines;
    std::string error;
    const ReadResult rr = ReadLines(PathOf(SETTINGS_FILE), lines, error);
    if (rr == ReadResult::Missing) return false;
    if (rr == ReadResult::Error) {
        std::cerr << "Warnung: " << error << " – verwende die Standardwerte\n";
        return false;
    }
    for (const auto& line : lines) {
        if (IsCommentOrEmpty(line)) continue;
        // Hier "schlüssel=rest der Zeile", weil der Servername Leerzeichen enthalten darf
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq), value = line.substr(eq + 1);
        if (key == "serverName") inOut.serverName = value;
        else if (key == "difficulty") ParseDifficulty(value, inOut.difficulty);
        else if (key == "enemyShips") ParseInt(value, inOut.enemyShips, 0, limits::MAX_ENEMY_SHIPS);
        else if (key == "tradeStations") ParseInt(value, inOut.tradeStations, 1, limits::MAX_TRADE_STATIONS);
        else if (key == "shipyards") ParseInt(value, inOut.shipyards, 1, limits::MAX_SHIPYARDS);
        else if (key == "moon") ParseMoonColor(value, inOut.moon);
        else if (key == "maxPlayers") ParseInt(value, inOut.maxPlayers, 1, limits::MAX_PLAYERS_LIMIT);
        else if (key == "lives") ParseInt(value, inOut.lives, 1, limits::MAX_LIVES);
        else if (key == "missions") ParseInt(value, inOut.missions, 0, limits::MAX_MISSIONS);
        else if (key == "maxInstances") ParseInt(value, inOut.maxInstances, 1, limits::MAX_INSTANCES);
        else if (key == "fpsMode") inOut.fpsMode = value != "0";
        else if (key == "yellowShare") ParseInt(value, inOut.yellowShare, 0, 100);
        else if (key == "sampleGoal") ParseInt(value, inOut.sampleGoal, 1, limits::MAX_SAMPLE_GOAL);
        else if (key == "groundPirates") ParseInt(value, inOut.groundPirates, 0, limits::MAX_GROUND_PIRATES);
        else if (key == "friendlyFire") inOut.friendlyFire = value != "0";
        else if (key == "registration") inOut.allowRegistration = value != "0";
    }
    Sanitize(inOut);
    return true;
}

void Accounts::SaveSettings(const GameSettings& s) {
    if (dir_.empty()) return;
    std::string out = "# Mondschürfer – auf der Verwaltungsseite geänderte Einstellungen.\n";
    out += "# Sie haben Vorrang vor den Werten aus docker-compose.yml (Umgebungsvariablen).\n";
    out += "# Datei löschen oder auf der Webseite \"Standardwerte\" wählen = wieder die Werte aus docker-compose.yml.\n";
    out += "serverName=" + s.serverName + "\n";
    out += std::string("difficulty=") + DifficultyKey(s.difficulty) + "\n";
    out += "enemyShips=" + std::to_string(s.enemyShips) + "\n";
    out += "tradeStations=" + std::to_string(s.tradeStations) + "\n";
    out += "shipyards=" + std::to_string(s.shipyards) + "\n";
    out += std::string("moon=") + MoonColorKey(s.moon) + "\n";
    out += "maxPlayers=" + std::to_string(s.maxPlayers) + "\n";
    out += "lives=" + std::to_string(s.lives) + "\n";
    out += "missions=" + std::to_string(s.missions) + "\n";
    out += "maxInstances=" + std::to_string(s.maxInstances) + "\n";
    out += std::string("fpsMode=") + (s.fpsMode ? "1" : "0") + "\n";
    out += "yellowShare=" + std::to_string(s.yellowShare) + "\n";
    out += "sampleGoal=" + std::to_string(s.sampleGoal) + "\n";
    out += "groundPirates=" + std::to_string(s.groundPirates) + "\n";
    out += std::string("friendlyFire=") + (s.friendlyFire ? "1" : "0") + "\n";
    out += std::string("registration=") + (s.allowRegistration ? "1" : "0") + "\n";
    QueueWrite(PathOf(SETTINGS_FILE), std::move(out), false, "Einstellungen");
}

// ships.txt: eine Zeile je Schiffstyp, in der Reihenfolge der Typen
//   ship=Modell|Schild|Scanner|Antrieb|Waffen|Lager|Preis|Kanonen|Verkauf|Name
// Der Name steht am Ende, weil er selbst "|" enthalten darf.
bool Accounts::LoadShips(std::vector<ShipType>& out) const {
    if (dir_.empty()) return false;
    std::vector<std::string> lines;
    std::string error;
    const ReadResult rr = ReadLines(PathOf(SHIPS_FILE), lines, error);
    if (rr == ReadResult::Missing) return false;
    if (rr == ReadResult::Error) {
        std::cerr << "Warnung: " << error << " – verwende die Standard-Schiffe\n";
        return false;
    }
    std::vector<ShipType> ships;
    for (const auto& line : lines) {
        if (IsCommentOrEmpty(line) || line.rfind("ship=", 0) != 0) continue;
        std::string part[10];
        size_t start = 5;
        int n = 0;
        while (n < 9) {
            const size_t bar = line.find('|', start);
            if (bar == std::string::npos) break;
            part[n++] = line.substr(start, bar - start);
            start = bar + 1;
        }
        if (n != 9) continue;
        part[9] = line.substr(start);
        ShipType t;
        int forSale = 1;
        t.model = part[0];
        if (!ParseInt(part[1], t.shield, limits::MIN_SHIP_SHIELD, limits::MAX_SHIP_SHIELD) ||
            !ParseInt(part[2], t.scanner, limits::MIN_SHIP_PERCENT, limits::MAX_SHIP_PERCENT) ||
            !ParseInt(part[3], t.speed, limits::MIN_SHIP_SPEED, limits::MAX_SHIP_SPEED) ||
            !ParseInt(part[4], t.weapon, limits::MIN_SHIP_PERCENT, limits::MAX_SHIP_PERCENT) ||
            !ParseInt(part[5], t.cargo, limits::MIN_SHIP_CARGO, limits::MAX_SHIP_CARGO) ||
            !ParseInt(part[6], t.cost, 0, limits::MAX_SHIP_COST) || !ParseInt(part[7], t.guns, 1, cfg::MAX_GUNS) ||
            !ParseInt(part[8], forSale, 0, 1))
            continue;
        t.forSale = forSale != 0;
        t.name = part[9];
        ships.push_back(t);
    }
    if (ships.empty()) return false;
    out = ships;   // Sanitize begrenzt Anzahl, Namen und Modelle
    return true;
}

void Accounts::SaveShips(const std::vector<ShipType>& ships) {
    if (dir_.empty()) return;
    std::string out = "# Mondschürfer – Schiffe des Raumschiffsverkäufers (Verwaltungsseite, Bereich \"Schiffe\").\n";
    out += "# Zeile = Schiffstyp, Reihenfolge nicht ändern (Spieler besitzen die Typen über ihre Nummer).\n";
    out += "# ship=Modell|Schild|Scanner %|Antrieb %|Waffen %|Lager|Preis|Kanonen|im Verkauf (0/1)|Name\n";
    for (const ShipType& t : ships) {
        out += "ship=" + t.model + "|" + std::to_string(t.shield) + "|" + std::to_string(t.scanner) + "|" +
               std::to_string(t.speed) + "|" + std::to_string(t.weapon) + "|" + std::to_string(t.cargo) + "|" +
               std::to_string(t.cost) + "|" + std::to_string(t.guns) + "|" + (t.forSale ? "1" : "0") + "|" + t.name + "\n";
    }
    QueueWrite(PathOf(SHIPS_FILE), std::move(out), false, "Schiffe");
}

void Accounts::RemoveSettings() {
    if (dir_.empty()) return;
    // Auch das Löschen geht über den Schreib-Thread: Läge noch ein
    // Schreibauftrag für settings.txt in der Warteschlange, würde er die
    // Datei sonst nach dem Löschen wieder anlegen.
    QueueWrite(PathOf(SETTINGS_FILE), std::string(), true, "Einstellungen");
}

// ---------------------------------------------------------------------------
// Karten
// ---------------------------------------------------------------------------
const ServerMap* Accounts::FindMap(const std::string& file) const {
    for (const ServerMap& m : maps_)
        if (m.file == file) return &m;
    return nullptr;
}

void Accounts::StoreMap(const GameMap& m, std::string& file) {
    // Besitzer im Dateinamen: Zwei Spieler dürfen Karten mit gleichem Namen
    // haben, ohne sich gegenseitig zu überschreiben.
    file = ToLowerAscii(m.author) + "-" + MapFileStem(m.name);
    ServerMap* existing = nullptr;
    for (ServerMap& sm : maps_)
        if (sm.file == file) existing = &sm;
    if (!existing) {
        maps_.push_back(ServerMap{});
        existing = &maps_.back();
    }
    existing->file = file;
    existing->map = m;
    existing->loops = static_cast<int>(FindMonorailLoops(m.pieces).size());
    std::sort(maps_.begin(), maps_.end(), [](const ServerMap& a, const ServerMap& b) { return a.map.name < b.map.name; });
    if (!dir_.empty()) QueueWrite(MapPath(file), MapToText(m), false, "Karte");
}

bool Accounts::RemoveMap(const std::string& file) {
    auto it = std::find_if(maps_.begin(), maps_.end(), [&](const ServerMap& m) { return m.file == file; });
    if (it == maps_.end()) return false;
    maps_.erase(it);
    if (!dir_.empty()) QueueWrite(MapPath(file), std::string(), true, "Karte");
    return true;
}

bool Accounts::SetMapReleased(const std::string& file, bool released) {
    for (ServerMap& sm : maps_)
        if (sm.file == file) {
            sm.released = released;
            return true;
        }
    return false;
}

std::vector<std::string> Accounts::MapUploaders() const {
    std::vector<std::string> out;
    for (const auto& entry : accounts_)   // std::map: schon nach (kleingeschriebenem) Namen sortiert
        if (entry.second.mapUpload) out.push_back(entry.second.name);
    return out;
}

std::vector<const Account*> Accounts::AccountsWithRoles() const {
    std::vector<const Account*> out;
    for (const auto& entry : accounts_)
        if (entry.second.roles != 0) out.push_back(&entry.second);
    return out;
}

// ---------------------------------------------------------------------------
// Events
// ---------------------------------------------------------------------------
const MapEvent* Accounts::FindEvent(int id) const {
    for (const MapEvent& e : events_)
        if (e.id == id) return &e;
    return nullptr;
}

bool Accounts::SetEvent(MapEvent& e) {
    if (e.id == 0) {
        if (events_.size() >= MAX_EVENTS) return false;
        e.id = nextEventId_++;
        events_.push_back(e);
    } else {
        auto it = std::find_if(events_.begin(), events_.end(), [&](const MapEvent& o) { return o.id == e.id; });
        if (it == events_.end()) return false;
        *it = e;
    }
    std::sort(events_.begin(), events_.end(), EventLess);
    return true;
}

bool Accounts::RemoveEvent(int id) {
    auto it = std::find_if(events_.begin(), events_.end(), [&](const MapEvent& e) { return e.id == id; });
    if (it == events_.end()) return false;
    events_.erase(it);
    return true;
}

bool Accounts::RemoveMapFromEvents(const std::string& file) {
    bool changed = false;
    for (MapEvent& e : events_)
        for (std::vector<std::string>* list : {&e.maps, &e.locked}) {
            const size_t before = list->size();
            list->erase(std::remove(list->begin(), list->end(), file), list->end());
            changed = changed || list->size() != before;
        }
    return changed;
}

// events.txt: eine Zeile je Event
//   event=Nummer|Von|Bis|Karten|Gesperrt|Eingerichtet von|Anlage|Name
// Von/Bis als JJJJ-MM-TT, Karten durch Komma getrennt (Dateinamen ohne
// Endung enthalten keins, MapFileStem), Anlage als Unix-Zeit. Der Name steht
// am Ende, weil er selbst "|" enthalten darf.
void Accounts::SaveEvents() {
    if (dir_.empty()) return;
    std::string out = "# Mondschürfer – Events: Einsatzkarten für einzelne Tage (Verwaltungsseite, Bereich \"Events\").\n";
    out += "# event=Nummer|Von|Bis (JJJJ-MM-TT)|zusätzliche Karten|gesperrte Karten|eingerichtet von|Anlage (Unix-Zeit)|Name\n";
    for (const MapEvent& e : events_) {
        out += "event=" + std::to_string(e.id) + "|" + e.from + "|" + e.to + "|" + JoinList(e.maps) + "|" +
               JoinList(e.locked) + "|" + e.by + "|" + std::to_string(e.created) + "|" + e.name + "\n";
    }
    QueueWrite(PathOf(EVENTS_FILE), std::move(out), false, "Events");
}

// ---------------------------------------------------------------------------
// Sperren
// ---------------------------------------------------------------------------
bool Accounts::AddBan(const Ban& b) {
    for (Ban& old : bans_) {
        const bool same = old.isIp == b.isIp &&
                          (b.isIp ? old.net == b.net && old.prefix == b.prefix : ToLowerAscii(old.target) == ToLowerAscii(b.target));
        if (same) {
            old = b;
            return true;
        }
    }
    if (bans_.size() >= MAX_BANS) return false;
    bans_.push_back(b);
    return true;
}

bool Accounts::RemoveBan(bool isIp, const std::string& target) {
    const std::string lower = ToLowerAscii(target);
    auto it = std::find_if(bans_.begin(), bans_.end(),
                           [&](const Ban& b) { return b.isIp == isIp && ToLowerAscii(b.target) == lower; });
    if (it == bans_.end()) return false;
    bans_.erase(it);
    return true;
}

void Accounts::RemoveExpiredBans(int64_t now, std::vector<Ban>& removed) {
    for (size_t i = 0; i < bans_.size();) {
        if (bans_[i].until > 0 && bans_[i].until <= now) {
            removed.push_back(bans_[i]);
            bans_.erase(bans_.begin() + static_cast<long>(i));
        } else {
            ++i;
        }
    }
}

// bans.txt: eine Zeile je Sperre
//   ban=Art|Ende|Anlage|Ziel|Grund
// Art "konto" oder "ip", Ende und Anlage als Unix-Zeit (Ende 0 = dauerhaft).
// Der Grund steht am Ende, weil er selbst "|" enthalten darf.
void Accounts::SaveBans() {
    if (dir_.empty()) return;
    std::string out = "# Mondschürfer – Sperren (Verwaltungsseite, Bereich \"Sperren\").\n";
    out += "# ban=Art (konto/ip)|Ende (Unix-Zeit, 0 = dauerhaft)|Anlage (Unix-Zeit)|Konto oder Adresse|Grund\n";
    for (const Ban& b : bans_) {
        out += std::string("ban=") + (b.isIp ? "ip" : "konto") + "|" + std::to_string(b.until) + "|" +
               std::to_string(b.created) + "|" + b.target + "|" + b.reason + "\n";
    }
    QueueWrite(PathOf(BANS_FILE), std::move(out), false, "Sperren");
}

// ---------------------------------------------------------------------------
// Lastprotokoll
// ---------------------------------------------------------------------------
std::string Accounts::LoadLogDir() const { return dir_.empty() ? std::string() : (fs::path(dir_) / LOGS_DIR).string(); }

void Accounts::AppendLoadLog(const std::string& day, const std::string& pruneBefore, const std::string& header,
                             const std::string& line) {
    if (dir_.empty()) return;
    std::lock_guard<std::mutex> lock(writeMutex_);
    if (day != loadLogDay_) {
        loadLogDay_ = day;
        WriteJob& prune = pendingWrites_[LoadLogDir()];
        prune = WriteJob{};
        prune.pruneLogs = true;
        prune.content = pruneBefore;
        prune.what = "Lastprotokoll";
    }
    // Liegt für die Datei schon ein Auftrag bereit, die Zeile einfach anhängen
    WriteJob& job = pendingWrites_[(fs::path(LoadLogDir()) / ("last-" + day + ".csv")).string()];
    if (!job.append) {
        job = WriteJob{};
        job.append = true;
        job.header = header;
        job.what = "Lastprotokoll";
    }
    job.content += line;
    if (!writer_.joinable()) writer_ = std::thread(&Accounts::WriterLoop, this);
    writeCv_.notify_one();
}

void Accounts::AppendBalanceLog(const std::string& header, const std::string& line) {
    if (dir_.empty()) return;
    std::lock_guard<std::mutex> lock(writeMutex_);
    WriteJob& job = pendingWrites_[(fs::path(LoadLogDir()) / BALANCE_LOG_FILE).string()];
    if (!job.append) {
        job = WriteJob{};
        job.append = true;
        job.header = header;
        job.what = "Kontostand-Protokoll";
    }
    job.content += line;
    if (!writer_.joinable()) writer_ = std::thread(&Accounts::WriterLoop, this);
    writeCv_.notify_one();
}
