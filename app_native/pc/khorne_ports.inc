// 1.2, khorne-ports and the save folder's start on the PC (included by pc_files.cpp, inside its namespace, after the save
// helpers; kKhornePort and kMarker are this port's). The same as the Android app's SaveFolder.java / SaveFolderActivity:
//   - khorne-ports: one folder for every port's saves, <base>/khorne-ports/<port>, which the player's sync app carries
//     between their PCs and phones. %APPDATA%\khorne-ports.txt names the khorne-ports folder the ports of this PC use
//     (KHORNE_PORTS_REGISTRY: a test's file); the sync apps' folders are offered first: Google Drive for desktop's My Drive
//     (Mi unidad), OneDrive, Dropbox (KHORNE_PORTS_CLOUDS=<label>=<folder>;...: a test's).
//   - the start (pc_files_before_game): the card when another port made khorne-ports (khorne_offer.txt: answer=no|never,
//     ports=: asked once, whatever the answer; khorne_lift.txt too), the in-use mark (<folder>/<kMarker>: written
//     at the start, again every 5 minutes, closed at a clean exit; another device's younger than 15 minutes is asked
//     about), the sync app's copies (sync_copies_seen.txt: told once each, never deleted) and the save updated from
//     another device (save_folder_seen.txt: the save as this PC last left it; a short notice over the game).
const char* const kKhorne = "khorne-ports";
const char* const kPorts[] = {"MHGU", "MHXX", "MH4U", "MH3U", "NFSC"};
const char* const kReadmeEn =
    "khorne-ports: the saves of the KHORNE Native Ports (MHGU, MHXX, MH4U, MH3U, NFSC), a folder for each game.\r\n\r\n"
    "To carry them between your devices, sync this whole folder with the app you like:\r\n"
    "- PC: Google Drive for desktop. Keep khorne-ports in My Drive (G:\\My Drive\\khorne-ports) and make it\r\n"
    "  \"Available offline\" (right click in File Explorer).\r\n"
    "- Android: a folder sync app (for example Autosync for Google Drive, or FolderSync) syncing\r\n"
    "  /sdcard/khorne-ports both ways with the same folder of your cloud.\r\n\r\n"
    "Rules:\r\n"
    "- Play on one device at a time.\r\n"
    "- Before you open a game on another device, wait until the sync app has uploaded the save.\r\n"
    "- A copy the sync app leaves (\"system (1)\", \"... conflicted copy ...\") is shown at the game's start; nothing is\r\n"
    "  deleted.\r\n\r\n"
    "Each game copies your save here before it uses this folder, and keeps the save it replaces in its own\r\n"
    "save_backups. The games ask for no account and upload nothing: the sync app you choose does that.\r\n";
const char* const kReadmeEs =
    "khorne-ports: las partidas de los KHORNE Native Ports (MHGU, MHXX, MH4U, MH3U, NFSC), una carpeta por juego.\r\n\r\n"
    "Para llevarlas entre tus dispositivos, sincroniza esta carpeta entera con la app que prefieras:\r\n"
    "- PC: Google Drive para PC. Deja khorne-ports en Mi unidad (G:\\Mi unidad\\khorne-ports) y márcala\r\n"
    "  \"Disponible sin conexión\" (clic derecho en el Explorador de archivos).\r\n"
    "- Android: una app de sincronización de carpetas (por ejemplo Autosync for Google Drive o FolderSync)\r\n"
    "  con /sdcard/khorne-ports en los dos sentidos, con la misma carpeta de tu nube.\r\n\r\n"
    "Reglas:\r\n"
    "- Juega en un dispositivo a la vez.\r\n"
    "- Antes de abrir un juego en otro dispositivo, espera a que la app de sincronización haya subido la partida.\r\n"
    "- Si la app de sincronización deja una copia (\"system (1)\", \"... conflicted copy ...\"), el juego lo avisa al\r\n"
    "  empezar; no se borra nada.\r\n\r\n"
    "Cada juego copia tu partida aquí antes de usar esta carpeta, y guarda la que reemplaza en sus propios\r\n"
    "save_backups. Los juegos no piden cuentas ni suben nada: eso lo hace la app de sincronización que elijas.\r\n";

