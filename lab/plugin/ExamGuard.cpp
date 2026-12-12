// SPDX-License-Identifier: GPL-2.0-or-later
#include <algorithm>

#include <QDir>
#include <QFile>
#include <QSettings>
#include <QUuid>

#include <windows.h>
#include <tlhelp32.h>

#include "ExamGuard.h"


static HHOOK keyboardHook = nullptr;


static LRESULT CALLBACK examKeyboardProc(int code, WPARAM wParam, LPARAM lParam)
{
	if (code == HC_ACTION && (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN))
	{
		const auto* event = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
		// программный ввод пропускаем, чтобы работало удалённое управление преподавателя
		if ((event->flags & LLKHF_INJECTED) == 0 &&
			ExamGuard::isBlockedKey(event->vkCode, GetAsyncKeyState(VK_CONTROL) < 0, event->flags & LLKHF_ALTDOWN))
		{
			return 1;
		}
	}

	return CallNextHookEx(nullptr, code, wParam, lParam);
}


static QString processName(DWORD pid)
{
	QString name;
	const auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
	if (process)
	{
		wchar_t path[MAX_PATH];
		DWORD size = MAX_PATH;
		if (QueryFullProcessImageNameW(process, 0, path, &size))
		{
			name = QString::fromWCharArray(path, int(size)).section(QLatin1Char('\\'), -1).toLower();
		}
		CloseHandle(process);
	}
	return name;
}


// Ctrl+Alt+Del перехватить нельзя, поэтому диспетчер задач закрываем сразу после запуска.
// Так же закрываются все браузеры, кроме окна экзамена: examPid и его дочерние процессы не трогаются
static void closeForbiddenProcesses(DWORD examPid)
{
	static const wchar_t* const forbidden[] = {
		L"Taskmgr.exe", L"chrome.exe", L"msedge.exe", L"firefox.exe", L"opera.exe", L"brave.exe", L"vivaldi.exe",
		L"browser.exe", L"iexplore.exe", L"waterfox.exe", L"chromium.exe", L"tor.exe", L"yandex.exe"};

	const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (snapshot == INVALID_HANDLE_VALUE)
	{
		return;
	}

	PROCESSENTRY32W entry{};
	entry.dwSize = sizeof(entry);
	QHash<DWORD, DWORD> parents;
	for (auto ok = Process32FirstW(snapshot, &entry); ok; ok = Process32NextW(snapshot, &entry))
	{
		parents.insert(entry.th32ProcessID, entry.th32ParentProcessID);
	}

	const auto isExam = [&parents, examPid](DWORD pid) {
		for (int depth = 0; depth < 8 && pid != 0 && examPid != 0; ++depth)
		{
			if (pid == examPid)
			{
				return true;
			}
			pid = parents.value(pid);
		}
		return false;
	};

	for (auto ok = Process32FirstW(snapshot, &entry); ok; ok = Process32NextW(snapshot, &entry))
	{
		if (isExam(entry.th32ProcessID) == false &&
			std::any_of(std::begin(forbidden), std::end(forbidden),
						[&entry](const wchar_t* name) { return _wcsicmp(entry.szExeFile, name) == 0; }))
		{
			const auto process = OpenProcess(PROCESS_TERMINATE, FALSE, entry.th32ProcessID);
			if (process)
			{
				TerminateProcess(process, 0);
				CloseHandle(process);
			}
		}
	}

	CloseHandle(snapshot);
}


struct WindowSearch
{
	DWORD pid;
	HWND window;
	LONG area;
};


static BOOL CALLBACK findLargestWindow(HWND window, LPARAM param)
{
	auto* search = reinterpret_cast<WindowSearch*>(param);
	DWORD pid = 0;
	GetWindowThreadProcessId(window, &pid);

	RECT rect{};
	if (pid == search->pid && IsWindowVisible(window) && GetWindow(window, GW_OWNER) == nullptr && GetWindowRect(window, &rect))
	{
		const auto area = IsIconic(window) ? 1 : (rect.right - rect.left) * (rect.bottom - rect.top);
		if (area > search->area)
		{
			search->window = window;
			search->area = area;
		}
	}

	return TRUE;
}


ExamGuard::ExamGuard(QObject* parent) :
	QObject(parent)
{
	connect(&m_timer, &QTimer::timeout, this, [this]() { enforce(); });
}



ExamGuard::~ExamGuard()
{
	stop();
}



