// main.cpp
#include <Logger.hpp>
#include <Windows.h>
#include <TlHelp32.h>
#include <conio.h>
#include <cstdio>
#include <cstring>
#include "../Cheat/Game/IpcLog.hpp"

static const char* PROCESS = "Pixel Gun 3D.exe";
#ifdef _DEBUG
static const char* DLL_NAME = "Nova Client-Debug.dll";
#else
static const char* DLL_NAME = "Nova Client-Release.dll";
#endif

static const DWORD READY_AGE_MS = 15000;   // minimum process age before injecting
static const DWORD READY_TIMEOUT_MS = 120000;  // hard cap on the whole wait after the process appeared

// Confirmed present in this build via System Informer.
static const char* RUNTIME_MODULE = "GameAssembly.dll";

static bool fileExists(const char* filePath) {
    return GetFileAttributesA(filePath) != INVALID_FILE_ATTRIBUTES;
}

static void launchGame() {
    Logger::Info("Launching Pixel Gun 3D via Steam...");
    ShellExecuteA(nullptr, "open", "Steam://rungameid/2524890", nullptr, nullptr, SW_SHOWNORMAL);
}

static bool injectDLL(const char* processName, const char* dllPath) {
    HANDLE hSnapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS | TH32CS_SNAPTHREAD, 0);
    if (hSnapshot == INVALID_HANDLE_VALUE) return false;

    PROCESSENTRY32 pe{ sizeof(pe) };
    THREADENTRY32 te{ sizeof(te) };
    DWORD processId = 0;
    DWORD threadId = 0;

    if (Process32First(hSnapshot, &pe)) {
        do {
            if (_stricmp(pe.szExeFile, processName) == 0) {
                processId = pe.th32ProcessID;
                break;
            }
        } while (Process32Next(hSnapshot, &pe));
    }

    if (processId == 0) {
        CloseHandle(hSnapshot);
        return false;
    }

    if (Thread32First(hSnapshot, &te)) {
        do {
            if (te.th32OwnerProcessID == processId) {
                threadId = te.th32ThreadID;
                break;
            }
        } while (Thread32Next(hSnapshot, &te));
    }

    CloseHandle(hSnapshot);

    if (threadId == 0) return false;

    HANDLE hProcess = OpenProcess(PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_QUERY_INFORMATION, FALSE, processId);
    if (!hProcess) return false;

    LPVOID pDllPath = VirtualAllocEx(hProcess, nullptr, strlen(dllPath) + 1, MEM_COMMIT, PAGE_READWRITE);
    if (!pDllPath) {
        CloseHandle(hProcess);
        return false;
    }

    if (!WriteProcessMemory(hProcess, pDllPath, dllPath, strlen(dllPath) + 1, nullptr)) {
        VirtualFreeEx(hProcess, pDllPath, 0, MEM_RELEASE);
        CloseHandle(hProcess);
        return false;
    }

    LPTHREAD_START_ROUTINE loadLibraryAddr = reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(GetModuleHandleA("Kernel32.dll"), "LoadLibraryA"));
    if (!loadLibraryAddr) {
        VirtualFreeEx(hProcess, pDllPath, 0, MEM_RELEASE);
        CloseHandle(hProcess);
        return false;
    }

    HANDLE hThread = OpenThread(THREAD_SET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, threadId);
    if (!hThread) {
        VirtualFreeEx(hProcess, pDllPath, 0, MEM_RELEASE);
        CloseHandle(hProcess);
        return false;
    }

    if (QueueUserAPC(reinterpret_cast<PAPCFUNC>(loadLibraryAddr), hThread, reinterpret_cast<ULONG_PTR>(pDllPath)) == 0) {
        VirtualFreeEx(hProcess, pDllPath, 0, MEM_RELEASE);
        CloseHandle(hThread);
        CloseHandle(hProcess);
        return false;
    }

    CloseHandle(hThread);
    CloseHandle(hProcess);
    return true;
}

static void countdown(int seconds) {
    for (int i = seconds; i > 0; --i) {
        printf("\rClosing in %d seconds...   ", i);
        fflush(stdout);
        Sleep(1000);
    }
    printf("\n");
}

