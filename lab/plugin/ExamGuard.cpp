// SPDX-License-Identifier: GPL-2.0-or-later
#include <algorithm>
#include <atomic>
#include <future>
#include <thread>

#include <QDir>
#include <QFile>
#include <QSettings>
#include <QUuid>

#include <windows.h>
#include <shobjidl.h>
#include <tlhelp32.h>

#include "ExamGuard.h"
#include "PolicyRefresh.h"


// перехватчик читает их из своего потока
static std::atomic<bool> keyboardPrograms{false};
static std::atomic<DWORD> examBrowser{0};
static std::thread keyboardThread;
static DWORD keyboardThreadId = 0;


static LRESULT CALLBACK examKeyboardProc(int code, WPARAM wParam, LPARAM lParam)
{
	if (code == HC_ACTION && (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN))
	{
		const auto* event = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
		DWORD foreground = 0;
		GetWindowThreadProcessId(GetForegroundWindow(), &foreground);
		// программный ввод пропускаем, чтобы работало удалённое управление преподавателя
		if ((event->flags & LLKHF_INJECTED) == 0 &&
			ExamGuard::isBlockedKey(event->vkCode, GetAsyncKeyState(VK_CONTROL) < 0, event->flags & LLKHF_ALTDOWN,
								 keyboardPrograms, foreground == examBrowser))
		{
			return 1;
		}
	}

	return CallNextHookEx(nullptr, code, wParam, lParam);
}


// Перехватчику нужен свой поток: если он хоть раз ответит с задержкой (главный поток занят запуском
// программ), Windows молча его снимет, и все сочетания снова заработают
static bool installKeyboardHook()
{
	std::promise<bool> installed;
	auto result = installed.get_future();
	keyboardThread = std::thread([&installed]() {
		MSG message{};
		PeekMessageW(&message, nullptr, WM_USER, WM_USER, PM_NOREMOVE);	// очередь до того, как в неё напишут
		keyboardThreadId = GetCurrentThreadId();
		SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
		const auto hook = SetWindowsHookExW(WH_KEYBOARD_LL, examKeyboardProc, GetModuleHandleW(nullptr), 0);
		installed.set_value(hook != nullptr);
		while (hook && GetMessageW(&message, nullptr, 0, 0) > 0)
		{
		}
		if (hook)
		{
			UnhookWindowsHookEx(hook);
		}
	});
	return result.get();
}


static void removeKeyboardHook()
{
	if (keyboardThread.joinable())
	{
		PostThreadMessageW(keyboardThreadId, WM_QUIT, 0, 0);
		keyboardThread.join();
	}
}


