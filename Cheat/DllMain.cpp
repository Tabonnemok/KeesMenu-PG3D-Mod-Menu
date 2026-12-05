#include "Backend/Backend.hpp"
#include "Utils/Utils.hpp"
#include "Cheat.hpp"

#include <Obfusheader.hpp>
#undef true
#undef false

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
	// This entire menu is skidded from leminare but he's a lazy fag so I updated his menu
	SetConsoleTextAttribute(GetStdHandle(STD_OUTPUT_HANDLE), FOREGROUND_INTENSITY);
}

static DWORD WINAPI MainThread(LPVOID param)
{
	Features.Load();

	AllocConsole();
	FILE* fp;
	freopen_s(&fp, "CONOUT$", "w", stdout);
	SetConsoleTitleA(OBF("-Kees-"));
	const HANDLE console = GetStdHandle(STD_OUTPUT_HANDLE);

	SetConsoleOutputCP(CP_UTF8);
	SetConsoleCP(CP_UTF8);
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