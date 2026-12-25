/*
 * BENCtagger - native open and save dialogs.
 * See tg_filedlg.h for why this is three platform cases and not a library.
 */

/* popen/pclose are POSIX, and the C++ standard alone does not declare them.
 * Only the zenity/kdialog case runs a program now - macOS calls its panels
 * directly from tg_filedlg_mac.mm - so this is for that case alone. */
#if !defined(_WIN32) && !defined(__APPLE__)
#define _POSIX_C_SOURCE 200809L
#endif

#include "tg_filedlg.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

using std::memset;
using std::snprintf;
using std::strlen;

/* ------------------------------------------------------------------ */
#if defined(_WIN32)

/* windows.h first, and not alphabetically. commdlg.h does not include it and
 * cannot stand alone: on its own it pulls in prsht.h, which uses UINT,
 * CALLBACK and LPCDLGTEMPLATE before anything has defined them, and the
 * compiler reports a hundred errors inside the system headers with nothing
 * pointing at the include order that caused them. Sorting these two lines is
 * enough to break the Windows build. */
#include <windows.h>

#include <commdlg.h>
#include <shellapi.h>
#include <shobjidl.h>

void tg_attach_console(void)
{
    /* Only when standard output has nowhere to go.
     *
     * If it is already a pipe or a file - `benctagger --timing > out.txt`, or
     * anything that captured this program's output, which is what a CI runner
     * does - then writing works and there is nothing to fix. Attaching a
     * console and pointing stdout at it in that case does the opposite of the
     * intent: it takes the output away from whoever asked for it and puts it
     * on a screen nobody is reading. Which is exactly what the first version
     * of this did, and why a CI run printed nothing at all.
     */
    const HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (h && h != INVALID_HANDLE_VALUE && GetFileType(h) != FILE_TYPE_UNKNOWN) return;

    if (!AttachConsole(ATTACH_PARENT_PROCESS)) return;

    FILE *f = nullptr;
    if (freopen_s(&f, "CONOUT$", "w", stdout) != 0) { /* nothing to be done */ }
    if (freopen_s(&f, "CONOUT$", "w", stderr) != 0) { /* nor here */ }
}

static std::wstring wide(const char *s)
{
    if (!s || !*s) return L"";
    const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    std::wstring w((size_t)(n > 0 ? n : 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, &w[0], n);
    w.resize(wcslen(w.c_str()));
    return w;
}

static int narrow(const wchar_t *w, char *out, size_t cap)
{
    return WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, nullptr, nullptr) > 0;
}

/* The filter is a run of NUL-terminated strings ending in a second NUL.
 * "mp3 flac" becomes "*.mp3;*.flac". */
static std::wstring build_filter(const char *desc, const char *exts)
{
    std::wstring pattern, e = wide(exts);
    size_t at = 0;
    while (at < e.size()) {
        size_t end = e.find(L' ', at);
        if (end == std::wstring::npos) end = e.size();
        if (end > at) pattern += (pattern.empty() ? L"*." : L";*.") + e.substr(at, end - at);
        at = end + 1;
    }
    std::wstring f = wide(desc);
    f += L'\0';
    f += pattern;
    f += L'\0';
    f += L"All files (*.*)";
    f += L'\0';
    f += L"*.*";
    f += L'\0';
    f += L'\0';
    return f;
}

static int run_dialog(void *owner, const char *title, const char *startDir, const char *name,
                      const char *filterDesc, const char *exts, bool save, char *out, size_t cap)
{
    if (!out || cap < 2) return TG_DLG_CANCELLED;
    static wchar_t file[32768];
    const std::wstring filter = build_filter(filterDesc, exts), t = wide(title), dir = wide(startDir),
                       ext = wide(exts), given = wide(name);
    wcsncpy(file, given.c_str(), 32767);

    OPENFILENAMEW ofn;
    std::memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = (HWND)owner;
    ofn.lpstrFilter = filter.c_str();
    ofn.lpstrFile = file;
    ofn.nMaxFile = 32768;
    ofn.lpstrTitle = t.c_str();
    ofn.lpstrInitialDir = dir.empty() ? nullptr : dir.c_str();
    /* NOCHANGEDIR because a file dialog that moves the process's working
     * directory turns every later relative path into a different path. */
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
    if (save) {
        ofn.lpstrDefExt = ext.c_str();
        ofn.Flags |= OFN_OVERWRITEPROMPT;
    } else {
        ofn.Flags |= OFN_FILEMUSTEXIST;
    }
    if (!(save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn))) return TG_DLG_CANCELLED;
    return narrow(file, out, cap) ? TG_DLG_OK : TG_DLG_CANCELLED;
}

