#include <windows.h>
#include <tlhelp32.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static DWORD find_process(const char *name) {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return 0;
    PROCESSENTRY32 entry;
    memset(&entry, 0, sizeof(entry));
    entry.dwSize = sizeof(entry);
    if (!Process32First(snapshot, &entry)) {
        CloseHandle(snapshot);
        return 0;
    }
    DWORD match = 0;
    do {
        if (_stricmp(entry.szExeFile, name) == 0) {
            if (match != 0) {
                CloseHandle(snapshot);
                return 0;
            }
            match = entry.th32ProcessID;
        }
    } while (Process32Next(snapshot, &entry));
    CloseHandle(snapshot);
    return match;
}

int main(int argc, char **argv) {
    if (argc == 3 && strcmp(argv[1], "--event") == 0) {
        HANDLE event = OpenEventA(EVENT_MODIFY_STATE, FALSE, argv[2]);
        if (event == NULL)
            return 8;
        const BOOL signaled = SetEvent(event);
        CloseHandle(event);
        return signaled ? 0 : 9;
    }
    if (argc != 3) {
        fprintf(stderr, "usage: %s <pid> <dll-path> | --event <name>\n", argv[0]);
        return 2;
    }
    char *end;
    DWORD pid = (DWORD)strtoul(argv[1], &end, 10);
    if (end == argv[1] || *end != '\0')
        pid = find_process(argv[1]);
    if (pid == 0)
        return 7;
    HANDLE process = OpenProcess(
        PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
        PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
        FALSE, pid);
    if (process == NULL)
        return 3;

    const SIZE_T path_size = strlen(argv[2]) + 1;
    void *remote_path = VirtualAllocEx(
        process, NULL, path_size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (remote_path == NULL ||
        !WriteProcessMemory(process, remote_path, argv[2], path_size, NULL)) {
        CloseHandle(process);
        return 4;
    }
    FARPROC load_library = GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "LoadLibraryA");
    HANDLE thread = CreateRemoteThread(
        process, NULL, 0, (LPTHREAD_START_ROUTINE)load_library,
        remote_path, 0, NULL);
    if (thread == NULL) {
        VirtualFreeEx(process, remote_path, 0, MEM_RELEASE);
        CloseHandle(process);
        return 5;
    }
    WaitForSingleObject(thread, INFINITE);
    DWORD module = 0;
    GetExitCodeThread(thread, &module);
    CloseHandle(thread);
    VirtualFreeEx(process, remote_path, 0, MEM_RELEASE);
    CloseHandle(process);
    return module == 0 ? 6 : 0;
}
