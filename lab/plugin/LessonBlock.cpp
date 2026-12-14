// SPDX-License-Identifier: GPL-2.0-or-later

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QMap>
#include <QRegularExpression>
#include <QSettings>
#include <QUrl>

#include <windows.h>
#include <tlhelp32.h>

#include "LessonBlock.h"
#include "PolicyRefresh.h"


namespace
{

// номера значений в списках политик: чужие записи (1, 2, …) не трогаются
constexpr int FirstEntry = 1001;
constexpr int MaximumEntries = 200;
constexpr int MaximumPrograms = 500;

// без этого не работает Windows или связь с преподавателем
bool isProtected(const QString& exe)
{
	static const QStringList names{
		QStringLiteral("explorer.exe"), QStringLiteral("csrss.exe"), QStringLiteral("winlogon.exe"),
		QStringLiteral("wininit.exe"), QStringLiteral("services.exe"), QStringLiteral("lsass.exe"),
		QStringLiteral("svchost.exe"), QStringLiteral("smss.exe"), QStringLiteral("dwm.exe"), QStringLiteral("sihost.exe"),
		QStringLiteral("ctfmon.exe"), QStringLiteral("taskhostw.exe"), QStringLiteral("runtimebroker.exe"),
		QStringLiteral("fontdrvhost.exe"), QStringLiteral("userinit.exe"), QStringLiteral("logonui.exe"),
		QStringLiteral("conhost.exe"), QStringLiteral("searchhost.exe"), QStringLiteral("startmenuexperiencehost.exe"),
		QStringLiteral("shellexperiencehost.exe"), QStringLiteral("textinputhost.exe")};
	return exe.startsWith(QStringLiteral("veyon")) || names.contains(exe);
}


// в сеансах пользователей: службы (сеанс 0) не трогаются, в них работают сценарии самого Veyon
void terminate(const QStringList& programs)
{
	const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (snapshot == INVALID_HANDLE_VALUE)
	{
		return;
	}
	PROCESSENTRY32W entry{};
	entry.dwSize = sizeof(entry);
	for (auto ok = Process32FirstW(snapshot, &entry); ok; ok = Process32NextW(snapshot, &entry))
	{
		DWORD session = 0;
		if (programs.contains(QString::fromWCharArray(entry.szExeFile).toLower()) == false ||
			ProcessIdToSessionId(entry.th32ProcessID, &session) == 0 || session == 0)
		{
			continue;
		}
		const auto process = OpenProcess(PROCESS_TERMINATE, FALSE, entry.th32ProcessID);
		if (process)
		{
			TerminateProcess(process, 0);
			CloseHandle(process);
		}
	}
	CloseHandle(snapshot);
}


// ключ списка политики и шаблон значения для узла
const QList<QPair<QString, QString>>& policyLists()
{
	static const QList<QPair<QString, QString>> lists{
		{QStringLiteral("Policies\\Google\\Chrome\\URLBlocklist"), QStringLiteral("%1")},
		{QStringLiteral("Policies\\Microsoft\\Edge\\URLBlocklist"), QStringLiteral("%1")},
		{QStringLiteral("Policies\\YandexBrowser\\URLBlocklist"), QStringLiteral("%1")},
		{QStringLiteral("Policies\\Mozilla\\Firefox\\WebsiteFilter\\Block"), QStringLiteral("*://*.%1/*")}};
	return lists;
}

}


QStringList installedPrograms()
{
	QStringList roots{qEnvironmentVariable("ProgramData") + QStringLiteral("/Microsoft/Windows/Start Menu/Programs")};
	const QDir users(qEnvironmentVariable("SystemDrive") + QStringLiteral("/Users"));
	const auto names = users.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
	for (const auto& name : names)
	{
		roots.append(users.filePath(name) + QStringLiteral("/AppData/Roaming/Microsoft/Windows/Start Menu/Programs"));
	}

	const auto windows = QDir::fromNativeSeparators(qEnvironmentVariable("SystemRoot")) + QLatin1Char('/');
	QMap<QString, QString> found;	// название → путь
	for (const auto& [name, path] : {QPair<QString, QString>{QStringLiteral("Блокнот"), QStringLiteral("System32/notepad.exe")},
									 {QStringLiteral("Калькулятор"), QStringLiteral("System32/calc.exe")},
									 {QStringLiteral("Paint"), QStringLiteral("System32/mspaint.exe")}})
	{
		if (QFileInfo::exists(windows + path))
		{
			found.insert(name, QDir::toNativeSeparators(windows + path));
		}
	}

	static const QRegularExpression skipped(QStringLiteral("unins|uninstall|удал|readme|справка|documentation|website"),
											QRegularExpression::CaseInsensitiveOption);
	for (const auto& root : std::as_const(roots))
	{
		QDirIterator links(root, {QStringLiteral("*.lnk")}, QDir::Files, QDirIterator::Subdirectories);
		while (links.hasNext() && found.size() < MaximumPrograms)
		{
			const QFileInfo link(links.next());
			const auto target = link.symLinkTarget();
			// служебные ярлыки Windows и деинсталляторы в список не идут
			if (target.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive) == false ||
				target.startsWith(windows, Qt::CaseInsensitive) || QFileInfo::exists(target) == false ||
				link.completeBaseName().contains(skipped) || QFileInfo(target).fileName().contains(skipped))
			{
				continue;
			}
			found.insert(link.completeBaseName(), QDir::toNativeSeparators(target));
		}
	}

	QStringList result;
	for (auto it = found.constBegin(); it != found.constEnd(); ++it)
	{
		result.append(it.key() + QLatin1Char('\t') + it.value());
	}
	return result;
}