void tg_utf8_args(int *argc, char ***argv)
{
    int n = 0;
    wchar_t **w = CommandLineToArgvW(GetCommandLineW(), &n);
    if (!w) return;
    char **out = (char **)std::calloc((size_t)n + 1, sizeof *out);
    for (int i = 0; i < n; i++) {
        const size_t cap = wcslen(w[i]) * 4 + 1;
        out[i] = (char *)std::calloc(cap, 1);
        narrow(w[i], out[i], cap);
    }
    LocalFree(w);
    *argc = n;
    *argv = out;   /* for as long as the program runs */
}

int tg_open_dialog(void *owner, const char *title, const char *startDir, const char *filterDesc,
                   const char *exts, int multiple, char *out, size_t cap)
{
    (void)multiple;
    return run_dialog(owner, title, startDir, "", filterDesc, exts, false, out, cap);
}

int tg_folder_dialog(void *owner, const char *title, const char *startDir, char *out, size_t cap)
{
    if (!out || cap < 2) return TG_DLG_CANCELLED;
    int rc = TG_DLG_UNAVAILABLE;
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    IFileOpenDialog *d = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IFileOpenDialog, (void **)&d))) {
        rc = TG_DLG_CANCELLED;
        DWORD how = 0;
        d->GetOptions(&how);
        d->SetOptions(how | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR);
        d->SetTitle(wide(title).c_str());
        IShellItem *at = nullptr;
        const std::wstring dir = wide(startDir);
        if (dir.size() > 1 && SUCCEEDED(SHCreateItemFromParsingName(dir.c_str(), nullptr, IID_IShellItem, (void **)&at))) {
            d->SetFolder(at);
            at->Release();
        }
        IShellItem *got = nullptr;
        PWSTR name = nullptr;
        if (d->Show((HWND)owner) == S_OK && SUCCEEDED(d->GetResult(&got))) {
            if (SUCCEEDED(got->GetDisplayName(SIGDN_FILESYSPATH, &name))) {
                if (narrow(name, out, cap)) rc = TG_DLG_OK;
                CoTaskMemFree(name);
            }
            got->Release();
        }
        d->Release();
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return rc;
}

int tg_save_dialog(void *owner, const char *title, const char *defaultName, const char *filterDesc,
                   const char *ext, char *out, size_t cap)
{
    return run_dialog(owner, title, nullptr, defaultName, filterDesc, ext, true, out, cap);
}

/* ------------------------------------------------------------------ */
#else

/* Nothing to do: a terminal-launched program on these systems already has
 * standard output going somewhere. */
void tg_attach_console(void) {}
void tg_utf8_args(int *, char ***) {}

/* ------------------------------------------------------------------ */
#if !defined(__APPLE__)

/* Everything the command printed, up to `cap`. Returns 0 when the command
 * could not be run or printed nothing - which for these dialogs means
 * cancelled. */
static int read_all(const char *cmd, char *out, size_t cap)
{
    FILE *p = popen(cmd, "r");
    if (!p) return 0;

    size_t n = 0;
    int c;
    while ((c = fgetc(p)) != EOF && n + 1 < cap) out[n++] = (char)c;
    out[n] = 0;
    pclose(p);

    while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r')) out[--n] = '\0';
    return n > 0;
}

static int have(const char *tool)
{
    char cmd[64];
    snprintf(cmd, sizeof cmd, "command -v %s >/dev/null 2>&1", tool);
    return std::system(cmd) == 0;
}

