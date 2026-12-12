// Самораспаковывающийся установщик: к этому exe дописаны zip и его длина (8 байт).
// Распаковывает в новую папку внутри Program Files (обычный пользователь туда не пишет),
// запускает setup.ps1 с переданными ключами и возвращает его код выхода.
#include <windows.h>
#include <shellapi.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

static DWORD run(std::wstring command, const fs::path& folder)
{
	STARTUPINFOW startup{};
	startup.cb = sizeof(startup);
	PROCESS_INFORMATION process{};
	if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
						folder.c_str(), &startup, &process))
	{
		return 1;
	}
	WaitForSingleObject(process.hProcess, INFINITE);
	DWORD code = 1;
	GetExitCodeProcess(process.hProcess, &code);
	CloseHandle(process.hThread);
	CloseHandle(process.hProcess);
	return code;
}

static bool extractPayload(const fs::path& target)
{
	wchar_t self[32768];
	GetModuleFileNameW(nullptr, self, 32768);
	std::ifstream in(fs::path(self), std::ios::binary | std::ios::ate);
	const auto size = static_cast<std::int64_t>(in.tellg());
	std::uint64_t length = 0;
	in.seekg(size - 8);
	in.read(reinterpret_cast<char*>(&length), 8);
	if (!in || length == 0 || length > static_cast<std::uint64_t>(size - 8))
	{
		return false;
	}
	in.seekg(size - 8 - static_cast<std::int64_t>(length));
	std::ofstream out(target, std::ios::binary);
	std::vector<char> block(1 << 20);
	while (length > 0)
	{
		const auto part = static_cast<std::streamsize>(length < block.size() ? length : block.size());
		in.read(block.data(), part);
		out.write(block.data(), part);
		if (!in || !out)
		{
			return false;
		}
		length -= static_cast<std::uint64_t>(part);
	}
	return true;
}

static bool veyonInstalled()
{
	HKEY key = nullptr;
	if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Services\\VeyonService", 0, KEY_READ,
					  &key) != ERROR_SUCCESS)
	{
		return false;
	}
	RegCloseKey(key);
	return true;
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
	int count = 0;
	const auto arguments = CommandLineToArgvW(GetCommandLineW(), &count);
	std::wstring options;
	bool silent = false;
	for (int i = 1; i < count; ++i)
	{
		const std::wstring argument = arguments[i];
		// дальше уходят только известные ключи
		if (argument == L"/S") silent = true;
		else if (argument == L"/UPDATEONLY") options += L" -UpdateOnly";
		else if (argument == L"/MASTER") options += L" -Master";
	}

	// где Veyon уже есть, обновляется то, что стоит. Где его нет, двойной щелчок спрашивает, чей это ПК
	if (!silent && options.empty() && !veyonInstalled())
	{
		const auto answer = MessageBoxW(nullptr, L"Установить приложение преподавателя (Veyon Master)?\n\n"
										L"Да — это компьютер преподавателя или админа.\n"
										L"Нет — это компьютер ученика.", L"Veyon",
										MB_YESNOCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2);
		if (answer != IDYES && answer != IDNO) return 2;
		if (answer == IDYES) options += L" -Master";
	}

	wchar_t programs[MAX_PATH], system[MAX_PATH];
	GetEnvironmentVariableW(L"ProgramFiles", programs, MAX_PATH);
	GetSystemDirectoryW(system, MAX_PATH);
	const auto folder = fs::path(programs) / (L"lab-setup-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
											  std::to_wstring(GetTickCount64()));
	DWORD code = 1;
	std::error_code error;
	if (fs::create_directory(folder, error) && extractPayload(folder / "payload.zip") &&
		run(L"\"" + std::wstring(system) + L"\\tar.exe\" -xf payload.zip", folder) == 0)
	{
		code = run(L"\"" + std::wstring(system) + L"\\WindowsPowerShell\\v1.0\\powershell.exe\" -NoProfile "
				   L"-NonInteractive -ExecutionPolicy Bypass -File setup.ps1" + options, folder);
	}
	fs::remove_all(folder, error);

	if (!silent)
	{
		const auto text = code == 0 ? L"Veyon установлен." :
						  code == 4 ? L"Veyon установлен, но удалённое управление не включилось. Подробности: C:\\ProgramData\\Veyon-lab-setup.log" :
						  code == 3010 ? L"Veyon установлен. Нужна перезагрузка." :
						  code == 2 ? L"Veyon на этом компьютере не установлен — обновлять нечего." :
						  code == 3 ? L"Сначала закройте Veyon Master и запустите установщик ещё раз." :
									  L"Установка не удалась. Подробности: C:\\ProgramData\\Veyon-lab-setup.log";
		MessageBoxW(nullptr, text, L"Veyon", code == 0 || code == 3010 ? MB_ICONINFORMATION : MB_ICONWARNING);
	}
	return static_cast<int>(code);
}
