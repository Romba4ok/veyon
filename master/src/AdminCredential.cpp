// SPDX-License-Identifier: GPL-2.0-or-later

#include <QFile>
#include <QSaveFile>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>

#include "AdminCredential.h"

#ifdef Q_OS_WIN
#include <windows.h>
#include <dpapi.h>
#endif


namespace
{

// поле из того, что Export-Clixml пишет для PSCredential
QString property(const char* name)
{
	QFile file(AdminCredential::filePath());
	if (file.open(QIODevice::ReadOnly) == false)
	{
		return {};
	}

	QXmlStreamReader xml(&file);
	while (xml.atEnd() == false)
	{
		if (xml.readNext() == QXmlStreamReader::StartElement &&
			xml.attributes().value(QStringLiteral("N")) == QLatin1String(name))
		{
			return xml.readElementText();
		}
	}
	return {};
}

}


QString AdminCredential::filePath()
{
	return qEnvironmentVariable("APPDATA") + QStringLiteral("/lab-admin.xml");
}


QString AdminCredential::userName()
{
	const auto name = property("UserName");
	return name.isEmpty() ? QStringLiteral("admin") : name;
}


QString AdminCredential::password()
{
	QString result;
#ifdef Q_OS_WIN
	auto bytes = QByteArray::fromHex(property("Password").toLatin1());
	DATA_BLOB input{DWORD(bytes.size()), reinterpret_cast<BYTE*>(bytes.data())};
	DATA_BLOB output{};
	if (bytes.isEmpty() == false &&
		CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output))
	{
		result = QString(reinterpret_cast<const QChar*>(output.pbData), qsizetype(output.cbData / sizeof(QChar)));
		SecureZeroMemory(output.pbData, output.cbData);
		LocalFree(output.pbData);
	}
#endif
	return result;
}


bool AdminCredential::save(const QString& userName, const QString& password)
{
#ifdef Q_OS_WIN
	DATA_BLOB input{DWORD(password.size() * sizeof(QChar)),
					reinterpret_cast<BYTE*>(const_cast<QChar*>(password.constData()))};
	DATA_BLOB output{};
	if (CryptProtectData(&input, L"", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output) == FALSE)
	{
		return false;
	}
	const auto secret = QByteArray(reinterpret_cast<const char*>(output.pbData), qsizetype(output.cbData)).toHex();
	LocalFree(output.pbData);

	QSaveFile file(filePath());
	if (file.open(QIODevice::WriteOnly) == false)
	{
		return false;
	}

	const auto type = QStringLiteral("System.Management.Automation.PSCredential");
	QXmlStreamWriter xml(&file);
	xml.writeStartElement(QStringLiteral("Objs"));
	xml.writeAttribute(QStringLiteral("Version"), QStringLiteral("1.1.0.1"));
	xml.writeDefaultNamespace(QStringLiteral("http://schemas.microsoft.com/powershell/2004/04"));
	xml.writeStartElement(QStringLiteral("Obj"));
	xml.writeAttribute(QStringLiteral("RefId"), QStringLiteral("0"));
	xml.writeStartElement(QStringLiteral("TN"));
	xml.writeAttribute(QStringLiteral("RefId"), QStringLiteral("0"));
	xml.writeTextElement(QStringLiteral("T"), type);
	xml.writeTextElement(QStringLiteral("T"), QStringLiteral("System.Object"));
	xml.writeEndElement();
	xml.writeTextElement(QStringLiteral("ToString"), type);
	xml.writeStartElement(QStringLiteral("Props"));
	xml.writeStartElement(QStringLiteral("S"));
	xml.writeAttribute(QStringLiteral("N"), QStringLiteral("UserName"));
	xml.writeCharacters(userName);
	xml.writeEndElement();
	xml.writeStartElement(QStringLiteral("SS"));
	xml.writeAttribute(QStringLiteral("N"), QStringLiteral("Password"));
	xml.writeCharacters(QString::fromLatin1(secret));
	xml.writeEndDocument();
	return file.commit();
#else
	Q_UNUSED(userName)
	Q_UNUSED(password)
	return false;
#endif
}