LessonBlock::LessonBlock(const QString& root, QObject* parent) :
	QObject(parent),
	m_root(root)
{
	connect(&m_timer, &QTimer::timeout, this, [this]() { enforce(); });
}



QString LessonBlock::host(const QString& site)
{
	const auto url = QUrl::fromUserInput(site.trimmed());
	auto result = url.host().toLower();
	if (result.startsWith(QStringLiteral("www.")))
	{
		result = result.mid(4);
	}
	static const QRegularExpression valid(QStringLiteral("^[\\p{L}\\p{N}-]+(\\.[\\p{L}\\p{N}-]+)+$"));
	return valid.match(result).hasMatch() ? result : QString();
}



QString LessonBlock::program(const QString& value)
{
	auto name = value.trimmed();
	name.remove(QLatin1Char('"'));
	name = QDir::fromNativeSeparators(name).section(QLatin1Char('/'), -1).toLower();
	if (name.isEmpty())
	{
		return {};
	}
	if (name.endsWith(QStringLiteral(".exe")) == false)
	{
		name += QStringLiteral(".exe");
	}
	return isProtected(name) ? QString() : name;
}



QString LessonBlock::stateKey() const
{
	return m_root + QStringLiteral("\\VeyonLab\\Block");
}



void LessonBlock::apply(const QStringList& sites, const QStringList& programs, int minutes)
{
	clear();

	QStringList hosts;
	for (const auto& site : sites)
	{
		const auto name = host(site);
		if (name.isEmpty() == false && hosts.contains(name) == false && hosts.size() < MaximumEntries)
		{
			hosts.append(name);
		}
	}
	QStringList names;
	for (const auto& value : programs)
	{
		const auto name = program(value);
		if (name.isEmpty() == false && names.contains(name) == false && names.size() < MaximumEntries)
		{
			names.append(name);
		}
	}
	// calc.exe только открывает Калькулятор, работает он под другим именем
	if (names.contains(QStringLiteral("calc.exe")))
	{
		names.append(QStringLiteral("calculatorapp.exe"));
	}
	if (hosts.isEmpty() && names.isEmpty())
	{
		return;
	}

	QSettings state(stateKey(), QSettings::NativeFormat);
	state.setValue(QStringLiteral("Sites"), hosts.join(QLatin1Char(';')));
	state.setValue(QStringLiteral("Programs"), names.join(QLatin1Char(';')));
	state.setValue(QStringLiteral("Until"), minutes > 0 ? QDateTime::currentDateTime().addSecs(minutes * 60).toString(Qt::ISODate)
														: QString());
	state.sync();
	restore();
}



void LessonBlock::restore()
{
	const QSettings state(stateKey(), QSettings::NativeFormat);
	const auto hosts = state.value(QStringLiteral("Sites")).toString().split(QLatin1Char(';'), Qt::SkipEmptyParts);
	m_programs = state.value(QStringLiteral("Programs")).toString().split(QLatin1Char(';'), Qt::SkipEmptyParts);
	const auto until = QDateTime::fromString(state.value(QStringLiteral("Until")).toString(), Qt::ISODate);
	if (hosts.isEmpty() && m_programs.isEmpty())
	{
		return;
	}
	if (until.isValid() && until <= QDateTime::currentDateTime())
	{
		clear();
		return;
	}
	writeSites(hosts);
	m_timer.start(2000);
	enforce();
}



void LessonBlock::clear()
{
	m_timer.stop();
	m_programs.clear();
	QSettings state(stateKey(), QSettings::NativeFormat);
	if (state.value(QStringLiteral("Sites")).toString().isEmpty() == false)
	{
		removeSites();
	}
	state.remove(QString());
}



void LessonBlock::writeSites(const QStringList& hosts)
{
	if (hosts.isEmpty())
	{
		return;
	}
	for (const auto& [key, pattern] : policyLists())
	{
		QSettings list(m_root + QLatin1Char('\\') + key, QSettings::NativeFormat);
		for (int i = 0; i < hosts.size(); ++i)
		{
			list.setValue(QString::number(FirstEntry + i), pattern.arg(hosts.at(i)));
		}
	}
	refreshBrowserPolicies();
}



void LessonBlock::removeSites()
{
	for (const auto& [key, pattern] : policyLists())
	{
		Q_UNUSED(pattern)
		QSettings list(m_root + QLatin1Char('\\') + key, QSettings::NativeFormat);
		for (int i = 0; i < MaximumEntries; ++i)
		{
			list.remove(QString::number(FirstEntry + i));
		}
	}
	refreshBrowserPolicies();
}



void LessonBlock::enforce()
{
	const QSettings state(stateKey(), QSettings::NativeFormat);
	const auto until = QDateTime::fromString(state.value(QStringLiteral("Until")).toString(), Qt::ISODate);
	if (until.isValid() && until <= QDateTime::currentDateTime())
	{
		clear();
		return;
	}
	if (m_programs.isEmpty() == false)
	{
		terminate(m_programs);
	}
}



void LessonBlock::closeBrowsers()
{
	terminate({QStringLiteral("chrome.exe"), QStringLiteral("msedge.exe"), QStringLiteral("firefox.exe"),
			   QStringLiteral("browser.exe"), QStringLiteral("opera.exe")});
}
