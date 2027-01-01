// <NAME>-updater.exe: the in-app update's helper on PC (1.2), the same file in the PC programs of MHGU, MHXX, MH4U and
// MH3U (pc_update.h). The program starts a copy of it, from <home>/update, with the plan it wrote there, and ends:
//
//   pid=<the program's>   from=<the new version's folder>   to=<the program's folder>   run=<MH4U.exe>
//   version=<1.2>   result=<update_result.txt>   log=<update_log.txt>   file=<a path in the zip's top folder>...
//
// It waits for the program to end (at most 2 minutes), then for each file: the old one moved aside into
// <to>/update_backup (keeping its path), the new one copied in. Only the zip's files, each path checked again as the
// program did (path_ok: never a save, a setting, a mod, the game code a player made or anything else of theirs). On any
// failure every file is put back as it was. Either way it opens the program again and writes the result ("ok <version>",
// or "failed" and why) for its next start, which says it and deletes update/ and update_backup/. No console window, no
// installer: Windows' own file functions, as the user the program ran as.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define MAX_FILES 4096

static FILE *g_log;
static wchar_t g_result[MAX_PATH * 2];

static void say(const char *fmt, const wchar_t *w) {
    if (!g_log) return;
    char u[2048] = "";
    if (w) WideCharToMultiByte(CP_UTF8, 0, w, -1, u, sizeof u, NULL, NULL);
    fprintf(g_log, fmt, u);
    fputc('\n', g_log);
    fflush(g_log);
}

static wchar_t *wide(const char *s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = (wchar_t *)calloc((size_t)n + 1, sizeof *w);
    if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    for (wchar_t *p = w; p && *p; ++p)
        if (*p == L'/') *p = L'\\';
    return w;
}

// The same rules as pc_update.cpp's pc_update_path_ok (a path inside the zip's top folder, '/' between its parts)
static int path_ok(const char *rel) {
    static const char *const theirs[] = {"user", "game", "data", "save", "saves", "save_backups", "backups", "sdmc", "mods",
                                         "textures", "builder", "update", "update_backup", "cache", "logs", "profiles",
                                         "layout profiles", "screenshots", "pictures", "gpu_drivers", "shader_cache",
                                         "sysdata", "nand", "extdata"};
    static const char *const files[] = {"game_folder.txt", "save_folder.txt", "notices.txt", "notices_notes.txt",
                                        "update_result.txt", "update_log.txt", "launch.txt"};
    size_t n = strlen(rel);
    if (n == 0 || n > 400 || rel[0] == '/' || rel[n - 1] == '/' || strpbrk(rel, "\\:*?\"<>|")) return 0;
    char low[512];
    for (size_t i = 0; i <= n; ++i) {
        unsigned char c = (unsigned char)rel[i];
        if (c && c < 0x20) return 0;
        low[i] = (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
    }
    int parts = 0;
    const char *leaf = low;
    for (const char *p = low;; ++p) {  // (each part: not empty, not . or .., not ending with a dot or a space)
        const char *start = p;
        while (*p && *p != '/') ++p;
        size_t len = (size_t)(p - start);
        if (len == 0 || (len == 1 && start[0] == '.') || (len == 2 && start[0] == '.' && start[1] == '.') ||
            start[len - 1] == '.' || start[len - 1] == ' ')
            return 0;
        ++parts, leaf = start;
        if (!*p) break;
    }
    if (parts > 1)
        for (size_t i = 0; i < sizeof theirs / sizeof *theirs; ++i) {
            size_t t = strlen(theirs[i]);
            if (!strncmp(low, theirs[i], t) && low[t] == '/') return 0;
        }
    size_t ln = strlen(leaf);
#define ENDS(s) (ln >= sizeof(s) - 1 && !strcmp(leaf + ln - (sizeof(s) - 1), s))
    if (ENDS(".ini") || (!strncmp(leaf, "log", 3) && ENDS(".txt"))) return 0;
    for (size_t i = 0; i < sizeof files / sizeof *files; ++i)
        if (!strcmp(leaf, files[i])) return 0;
    if (!strncmp(leaf, "mhgugame", 8) || strstr(leaf, "_code_native")) return 0;
    if (parts == 1 && ln > 5 && !strncmp(leaf, "mh", 2) && leaf[4] == '_' && (ENDS(".dll") || ENDS(".id"))) return 0;
#undef ENDS
    return 1;
}

static void make_parents(const wchar_t *file) {  // (the folders above `file`, made when missing)
    wchar_t d[MAX_PATH * 2];
    wcsncpy(d, file, MAX_PATH * 2 - 1);
    d[MAX_PATH * 2 - 1] = 0;
    for (wchar_t *p = d + 3; *p; ++p)
        if (*p == L'\\') {
            *p = 0;
            CreateDirectoryW(d, NULL);
            *p = L'\\';
        }
}

static void delete_tree(const wchar_t *dir) {
    wchar_t pat[MAX_PATH * 2];
    _snwprintf(pat, MAX_PATH * 2, L"%ls\\*", dir);
    WIN32_FIND_DATAW f;
    HANDLE h = FindFirstFileW(pat, &f);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(f.cFileName, L".") || !wcscmp(f.cFileName, L"..")) continue;
            wchar_t sub[MAX_PATH * 2];
            _snwprintf(sub, MAX_PATH * 2, L"%ls\\%ls", dir, f.cFileName);
            if ((f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(f.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) delete_tree(sub);
            else if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) RemoveDirectoryW(sub);
            else SetFileAttributesW(sub, FILE_ATTRIBUTE_NORMAL), DeleteFileW(sub);
        } while (FindNextFileW(h, &f));
        FindClose(h);
    }
    RemoveDirectoryW(dir);
}

