// dllmain.cpp
#include "Backend/Backend.hpp"
#include "Utils/Utils.hpp"
#include "Cheat.hpp"
#include "Game/IpcLog.hpp"

#include <Obfusheader.hpp>
#include <io.h>
#include <fcntl.h>
#undef true
#undef false

// Connects to the injector's log pipe and makes it this process's stdout, so
// printf/std::cout output (including everything Cheat::Init() already prints)
// survives a crash: the other end of the pipe lives in the injector process,
// not this one. Falls back to a local AllocConsole if the pipe isn't there
// (e.g. injected by something other than this injector); in that case output
// is lost once this process dies, same as before.
static bool RedirectStdoutToPipe()
{
	HANDLE hPipe = INVALID_HANDLE_VALUE;
	const DWORD deadline = GetTickCount() + IpcLog::kConnectTimeoutMs;

	do
	{
		hPipe = CreateFileW(IpcLog::kPipeName, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
		if (hPipe != INVALID_HANDLE_VALUE) break;
		Sleep(IpcLog::kConnectRetryMs);
	} while (GetTickCount() < deadline);

	if (hPipe == INVALID_HANDLE_VALUE) return false;

	const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(hPipe), _O_WRONLY | _O_TEXT);
	if (fd == -1)
	{
		CloseHandle(hPipe);
		return false;
	}

	if (_dup2(fd, _fileno(stdout)) != 0)
	{
		_close(fd);
		return false;
	}
	_close(fd); // dup2 duplicated it onto fd 1 (stdout); this instance is no longer needed

	setvbuf(stdout, nullptr, _IONBF, 0); // unbuffered: lines reach the injector before a crash can eat them
	return true;
}

static void PrintLogo()
{
	SetConsoleTextAttribute(GetStdHandle(STD_OUTPUT_HANDLE), FOREGROUND_BLUE);

	std::cout << " _                                                    " << std::endl;
	std::cout << "| | __  ___   ___  ___  _ __ ___    ___  _ __   _   _ " << std::endl;
	std::cout << "| |/ / / _ \\ / _ \\/ __|| '_ ` _ \\  / _ \\| '_ \\ | | | |" << std::endl;
	std::cout << "|   < |  __/|  __/\\__ \\| | | | | ||  __/| | | || |_| |" << std::endl;
	std::cout << "|_|\\_\\ \\___| \\___||___/|_| |_| |_| \\___||_| |_| \\__,_|" << std::endl;
	std::cout << "This menu is in development and is subject to frequent crashes." << std::endl;
	std::cout << "InfiniteJump and TeamCheck DO NOT WORK. Don't Toggle them!!!" << std::endl;
	std::cout << std::endl;
	SetConsoleTextAttribute(GetStdHandle(STD_OUTPUT_HANDLE), FOREGROUND_INTENSITY);
}

static DWORD WINAPI MainThread(LPVOID param)
{
	Features.Load();

	if (!RedirectStdoutToPipe())
	{
		AllocConsole();
		FILE* fp;
		freopen_s(&fp, "CONOUT$", "w", stdout);
		SetConsoleTitleA(OBF("-Kees-"));
		SetConsoleOutputCP(CP_UTF8);
		SetConsoleCP(CP_UTF8);
	}

	std::wcout.imbue(std::locale("en_US.UTF-8"));

	PrintLogo();
	Cheat::Init();
	printf("Press Right Control to open the menu\n");

	return 0;
}

extern "C" __declspec(dllexport)
BOOL WINAPI DllMain(HINSTANCE hModule, DWORD dwReason, LPVOID lpReserved)
{
	switch (dwReason)
	{
	case 1:
		HANDLE hMainThread = CreateThread(nullptr, 0, LPTHREAD_START_ROUTINE(MainThread), hModule, 0, nullptr);
		if (hMainThread)
			CloseHandle(hMainThread);
		break;
	}

	return TRUE;
}