bool ExamGuard::isAllowedUrl(const QUrl& url)
{
	// только веб-адреса: file:// и строки, похожие на ключи запуска, браузеру не передаём
	return url.isValid() && url.host().isEmpty() == false &&
		   (url.scheme() == QStringLiteral("https") || url.scheme() == QStringLiteral("http"));
}



bool ExamGuard::isBlockedKey(unsigned int vk, bool ctrl, bool alt)
{
	const bool modifier = vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT ||
						  vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
						  vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU;

	if (vk == VK_LWIN || vk == VK_RWIN || vk == VK_APPS || vk == VK_F1 || vk == VK_F11 || vk == VK_F12 ||
		(vk >= VK_BROWSER_BACK && vk <= VK_BROWSER_HOME) || (vk >= VK_LAUNCH_MAIL && vk <= VK_LAUNCH_APP2))
	{
		return true;
	}

	// Alt+Shift и Ctrl+Shift (смена раскладки) должны работать
	if (modifier)
	{
		return false;
	}

	// Alt+← и Alt+→ — вперёд и назад по сайту: со страницы блокировки иначе не вернуться (адресной строки нет)
	if (alt && ctrl == false && (vk == VK_LEFT || vk == VK_RIGHT))
	{
		return false;
	}

	if (alt)
	{
		// Ctrl+Alt (AltGr) нужен некоторым раскладкам для набора символов
		return ctrl == false || vk == VK_TAB || vk == VK_ESCAPE;
	}

	if (ctrl)
	{
		switch (vk)
		{
		case 'A': case 'C': case 'V': case 'X': case 'Y': case 'Z':
		case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN:
		case VK_HOME: case VK_END: case VK_BACK: case VK_DELETE: case VK_INSERT:
			return false;
		default:
			return true;
		}
	}

	return false;
}



QStringList ExamGuard::policyKeys()
{
	return {QStringLiteral(R"(HKEY_LOCAL_MACHINE\SOFTWARE\Policies\Google\Chrome)"),
			QStringLiteral(R"(HKEY_LOCAL_MACHINE\SOFTWARE\Policies\Microsoft\Edge)")};
}


ExamGuard::PolicyValues ExamGuard::policyValues(const QUrl& url)
{
	// узел и узел без «www.»: сайт может отвечать на оба; поддомены разрешены самим правилом
	auto host = url.host().toLower();
	QStringList hosts{host};
	if (host.startsWith(QStringLiteral("www.")))
	{
		hosts.append(host.mid(4));
	}

	PolicyValues values;
	int number = 1;
	for (const auto& blocked : {QStringLiteral("*"), QStringLiteral("edge://*"), QStringLiteral("chrome://*"),
								QStringLiteral("file://*"), QStringLiteral("view-source:*"), QStringLiteral("javascript:*")})
	{
		values.append({QStringLiteral("URLBlocklist/%1").arg(number++), blocked});
	}
	number = 1;
	for (const auto& allowed : std::as_const(hosts))
	{
		values.append({QStringLiteral("URLAllowlist/%1").arg(number++), allowed});
	}
	values.append({QStringLiteral("ExtensionInstallBlocklist/1"), QStringLiteral("*")});
	values.append({QStringLiteral("DeveloperToolsAvailability"), 2});
	values.append({QStringLiteral("InPrivateModeAvailability"), 1});
	values.append({QStringLiteral("IncognitoModeAvailability"), 1});
	values.append({QStringLiteral("BackgroundModeEnabled"), 0});
	// без всплывающих окон поверх экзамена: перевод страницы и предложение сохранить пароль
	values.append({QStringLiteral("TranslateEnabled"), 0});
	values.append({QStringLiteral("PasswordManagerEnabled"), 0});
	values.append({QStringLiteral("BrowserGuestModeEnabled"), 0});
	values.append({QStringLiteral("BrowserSignin"), 0});
	values.append({QStringLiteral("AllowFileSelectionDialogs"), 0});
	return values;
}



void ExamGuard::applyPolicy(const QUrl& url)
{
	clearPolicy();
	for (const auto& path : policyKeys())
	{
		QSettings policy(path, QSettings::NativeFormat);
		for (const auto& [key, value] : policyValues(url))
		{
			policy.setValue(key, value);
		}
		policy.sync();
	}
}



void ExamGuard::clearPolicy()
{
	for (const auto& path : policyKeys())
	{
		QSettings policy(path, QSettings::NativeFormat);
		for (const auto& [key, value] : policyValues(QUrl()))
		{
			policy.remove(key.section(QLatin1Char('/'), 0, 0));
		}
		policy.sync();
	}
}



