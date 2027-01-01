// The chat's texts: chat_text.h. Spanish follows the ports' rules (never the console maker's or the publisher's names).
#include "chat_text.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>

namespace chat {
namespace {
std::atomic<bool> g_es{false};
std::string fmt1(const char *f, const std::string &a) {
    char b[512];
    snprintf(b, sizeof b, f, a.c_str());
    return b;
}
}  // namespace

std::string game_title(const std::string &g) {
    return g == "mh4u" ? "MH4U" : g == "mh3u" ? "MH3U" : g == "mhxx" ? "MHXX" : g == "mhgen" ? "MHGen" : g == "mhgu" ? "MHGU" : "";
}
// The port's link is a room (MH4U, MH3U, MHXX and Generations: Azahar's rooms), not MHGU's hub
bool rooms_port() { return game() != "mhgu"; }
bool share_usable(const Line &l) {
    if (l.mine || l.system || l.share != (rooms_port() ? SHARE_ROOM : SHARE_KEY)) return false;
    std::string g = l.game;  // (Global: the game the line names; General: this one's; a friend's: their presence's)
    if (l.channel == FRIEND)
        for (const Person &p : people())
            if (p.id == l.peer) g = p.game;
    return g.empty() || g == game();
}

void set_spanish(bool on) { g_es = on; }
bool spanish() { return g_es; }

std::string explain(const std::string &coded) {
    if (coded.size() < 2 || coded[0] != '\x01') return coded;
    size_t end = coded.find('\x01', 1);
    std::string what = coded.substr(1, end == std::string::npos ? std::string::npos : end - 1);
    std::string arg = end == std::string::npos ? "" : coded.substr(end + 1);
    if (what == "wait") return fmt1(t("Not so fast: wait %s s.", "No tan rápido: espera %s s."), arg);
    if (what == "same") return t("You just said that.", "Acabas de decir eso.");
    if (what == "offline")
        return t("The online chat is not connected: turn it on, or wait until a relay answers.",
                 "El chat en línea no está conectado: actívalo, o espera a que responda un relé.");
    if (what == "away") return fmt1(t("%s is not online: private messages reach only a friend who is connected.",
                                      "%s no está en línea: los mensajes privados solo le llegan a un amigo conectado."), arg);
    if (what == "notyet") return fmt1(t("%s has not added you back yet: they get your request when they are online.",
                                        "%s todavía no te agregó: le llega tu solicitud cuando esté en línea."), arg);
    if (what == "nohub")
        return rooms_port() ? t("You are not in a room.", "No estás en una sala.") : t("You are not in a hub.", "No estás en una sala.");
    if (what == "hubchat")
        return rooms_port() ? t("The room chat is off: turn it on above to talk in the room.",
                                    "El chat de la sala está apagado: actívalo arriba para hablar en la sala.")
                                : t("The hub chat is off: turn it on above to talk in the hub.",
                                    "El chat de la sala está apagado: actívalo arriba para hablar en la sala.");
    if (what == "hubshare")
        return t("Everyone here is already with you: share it with a friend, or in Global or General.",
                 "Todos acá ya están contigo: compártelo con un amigo, o en Global o General.");
    if (what == "badcode")
        return t("That is not a friend code: 12 letters and digits, as XXXX-XXXX-XXXX.",
                 "Eso no es un código de amigo: 12 letras y números, como XXXX-XXXX-XXXX.");
    if (what == "yours") return t("That is your own code.", "Ese es tu propio código.");
    if (what == "already") return fmt1(t("%s is already your friend.", "%s ya es tu amigo."), arg);
    if (what == "silenced")
        return fmt1(t("%s sent too many lines and is silenced here for 5 minutes.",
                      "%s mandó demasiadas líneas y queda silenciado acá por 5 minutos."), arg);
    if (what == "request")
        return fmt1(t("%s added you as a friend. Accept in Friends to talk privately.",
                      "%s te agregó como amigo. Acepta en Amigos para hablar en privado."), arg);
    if (what == "added")
        return fmt1(t("%s was found online and added. You can talk once they add you back.",
                      "%s fue encontrado en línea y agregado. Pueden hablar cuando te agregue también."), arg);
    if (what == "accepted") return fmt1(t("%s added you back: you can talk privately now.", "%s te agregó también: ya pueden hablar en privado."), arg);
    return what;
}

std::string line_text(const Line &l) {
    if (l.system) return explain(l.text);
    std::string s = l.text;
    if (l.share == SHARE_KEY) {
        std::string what = fmt1(t("Matchmaking key %s", "Clave de emparejamiento %s"), l.share_b);
        if (!l.share_a.empty()) what += fmt1(t(", hub server %s", ", servidor de salas %s"), l.share_a);
        s += (s.empty() ? "" : " ") + std::string("[") + what + "]";
    } else if (l.share == SHARE_ROOM) {
        std::string what = fmt1(t("Room %s", "Sala %s"), l.share_a);
        if (!l.share_b.empty()) what += fmt1(t(", password %s", ", contraseña %s"), l.share_b);
        s += (s.empty() ? "" : " ") + std::string("[") + what + "]";
    }
    return s;
}

std::string channel_name(int channel) {
    switch (channel) {
    case GLOBAL: return t("Global", "Global");
    case GENERAL: return std::string(t("General", "General")) + " (" + game_title(game()) + ")";
    case HUB: return rooms_port() ? t("Room", "Sala") : t("Hub", "Sala");
    default: return t("Friends", "Amigos");
    }
}
std::string channel_help(int channel) {
    switch (channel) {
    case GLOBAL:
        return t("Everyone in the online chat, from every port (MHGU, MH4U, MH3U, MHXX and MHGen). Anyone can read it: never share anything private.",
                 "Todos los del chat en línea, de todos los ports (MHGU, MH4U, MH3U, MHXX y MHGen). Cualquiera puede leerlo: nunca compartas nada privado.");
    case GENERAL:
        return fmt1(t("Everyone in the online chat who plays %s. Anyone can read it.", "Todos los del chat en línea que juegan %s. Cualquiera puede leerlo."),
                    game_title(game()));
    case HUB:
        return rooms_port()
                   ? t("The room you are in: everyone in it reads it, emulator players too. It needs no online chat.",
                       "La sala en la que estás: la leen todos los que están en ella, también los de un emulador. No necesita el chat en línea.")
                   : t("The hub you are in: the hunters in it with this version read it. It travels with the hub itself and needs no online chat.",
                       "La sala en la que estás: la leen los cazadores que están en ella con esta versión. Viaja con la sala misma y no necesita el chat en línea.");
    default:
        return t("Only that friend can read it: it is encrypted on this device.", "Solo ese amigo puede leerlo: se cifra en este dispositivo.");
    }
}
std::string status_text(Status s, int up, int total) {
    char b[160];
    switch (s) {
    case ONLINE: snprintf(b, sizeof b, t("On, %d of %d relays", "Activo, %d de %d relés"), up, total); return b;
    case CONNECTING: return t("Connecting...", "Conectando...");
    case NO_RELAY: return t("No relay answers", "Ningún relé responde");
    case UNAVAILABLE: return t("Not on this system", "No en este sistema");
    default: return t("Off", "Apagado");
    }
}
std::string hub_chat_name() { return rooms_port() ? t("Room chat", "Chat de la sala") : t("Hub chat", "Chat de la sala"); }
std::string chat_state_text(Status s, int up, int total) {
    if (enabled() || !hub_chat()) return status_text(s, up, total);
    return rooms_port() ? t("Room chat only", "Solo el chat de la sala") : t("Hub chat only", "Solo el chat de la sala");
}
std::string ago(int64_t at) {
    int64_t d = (int64_t)std::time(nullptr) - at;
    char b[64];
    if (d < 60) return t("just now", "recién");
    if (d < 3600) snprintf(b, sizeof b, t("%d min ago", "hace %d min"), (int)(d / 60));
    else snprintf(b, sizeof b, t("%d h ago", "hace %d h"), (int)(d / 3600));
    return b;
}

// (1.2) Text for a font with no Japanese (the MHGU, MH4U and MH3U apps' own: Port::shown): hiragana and katakana
// (halfwidth too) as romaji, the fullwidth Latin letters and digits and the CJK punctuation as ASCII, the rest kept
// (the crossplay link's xpl_gu_fold_utf8 does the same for the MHGU game's names, whose font has that punctuation)
namespace {
static const char *const KANA_ROMAJI[86] = {
    "a", "a", "i", "i", "u", "u", "e", "e", "o", "o", "ka", "ga",
    "ki", "gi", "ku", "gu", "ke", "ge", "ko", "go", "sa", "za", "shi", "ji",
    "su", "zu", "se", "ze", "so", "zo", "ta", "da", "chi", "ji", "", "tsu",
    "zu", "te", "de", "to", "do", "na", "ni", "nu", "ne", "no", "ha", "ba",
    "pa", "hi", "bi", "pi", "fu", "bu", "pu", "he", "be", "pe", "ho", "bo",
    "po", "ma", "mi", "mu", "me", "mo", "ya", "ya", "yu", "yu", "yo", "yo",
    "ra", "ri", "ru", "re", "ro", "wa", "wa", "wi", "we", "wo", "n", "vu",
    "ka", "ke",
};
static const uint16_t HALF_KANA[56] = {
    0x30f2, 0x30a1, 0x30a3, 0x30a5, 0x30a7, 0x30a9, 0x30e3, 0x30e5, 0x30e7, 0x30c3,
    0x30fc, 0x30a2, 0x30a4, 0x30a6, 0x30a8, 0x30aa, 0x30ab, 0x30ad, 0x30af, 0x30b1,
    0x30b3, 0x30b5, 0x30b7, 0x30b9, 0x30bb, 0x30bd, 0x30bf, 0x30c1, 0x30c4, 0x30c6,
    0x30c8, 0x30ca, 0x30cb, 0x30cc, 0x30cd, 0x30ce, 0x30cf, 0x30d2, 0x30d5, 0x30d8,
    0x30db, 0x30de, 0x30df, 0x30e0, 0x30e1, 0x30e2, 0x30e4, 0x30e6, 0x30e8, 0x30e9,
    0x30ea, 0x30eb, 0x30ec, 0x30ed, 0x30ef, 0x30f3,
};
uint32_t u8_next(const char **s) {
    const uint8_t *p = (const uint8_t *)*s;
    uint32_t c = p[0];
    if (!c) return 0;
    const int n = c < 0x80 ? 0 : c >= 0xf0 && c < 0xf5 ? 3 : c >= 0xe0 && c < 0xf0 ? 2 : c >= 0xc2 && c < 0xe0 ? 1 : -1;
    if (n < 0) {
        *s = (const char *)(p + 1);
        return 0xfffd;
    }
    c = n == 0 ? c : n == 1 ? c & 0x1f : n == 2 ? c & 0x0f : c & 0x07;
    for (int i = 1; i <= n; i++) {
        if ((p[i] & 0xc0) != 0x80) {
            *s = (const char *)(p + i);
            return 0xfffd;
        }
        c = c << 6 | (p[i] & 0x3f);
    }
    *s = (const char *)(p + n + 1);
    return c;
}
}  // namespace
std::string fold_kana(const std::string &text) {
    std::string out;
    out.reserve(text.size() + 8);
    const char *s = text.c_str();
    const size_t NONE = (size_t)-1;
    size_t o = 0;
    auto put = [&](uint32_t c) {
        if (c >= 0xd800 && c < 0xe000) c = 0xfffd;
        if (c < 0x80) out += (char)c;
        else if (c < 0x800) out += (char)(0xc0 | c >> 6), out += (char)(0x80 | (c & 0x3f));
        else if (c < 0x10000) out += (char)(0xe0 | c >> 12), out += (char)(0x80 | (c >> 6 & 0x3f)), out += (char)(0x80 | (c & 0x3f));
        else
            out += (char)(0xf0 | c >> 18), out += (char)(0x80 | (c >> 12 & 0x3f)), out += (char)(0x80 | (c >> 6 & 0x3f)),
                out += (char)(0x80 | (c & 0x3f));
        o = out.size();
        return 1;
    };
    size_t kana_at = NONE;  // (where the last kana's romaji starts in out: a small kana after it changes its vowel)
    int sokuon = 0;         // (a small tsu: the next kana's first consonant doubled)
    for (uint32_t c; (c = u8_next(&s)) != 0;) {
        static const char *const vkana[4] = {"va", "vi", "ve", "vo"};
        if (c >= 0xff66 && c <= 0xff9d) c = HALF_KANA[c - 0xff66];  // (halfwidth katakana)
        const uint32_t h = c >= 0x30a1 && c <= 0x30f6 ? c - 0x60 : c;  // (katakana as hiragana)
        const int k = h >= 0x3041 && h <= 0x3096 ? (int)(h - 0x3041) : -1;
        const char *r = c >= 0x30f7 && c <= 0x30fa ? vkana[c - 0x30f7] : k >= 0 ? KANA_ROMAJI[k] : NULL;
        if (!r) {
            switch (c) {  // (the CJK punctuation: the apps' own fonts have none of it either)
            case 0x3000: c = ' '; break;
            case 0x3001: case 0xff64: c = ','; break;
            case 0x3002: case 0x30fb: case 0xff61: case 0xff65: c = '.'; break;
            case 0x300c: case 0x300d: case 0x300e: case 0x300f: case 0xff62: case 0xff63: c = '"'; break;
            case 0x3010: c = '['; break;
            case 0x3011: c = ']'; break;
            case 0x301c: c = '~'; break;
            case 0x30fc: c = '-'; break;
            default: break;
            }
            if (c == 0x30fc && kana_at != NONE) c = '-';  // (a long vowel after romaji)
            else if (c >= 0xff01 && c <= 0xff5e) c -= 0xfee0;  // (fullwidth ASCII)
            else if (c == 0xff62 || c == 0xff63) c += 0x300c - 0xff62;  // (halfwidth corner brackets: the font's 「」)
            else if (c == 0xff9e || c == 0xff9f) continue;  // (halfwidth sound marks)
            else if (c >= 0x10000) c = '?';  // (past the fonts' plane: emoji and the like)
            sokuon = 0, kana_at = c == '-' ? kana_at : NONE;
            if (!put(c)) break;
            continue;
        }
        if (k == 0x22) {  // (small tsu)
            sokuon = 1;
            continue;
        }
        const int small_y = k == 0x42 || k == 0x44 || k == 0x46, small_v = k == 0 || k == 2 || k == 4 || k == 6 || k == 8;
        if ((small_y || small_v) && kana_at != NONE && o > kana_at && strchr("aiueo", out[o - 1])) {
            out.pop_back(), o--;  // (the kana before: its vowel replaced - kya, sha, ju, fa, ti, che)
            const int sh = (o >= kana_at + 2 && out[o - 1] == 'h' && (out[o - 2] == 's' || out[o - 2] == 'c')) ||
                           (o >= kana_at + 1 && out[o - 1] == 'j');
            if (small_y && !sh && !put('y')) break;
            if (!put((uint32_t)(small_y ? r[1] : r[0]))) break;
            continue;
        }
        kana_at = o;
        if (sokuon && r[0] && !strchr("aiueon", r[0]) && !put((uint32_t)(r[0] == 'c' ? 't' : r[0]))) break;
        sokuon = 0;
        int full = 0;
        for (const char *t = r; *t; t++)
            if (!put((uint32_t)*t)) {
                full = 1;
                break;
            }
        if (full) break;
    }
    return out;
}

}  // namespace chat