std::string EnvU(const char* name) {  // (the process's own variable, UTF-8)
    wchar_t v[2048];
    const DWORD n = GetEnvironmentVariableW(mh4n::utf8::ToWide(name).c_str(), v, 2048);
    return n > 0 && n < 2048 ? U(fs::path(std::wstring(v, n))) : std::string();
}
// (1.2) A test's run (a home of its own, MH4U_HOME, or any MH4U_TEST_ variable) never sees the player's khorne-ports: two
// PC test runs of 1.2 found %APPDATA%\khorne-ports.txt, their scripted keys took the start's card, and the player's
// synced save was used. There khorne-ports is off (no registry, no sync app's folder, so no card) unless the test
// names its own (KHORNE_PORTS_REGISTRY, KHORNE_PORTS_CLOUDS)
bool KhorneTestRun() {
    static int known = -1;  // (once: a test's MH4U_TEST_ANSWER is used up as it answers)
    if (known >= 0) return known != 0;
    bool test = !EnvU("MH4U_HOME").empty();
    if (wchar_t* env = test ? nullptr : GetEnvironmentStringsW()) {
        for (const wchar_t* e = env; *e; e += wcslen(e) + 1)
            if (!_wcsnicmp(e, L"MH4U_TEST_", 10)) {
                test = true;
                break;
            }
        FreeEnvironmentStringsW(env);
    }
    known = test;
    return test;
}
fs::path KhorneRegistry() {
    if (const std::string t = EnvU("KHORNE_PORTS_REGISTRY"); !t.empty()) return P(t);
    if (KhorneTestRun()) return fs::path();  // (a test without its own: none, khorne-ports off)
    const std::string appdata = EnvU("APPDATA");
    return appdata.empty() ? fs::path() : P(appdata) / "khorne-ports.txt";
}
// khorne-ports as a folder picked one level off names it: itself, a port's folder in it, or the folder to make it in
fs::path KhorneRootOf(const fs::path& picked) {
    if (Lower(Name(picked)) == kKhorne) return picked;
    if (Lower(Name(picked.parent_path())) == kKhorne) return picked.parent_path();
    return picked / kKhorne;
}
bool UsesKhorne() {
    return Lower(Name(SaveRoot())) == Lower(kKhornePort) && Lower(Name(SaveRoot().parent_path())) == kKhorne;
}
// The sync apps' folders on this PC: {label, folder}
std::vector<std::pair<std::string, fs::path>> Clouds() {
    std::vector<std::pair<std::string, fs::path>> out;
    auto add = [&out](const std::string& label, const fs::path& p) {
        if (p.empty() || !IsDir(p)) return;
        for (const auto& o : out)
            if (Lower(U(o.second)) == Lower(U(p))) return;
        out.push_back({label, p});
    };
    if (const std::string t = EnvU("KHORNE_PORTS_CLOUDS"); !t.empty()) {
        for (size_t at = 0; at < t.size();) {
            size_t end = t.find(';', at);
            if (end == std::string::npos) end = t.size();
            const std::string one = t.substr(at, end - at);
            if (const size_t eq = one.find('='); eq != std::string::npos) add(one.substr(0, eq), P(one.substr(eq + 1)));
            at = end + 1;
        }
        return out;
    }
    if (KhorneTestRun()) return out;  // (a test without its own: none, KhorneTestRun)
    // Google Drive for desktop: a drive of its own (G: by default) with My Drive ("Mi unidad" in Spanish)
    const DWORD drives = GetLogicalDrives();
    for (int d = 2; d < 26; d++) {
        if (!(drives & (1u << d))) continue;
        const std::wstring root = std::wstring(1, static_cast<wchar_t>(L'A' + d)) + L":\\";
        const UINT type = GetDriveTypeW(root.c_str());
        if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE) continue;
        for (const wchar_t* name : {L"My Drive", L"Mi unidad"}) add("Google Drive", fs::path(root) / name);
    }
    for (const char* v : {"OneDrive", "OneDriveConsumer", "OneDriveCommercial"})
        if (const std::string p = EnvU(v); !p.empty()) add("OneDrive", P(p));
    for (const char* v : {"APPDATA", "LOCALAPPDATA"}) {  // (Dropbox's info.json names its folder)
        const std::string base = EnvU(v);
        if (base.empty()) continue;
        const std::string json = ReadText(P(base) / "Dropbox" / "info.json");
        const size_t at = json.find("\"path\"");
        if (at == std::string::npos) continue;
        const size_t colon = json.find(':', at);
        const size_t q1 = colon == std::string::npos ? colon : json.find('"', colon + 1);
        const size_t q2 = q1 == std::string::npos ? q1 : json.find('"', q1 + 1);
        if (q2 == std::string::npos) continue;
        std::string path;
        for (size_t i = q1 + 1; i < q2; i++) path += json[i] == '\\' && i + 1 < q2 && json[i + 1] == '\\' ? json[++i] : json[i];
        add("Dropbox", P(path));
    }
    if (const std::string home = EnvU("USERPROFILE"); !home.empty()) add("Dropbox", P(home) / "Dropbox");
    return out;
}
// The khorne-ports folder already there: the one this PC's ports use, else one in a sync app's folder
fs::path KhorneFound() {
    if (const fs::path reg = KhorneRegistry(); !reg.empty()) {
        std::string line = ReadText(reg);
        line = line.substr(0, line.find_first_of("\r\n"));
        if (!line.empty() && IsDir(P(line))) return P(line);
    }
    for (const auto& c : Clouds())
        if (IsDir(c.second / kKhorne)) return c.second / kKhorne;
    return {};
}
// The other ports with a folder (not empty) in khorne-ports
std::vector<std::string> KhorneOthers(const fs::path& root) {
    std::vector<std::string> out;
    for (const char* p : kPorts) {
        if (Lower(p) == Lower(kKhornePort)) continue;
        const fs::path d = Child(root, p, true);
        if (!d.empty() && (!Kids(d, false).empty() || !Kids(d, true).empty())) out.push_back(p);
    }
    return out;
}
// khorne-ports/<port> made, the README beside it (only when missing: a sync app carries each change), written down as
// this PC's; "" or the folder that couldn't be made
std::string MakeKhorne(const fs::path& root) {
    const fs::path mine = root / kKhornePort;
    std::error_code ec;
    fs::create_directories(mine, ec);
    const fs::path probe = mine / ".khorne_write_test";
    WriteText(probe, "0");
    if (!IsFile(probe)) return U(mine);
    fs::remove(probe, ec);
    if (!IsFile(root / "README.txt")) WriteText(root / "README.txt", kReadmeEn);
    if (!IsFile(root / "LEEME.txt")) WriteText(root / "LEEME.txt", kReadmeEs);
    if (const fs::path reg = KhorneRegistry(); !reg.empty()) WriteText(reg, U(root) + "\n");
    return "";
}
// What happens to the saves when khorne-ports/<port> is used, asked as Save folder's own choice does: 1 the folder's
// kept, 0 this PC's copied there, -1 cancelled
int KhorneKeep(const fs::path& to, bool restarts) {
    const bool es = Spanish();
    const SaveInfo there = DescribeSave(to), here = DescribeSave(SaveRoot());
    const std::string where = std::string("khorne-ports\\") + kKhornePort;
    const std::string restart = restarts ? (es ? "\n\nEl juego se reinicia: guarda antes lo que no quieras perder."
                                               : "\n\nThe game restarts: save first if you have progress to keep.")
                                         : "";
    if (there.valid && here.valid && Lower(U(to)) != Lower(U(SaveRoot()))) {
        const std::string mark = es ? " (la más nueva)" : " (the newer)";
        const int a = Ask(es ? std::string("KHORNE-PORTS YA TIENE UNA PARTIDA DE ") + kKhornePort
                             : std::string("KHORNE-PORTS ALREADY HAS AN ") + kKhornePort + " SAVE",
                          (es ? "En khorne-ports: " : "In khorne-ports: ") + SaveLine(there, es) + (there.time > here.time ? mark : "") + "\n" +
                              (es ? "En esta PC: " : "On this PC: ") + SaveLine(here, es) + (here.time > there.time ? mark : "") + "\n\n" +
                              (es ? "Elige con cuál seguir. La otra queda guardada en una copia, en save_backups: no se pierde ninguna."
                                  : "Choose the one to go on with. The other is kept in a copy, in save_backups: neither is lost.") +
                              restart,
                          {es ? "Usar la de khorne-ports" : "Use the one in khorne-ports", es ? "Usar la de esta PC" : "Use this PC's",
                           es ? "Cancelar" : "Cancel"});
        return a == 0 ? 1 : a == 1 ? 0 : -1;
    }
    const std::string body =
        there.valid ? (es ? where + " ya tiene una partida (" + SaveLine(there, es) + "), quizá de otro dispositivo: el juego la usa desde ahí."
                          : where + " has a save already (" + SaveLine(there, es) + "), maybe from another device: the game uses it from there.")
        : here.valid ? (es ? "Tu partida (" + SaveLine(here, es) + ") se copia a " + where + ", se comprueba y queda además una copia en "
                             "save_backups; después el juego la usa desde ahí."
                           : "Your save (" + SaveLine(here, es) + ") is copied to " + where + ", checked, and kept in a copy in "
                             "save_backups too; then the game uses it from there.")
                     : (es ? "El juego guardará tu partida en " + where + "." : "The game will keep your save in " + where + ".");
    const int a = Ask("KHORNE-PORTS", body + "\n\n" + U(to) + restart,
                      {restarts ? (es ? "Usar y reiniciar" : "Use it and restart") : (es ? "Usar" : "Use it"), es ? "Cancelar" : "Cancel"});
    return a == 0 ? (there.valid ? 1 : 0) : -1;
}
// Use khorne-ports in `root` (the game running: it restarts to use it)
void KhorneAt(const fs::path& root) {
    const bool es = Spanish();
    if (const std::string bad = MakeKhorne(root); !bad.empty()) {
        Ask("KHORNE-PORTS", (es ? "No se pudo crear " : "Couldn't make ") + bad + (es ? ". No se cambió nada." : ". Nothing was changed."),
            {es ? "Entendido" : "OK"});
        return;
    }
    const fs::path to = root / kKhornePort;
    const int keep = KhorneKeep(to, true);
    if (keep < 0) return;
    WriteText(Home() / "save_folder_pending.txt", "folder=" + U(to) + "\nkeep=" + (keep ? "folder" : "device") + "\n");
    Restart();
}
void KhorneAction() {
    const bool es = Spanish();
    if (UsesKhorne()) {
        Ask("KHORNE-PORTS", (es ? "Tu partida ya está en " : "Your save is in ") + U(SaveRoot()) + (es ? "." : " already."),
            {es ? "Entendido" : "OK"});
        return;
    }
    std::vector<std::pair<std::string, fs::path>> places;  // {button, khorne-ports folder}
    if (const fs::path found = KhorneFound(); !found.empty())
        places.push_back({(es ? "La de tus otros ports: " : "Your other ports' one: ") + U(found), found});
    for (const auto& [label, folder] : Clouds()) {
        const fs::path root = folder / kKhorne;
        bool dup = false;
        for (const auto& p : places) dup |= Lower(U(p.second)) == Lower(U(root));
        if (!dup) places.push_back({label + ": " + U(root), root});
    }
    std::vector<std::string> buttons;
    for (const auto& p : places) buttons.push_back(p.first);
    buttons.push_back(es ? "Elegir otra carpeta..." : "Choose another folder...");
    buttons.push_back(es ? "Cancelar" : "Cancel");
    const std::string text =
        std::string(es ? "khorne-ports es una carpeta para las partidas de todos los ports de KHORNE, con una carpeta por juego. "
                         "Si la sincronizas con tu nube, tu partida sigue en tus otros dispositivos.\n\n"
                       : "khorne-ports is one folder for the saves of every KHORNE port, a folder for each game. Synced with your "
                         "cloud, your save goes on on your other devices.\n\n") +
        (places.empty() ? (es ? "No encontré Google Drive para PC, OneDrive ni Dropbox: elige la carpeta que sincroniza tu app "
                                "(khorne-ports se crea adentro)."
                              : "Google Drive for desktop, OneDrive or Dropbox weren't found: choose the folder your sync app syncs "
                                "(khorne-ports is made in it).")
                        : (es ? "¿Dónde va? Se crea si no está." : "Where does it go? It is made if it isn't there."));
    const int a = Ask(es ? "USAR KHORNE-PORTS (SINCRONIZAR)" : "USE KHORNE-PORTS (SYNC)", text, buttons);
    if (a >= 0 && a < static_cast<int>(places.size())) KhorneAt(places[a].second);
    else if (a == static_cast<int>(places.size()))
        SDL_RunOnMainThread([](void*) { PickFolder([](const std::string& p) { KhorneAt(KhorneRootOf(P(p))); }); }, nullptr, false);
}
void SyncHelp() {
    const bool es = Spanish();
    Ask(es ? "SINCRONIZAR ENTRE DISPOSITIVOS" : "SYNC BETWEEN DEVICES",
        es ? "- PC: instala Google Drive para PC. En el juego, Carpeta de partidas, Usar khorne-ports: elige Google Drive "
             "(G:\\Mi unidad\\khorne-ports). En el Explorador, clic derecho en khorne-ports: Disponible sin conexión.\n"
             "- Android: con una app de sincronización de carpetas (por ejemplo Autosync for Google Drive o FolderSync), "
             "sincroniza /sdcard/khorne-ports en los dos sentidos con esa misma carpeta de tu nube.\n"
             "- Juega en un dispositivo a la vez, y espera a que la app suba la partida antes de abrir el juego en otro.\n\n"
             "El juego no pide cuentas ni sube nada: la sincronización la hace la app que elijas."
           : "- PC: install Google Drive for desktop. In the game, Save folder, Use khorne-ports: choose Google Drive "
             "(G:\\My Drive\\khorne-ports). In File Explorer, right click khorne-ports: Available offline.\n"
             "- Android: with a folder sync app (for example Autosync for Google Drive, or FolderSync), sync "
             "/sdcard/khorne-ports both ways with that same folder of your cloud.\n"
             "- Play on one device at a time, and wait until the app has uploaded the save before opening the game on another.\n\n"
             "The game asks for no account and uploads nothing: the sync app you choose does the syncing.",
        {es ? "Entendido" : "OK"});
}