bool ExamGuard::start(const QUrl& url)
{
	if (isAllowedUrl(url) == false)
	{
		return false;
	}

	if (m_timer.isActive() && url == m_url)
	{
		return true;
	}

	stop();

	m_url = url;
	m_profile = QDir::temp().filePath(QStringLiteral("veyon-exam-") + QUuid::createUuid().toString(QUuid::WithoutBraces));
	keyboardHook = SetWindowsHookExW(WH_KEYBOARD_LL, examKeyboardProc, GetModuleHandleW(nullptr), 0);

	launchBrowser();
	m_timer.start(300);

	return keyboardHook != nullptr && m_browser.waitForStarted();
}



void ExamGuard::stop()
{
	m_timer.stop();

	if (keyboardHook)
	{
		UnhookWindowsHookEx(keyboardHook);
		keyboardHook = nullptr;
	}

	if (m_browser.state() != QProcess::NotRunning)
	{
		m_browser.kill();
		m_browser.waitForFinished(3000);
	}

	if (m_profile.isEmpty() == false)
	{
		QDir(m_profile).removeRecursively();
		m_profile.clear();
	}
}



// путь установленного браузера: для всех пользователей или поставленного только ученику
static QString browserPath(const QString& exe, const QString& folder)
{
	for (const auto& root : {QStringLiteral("HKEY_CURRENT_USER"), QStringLiteral("HKEY_LOCAL_MACHINE")})
	{
		const auto path = QSettings(root + QStringLiteral("\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\") + exe,
									QSettings::NativeFormat).value(QStringLiteral(".")).toString();
		if (path.isEmpty() == false && QFile::exists(path))
		{
			return path;
		}
	}
	for (const auto& base : {qEnvironmentVariable("ProgramFiles"), qEnvironmentVariable("ProgramFiles(x86)"),
							 qEnvironmentVariable("LOCALAPPDATA")})
	{
		const auto path = base + folder + exe;
		if (QFile::exists(path))
		{
			return path;
		}
	}
	return {};
}



void ExamGuard::launchBrowser()
{
	auto browser = browserPath(QStringLiteral("chrome.exe"), QStringLiteral("/Google/Chrome/Application/"));
	const auto chrome = browser.isEmpty() == false;
	if (chrome == false)
	{
		browser = browserPath(QStringLiteral("msedge.exe"), QStringLiteral("/Microsoft/Edge/Application/"));
	}
	if (browser.isEmpty())
	{
		return;
	}

	// отдельный профиль: без закладок и расширений ученика, и процесс не передаётся уже открытому браузеру
	QStringList arguments{QStringLiteral("--kiosk"), m_url.toString(QUrl::FullyEncoded),
						  QStringLiteral("--no-first-run"), QStringLiteral("--no-default-browser-check"),
						  QStringLiteral("--user-data-dir=") + QDir::toNativeSeparators(m_profile)};
	if (chrome == false)
	{
		arguments.append({QStringLiteral("--edge-kiosk-type=fullscreen"), QStringLiteral("--kiosk-idle-timeout-minutes=0")});
	}
	m_browser.start(browser, arguments);
}



void ExamGuard::enforce()
{
	closeForbiddenProcesses(DWORD(m_browser.processId()));

	if (m_browser.state() == QProcess::NotRunning)
	{
		launchBrowser();
		return;
	}

	WindowSearch search{DWORD(m_browser.processId()), nullptr, 0};
	EnumWindows(findLargestWindow, reinterpret_cast<LPARAM>(&search));
	if (search.window == nullptr)
	{
		return;
	}

	if (IsIconic(search.window))
	{
		ShowWindow(search.window, SW_RESTORE);
	}

	const auto foreground = GetForegroundWindow();
	DWORD foregroundPid = 0;
	const auto foregroundThread = GetWindowThreadProcessId(foreground, &foregroundPid);
	// сообщения преподавателя показывает veyon-worker, их не перекрываем
	if (foregroundPid == search.pid || processName(foregroundPid) == QStringLiteral("veyon-worker.exe"))
	{
		return;
	}

	// Windows не даёт фоновому процессу забрать фокус без присоединения к активному потоку
	const auto attached = AttachThreadInput(GetCurrentThreadId(), foregroundThread, TRUE);
	SetWindowPos(search.window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
	SetForegroundWindow(search.window);
	if (attached)
	{
		AttachThreadInput(GetCurrentThreadId(), foregroundThread, FALSE);
	}
}