/* One shell word, whatever is in it. */
static std::string quote(const std::string &s)
{
    std::string q = "'";
    for (char c : s) q += c == '\'' ? std::string("'\\''") : std::string(1, c);
    return q + "'";
}

/* "mp3 flac" -> "*.mp3 *.MP3 *.flac *.FLAC". Both cases, because these
 * filters mind and the names on people's disks do not. */
static std::string patterns(const char *exts)
{
    std::string out, up, low;
    for (const char *s = exts;; s++) {
        if (*s && *s != ' ') {
            low += *s;
            up += (char)(*s >= 'a' && *s <= 'z' ? *s - 32 : *s);
            continue;
        }
        if (!low.empty()) out += (out.empty() ? "*." : " *.") + low + " *." + up;
        low.clear();
        up.clear();
        if (!*s) return out;
    }
}

int tg_open_dialog(void *owner, const char *title, const char *startDir, const char *filterDesc,
                   const char *exts, int multiple, char *out, size_t cap)
{
    (void)owner; /* X11 parents these dialogs itself */
    if (!out || cap < 2) return TG_DLG_CANCELLED;
    const std::string dir = startDir && *startDir ? startDir : ".";
    std::string cmd;
    if (have("zenity"))
        cmd = "zenity --file-selection " + std::string(multiple ? "--multiple --separator='\n' " : "") +
              "--title=" + quote(title) + " --filename=" + quote(dir + "/") +
              " --file-filter=" + quote(std::string(filterDesc) + " | " + patterns(exts)) +
              " --file-filter='All files | *' 2>/dev/null";
    else if (have("kdialog"))
        cmd = "kdialog --title " + quote(title) +
              (multiple ? " --multiple --separate-output" : "") + " --getopenfilename " + quote(dir) +
              " " + quote(patterns(exts) + "|" + filterDesc) + " 2>/dev/null";
    else
        return TG_DLG_UNAVAILABLE;
    return read_all(cmd.c_str(), out, cap) ? TG_DLG_OK : TG_DLG_CANCELLED;
}

int tg_folder_dialog(void *owner, const char *title, const char *startDir, char *out, size_t cap)
{
    (void)owner;
    if (!out || cap < 2) return TG_DLG_CANCELLED;
    const std::string dir = startDir && *startDir ? startDir : ".";
    std::string cmd;
    if (have("zenity"))
        cmd = "zenity --file-selection --directory --title=" + quote(title) + " --filename=" + quote(dir + "/") + " 2>/dev/null";
    else if (have("kdialog"))
        cmd = "kdialog --title " + quote(title) + " --getexistingdirectory " + quote(dir) + " 2>/dev/null";
    else
        return TG_DLG_UNAVAILABLE;
    return read_all(cmd.c_str(), out, cap) ? TG_DLG_OK : TG_DLG_CANCELLED;
}

int tg_save_dialog(void *owner, const char *title, const char *defaultName, const char *filterDesc,
                   const char *ext, char *out, size_t cap)
{
    (void)owner;
    if (!out || cap < 2) return TG_DLG_CANCELLED;
    const std::string name = defaultName ? defaultName : "";
    std::string cmd;
    if (have("zenity"))
        cmd = "zenity --file-selection --save --confirm-overwrite --title=" + quote(title) +
              " --filename=" + quote(name) +
              " --file-filter=" + quote(std::string(filterDesc) + " | " + patterns(ext)) +
              " --file-filter='All files | *' 2>/dev/null";
    else if (have("kdialog"))
        cmd = "kdialog --title " + quote(title) + " --getsavefilename " + quote(name) + " " +
              quote(patterns(ext) + "|" + filterDesc) + " 2>/dev/null";
    else
        return TG_DLG_UNAVAILABLE;
    return read_all(cmd.c_str(), out, cap) ? TG_DLG_OK : TG_DLG_CANCELLED;
}

#endif /* !__APPLE__ - the panels are in tg_filedlg_mac.mm */

#endif /* !_WIN32 */
