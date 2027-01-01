// (1.2) F1, System, Check now: the in-app update on PC (pc/pc_update.h), as Android's UpdateActivity but in the menu's
// rows: GitHub asked, the new version with its size, Update and See changes; the download's bar with Cancel (it goes on
// with the menu closed); then "it goes in when the game closes", or Close and update now. Only in our release build
// (pc_update_on). Included by settings_panel.cpp off Android only; the same rows in MHXX, MH4U and MH3U for PC.

bool s_update_notes = false, s_update_close = false;

std::string update_mb(uint64_t bytes) {
    std::string t = fmt("%.1f MB", bytes / 1048576.0);
    if (spanish()) std::replace(t.begin(), t.end(), '.', ',');
    return t;
}

// The row's value: where the update is
std::string update_value() {
    const PcUpdate u = pc_update_get();
    switch (u.stage) {
    case PcUpdate::Checking: return say("Checking...", "Buscando...");
    case PcUpdate::UpToDate: return say("Up to date", "Al día");
    case PcUpdate::Available: case PcUpdate::NoZip: return u.version + say(" is out", " disponible");
    case PcUpdate::Downloading: return fmt("%d %%", u.total ? (int)(u.done * 100 / u.total) : 0);
    case PcUpdate::Verifying: return say("Checking...", "Comprobando...");
    case PcUpdate::Ready: return say("Ready", "Lista");
    case PcUpdate::Failed: case PcUpdate::CheckFailed: return say("Failed", "Falló");
    default: return "";
    }
}

void update_open() {
    const PcUpdate u = pc_update_get();
    if (u.stage == PcUpdate::Idle || u.stage == PcUpdate::UpToDate || u.stage == PcUpdate::CheckFailed || u.stage == PcUpdate::NoZip)
        pc_update_check();
    s_update_notes = s_update_close = false;
    push(View::Update, "update.back");
}