static DWORD findProcessId(const char* processName) {
    HANDLE hSnapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (hSnapshot == INVALID_HANDLE_VALUE) return 0;

    PROCESSENTRY32 pe{ sizeof(pe) };
    DWORD processId = 0;
    if (Process32First(hSnapshot, &pe)) {
        do {
            if (_stricmp(pe.szExeFile, processName) == 0) {
                processId = pe.th32ProcessID;
                break;
            }
        } while (Process32Next(hSnapshot, &pe));
    }
    CloseHandle(hSnapshot);
    return processId;
}

static bool hasModule(DWORD pid, const char* moduleName) {
    HANDLE hSnapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (hSnapshot == INVALID_HANDLE_VALUE) return false; // fails while the process is still starting: counts as "not yet"

    MODULEENTRY32 me{ sizeof(me) };
    bool found = false;
    if (Module32First(hSnapshot, &me)) {
        do {
            if (_stricmp(me.szModule, moduleName) == 0) {
                found = true;
                break;
            }
        } while (Module32Next(hSnapshot, &me));
    }
    CloseHandle(hSnapshot);
    return found;
}

struct WindowSearch {
    DWORD pid;
    bool found;
};

static BOOL CALLBACK enumWindowsCb(HWND hwnd, LPARAM lParam) {
    auto* search = reinterpret_cast<WindowSearch*>(lParam);
    DWORD windowPid = 0;
    GetWindowThreadProcessId(hwnd, &windowPid);
    if (windowPid == search->pid && IsWindowVisible(hwnd) && GetWindow(hwnd, GW_OWNER) == nullptr) {
        search->found = true;
        return FALSE;
    }
    return TRUE;
}

static bool hasVisibleWindow(DWORD pid) {
    WindowSearch search{ pid, false };
    EnumWindows(enumWindowsCb, reinterpret_cast<LPARAM>(&search));
    return search.found;
}

// Milliseconds since the process was created, or 0 if it cannot be read.
static ULONGLONG processAgeMs(HANDLE hProcess) {
    FILETIME creationTime{}, exitTime{}, kernelTime{}, userTime{};
    if (!GetProcessTimes(hProcess, &creationTime, &exitTime, &kernelTime, &userTime)) return 0;

    FILETIME nowFt{};
    GetSystemTimeAsFileTime(&nowFt);

    ULARGE_INTEGER created{}, now{};
    created.LowPart = creationTime.dwLowDateTime;
    created.HighPart = creationTime.dwHighDateTime;
    now.LowPart = nowFt.dwLowDateTime;
    now.HighPart = nowFt.dwHighDateTime;

    if (now.QuadPart <= created.QuadPart) return 0;
    return (now.QuadPart - created.QuadPart) / 10000ULL; // 100 ns units to ms
}

// True when the game is old enough, has a visible window and the runtime module.
// False if the process exited or the timeout hit; the reason is logged.
static bool waitForGameReady(DWORD pid) {
    HANDLE hProcess = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProcess) {
        Logger::Error("Could not open the game process to wait on it.");
        return false;
    }

    const ULONGLONG waitStart = GetTickCount64();
    bool ready = false;

    for (;;) {
        if (WaitForSingleObject(hProcess, 0) == WAIT_OBJECT_0) {
            Logger::Error("Game exited while waiting for it to initialize.");
            break;
        }
        if (GetTickCount64() - waitStart >= READY_TIMEOUT_MS) {
            Logger::Error("Timed out waiting for the game to initialize.");
            break;
        }

        const bool ageOk = processAgeMs(hProcess) >= READY_AGE_MS;
        const bool windowOk = hasVisibleWindow(pid);
        const bool moduleOk = (RUNTIME_MODULE == nullptr) || hasModule(pid, RUNTIME_MODULE);

        if (ageOk && windowOk && moduleOk) {
            ready = true;
            break;
        }
        Sleep(250);
    }

    CloseHandle(hProcess);
    return ready;
}