// Shift пять раз (а также долгий Shift и NumLock) открывает окна со ссылкой в «Параметры».
// Меняется только память сеанса: после выхода из системы настройки вернутся сами
static void accessibilityHotkeys(bool enabled)
{
	static STICKYKEYS sticky{sizeof(STICKYKEYS), 0};
	static TOGGLEKEYS toggle{sizeof(TOGGLEKEYS), 0};
	static FILTERKEYS filter{sizeof(FILTERKEYS), 0, 0, 0, 0, 0};
	static bool muted = false;
	if (enabled == false && muted == false)
	{
		SystemParametersInfoW(SPI_GETSTICKYKEYS, sizeof(sticky), &sticky, 0);
		SystemParametersInfoW(SPI_GETTOGGLEKEYS, sizeof(toggle), &toggle, 0);
		SystemParametersInfoW(SPI_GETFILTERKEYS, sizeof(filter), &filter, 0);
		auto quietSticky = sticky;
		auto quietToggle = toggle;
		auto quietFilter = filter;
		quietSticky.dwFlags &= ~DWORD(SKF_HOTKEYACTIVE);
		quietToggle.dwFlags &= ~DWORD(TKF_HOTKEYACTIVE);
		quietFilter.dwFlags &= ~DWORD(FKF_HOTKEYACTIVE);
		SystemParametersInfoW(SPI_SETSTICKYKEYS, sizeof(quietSticky), &quietSticky, 0);
		SystemParametersInfoW(SPI_SETTOGGLEKEYS, sizeof(quietToggle), &quietToggle, 0);
		SystemParametersInfoW(SPI_SETFILTERKEYS, sizeof(quietFilter), &quietFilter, 0);
		muted = true;
	}
	else if (enabled && muted)
	{
		SystemParametersInfoW(SPI_SETSTICKYKEYS, sizeof(sticky), &sticky, 0);
		SystemParametersInfoW(SPI_SETTOGGLEKEYS, sizeof(toggle), &toggle, 0);
		SystemParametersInfoW(SPI_SETFILTERKEYS, sizeof(filter), &filter, 0);
		muted = false;
	}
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
// Так же закрываются все браузеры, кроме окна экзамена и выбранных преподавателем: браузер, открытый
// из разрешённой программы (справка, ссылка в окне выбора файла), тоже лишний
static void closeForbiddenProcesses(qint64 browser, const QStringList& allowed)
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
		if (descends(parents, {browser}, entry.th32ProcessID) == false &&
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


// «Пуск» не всегда оказывается активным окном: открыт ли он, Windows сообщает отдельно
static bool startMenuVisible()
{
	static const CLSID clsid{0x7E5FE3D9, 0x985F, 0x4908, {0x91, 0xF9, 0xEE, 0x19, 0xF9, 0xFD, 0x15, 0x14}};
	static const IID iid{0x2246EA2D, 0xCAEA, 0x4444, {0xA3, 0xC4, 0x6D, 0xE8, 0x27, 0xE4, 0x43, 0x13}};

	// интерфейс — только из заголовка системы: объявленный здесь же компилятор «оптимизировал» в падение
	IAppVisibility* shell = nullptr;
	if (FAILED(CoCreateInstance(clsid, nullptr, CLSCTX_ALL, iid, reinterpret_cast<void**>(&shell))))
	{
		return false;
	}
	BOOL visible = FALSE;
	const auto ok = SUCCEEDED(shell->IsLauncherVisible(&visible));
	shell->Release();
	return ok && visible;
}


// нажатие от самой программы: перехватчик экзамена программный ввод пропускает
static void tapKey(WORD vk, DWORD flags)
{
	INPUT input[2]{};
	input[0].type = INPUT_KEYBOARD;
	input[0].ki.wVk = vk;
	input[0].ki.dwFlags = flags;
	input[1] = input[0];
	input[1].ki.dwFlags |= KEYEVENTF_KEYUP;
	SendInput(2, input, sizeof(INPUT));
}


// «Пуск», поиск и центр уведомлений лежат в слое выше обычных окон: забрать у них фокус нельзя.
// Поиск и уведомления закрывает Esc, а «Пуск» на Windows 10 — только клавиша Windows
static bool closeShellPopup(HWND window)
{
	if (startMenuVisible())
	{
		// пока «Пуск» исчезает, он ещё числится открытым: второе нажатие открыло бы его снова
		static ULONGLONG tapped = 0;
		if (GetTickCount64() - tapped > 1000)
		{
			tapped = GetTickCount64();
			tapKey(VK_LWIN, KEYEVENTF_EXTENDEDKEY);
		}
		return true;
	}

	DWORD pid = 0;
	GetWindowThreadProcessId(window, &pid);
	static const QStringList shell{QStringLiteral("startmenuexperiencehost.exe"), QStringLiteral("searchapp.exe"),
								   QStringLiteral("searchhost.exe"), QStringLiteral("searchui.exe"),
								   QStringLiteral("shellexperiencehost.exe")};
	if (window == nullptr || shell.contains(processName(pid)) == false)
	{
		return false;
	}

	tapKey(VK_ESCAPE, 0);
	return true;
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



bool ExamGuard::isStartMenuOpen()
{
	return startMenuVisible();
}



bool ExamGuard::isBlockedKey(unsigned int vk, bool ctrl, bool alt, bool programs, bool inBrowser)
{
	// выходы в саму Windows и клавиши, открывающие что-то своё: справка, «Ножницы», калькулятор, почта
	if (vk == VK_LWIN || vk == VK_RWIN || vk == VK_APPS || vk == VK_F1 || vk == VK_SNAPSHOT || vk == VK_SLEEP ||
		(vk >= VK_BROWSER_BACK && vk <= VK_BROWSER_HOME) || (vk >= VK_LAUNCH_MAIL && vk <= VK_LAUNCH_APP2) ||
		(ctrl && vk == VK_ESCAPE) || (alt && vk == VK_ESCAPE) || (ctrl && alt && vk == VK_TAB))
	{
		return true;
	}

	// в окне браузера действуют правила сайта, даже если экзамен с программами; переключиться к ним можно
	if (programs && inBrowser)
	{
		if (alt && ctrl == false && vk == VK_TAB)
		{
			return false;
		}
		programs = false;
	}

	// в программах нужны их сочетания и Alt+Tab
	if (programs)
	{
		return false;
	}

	const bool modifier = vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT ||
						  vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
						  vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU;

	if (vk == VK_F11 || vk == VK_F12)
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
		case VK_TAB:	// переключение вкладок с сайтами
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


ExamGuard::PolicyValues ExamGuard::policyValues(const QList<QUrl>& sites)
{
	// узел и узел без «www.»: сайт может отвечать на оба; поддомены разрешены самим правилом
	QStringList hosts;
	for (const auto& site : sites)
	{
		const auto host = site.host().toLower();
		if (hosts.contains(host) == false)
		{
			hosts.append(host);
		}
		if (host.startsWith(QStringLiteral("www.")) && hosts.contains(host.mid(4)) == false)
		{
			hosts.append(host.mid(4));
		}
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



void ExamGuard::applyPolicy(const QList<QUrl>& sites)
{
	clearPolicy();
	for (const auto& path : policyKeys())
	{
		QSettings policy(path, QSettings::NativeFormat);
		for (const auto& [key, value] : policyValues(sites))
		{
			policy.setValue(key, value);
		}
		policy.sync();
	}
	refreshBrowserPolicies();
}



void ExamGuard::clearPolicy()
{
	for (const auto& path : policyKeys())
	{
		QSettings policy(path, QSettings::NativeFormat);
		for (const auto& [key, value] : policyValues({QUrl()}))
		{
			policy.remove(key.section(QLatin1Char('/'), 0, 0));
		}
		policy.sync();
	}
	refreshBrowserPolicies();
}



bool ExamGuard::start(const QList<QUrl>& sites, const QStringList& programs)
{
	const auto site = sites.isEmpty() == false;
	if (std::all_of(sites.begin(), sites.end(), isAllowedUrl) == false || (site == false && programs.isEmpty()))
	{
		return false;
	}

	if (m_timer.isActive() && sites == m_sites && programs == m_programs)
	{
		return true;
	}

	stop();

	m_sites = sites;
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
	const auto hooked = installKeyboardHook();
	accessibilityHotkeys(false);

	launchPrograms();
	if (site)
	{
		launchBrowser();
		examBrowser = DWORD(m_browser.processId());
	}
	m_timer.start(300);

	const auto launched = std::any_of(m_started.cbegin(), m_started.cend(), [](qint64 pid) { return pid != 0; });
	return hooked && (site ? m_browser.waitForStarted() : launched);
}



void ExamGuard::stop()
{
	m_timer.stop();
	// программы ученика не закрываются: в них может быть несданная работа
	m_programs.clear();
	m_names.clear();
	m_started.clear();
	m_seen.clear();
	m_lastWindow = nullptr;

	removeKeyboardHook();
	accessibilityHotkeys(true);
	examBrowser = 0;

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
	// один сайт без программ — на весь экран; с программами — окно без адресной строки, иначе к ним не переключиться;
	// несколько сайтов — вкладки одного окна (в режиме на весь экран их не видно и не переключить)
	const auto single = m_sites.size() == 1;
	const auto kiosk = single && m_programs.isEmpty();
	QStringList addresses;
	for (const auto& site : std::as_const(m_sites))
	{
		addresses.append(site.toString(QUrl::FullyEncoded));
	}
	QStringList arguments{QStringLiteral("--no-first-run"), QStringLiteral("--no-default-browser-check"),
						  QStringLiteral("--user-data-dir=") + QDir::toNativeSeparators(m_profile)};
	if (kiosk)
	{
		arguments.append({QStringLiteral("--kiosk"), addresses.first()});
	}
	else if (single)
	{
		arguments.append({QStringLiteral("--app=") + addresses.first(), QStringLiteral("--start-maximized")});
	}
	else
	{
		arguments.append({QStringLiteral("--new-window"), QStringLiteral("--start-maximized")});
		arguments.append(addresses);
	}
	if (chrome == false && kiosk)
	{
		arguments.append({QStringLiteral("--edge-kiosk-type=fullscreen"), QStringLiteral("--kiosk-idle-timeout-minutes=0")});
	}
	m_browser.start(browser, arguments);
}



void ExamGuard::launchPrograms()
{
	m_started.clear();
	m_seen.clear();
	for (const auto& program : std::as_const(m_programs))
	{
		m_started.append(launchProgram(program));
		m_seen.append(false);
	}
}



qint64 ExamGuard::launchProgram(const QString& program)
{
	m_launched.start();
	qint64 pid = 0;
	auto path = QString(program).remove(QLatin1Char('"'));
	if (QFile::exists(path) == false)
	{
		// имя без пути: где установлена программа, знает реестр Windows
		const auto name = QDir::fromNativeSeparators(path).section(QLatin1Char('/'), -1);
		const auto found = browserPath(name, QStringLiteral("/"));
		path = found.isEmpty() ? name : found;
	}
	return QProcess::startDetached(path, {}, {}, &pid) ? pid : 0;
}



// без «Пуска» ученик сам закрытую программу не вернёт
void ExamGuard::reopenClosedPrograms()
{
	const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (snapshot == INVALID_HANDLE_VALUE)
	{
		return;
	}
	const auto parents = processParents(snapshot);
	QStringList running;
	PROCESSENTRY32W entry{};
	entry.dwSize = sizeof(entry);
	for (auto ok = Process32FirstW(snapshot, &entry); ok; ok = Process32NextW(snapshot, &entry))
	{
		running.append(QString::fromWCharArray(entry.szExeFile).toLower());
	}
	CloseHandle(snapshot);

	for (int i = 0; i < m_programs.size(); ++i)
	{
		// процесс с тем же именем или потомок запущенного нами (программа могла стартовать через загрузчик)
		auto alive = running.contains(m_names[i]) ||
					 (m_names[i] == QStringLiteral("calc.exe") && running.contains(QStringLiteral("calculatorapp.exe")));
		for (auto it = parents.cbegin(); alive == false && m_started[i] != 0 && it != parents.cend(); ++it)
		{
			alive = descends(parents, {m_started[i]}, it.key());
		}
		if (alive)
		{
			m_seen[i] = true;
		}
		else if (m_seen[i] && m_launched.elapsed() > 3000)
		{
			m_seen[i] = false;
			m_started[i] = launchProgram(m_programs[i]);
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
	if (closeShellPopup(foreground))
	{
		return;
	}
	// активного окна нет, пока Windows переключает окна: вмешательство в этот миг гасило миниатюры панели задач
	if (foreground == nullptr)
	{
		return;
	}
	const auto name = windowClass(foreground);
	// список Alt+Tab (Windows 10 и 11) не трогаем, иначе переключиться не получится
	if (name == QStringLiteral("MultitaskingViewFrame") || name == QStringLiteral("XamlExplorerHostIslandWindow") ||
		name == QStringLiteral("ForegroundStaging") || name == QStringLiteral("TaskSwitcherWnd"))
	{
		return;
	}
	// панель задач нужна, чтобы переключаться между разрешёнными окнами. У программы с несколькими окнами
	// щелчок по значку сначала показывает миниатюры — это тоже часть панели
	if (name == QStringLiteral("Shell_TrayWnd") || name == QStringLiteral("Shell_SecondaryTrayWnd") ||
		name == QStringLiteral("TaskListThumbnailWnd"))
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
	examBrowser = DWORD(m_browser.processId());
	closeForbiddenProcesses(m_browser.processId() > 0 ? m_browser.processId() : -1, m_names);

	if (m_sites.isEmpty() == false && m_browser.state() == QProcess::NotRunning)
	{
		launchBrowser();
		return;
	}
	if (m_programs.isEmpty() == false)
	{
		reopenClosedPrograms();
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
	if (closeShellPopup(foreground))
	{
		return;
	}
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