void update_rows(std::vector<Row>& r) {
    const PcUpdate u = pc_update_get();
    const Look k = touch_look();
    const std::string repo = "github.com/khorne-hub/" + pc_update_config().repo;
    switch (u.stage) {
    case PcUpdate::Idle:
    case PcUpdate::Checking:
        note(r, "update.asking", say("Asking GitHub for the latest version (nothing else is sent)...",
                                     "Preguntando a GitHub cuál es la última versión (no se envía nada más)..."));
        r.back().mark = theme().accent;
        break;
    case PcUpdate::CheckFailed:
        header(r, "update.head", say("Couldn't check", "No se pudo buscar"));
        note(r, "update.why", fmt(say("GitHub couldn't be asked (%s). Check the connection and try again.",
                                      "No se pudo preguntar a GitHub (%s). Revisa la conexión y prueba otra vez."),
                                  (spanish() ? u.error_es : u.error_en).c_str()), theme().warn);
        action(r, "update.again", say("Try again", "Reintentar"), []() { pc_update_check(); });
        r.back().arrow = false;
        break;
    case PcUpdate::UpToDate:
        header(r, "update.head", say("You're up to date", "Estás al día"));
        note(r, "update.mine", fmt(say("You have the latest version, %s.", "Tienes la última versión, la %s."), MH4U_APP_VERSION));
        r.back().mark = theme().accent;
        break;
    case PcUpdate::NoZip:
        header(r, "update.head", fmt(say("Version %s is out", "Hay una versión nueva: %s"), u.version.c_str()));
        note(r, "update.nozip", say("It doesn't have its PC zip yet. Try later.", "Todavía no trae el zip para PC. Prueba más tarde."), k.dim);
        action(r, "update.page", say("View the page", "Ver la página"), [tag = u.tag]() { pc_update_open_page(tag); });
        break;
    case PcUpdate::Available:
        header(r, "update.head", fmt(say("Version %s is out (you have %s)", "Hay una versión nueva: %s (tienes la %s)"),
                                     u.version.c_str(), MH4U_APP_VERSION));
        note(r, "update.size", fmt(say("Download: %s, from %s.", "Descarga: %s, desde %s."), update_mb(u.size).c_str(), repo.c_str()));
        r.back().mark = theme().accent;
        note(r, "update.how", say("Update downloads it and checks that it is the official one; it goes in when you close the game, "
                                  "which then opens again by itself. Your saves, your settings, your mods and the game code you made "
                                  "stay as they are.",
                                  "Actualizar la descarga y comprueba que sea la oficial; se instala cuando cierras el juego, que "
                                  "después se vuelve a abrir solo. Tus partidas, tus ajustes, tus mods y el código del juego que "
                                  "creaste se quedan como están."), k.dim);
        action(r, "update.go", say("Update", "Actualizar"), []() { pc_update_start(); });
        r.back().arrow = false;
        action(r, "update.notes", s_update_notes ? say("Hide the changes", "Ocultar los cambios") : say("See changes", "Ver cambios"),
               []() { s_update_notes = !s_update_notes; });
        r.back().arrow = false;
        if (s_update_notes) {
            header(r, "update.notes.head", fmt(say("What's new in %s", "Cambios de la %s"), u.version.c_str()));
            std::stringstream ss(u.notes);
            int n = 0;
            for (std::string line; std::getline(ss, line);)
                if (!line.empty()) note(r, "update.n." + std::to_string(n++), line, k.dim);
            if (n == 0) note(r, "update.n.none", say("The release has no text.", "La versión no trae texto."), k.dim);
        }
        break;
    case PcUpdate::Downloading:
    case PcUpdate::Verifying: {
        const bool down = u.stage == PcUpdate::Downloading;
        note(r, "update.progress",
             down ? fmt(say("Downloading %s: %s of %s", "Descargando la %s: %s de %s"), u.version.c_str(), update_mb(u.done).c_str(),
                        update_mb(u.total).c_str())
                  : std::string(say("Checking the download (SHA-256) and unpacking it...", "Comprobando la descarga (SHA-256) y descomprimiéndola...")));
        r.back().progress = down && u.total ? (float)((double)u.done / (double)u.total) : 1.f, r.back().mark = theme().accent;
        note(r, "update.wait", say("You can leave this page or close the menu: the download goes on.",
                                   "Puedes salir de esta página o cerrar el menú: la descarga sigue."), k.dim);
        if (down) {
            action(r, "update.cancel", say("Cancel", "Cancelar"), []() { pc_update_cancel(); });
            r.back().arrow = false;
        }
        break;
    }
    case PcUpdate::Ready:
        header(r, "update.head", fmt(say("Version %s is ready", "La versión %s está lista"), u.version.c_str()));
        note(r, "update.ready", say("Downloaded and checked. It goes in when you close the game, which then opens again by itself.",
                                    "Descargada y comprobada. Se instala cuando cierras el juego, que después se vuelve a abrir solo."));
        r.back().mark = theme().accent;
        if (!s_update_close) {
            action(r, "update.close", say("Close the game and update now", "Cerrar el juego y actualizar ahora"), []() { s_update_close = true; });
            r.back().arrow = false;
        } else {
            note(r, "update.save", say("Save your hunt in the game first: the game closes at once.",
                                       "Guarda tu cacería en el juego antes: el juego se cierra en el acto."), theme().warn);
            action(r, "update.close.yes", say("Close and update", "Cerrar y actualizar"), []() { app_call_activity("updateNow"); });
            r.back().arrow = false;
            action(r, "update.close.no", say("Not yet", "Todavía no"), []() { s_update_close = false; });
            r.back().arrow = false;
        }
        break;
    case PcUpdate::Failed:
        header(r, "update.head", say("Not installed", "No se instaló"));
        note(r, "update.why", spanish() ? u.error_es : u.error_en, theme().warn);
        action(r, "update.again", say("Try again", "Reintentar"), []() { pc_update_start(); });
        r.back().arrow = false;
        break;
    }
    action(r, "update.back", tr("Back"), []() { pop(); });
    r.back().arrow = false;
}