// A file moved or copied, a few tries apart (the program's files can stay locked for a moment after it ends)
static BOOL move_retry(const wchar_t *from, const wchar_t *to) {
    for (int i = 0; i < 25; ++i) {
        if (MoveFileExW(from, to, MOVEFILE_REPLACE_EXISTING)) return TRUE;
        Sleep(200);
    }
    return FALSE;
}
static BOOL copy_retry(const wchar_t *from, const wchar_t *to) {
    for (int i = 0; i < 25; ++i) {
        if (CopyFileW(from, to, FALSE)) return TRUE;
        Sleep(200);
    }
    return FALSE;
}

// update_result.txt: "ok <version>", or "failed" and on the next line what failed as "<code> <the file>" (timeout, path,
// missing, busy, write: the program says it in the player's language, pc_updates.cpp)
static void write_result(const char *first, const char *code, const wchar_t *file) {
    FILE *f = _wfopen(g_result, L"wb");
    if (!f) return;
    char u[1024] = "";
    if (file) WideCharToMultiByte(CP_UTF8, 0, file, -1, u, sizeof u, NULL, NULL);
    fprintf(f, "%s\n%s%s%s\n", first, code ? code : "", code && *u ? " " : "", u);
    fclose(f);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR line, int show) {
    (void)inst, (void)prev, (void)line, (void)show;
    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv || argc < 2) return 2;
    FILE *pf = _wfopen(argv[1], L"rb");
    if (!pf) return 2;
    static char text[1 << 20];
    size_t n = fread(text, 1, sizeof text - 1, pf);
    fclose(pf);
    text[n] = 0;
    // the plan
    DWORD pid = 0;
    wchar_t *from = NULL, *to = NULL, *run = NULL, *result = NULL, *log = NULL;
    char version[64] = "";
    static char *files[MAX_FILES];
    int count = 0;
    for (char *l = strtok(text, "\r\n"); l; l = strtok(NULL, "\r\n")) {
        if (!strncmp(l, "pid=", 4)) pid = (DWORD)strtoul(l + 4, NULL, 10);
        else if (!strncmp(l, "from=", 5)) from = wide(l + 5);
        else if (!strncmp(l, "to=", 3)) to = wide(l + 3);
        else if (!strncmp(l, "run=", 4)) run = wide(l + 4);
        else if (!strncmp(l, "result=", 7)) result = wide(l + 7);
        else if (!strncmp(l, "log=", 4)) log = wide(l + 4);
        else if (!strncmp(l, "version=", 8)) snprintf(version, sizeof version, "%s", l + 8);
        else if (!strncmp(l, "file=", 5) && count < MAX_FILES) files[count++] = l + 5;
    }
    if (!from || !to || !run || !result || count == 0) return 2;
    wcsncpy(g_result, result, MAX_PATH * 2 - 1);
    if (log) g_log = _wfopen(log, L"wb");
    say("the update to %s", wide(version)), say("  from %s", from), say("  to %s", to);

    // 1. the program ends (it started this and closes right after)
    if (pid) {
        HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, pid);
        if (p) {
            DWORD w = WaitForSingleObject(p, 120000);
            CloseHandle(p);
            if (w == WAIT_TIMEOUT) {
                say("the program didn't end in 2 minutes: nothing changed", NULL);
                write_result("failed", "timeout", NULL);
                return 1;
            }
        }
        Sleep(300);
    }

    // 2. each file: the old one aside, the new one in
    wchar_t backup[MAX_PATH * 2];
    _snwprintf(backup, MAX_PATH * 2, L"%ls\\update_backup", to);
    delete_tree(backup);
    CreateDirectoryW(backup, NULL);
    static unsigned char had[MAX_FILES], put[MAX_FILES];
    wchar_t why[600] = L"", what[MAX_PATH * 2] = L"";
    const char *code = "";
    int i = 0;
    for (; i < count; ++i) {
        if (!path_ok(files[i])) {
            _snwprintf(why, 600, L"a path the update may not write: %hs", files[i]);
            code = "path", MultiByteToWideChar(CP_UTF8, 0, files[i], -1, what, MAX_PATH * 2);
            break;
        }
        wchar_t *rel = wide(files[i]);
        wchar_t src[MAX_PATH * 2], dst[MAX_PATH * 2], bak[MAX_PATH * 2];
        _snwprintf(src, MAX_PATH * 2, L"%ls\\%ls", from, rel);
        _snwprintf(dst, MAX_PATH * 2, L"%ls\\%ls", to, rel);
        _snwprintf(bak, MAX_PATH * 2, L"%ls\\%ls", backup, rel);
        free(rel);
        if (GetFileAttributesW(src) == INVALID_FILE_ATTRIBUTES) {
            _snwprintf(why, 600, L"the new file is missing: %ls", src);
            code = "missing", wcsncpy(what, src, MAX_PATH * 2 - 1);
            break;
        }
        make_parents(dst);
        if (GetFileAttributesW(dst) != INVALID_FILE_ATTRIBUTES) {
            make_parents(bak);
            if (!move_retry(dst, bak)) {
                _snwprintf(why, 600, L"%ls can't be moved aside (error %lu: is it open?)", dst, GetLastError());
                code = "busy", wcsncpy(what, dst, MAX_PATH * 2 - 1);
                break;
            }
            had[i] = 1;
        }
        if (!copy_retry(src, dst)) {
            _snwprintf(why, 600, L"%ls can't be written (error %lu)", dst, GetLastError());
            code = "write", wcsncpy(what, dst, MAX_PATH * 2 - 1);
            if (had[i]) move_retry(bak, dst), had[i] = 0;
            break;
        }
        put[i] = 1;
    }

    // 3. a failure: every file back as it was
    if (i < count) {
        say("failed: %s", why);
        for (int j = i; j >= 0; --j) {
            if (j >= count) continue;
            wchar_t *rel = wide(files[j]);
            wchar_t dst[MAX_PATH * 2], bak[MAX_PATH * 2];
            _snwprintf(dst, MAX_PATH * 2, L"%ls\\%ls", to, rel);
            _snwprintf(bak, MAX_PATH * 2, L"%ls\\%ls", backup, rel);
            free(rel);
            if (put[j] && !had[j]) DeleteFileW(dst);
            if (had[j] && !move_retry(bak, dst)) say("  COULD NOT PUT BACK %s", dst);
        }
        say("every file put back as it was", NULL);
        write_result("failed", code, what);
    } else {
        wchar_t done[64];
        _snwprintf(done, 64, L"%d", count);
        say("done: %s files in place", done);
        char ok[96];
        snprintf(ok, sizeof ok, "ok %s", version);
        write_result(ok, NULL, NULL);
    }

    // 4. the program again (the old one after a failure, the new one otherwise)
    wchar_t exe[MAX_PATH * 2], cmd[MAX_PATH * 2 + 4];
    _snwprintf(exe, MAX_PATH * 2, L"%ls\\%ls", to, run);
    _snwprintf(cmd, MAX_PATH * 2 + 4, L"\"%ls\"", exe);
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si), si.cb = sizeof si;
    if (CreateProcessW(exe, cmd, NULL, NULL, FALSE, 0, NULL, to, &si, &pi)) {
        say("started again: %s", exe);
        CloseHandle(pi.hThread), CloseHandle(pi.hProcess);
    } else {
        say("couldn't start %s again", exe);
    }
    if (g_log) fclose(g_log);
    return i < count ? 1 : 0;
}
