#pragma once
// IpcLog.hpp
#pragma once
#include <Windows.h>

// Shared between the injector (pipe server, owns the real console) and the
// DLL (pipe client, writes its stdout into the pipe). The injector outlives
// the game process, so routing stdout here keeps the log visible after a
// crash tears down the process that would otherwise own the console.
namespace IpcLog {

	inline constexpr wchar_t kPipeName[] = L"\\\\.\\pipe\\NovaClientLog";

	// How long the DLL retries connecting before giving up and falling back to
	// its own local AllocConsole. Covers the case of the DLL being injected by
	// something other than this injector, where no server is listening.
	inline constexpr DWORD kConnectTimeoutMs = 3000;
	inline constexpr DWORD kConnectRetryMs = 100;

} // namespace IpcLog