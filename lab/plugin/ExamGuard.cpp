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
static bool keyboardPrograms = false;


static LRESULT CALLBACK examKeyboardProc(int code, WPARAM wParam, LPARAM lParam)
{
	if (code == HC_ACTION && (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN))
	{
		const auto* event = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
		// программный ввод пропускаем, чтобы работало удалённое управление преподавателя
		if ((event->flags & LLKHF_INJECTED) == 0 &&
			ExamGuard::isBlockedKey(event->vkCode, GetAsyncKeyState(VK_CONTROL) < 0, event->flags & LLKHF_ALTDOWN,
								 keyboardPrograms))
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


// pid — сам разрешённый процесс или его потомок
static bool descends(const QHash<DWORD, DWORD>& parents, const QList<qint64>& roots, DWORD pid)
{
	for (int depth = 0; depth < 8 && pid != 0; ++depth)
	{
		if (roots.contains(qint64(pid)))
		{
			return true;
		}
		pid = parents.value(pid);
	}
	return false;
}


static QHash<DWORD, DWORD> processParents(HANDLE snapshot)
{
	PROCESSENTRY32W entry{};
	entry.dwSize = sizeof(entry);
	QHash<DWORD, DWORD> parents;
	for (auto ok = Process32FirstW(snapshot, &entry); ok; ok = Process32NextW(snapshot, &entry))
	{
		parents.insert(entry.th32ProcessID, entry.th32ParentProcessID);
	}
	return parents;
}


// Ctrl+Alt+Del перехватить нельзя, поэтому диспетчер задач закрываем сразу после запуска.
// Так же закрываются все браузеры, кроме окна экзамена и разрешённых программ с их дочерними процессами
static void closeForbiddenProcesses(const QList<qint64>& roots, const QStringList& allowed)
{
	static const wchar_t* const forbidden[] = {
		L"Taskmgr.exe", L"chrome.exe", L"msedge.exe", L"firefox.exe", L"opera.exe", L"brave.exe", L"vivaldi.exe",
		L"browser.exe", L"iexplore.exe", L"waterfox.exe", L"chromium.exe", L"tor.exe", L"yandex.exe"};

	const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (snapshot == INVALID_HANDLE_VALUE)
	{
		return;
	}

	const auto parents = processParents(snapshot);
	PROCESSENTRY32W entry{};
	entry.dwSize = sizeof(entry);
	for (auto ok = Process32FirstW(snapshot, &entry); ok; ok = Process32NextW(snapshot, &entry))
	{
		if (descends(parents, roots, entry.th32ProcessID) == false &&
			allowed.contains(QString::fromWCharArray(entry.szExeFile).toLower()) == false &&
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


struct HostedSearch
{
	DWORD host;
	DWORD pid;
};


static BOOL CALLBACK findHosted(HWND window, LPARAM param)
{
	auto* search = reinterpret_cast<HostedSearch*>(param);
	DWORD pid = 0;
	GetWindowThreadProcessId(window, &pid);
	if (pid != search->host)
	{
		search->pid = pid;
		return FALSE;
	}
	return TRUE;
}


// окно разрешённой программы, браузера экзамена или сообщения преподавателя
static bool isAllowedWindow(HWND window, const QList<qint64>& roots, const QStringList& allowed)
{
	DWORD pid = 0;
	GetWindowThreadProcessId(window, &pid);
	auto name = processName(pid);
	// окна приложений из Store (Калькулятор) держит общий процесс, сама программа — в дочернем окне
	if (name == QStringLiteral("applicationframehost.exe"))
	{
		HostedSearch search{pid, 0};
		EnumChildWindows(window, findHosted, reinterpret_cast<LPARAM>(&search));
		if (search.pid != 0)
		{
			pid = search.pid;
			name = processName(pid);
		}
	}
	if (name == QStringLiteral("veyon-worker.exe") || allowed.contains(name))
	{
		return true;
	}
	const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (snapshot == INVALID_HANDLE_VALUE)
	{
		return false;
	}
	const auto result = descends(processParents(snapshot), roots, pid);
	CloseHandle(snapshot);
	return result;
}


static QString windowClass(HWND window)
{
	wchar_t name[64] = {};
	GetClassNameW(window, name, 64);
	return QString::fromWCharArray(name);
}


static void focusWindow(HWND window)
{
	DWORD pid = 0;
	const auto foregroundThread = GetWindowThreadProcessId(GetForegroundWindow(), &pid);
	// Windows не даёт фоновому процессу забрать фокус без присоединения к активному потоку
	const auto attached = AttachThreadInput(GetCurrentThreadId(), foregroundThread, TRUE);
	if (IsIconic(window))
	{
		ShowWindow(window, SW_RESTORE);
	}
	SetForegroundWindow(window);
	if (attached)
	{
		AttachThreadInput(GetCurrentThreadId(), foregroundThread, FALSE);
	}
}


struct AllowedSearch
{
	const QList<qint64>* roots;
	const QStringList* allowed;
	HWND window;
};


static BOOL CALLBACK findAllowedWindow(HWND window, LPARAM param)
{
	auto* search = reinterpret_cast<AllowedSearch*>(param);
	if (IsWindowVisible(window) && GetWindow(window, GW_OWNER) == nullptr && GetWindowTextLengthW(window) > 0 &&
		isAllowedWindow(window, *search->roots, *search->allowed))
	{
		search->window = window;
		return FALSE;
	}
	return TRUE;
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



bool ExamGuard::isBlockedKey(unsigned int vk, bool ctrl, bool alt, bool programs)
{
	// в программах нужны их сочетания и Alt+Tab; закрыты только выходы в саму Windows
	if (programs)
	{
		return vk == VK_LWIN || vk == VK_RWIN || vk == VK_APPS || (ctrl && vk == VK_ESCAPE) || (alt && vk == VK_ESCAPE) ||
			(ctrl && alt && vk == VK_TAB);
	}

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



bool ExamGuard::start(const QUrl& url, const QStringList& programs)
{
	const auto site = url.isEmpty() == false;
	if ((site && isAllowedUrl(url) == false) || (site == false && programs.isEmpty()))
	{
		return false;
	}

	if (m_timer.isActive() && url == m_url && programs == m_programs)
	{
		return true;
	}

	stop();

	m_url = url;
	m_programs = programs;
	for (const auto& program : programs)
	{
		m_names.append(QDir::fromNativeSeparators(program).section(QLatin1Char('/'), -1).remove(QLatin1Char('"')).toLower());
	}
	// calc.exe только открывает Калькулятор, окно принадлежит другому процессу
	if (m_names.contains(QStringLiteral("calc.exe")))
	{
		m_names.append(QStringLiteral("calculatorapp.exe"));
	}
	m_profile = QDir::temp().filePath(QStringLiteral("veyon-exam-") + QUuid::createUuid().toString(QUuid::WithoutBraces));
	keyboardPrograms = programs.isEmpty() == false;
	keyboardHook = SetWindowsHookExW(WH_KEYBOARD_LL, examKeyboardProc, GetModuleHandleW(nullptr), 0);

	launchPrograms();
	if (site)
	{
		launchBrowser();
	}
	m_timer.start(300);

	return keyboardHook != nullptr && (site ? m_browser.waitForStarted() : m_started.isEmpty() == false);
}



void ExamGuard::stop()
{
	m_timer.stop();
	// программы ученика не закрываются: в них может быть несданная работа
	m_programs.clear();
	m_names.clear();
	m_started.clear();
	m_lastWindow = nullptr;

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
	// с программами сайт — обычное окно без адресной строки: иначе к ним не переключиться
	const auto kiosk = m_programs.isEmpty();
	const auto address = m_url.toString(QUrl::FullyEncoded);
	QStringList arguments{kiosk ? QStringLiteral("--kiosk") : QStringLiteral("--app=") + address,
						  kiosk ? address : QStringLiteral("--start-maximized"),
						  QStringLiteral("--no-first-run"), QStringLiteral("--no-default-browser-check"),
						  QStringLiteral("--user-data-dir=") + QDir::toNativeSeparators(m_profile)};
	if (chrome == false && kiosk)
	{
		arguments.append({QStringLiteral("--edge-kiosk-type=fullscreen"), QStringLiteral("--kiosk-idle-timeout-minutes=0")});
	}
	m_browser.start(browser, arguments);
}



void ExamGuard::launchPrograms()
{
	m_launched.start();
	for (const auto& program : std::as_const(m_programs))
	{
		auto path = QString(program).remove(QLatin1Char('"'));
		if (QFile::exists(path) == false)
		{
			// имя без пути: где установлена программа, знает реестр Windows
			const auto name = QDir::fromNativeSeparators(path).section(QLatin1Char('/'), -1);
			const auto found = browserPath(name, QStringLiteral("/"));
			path = found.isEmpty() ? name : found;
		}
		qint64 pid = 0;
		if (QProcess::startDetached(path, {}, {}, &pid))
		{
			m_started.append(pid);
		}
	}
}



// экзамен в программах: между разрешёнными окнами переключаться можно, любое другое убирается
void ExamGuard::enforcePrograms()
{
	auto roots = m_started;
	if (m_browser.processId() > 0)
	{
		roots.append(m_browser.processId());
	}

	const auto foreground = GetForegroundWindow();
	const auto name = windowClass(foreground);
	// список Alt+Tab (Windows 10 и 11) не трогаем, иначе переключиться не получится
	if (name == QStringLiteral("MultitaskingViewFrame") || name == QStringLiteral("XamlExplorerHostIslandWindow") ||
		name == QStringLiteral("ForegroundStaging") || name == QStringLiteral("TaskSwitcherWnd"))
	{
		return;
	}
	// панель задач нужна, чтобы переключаться между разрешёнными окнами
	if (name == QStringLiteral("Shell_TrayWnd") || name == QStringLiteral("Shell_SecondaryTrayWnd"))
	{
		return;
	}
	if (foreground && isAllowedWindow(foreground, roots, m_names))
	{
		m_lastWindow = foreground;
		return;
	}

	auto target = static_cast<HWND>(m_lastWindow);
	if (IsWindow(target) == FALSE || IsWindowVisible(target) == FALSE)
	{
		AllowedSearch search{&roots, &m_names, nullptr};
		EnumWindows(findAllowedWindow, reinterpret_cast<LPARAM>(&search));
		target = search.window;
	}
	if (target == nullptr)
	{
		// программу закрыли: открывается снова, но не чаще раза в 15 секунд
		if (m_launched.elapsed() > 15000)
		{
			launchPrograms();
		}
		return;
	}

	// рабочий стол не сворачивается, остальное чужое — да
	if (foreground && name != QStringLiteral("Progman") && name != QStringLiteral("WorkerW"))
	{
		ShowWindow(foreground, SW_MINIMIZE);
	}
	focusWindow(target);
}



void ExamGuard::enforce()
{
	auto roots = m_started;
	if (m_browser.processId() > 0)
	{
		roots.append(m_browser.processId());
	}
	closeForbiddenProcesses(roots, m_names);

	if (m_url.isEmpty() == false && m_browser.state() == QProcess::NotRunning)
	{
		launchBrowser();
		return;
	}
	if (m_programs.isEmpty() == false)
	{
		enforcePrograms();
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