// ---- the start
std::map<std::string, std::string> Keys(const fs::path& p) {
    std::map<std::string, std::string> m;
    for (const std::string& l : Lines(p))
        if (const size_t eq = l.find('='); eq != std::string::npos) m[l.substr(0, eq)] = l.substr(eq + 1);
    return m;
}
std::map<std::string, std::string> Device() {  // (<home>/device.txt: this PC, as Android's)
    auto m = Keys(Home() / "device.txt");
    if (m["id"].empty()) {
        std::random_device r;
        char id[24];
        std::snprintf(id, sizeof id, "%08x%08x", static_cast<unsigned>(r()), static_cast<unsigned>(r()));
        m["id"] = id;
        m["name"] = EnvU("COMPUTERNAME").empty() ? "PC" : EnvU("COMPUTERNAME");
        WriteText(Home() / "device.txt", "id=" + m["id"] + "\nname=" + m["name"] + "\n");
    }
    return m;
}
// A sync app's copy: "x (1)", "x (1).ext", "x (... conflicted copy ...)", "x.sync-conflict-...", "x-conflict"...
bool SyncCopyName(const std::string& name) {
    const std::string n = Lower(name);
    if (n.find("-in-use") != std::string::npos || n.rfind("readme", 0) == 0 || n.rfind("leeme", 0) == 0) return false;  // (a mark's, the README's)
    if (n.find("conflict") != std::string::npos || n.find("conflicto") != std::string::npos) return true;
    const size_t close = n.rfind(')');
    if (close == std::string::npos) return false;
    if (close + 1 < n.size() && (n[close + 1] != '.' || n.find_first_of(" .", close + 2) != std::string::npos)) return false;
    const size_t open = n.rfind(" (", close);
    if (open == std::string::npos || open == 0 || open + 2 == close) return false;
    for (size_t i = open + 2; i < close; i++)
        if (!std::isdigit(static_cast<unsigned char>(n[i]))) return false;
    return true;
}
void SyncCopies(const fs::path& dir, std::vector<fs::path>& out, int depth) {
    if (depth > 12) return;
    for (const fs::path& f : Kids(dir, false))
        if (Name(f)[0] != '.' && SyncCopyName(Name(f))) out.push_back(f);
    for (const fs::path& d : Kids(dir, true)) {
        if (Name(d)[0] == '.') continue;
        if (SyncCopyName(Name(d))) out.push_back(d);
        else SyncCopies(d, out, depth + 1);
    }
}
// The save in root as one number: every file of its sdmc/ (but the dot ones, this program's work files), by its path
// inside root, its size and its CRC-32; 0: none
uint64_t Fingerprint(const fs::path& root) {
    std::vector<fs::path> files;
    std::function<void(const fs::path&)> walk = [&](const fs::path& d) {
        for (const fs::path& f : Kids(d, false))
            if (Name(f)[0] != '.' && Lower(U(f.extension())) != ".mh4u-copy") files.push_back(f);
        for (const fs::path& k : Kids(d, true))
            if (Name(k)[0] != '.') walk(k);
    };
    walk(root / "sdmc");
    if (files.empty()) return 0;
    std::sort(files.begin(), files.end());
    uint64_t h = 1469598103934665603ull;  // (FNV-1a)
    const size_t from = U(root).size();
    auto mix = [&h](uint64_t v) {
        for (int s = 0; s < 64; s += 8) h = (h ^ ((v >> s) & 0xFF)) * 1099511628211ull;
    };
    for (const fs::path& f : files) {
        for (char c : U(f).substr(from)) mix(static_cast<unsigned char>(c == '\\' ? '/' : c));
        mix(SizeOf(f));
        mix(Crc32(f));
    }
    return h;
}
std::string Hex(uint64_t v) {
    char s[24];
    std::snprintf(s, sizeof s, "%llx", static_cast<unsigned long long>(v));
    return s;
}
std::atomic<bool> g_leaving{false};
fs::path g_marked;          // (the save folder this run marked)
std::string g_device_id;
void Remember() {           // (the save as this PC leaves it)
    if (g_marked.empty() || !IsDir(g_marked)) return;
    WriteText(Home() / "save_folder_seen.txt", "folder=" + U(g_marked) + "\nsum=" + Hex(Fingerprint(g_marked)) + "\n");
}
void MarkNow() {
    if (g_marked.empty() || g_leaving) return;
    const auto d = Device();
    for (const char* n : {kMarkFile, kMarker}) {  // (the visible one, and 1.1's: Autosync's default leaves hidden files out)
        std::ofstream out(g_marked / n, std::ios::binary | std::ios::trunc);  // (in place: a sync app sees one file change)
        out << "id=" << d.at("id") << "\nname=" << d.at("name") << "\ntime=" << static_cast<long long>(std::time(nullptr)) << "\n";
    }
}
// (1.2) closed= (as new as its time= or newer): a mark rewritten at a clean exit (Unmark), or for the background on
// Android (SaveFolder.unmark): nobody has the game open there
bool Closed(std::map<std::string, std::string>& m) {
    const long long c = std::atoll(m["closed"].c_str());
    return c > 0 && c >= std::atoll(m["time"].c_str());
}
void Unmark() {  // (atexit: a clean exit; a crashed run's mark goes stale in 15 minutes)
    g_leaving = true;
    if (g_marked.empty() || g_device_id.empty()) return;
    Remember();
    // (1.2) the visible one rewritten with closed=, not taken out: a sync app (Autosync) uploads a change at once but a
    // removal only at its next run, and meanwhile the other devices read the old mark as open; 1.1's taken out
    auto mark = Keys(g_marked / kMarkFile);
    if (mark["id"] == g_device_id && !Closed(mark)) {
        const long long now = static_cast<long long>(std::time(nullptr));
        std::ofstream out(g_marked / kMarkFile, std::ios::binary | std::ios::trunc);  // (in place, as MarkNow writes it)
        out << "id=" << g_device_id << "\nname=" << mark["name"] << "\ntime=" << now << "\nclosed=" << now << "\n";
    }
    if (Keys(g_marked / kMarker)["id"] == g_device_id) {
        std::error_code ec;
        fs::remove(g_marked / kMarker, ec);
    }
}
// Before the game, with a folder chosen; false: the player chose to leave
bool StartGate(bool es) {
    const fs::path folder = SaveRoot(), own = P(pc_paths().own_saves);
    if (Lower(U(folder)) == Lower(U(own)) || !IsDir(folder)) return true;
    g_device_id = Device().at("id");
    auto mark = Keys(folder / kMarkFile), old = Keys(folder / kMarker);  // (the newer of the visible one and 1.1's)
    if (std::atoll(old["time"].c_str()) > std::atoll(mark["time"].c_str())) mark = old;
    const long long t = std::atoll(mark["time"].c_str()), now = static_cast<long long>(std::time(nullptr));
    const bool shut = Closed(mark);  // (1.2: closed at a clean exit there)
    if (t > 0 && !shut && now - t < 15 * 60 && now >= t - 60 && !mark["id"].empty() && mark["id"] != g_device_id) {
        const std::time_t tt = static_cast<std::time_t>(t);
        std::tm tm{};
        localtime_s(&tm, &tt);
        char at[16];
        std::strftime(at, sizeof at, "%H:%M", &tm);
        const std::string who = mark["name"].empty() ? "?" : mark["name"];
        if (Ask(es ? "LA PARTIDA ESTÁ ABIERTA EN OTRO DISPOSITIVO" : "THE SAVE IS OPEN ON ANOTHER DEVICE",
                es ? who + " la abrió a las " + at + " y no la cerró. Cierra el juego ahí y deja que termine la sincronización, o "
                     "se perderá una de las dos partidas."
                   : who + " opened it at " + at + " and hasn't closed it. Close the game there and let the sync finish, or one of "
                     "the two saves will be lost.",
                {es ? "Jugar igual" : "Play anyway", es ? "Salir" : "Exit"}) != 0)
            return false;
    }
    // the save updated from another device: changed since this PC last left it, and the last run on it wasn't this PC's
    // (its mark, left by a run that crashed, would still be there)
    auto seen = Keys(Home() / "save_folder_seen.txt");
    if (Lower(seen["folder"]) == Lower(U(folder)) && !seen["sum"].empty() && (mark["id"] != g_device_id || shut)) {
        const uint64_t sum = Fingerprint(folder);
        if (sum != 0 && Hex(sum) != seen["sum"]) {
            const std::string when = When(DescribeSave(folder).time);
            Log("the save was updated from another device");
            Notice("Save updated from another device (saved " + when + ").",
                   "Partida actualizada desde otro dispositivo (guardada el " + when + ").", 8);
        }
    }
    // the sync app's copies: of the save's files or folders, or of the folder itself beside it (told once each)
    std::vector<fs::path> copies;
    SyncCopies(folder, copies, 0);
    for (const fs::path& b : Kids(folder.parent_path(), true))
        if (Lower(Name(b)) != Lower(Name(folder)) && Lower(Name(b)).rfind(Lower(Name(folder)), 0) == 0 && SyncCopyName(Name(b)))
            copies.push_back(b);
    std::set<std::string> told;
    for (const std::string& l : Lines(Home() / "sync_copies_seen.txt")) told.insert(l);
    std::string all, fresh;
    int n = 0;
    for (const fs::path& c : copies) {
        all += U(c) + "\n";
        if (told.count(U(c))) continue;
        if (++n <= 5) fresh += "\n- " + U(c.lexically_relative(folder.parent_path()));
    }
    WriteText(Home() / "sync_copies_seen.txt", all);
    if (n > 0)
        Ask(es ? "COPIAS DE LA APP DE SINCRONIZACIÓN" : "THE SYNC APP'S COPIES",
            (es ? "Tu app de sincronización dejó copias de conflicto en la carpeta de partidas:"
                : "Your sync app left conflict copies in the save folder:") +
                fresh + (n > 5 ? "\n- ..." : "") + "\n\n" +
                (es ? "No se borró nada: el juego sigue con la partida de siempre. Si alguna copia es la buena, revísala con tu app "
                      "de sincronización."
                    : "Nothing was deleted: the game goes on with the save as it is. If a copy is the right one, look at it with your "
                      "sync app."),
            {es ? "Continuar" : "Continue"});
    // marked now, again every 5 minutes, closed at a clean exit
    g_marked = folder;
    MarkNow();
    Remember();
    std::atexit(Unmark);
    std::thread([] {
        for (;;) {
            std::this_thread::sleep_for(std::chrono::minutes(5));
            if (g_leaving) return;
            MarkNow();
            Remember();
        }
    }).detach();
    return true;
}
// 1.1 made "<port> save" in an empty khorne-ports/<port> (Android's Choose folder; the PC took it so when it held the
// save): the save goes up to khorne-ports/<port>, where every device looks (asked as the button asks; the folder's old
// copy stays as it is). 1.2: no save in it, nothing to lose: done unasked; with one, asked once and the answer kept
// (khorne_lift.txt: Cancel doesn't ask again; Save folder's "Use khorne-ports" still does it). true: the save folder is
// such a one (in khorne-ports already: the card isn't for it)
bool KhorneLegacy(bool es) {
    (void)es;
    const fs::path f = SaveRoot(), port = f.parent_path();
    if (Lower(Name(f)) != Lower(std::string(kKhornePort) + " save") || Lower(Name(port)) != Lower(kKhornePort) ||
        (Lower(Name(port.parent_path())) != kKhorne && Lower(Name(port.parent_path())) != std::string(kKhorne) + "-test"))
        return false;
    const fs::path lift = Home() / "khorne_lift.txt";
    if (auto k = Keys(lift); !k["answer"].empty() && Lower(k["folder"]) == Lower(U(f))) return true;  // (answered: not again)
    Log("save folder: " + U(f) + " is 1.1's, inside khorne-ports' own: up to it");
    int keep;
    if (!DescribeSave(f).valid) {
        keep = DescribeSave(port).valid ? 1 : 0;
        Log(std::string("save folder: no save in it: up by itself") + (keep ? " (khorne-ports' own save kept)" : ""));
        WriteText(lift, "answer=auto\nfolder=" + U(f) + "\n");
    } else {
        keep = KhorneKeep(port, false);
        WriteText(lift, std::string("answer=") + (keep >= 0 ? "yes" : "cancel") + "\nfolder=" + U(f) + "\n");
    }
    if (keep >= 0) WriteText(Home() / "save_folder_pending.txt", "folder=" + U(port) + "\nkeep=" + (keep ? "folder" : "device") + "\n");
    return true;
}
// The start's card (as Android's): khorne-ports is there with another port's saves and this port doesn't use it. Once,
// whatever the answer (1.2; Save folder's button stays for later). Yes: the change waits in save_folder_pending.txt,
// which the start applies at once (the game isn't running yet).
void KhorneOffer(bool es) {
    if (UsesKhorne()) return;
    const fs::path root = KhorneFound();
    if (root.empty()) return;
    const std::vector<std::string> others = KhorneOthers(root);
    if (others.empty()) return;
    std::string used;
    for (const std::string& o : others) used += (used.empty() ? "" : ",") + o;
    if (!Keys(Home() / "khorne_offer.txt")["answer"].empty()) return;  // (1.2: answered once, whatever the answer)
    std::string list;
    for (const std::string& o : others) list += "\n- " + o + (es ? ": con partidas ahí" : ": has saves there");
    const int a = Ask("KHORNE-PORTS",
                      (es ? std::string("Encontré khorne-ports de tus otros ports: ¿guardar acá también las partidas de ") + kKhornePort + "?"
                          : std::string("I found khorne-ports from your other ports: keep ") + kKhornePort + "'s saves there too?") +
                          "\n\n" + U(root) + list + "\n\n" +
                          (es ? "Tu partida se copia ahí antes de cambiar nada, y queda una copia en save_backups. Se pregunta una "
                                "sola vez: después está en Carpeta de partidas."
                              : "Your save is copied there before anything changes, and a copy is kept in save_backups. Asked only "
                                "once: later it is in Save folder."),
                      {es ? "Sí" : "Yes", "No"});
    WriteText(Home() / "khorne_offer.txt", std::string("answer=") + (a == 0 ? "yes" : "no") + "\nports=" + used + "\n");
    if (a != 0) return;
    if (const std::string bad = MakeKhorne(root); !bad.empty()) {
        Ask("KHORNE-PORTS", (es ? "No se pudo crear " : "Couldn't make ") + bad + (es ? ". No se cambió nada." : ". Nothing was changed."),
            {es ? "Entendido" : "OK"});
        return;
    }
    const int keep = KhorneKeep(root / kKhornePort, false);
    if (keep < 0) return;
    WriteText(Home() / "save_folder_pending.txt", "folder=" + U(root / kKhornePort) + "\nkeep=" + (keep ? "folder" : "device") + "\n");
}
