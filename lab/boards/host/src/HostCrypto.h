// Криптография и проверка запросов сервера показа экрана (PROTOCOL.md §2, §2а, §5). Без сети и без окна:
// чистая логика, повторяющая lab/boards/pc/host.py, проверяется общими векторами docs/protocol-vectors.json.
#pragma once

#include <QByteArray>
#include <QMap>
#include <QSet>
#include <QString>

namespace HostCrypto
{

constexpr qint64 Window = 120'000'000; // мкс: окно Guard

// ---- подписанный запрос (§2) ----
// canon = путь + "\n" + "k=v&..." по алфавиту ключей, без s
QByteArray canon(const QString& path, const QMap<QString, QString>& params);
// s = hex HMAC-SHA256(ключ K_hex как UTF-8 строка, canon)
QString sign(const QString& keyHex, const QString& path, const QMap<QString, QString>& params);
// k=v&... -> словарь; значения декодированы ('+' остаётся плюсом); повтор ключа — false
bool parseQuery(const QString& query, QMap<QString, QString>& out);
// сравнение подписей за постоянное время
bool equalHex(const QString& a, const QString& b);

// «номер принимается, если он новее maxN-120 с и ещё не встречался» (как Sign.Guard)
class Guard
{
public:
	explicit Guard(qint64 maxn = 0);
	bool accept(qint64 n);
	qint64 maxn() const { return m_maxn; }

private:
	qint64 m_maxn, m_floor, m_pruned;
	QSet<qint64> m_seen;
};

// ---- DH группа 14 (RFC 3526), §5 ----
struct DhKey
{
	QByteArray secret; // показатель, 32 байта big-endian
	QString pub;       // 2^x mod p, hex строчными без ведущих нулей
};
DhKey dhKeypair();
QString dhPublic(const QByteArray& secret);
// S = пир^x mod p — 256 байт big-endian; пир вне 1 < X < p-1 или не в каноническом виде — пустой результат
QByteArray dhSecret(const QByteArray& secret, const QString& peerHex);

// ---- сопряжение (§5) ----
QString pairT(const QString& pairId, const QString& nh, const QString& A, const QString& B);
QByteArray pairMk(const QByteArray& S, const QString& code, const QString& T);
QString pairProof(const QByteArray& mk, const QString& T);
// K (32 байта) -> ct и tag для ответа /pair/finish
void pairWrap(const QByteArray& mk, const QString& T, const QString& hostId, const QByteArray& K, QString& ct, QString& tag);
QString pairSas(const QByteArray& mk, const QString& T);
// доказательство знания K (§2а): who = "host" или "board"
QString mutual(const QString& keyHex, const QString& who, const QString& c, const QString& a);

}
