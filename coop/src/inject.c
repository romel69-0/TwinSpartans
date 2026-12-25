// Starts <port folder>\gow1.exe with a DLL in it: inject.exe <port folder> <dll>. Prints the process id. For tests.
#include <windows.h>
#include <stdio.h>
int wmain(int n, wchar_t** a) {
    wchar_t exe[1024], cmd[1100]; STARTUPINFOW si = {sizeof si}; PROCESS_INFORMATION pi; SIZE_T w; DWORD ok = 0;
    if (n < 3) return 2;
    swprintf(exe, 1024, L"%s\\gow1.exe", a[1]); swprintf(cmd, 1100, L"\"%s\"", exe);
    if (!CreateProcessW(exe, cmd, NULL, NULL, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW, NULL, a[1], &si, &pi)) { printf("cannot start %lu\n", GetLastError()); return 1; }
    size_t len = (wcslen(a[2]) + 1) * 2; void* m = VirtualAllocEx(pi.hProcess, NULL, len, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    WriteProcessMemory(pi.hProcess, m, a[2], len, &w);
    HANDLE t = CreateRemoteThread(pi.hProcess, NULL, 0, (LPTHREAD_START_ROUTINE)GetProcAddress(GetModuleHandleA("kernel32"), "LoadLibraryW"), m, 0, NULL);
    WaitForSingleObject(t, 20000); GetExitCodeThread(t, &ok);
    if (!ok) { TerminateProcess(pi.hProcess, 1); printf("the dll did not load\n"); return 1; }
    ResumeThread(pi.hThread); printf("%lu\n", pi.dwProcessId); return 0;
}