// Listens on IpcLog::kPipeName and prints whatever the DLL writes to it, as it
// arrives, to this process's own console. Runs for the life of the injector;
// ends on its own when the pipe breaks (the DLL's process died) or the
// injector exits.
static DWORD WINAPI pipeReaderThread(LPVOID) {
    HANDLE hPipe = CreateNamedPipeW(
        IpcLog::kPipeName,
        PIPE_ACCESS_INBOUND,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
        1,      // one instance: one game session per injector run
        0,      // out buffer unused, inbound only
        4096,   // in buffer
        0,      // default timeout
        nullptr);

    if (hPipe == INVALID_HANDLE_VALUE) {
        Logger::Error("Could not create the log pipe; module output will not be relayed here.");
        return 1;
    }

    const BOOL connected = ConnectNamedPipe(hPipe, nullptr) ? TRUE : (GetLastError() == ERROR_PIPE_CONNECTED);
    if (!connected) {
        CloseHandle(hPipe);
        return 1;
    }

    char buffer[4096];
    DWORD bytesRead = 0;
    while (ReadFile(hPipe, buffer, sizeof(buffer) - 1, &bytesRead, nullptr) && bytesRead > 0) {
        buffer[bytesRead] = '\0';
        fputs(buffer, stdout);
        fflush(stdout);
    }

    DisconnectNamedPipe(hPipe);
    CloseHandle(hPipe);
    return 0;
}

// Blocks until the game process exits, reports whether the exit code looks
// like an unhandled exception, then waits for a keypress. The window and
// everything the pipe reader already printed stay on screen until you close
// it yourself, regardless of how the game ended.
static void monitorUntilExitThenWait(DWORD pid) {
    HANDLE hProcess = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProcess) {
        Logger::Warning("Could not open the game process to monitor it for exit or crash.");
    }
    else {
        WaitForSingleObject(hProcess, INFINITE);

        DWORD exitCode = 0;
        if (GetExitCodeProcess(hProcess, &exitCode)) {
            if (exitCode >= 0xC0000000) {
                Logger::Error("Game exited with an exception code - looks like a crash.");
                printf("Exit code: 0x%08lX\n", exitCode);
            }
            else {
                Logger::Info("Game exited normally.");
                printf("Exit code: %lu\n", exitCode);
            }
        }
        else {
            Logger::Warning("Game process ended; could not read its exit code.");
        }
        CloseHandle(hProcess);
    }

    printf("\nPress any key to close this window...");
    fflush(stdout);
    _getch();
}

int main() {
    SetConsoleTitleA("Clan Utils Launcher");

    HANDLE hPipeThread = CreateThread(nullptr, 0, pipeReaderThread, nullptr, 0, nullptr);
    if (hPipeThread) CloseHandle(hPipeThread);

    char dllPath[MAX_PATH];
    GetCurrentDirectoryA(MAX_PATH, dllPath);
    strcat_s(dllPath, "\\");
    strcat_s(dllPath, DLL_NAME);

    if (!fileExists(dllPath)) {
        Logger::Error("{} not found.", DLL_NAME);
        Logger::Info("Ensure that {} is in the same folder as the injector.", DLL_NAME);
        countdown(10);
        return 1;
    }

    Logger::Info("Checking if Pixel Gun 3D is running...");

    DWORD pid = findProcessId(PROCESS);
    if (pid == 0) {
        Logger::Warning("Pixel Gun 3D not found. Launching the game...");
        launchGame();

        while ((pid = findProcessId(PROCESS)) == 0) {
            Logger::Warning("Waiting for Pixel Gun 3D to start...");
            Sleep(2000);
        }
    }

    Logger::Info("Game process found. Waiting for it to finish initializing...");
    if (!waitForGameReady(pid)) {
        countdown(10);
        return 1;
    }

    if (!injectDLL(PROCESS, dllPath)) {
        Logger::Error("Injection failed.");
        countdown(10);
        return 1;
    }

    Logger::Success("{} injected successfully.", DLL_NAME);
    monitorUntilExitThenWait(pid);
    return 0;
}