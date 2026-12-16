// Veyon - ShareHost.cpp
// SPDX-License-Identifier: GPL-2.0-or-later

#include "ShareHost.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>

#ifdef Q_OS_WIN
#include <windows.h>
#include <shellapi.h>
#include <sddl.h>
#endif

namespace
{

QByteArray scriptText()
{
	QFile file(QStringLiteral(":/remotesettings/share.ps1"));
	if (file.open(QIODevice::ReadOnly) == false)
	{
		return {};
	}
	auto data = file.readAll();
	if (data.startsWith("\xEF\xBB\xBF"))
	{
		data.remove(0, 3);
	}
	return data;
}

// SID пользователя Master: результат читает только он
QString ownerSid()
{
#ifdef Q_OS_WIN
	QString result;
	HANDLE token = nullptr;
	if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
	{
		DWORD size = 0;
		GetTokenInformation(token, TokenUser, nullptr, 0, &size);
		QByteArray buffer(int(size), 0);
		if (GetTokenInformation(token, TokenUser, buffer.data(), size, &size))
		{
			LPWSTR text = nullptr;
			if (ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buffer.data())->User.Sid, &text))
			{
				result = QString::fromWCharArray(text);
				LocalFree(text);
			}
		}
		CloseHandle(token);
	}
	return result;
#else
	return {};
#endif
}

}



ShareHost::ShareHost(QObject* parent) :
	QObject(parent),
	m_timer(new QTimer(this))
{
	m_timer->setInterval(500);
}



ShareHost::~ShareHost()
{
	// обычный выход из Master: папка закрывается; при аварийном — помощник сам видит, что Master исчез
	if (m_active)
	{
		stop();
	}
}



QString ShareHost::stateDirectory()
{
	return qEnvironmentVariable("LOCALAPPDATA", QDir::homePath()) + QStringLiteral("/Veyon/ShareInstall");
}



bool ShareHost::hasLeftovers()
{
	return QFile::exists(stateDirectory() + QStringLiteral("/state.json"));
}



bool ShareHost::launch(const QString& mode, const QString& folder)
{
#ifdef Q_OS_WIN
	QDir().mkpath(stateDirectory());
	const QJsonObject parameters{{QStringLiteral("mode"), mode},
								 {QStringLiteral("folder"), folder},
								 {QStringLiteral("stateDir"), QDir::toNativeSeparators(stateDirectory())},
								 {QStringLiteral("ownerSid"), ownerSid()},
								 {QStringLiteral("parentPid"), qint64(QCoreApplication::applicationPid())}};
	auto json = QString::fromUtf8(QJsonDocument(parameters).toJson(QJsonDocument::Compact));
	json.replace(QLatin1Char('\''), QStringLiteral("''"));
	const auto code = QStringLiteral("$P = '%1' | ConvertFrom-Json\n").arg(json) + QString::fromUtf8(scriptText());
	const auto encoded = QByteArray(reinterpret_cast<const char*>(code.utf16()), code.size() * 2).toBase64();
	const auto arguments = QStringLiteral("-NoProfile -NonInteractive -WindowStyle Hidden -EncodedCommand ") + QString::fromLatin1(encoded);
	const auto exe = qEnvironmentVariable("SystemRoot") + QStringLiteral("\\System32\\WindowsPowerShell\\v1.0\\powershell.exe");

	SHELLEXECUTEINFOW info{};
	info.cbSize = sizeof(info);
	info.fMask = SEE_MASK_NOASYNC;
	info.lpVerb = L"runas";
	const auto exeW = exe.toStdWString();
	const auto argsW = arguments.toStdWString();
	info.lpFile = exeW.c_str();
	info.lpParameters = argsW.c_str();
	info.nShow = SW_HIDE;
	return ShellExecuteExW(&info) != FALSE;
#else
	Q_UNUSED(mode)
	Q_UNUSED(folder)
	return false;
#endif
}



void ShareHost::start(const QString& folder)
{
	if (m_active)
	{
		return;
	}
	QDir().mkpath(stateDirectory());
	QFile::remove(stateDirectory() + QStringLiteral("/result.json"));
	QFile::remove(stateDirectory() + QStringLiteral("/stop"));
	if (launch(QStringLiteral("share"), folder) == false)
	{
		Q_EMIT failed(QStringLiteral("не получены права администратора (запрос UAC отклонён) — папка не открыта"));
		return;
	}
	m_active = true;
	m_stopping = false;
	m_waited = 0;
	disconnect(m_timer, nullptr, this, nullptr);
	connect(m_timer, &QTimer::timeout, this, &ShareHost::pollResult);
	m_timer->start();
}



void ShareHost::pollResult()
{
	QFile file(stateDirectory() + QStringLiteral("/result.json"));
	m_waited += m_timer->interval();
	if (file.exists() && file.open(QIODevice::ReadOnly))
	{
		const auto data = file.readAll();
		file.close();
		const auto object = QJsonDocument::fromJson(data).object();
		if (object.isEmpty() == false)
		{
			// пароль забирается один раз, файл с ним сразу стирается
			QFile::remove(file.fileName());
			m_timer->stop();
			if (object.contains(QStringLiteral("error")))
			{
				m_active = false;
				Q_EMIT failed(object.value(QStringLiteral("error")).toString());
				return;
			}
			Info info;
			info.user = object.value(QStringLiteral("user")).toString();
			info.password = object.value(QStringLiteral("password")).toString();
			info.share = object.value(QStringLiteral("share")).toString();
			info.computer = object.value(QStringLiteral("computer")).toString();
			for (const auto& address : object.value(QStringLiteral("addresses")).toArray())
			{
				info.addresses.append(address.toString());
			}
			Q_EMIT ready(info);
			return;
		}
	}
	if (m_waited > 90000)
	{
		m_timer->stop();
		m_active = false;
		Q_EMIT failed(QStringLiteral("помощник не ответил за 90 секунд — папка не открыта"));
	}
}



void ShareHost::stop()
{
	if (m_active == false || m_stopping)
	{
		return;
	}
	m_stopping = true;
	QFile stop(stateDirectory() + QStringLiteral("/stop"));
	if (stop.open(QIODevice::WriteOnly))
	{
		stop.close();
	}
	m_waited = 0;
	m_timer->stop();
	disconnect(m_timer, nullptr, this, nullptr);
	connect(m_timer, &QTimer::timeout, this, &ShareHost::pollClosed);
	m_timer->start();
}



void ShareHost::pollClosed()
{
	m_waited += m_timer->interval();
	// закрыто, когда помощник удалил файл состояния
	if (hasLeftovers() == false)
	{
		m_timer->stop();
		m_active = false;
		m_stopping = false;
		Q_EMIT stopped();
	}
	else if (m_waited > 30000)
	{
		m_timer->stop();
		m_active = false;
		m_stopping = false;
		Q_EMIT failed(QStringLiteral("папка не закрылась за 30 секунд: нажмите «Закрыть доступ» ещё раз"));
	}
}



void ShareHost::cleanupLeftovers()
{
	if (launch(QStringLiteral("cleanup"), {}) == false)
	{
		Q_EMIT failed(QStringLiteral("не получены права администратора — остатки не убраны"));
		return;
	}
	m_active = true;
	m_stopping = true;
	m_waited = 0;
	disconnect(m_timer, nullptr, this, nullptr);
	connect(m_timer, &QTimer::timeout, this, &ShareHost::pollClosed);
	m_timer->start();
}
