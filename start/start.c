/* Land of the Dead.exe: the one program to start.
 * The first time it builds the game out of your own disc image (builder\build.py does that work), afterwards it starts it.
 *   (nothing)            play; without a finished game: build it, in a window that asks
 *   <image or folder>    build it from this copy
 *   --play               play, never build (for launchers)
 *   --prepare --game=..  build without a window and without questions, one "progress 0.4 text" line after the other (for launchers)
 * The game goes beside this file, or into the folder a launcher names in RECOMPLAUNCHER_DATA. */
#ifndef UNICODE
#define UNICODE
#endif
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <wchar.h>

#define LEN 1200
static wchar_t s_top[LEN], s_out[LEN], s_cmd[32768];
static int there(const wchar_t *d, const wchar_t *f) { wchar_t p[LEN + 80]; swprintf(p, LEN + 80, L"%ls\\%ls", d, f); return GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES; }
static int fail(const wchar_t *t, int show, int rc) { if (show) MessageBoxW(NULL, t, L"Land of the Dead", MB_ICONWARNING); else { fprintf(stderr, "%ls\n", t); fflush(stderr); } return rc; }

/* Starts a program and waits for it and for everything it starts: the game begins anew for every level. Closing this one closes them. */
static int run(const wchar_t *exe, const wchar_t *dir, DWORD flags, int pipes)
{
    STARTUPINFOW si = { sizeof si }; PROCESS_INFORMATION pi; JOBOBJECT_EXTENDED_LIMIT_INFORMATION li = {0}; JOBOBJECT_ASSOCIATE_COMPLETION_PORT ap;
    HANDLE job = CreateJobObjectW(NULL, NULL), port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 1), last; DWORD rc = 1; int in_job;
    li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE; SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof li);
    ap.CompletionKey = job; ap.CompletionPort = port; SetInformationJobObject(job, JobObjectAssociateCompletionPortInformation, &ap, sizeof ap);
    if (pipes) {
        int i; HANDLE *h[3] = { &si.hStdInput, &si.hStdOutput, &si.hStdError }; static const DWORD id[3] = { STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE };
        for (i = 0; i < 3; i++) { *h[i] = GetStdHandle(id[i]); if (*h[i] && *h[i] != INVALID_HANDLE_VALUE) SetHandleInformation(*h[i], HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT); }
        si.dwFlags = STARTF_USESTDHANDLES;
    }
    if (!CreateProcessW(exe, s_cmd, NULL, NULL, pipes, flags | CREATE_SUSPENDED, NULL, dir, &si, &pi)) return fail(L"A part of this folder is missing or was blocked. Please unpack the whole download again.", !pipes, 21);
    in_job = AssignProcessToJobObject(job, pi.hProcess); AllowSetForegroundWindow(pi.dwProcessId); ResumeThread(pi.hThread); CloseHandle(pi.hThread); last = pi.hProcess;
    if (in_job) {
        DWORD what; ULONG_PTR key; LPOVERLAPPED id;
        while (GetQueuedCompletionStatus(port, &what, &key, &id, INFINITE)) {
            if (what == JOB_OBJECT_MSG_ACTIVE_PROCESS_ZERO) break;
            if (what == JOB_OBJECT_MSG_NEW_PROCESS && !pipes && !(flags & CREATE_NEW_CONSOLE)) { HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)(ULONG_PTR)id); if (h) { CloseHandle(last); last = h; } }
        }
    }
    WaitForSingleObject(last, INFINITE); GetExitCodeProcess(last, &rc); return (int)rc;
}

static int build(const wchar_t *args, int quiet)
{
    wchar_t py[LEN];
    swprintf(py, LEN, L"%ls\\builder\\python\\python.exe", s_top); swprintf(s_cmd, 32768, L"\"%ls\" -s -B \"%ls\\builder\\build.py\" %ls%ls", py, s_top, quiet ? L"" : L"--window ", args);
    SetEnvironmentVariableW(L"PYTHONHOME", NULL); SetEnvironmentVariableW(L"PYTHONPATH", NULL); SetEnvironmentVariableW(L"PYTHONIOENCODING", quiet ? L"utf-8" : NULL);
    return run(py, s_top, quiet ? CREATE_NO_WINDOW : CREATE_NEW_CONSOLE, quiet);
}

static int play(void)
{
    wchar_t exe[LEN], a[LEN], b[LEN]; int i;
    swprintf(a, LEN, L"%ls\\logs", s_out); CreateDirectoryW(a, NULL);       /* the last four evenings */
    for (i = 3; i > 0; i--) {
        if (i > 1) swprintf(a, LEN, L"%ls\\logs\\land-of-the-dead.%d.log", s_out, i - 1); else swprintf(a, LEN, L"%ls\\logs\\land-of-the-dead.log", s_out);
        swprintf(b, LEN, L"%ls\\logs\\land-of-the-dead.%d.log", s_out, i); MoveFileExW(a, b, MOVEFILE_REPLACE_EXISTING);
    }
    SetEnvironmentVariableW(L"LOTD_LOG", L"logs\\land-of-the-dead.log");
    swprintf(exe, LEN, L"%ls\\Land of the Dead.exe", s_out); swprintf(s_cmd, 32768, L"\"%ls\"", exe); return run(exe, s_out, 0, 0);
}

int WINAPI wWinMain(HINSTANCE me, HINSTANCE prev, PWSTR line, int show)
{
    int n, i, prepare = 0, only_play = 0, copy = 0; wchar_t **v = CommandLineToArgvW(GetCommandLineW(), &n), *e; DWORD k; (void)me; (void)prev; (void)show;
    k = GetModuleFileNameW(NULL, s_top, LEN); if (!k || k >= LEN - 200 || !(e = wcsrchr(s_top, L'\\'))) return fail(L"Please move this folder to a shorter path.", 1, 21); *e = 0;
    k = GetEnvironmentVariableW(L"RECOMPLAUNCHER_DATA", s_out, LEN - 200); if (!k || k >= LEN - 200) wcscpy(s_out, s_top); wcscat(s_out, L"\\Land of the Dead");
    for (i = 1; i < n; i++) { if (!wcscmp(v[i], L"--prepare")) prepare = 1; else if (!wcscmp(v[i], L"--play")) only_play = 1; else if (wcsncmp(v[i], L"--", 2)) copy = 1; }
    if (prepare) return build(line, 1);
    if (!copy && there(s_out, L"Land of the Dead.exe") && there(s_out, L"built.txt")) return play();
    if (only_play) return fail(L"The game is not built yet.", 0, 20);
    return build(copy ? line : L"", 0);
}
