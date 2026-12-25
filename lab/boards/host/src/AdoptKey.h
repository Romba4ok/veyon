// Привязка доски по ключу, как ПК в Veyon (PROTOCOL.md §5а): в приложении на доске загружен открытый ключ Veyon,
// ПК с парным закрытым ключом подписывает им обмен ключами Диффи-Хеллмана - и доска привязывается без кода.
// Здесь - чистая логика без сети: поиск закрытого ключа, подпись RSA, строка обмена и вывод ключа K.
#pragma once

#include <QByteArray>
#include <QList>
#include <QPair>
#include <QString>

namespace AdoptKey
{

// закрытый ключ Veyon этого ПК: переменная CASPIAN_ADOPT_KEY или %ProgramData%\Veyon\keys\private\<имя>\key
// (первый, который читается). Пусто - ключа нет или к нему нет доступа; name - имя ключа (папка)
QString privateKeyPath(QString* name = nullptr);
// все читаемые закрытые ключи (key или key.pem в каждой папке): доска примет подпись того, чей открытый ключ в ней загружен
QList<QPair<QString, QString>> privateKeys(); // (имя, путь)

// подпись RSA PKCS#1 v1.5 + SHA-256 закрытым ключом PKCS#8 в PEM (так его хранит Veyon); пусто - не вышло
QByteArray sign(const QByteArray& pem, const QByteArray& data);

// строка обмена, которую подписывает ПК и проверяет доска; addr - адрес доски ip:8790, как его видит ПК
QString transcript(const QString& nonce, const QString& A, const QString& B, const QString& hostId, const QString& hostName,
				   int port, const QString& addr);

// K (hex, 64 символа) из общего секрета DH: оба конца получают его сами, по сети он не идёт
QString deriveKey(const QByteArray& S, const QString& T);

// ответ доски: доказывает, что она вывела тот же K
QString boardProof(const QString& keyHex, const QString& T);

}
