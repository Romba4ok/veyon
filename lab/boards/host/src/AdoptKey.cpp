#include "AdoptKey.h"

#include <windows.h>
#include <bcrypt.h>
#include <ncrypt.h>

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMessageAuthenticationCode>

namespace AdoptKey
{

QList<QPair<QString, QString>> privateKeys()
{
	QList<QPair<QString, QString>> keys;
	const auto readable = [](const QString& path) {
		QFile file(path);
		return file.open(QIODevice::ReadOnly) && file.read(64).contains("BEGIN PRIVATE KEY");
	};
	const QString given = qEnvironmentVariable("CASPIAN_ADOPT_KEY");
	if (!given.isEmpty())
	{
		if (readable(given))
			keys.append({QFileInfo(given).dir().dirName(), given});
		return keys;
	}
	const QString root = qEnvironmentVariable("ProgramData", QStringLiteral("C:/ProgramData")) + QStringLiteral("/Veyon/keys/private");
	for (const auto& dir : QDir(root).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
	{
		for (const auto& file : {QStringLiteral("/key"), QStringLiteral("/key.pem")})
		{
			if (readable(root + "/" + dir + file))
			{
				keys.append({dir, root + "/" + dir + file});
				break;
			}
		}
	}
	return keys;
}

QString privateKeyPath(QString* name)
{
	const auto keys = privateKeys();
	if (keys.isEmpty())
		return {};
	if (name)
	{
		QStringList names;
		for (const auto& k : keys)
			names << k.first;
		*name = names.join(QStringLiteral(", "));
	}
	return keys.first().second;
}

QByteArray sign(const QByteArray& pem, const QByteArray& data)
{
	QByteArray base64;
	for (const auto& line : pem.split('\n'))
	{
		const QByteArray t = line.trimmed();
		if (!t.isEmpty() && !t.startsWith("-----"))
			base64 += t;
	}
	QByteArray der = QByteArray::fromBase64(base64);
	if (der.isEmpty() || !pem.contains("BEGIN PRIVATE KEY"))
		return {};

	NCRYPT_PROV_HANDLE provider = 0;
	NCRYPT_KEY_HANDLE key = 0;
	QByteArray result;
	if (NCryptOpenStorageProvider(&provider, MS_KEY_STORAGE_PROVIDER, 0) == ERROR_SUCCESS)
	{
		// без имени ключ не сохраняется в хранилище Windows: живёт только до NCryptFreeObject
		if (NCryptImportKey(provider, 0, NCRYPT_PKCS8_PRIVATE_KEY_BLOB, nullptr, &key, reinterpret_cast<PBYTE>(der.data()), DWORD(der.size()),
							NCRYPT_SILENT_FLAG) == ERROR_SUCCESS)
		{
			QByteArray hash = QCryptographicHash::hash(data, QCryptographicHash::Sha256);
			BCRYPT_PKCS1_PADDING_INFO padding{BCRYPT_SHA256_ALGORITHM};
			DWORD size = 0;
			if (NCryptSignHash(key, &padding, reinterpret_cast<PBYTE>(hash.data()), DWORD(hash.size()), nullptr, 0, &size, BCRYPT_PAD_PKCS1) == ERROR_SUCCESS)
			{
				result.resize(int(size));
				if (NCryptSignHash(key, &padding, reinterpret_cast<PBYTE>(hash.data()), DWORD(hash.size()), reinterpret_cast<PBYTE>(result.data()), size, &size,
								   BCRYPT_PAD_PKCS1) == ERROR_SUCCESS)
					result.resize(int(size));
				else
					result.clear();
			}
			NCryptFreeObject(key);
		}
		NCryptFreeObject(provider);
	}
	der.fill(0); // закрытый ключ в памяти не оставляем
	return result;
}

QString transcript(const QString& nonce, const QString& A, const QString& B, const QString& hostId, const QString& hostName, int port,
				   const QString& addr)
{
	return QStringLiteral("caspian-adopt-v1\n%1\n%2\n%3\n%4\n%5\n%6\n%7").arg(nonce, A, B, hostId, hostName).arg(port).arg(addr);
}

QString deriveKey(const QByteArray& S, const QString& T)
{
	return QString::fromLatin1(QMessageAuthenticationCode::hash("caspian-adopt-k|" + T.toUtf8(), S, QCryptographicHash::Sha256).toHex());
}

QString boardProof(const QString& keyHex, const QString& T)
{
	return QString::fromLatin1(QMessageAuthenticationCode::hash("caspian-adopt-board|" + T.toUtf8(), keyHex.toUtf8(), QCryptographicHash::Sha256).toHex());
}

}
