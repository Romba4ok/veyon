#include "HostCrypto.h"

#include <QCryptographicHash>
#include <QMessageAuthenticationCode>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QStringList>
#include <QUrl>

#include <algorithm>
#include <array>
#include <vector>

namespace HostCrypto
{

static QByteArray hmac(const QByteArray& key, const QByteArray& msg)
{
	return QMessageAuthenticationCode::hash(msg, key, QCryptographicHash::Sha256);
}

QByteArray canon(const QString& path, const QMap<QString, QString>& params)
{
	QStringList parts;
	for (auto it = params.constBegin(); it != params.constEnd(); ++it) // QMap уже по алфавиту (по кодовым единицам)
		if (it.key() != QLatin1String("s"))
			parts << it.key() + QLatin1Char('=') + it.value();
	return (path + QLatin1Char('\n') + parts.join(QLatin1Char('&'))).toUtf8();
}

QString sign(const QString& keyHex, const QString& path, const QMap<QString, QString>& params)
{
	return QString::fromLatin1(hmac(keyHex.toUtf8(), canon(path, params)).toHex());
}

bool parseQuery(const QString& query, QMap<QString, QString>& out)
{
	out.clear();
	if (query.isEmpty())
		return true;
	for (const QString& part : query.split(QLatin1Char('&')))
	{
		const int eq = part.indexOf(QLatin1Char('='));
		const QString k = QUrl::fromPercentEncoding((eq < 0 ? part : part.left(eq)).toUtf8());
		const QString v = eq < 0 ? QString() : QUrl::fromPercentEncoding(part.mid(eq + 1).toUtf8());
		if (out.contains(k))
			return false;
		out.insert(k, v);
	}
	return true;
}

bool equalHex(const QString& a, const QString& b)
{
	if (a.size() != b.size())
		return false;
	int diff = 0;
	for (int i = 0; i < a.size(); ++i)
		diff |= a.at(i).unicode() ^ b.at(i).unicode();
	return diff == 0;
}

Guard::Guard(qint64 maxn) : m_maxn(maxn), m_floor(maxn ? maxn + 1'000'000 : 0), m_pruned(maxn) {}

bool Guard::accept(qint64 n)
{
	if (n <= std::max(m_floor, m_maxn - Window) || m_seen.contains(n))
		return false;
	m_seen.insert(n);
	m_maxn = std::max(m_maxn, n);
	if (m_maxn - m_pruned > 5'000'000)
	{
		QSet<qint64> keep;
		for (qint64 x : std::as_const(m_seen))
			if (x > m_maxn - Window)
				keep.insert(x);
		m_seen = keep;
		m_pruned = m_maxn;
	}
	return true;
}

// ---- большие числа: 2048 бит, умножение Монтгомери ----

namespace
{
constexpr int N = 64; // 32-битных слов
using Big = std::array<quint32, N>;

const char* PrimeHex =
	"ffffffffffffffffc90fdaa22168c234c4c6628b80dc1cd129024e088a67cc74"
	"020bbea63b139b22514a08798e3404ddef9519b3cd3a431b302b0a6df25f1437"
	"4fe1356d6d51c245e485b576625e7ec6f44c42e9a637ed6b0bff5cb6f406b7ed"
	"ee386bfb5a899fa5ae9f24117c4b1fe649286651ece45b3dc2007cb8a163bf05"
	"98da48361c55d39a69163fa8fd24cf5f83655d23dca3ad961c62f356208552bb"
	"9ed529077096966d670c354e4abc9804f1746c08ca18217c32905e462e36ce3b"
	"e39e772c180e86039b2783a2ec07a28fb5c55df06f4c52c9de2bcbf695581718"
	"3995497cea956ae515d2261898fa051015728e5a8aacaa68ffffffffffffffff";

Big fromBytes(const QByteArray& be) // big-endian, не длиннее 256 байт
{
	Big r{};
	for (int i = 0; i < be.size(); ++i)
	{
		const int bit = (be.size() - 1 - i); // номер байта с конца
		r[bit / 4] |= quint32(quint8(be[i])) << (8 * (bit % 4));
	}
	return r;
}

QByteArray toBytes(const Big& a) // 256 байт big-endian
{
	QByteArray out(N * 4, 0);
	for (int w = 0; w < N; ++w)
		for (int b = 0; b < 4; ++b)
			out[N * 4 - 1 - (w * 4 + b)] = char((a[w] >> (8 * b)) & 0xff);
	return out;
}

int cmp(const Big& a, const Big& b)
{
	for (int i = N - 1; i >= 0; --i)
		if (a[i] != b[i])
			return a[i] < b[i] ? -1 : 1;
	return 0;
}

quint32 subInPlace(Big& a, const Big& b) // a -= b, возвращает заём
{
	qint64 borrow = 0;
	for (int i = 0; i < N; ++i)
	{
		const qint64 d = qint64(a[i]) - b[i] - borrow;
		a[i] = quint32(d);
		borrow = d < 0 ? 1 : 0;
	}
	return quint32(borrow);
}

const Big& prime()
{
	static const Big p = fromBytes(QByteArray::fromHex(PrimeHex));
	return p;
}

struct Mont
{
	Big p, r2;
	quint32 n0; // -p^-1 mod 2^32

	Mont()
	{
		p = prime();
		quint32 inv = 1; // p^-1 mod 2^32 итерацией Ньютона
		for (int i = 0; i < 5; ++i)
			inv *= 2 - p[0] * inv;
		n0 = quint32(0 - inv);
		// R^2 mod p: 1, затем 4096 удвоений по модулю p
		Big x{};
		x[0] = 1;
		for (int i = 0; i < 2 * N * 32; ++i)
		{
			quint32 carry = 0;
			for (int w = 0; w < N; ++w)
			{
				const quint32 nc = x[w] >> 31;
				x[w] = (x[w] << 1) | carry;
				carry = nc;
			}
			if (carry || cmp(x, p) >= 0)
				subInPlace(x, p);
		}
		r2 = x;
	}

	// a*b*R^-1 mod p (CIOS)
	Big mul(const Big& a, const Big& b) const
	{
		std::array<quint32, N + 2> t{};
		for (int i = 0; i < N; ++i)
		{
			quint64 c = 0;
			for (int j = 0; j < N; ++j)
			{
				const quint64 s = quint64(t[j]) + quint64(a[j]) * b[i] + c;
				t[j] = quint32(s);
				c = s >> 32;
			}
			quint64 s = quint64(t[N]) + c;
			t[N] = quint32(s);
			t[N + 1] = quint32(s >> 32);
			const quint32 m = t[0] * n0;
			s = quint64(t[0]) + quint64(m) * p[0];
			c = s >> 32;
			for (int j = 1; j < N; ++j)
			{
				s = quint64(t[j]) + quint64(m) * p[j] + c;
				t[j - 1] = quint32(s);
				c = s >> 32;
			}
			s = quint64(t[N]) + c;
			t[N - 1] = quint32(s);
			t[N] = t[N + 1] + quint32(s >> 32);
		}
		Big r;
		std::copy(t.begin(), t.begin() + N, r.begin());
		if (t[N] || cmp(r, p) >= 0)
			subInPlace(r, p);
		return r;
	}

	// base^exp mod p; exp — big-endian байты
	Big pow(const Big& base, const QByteArray& exp) const
	{
		Big one{};
		one[0] = 1;
		Big acc = mul(one, r2); // 1 в форме Монтгомери
		const Big b = mul(base, r2);
		for (int i = 0; i < exp.size(); ++i)
			for (int bit = 7; bit >= 0; --bit)
			{
				acc = mul(acc, acc);
				if ((quint8(exp[i]) >> bit) & 1)
					acc = mul(acc, b);
			}
		return mul(acc, one); // из формы Монтгомери
	}
};

const Mont& mont()
{
	static const Mont m;
	return m;
}

QString hexTrim(const QByteArray& be)
{
	QString h = QString::fromLatin1(be.toHex());
	int i = 0;
	while (i < h.size() - 1 && h[i] == QLatin1Char('0'))
		++i;
	return h.mid(i);
}
}

QString dhPublic(const QByteArray& secret)
{
	Big two{};
	two[0] = 2;
	return hexTrim(toBytes(mont().pow(two, secret)));
}

DhKey dhKeypair()
{
	QByteArray x(32, 0);
	for (;;)
	{
		for (int i = 0; i < 32; i += 4)
		{
			const quint32 v = QRandomGenerator::system()->generate();
			memcpy(x.data() + i, &v, 4);
		}
		if (x.left(31).count(char(0)) < 31 || quint8(x[31]) >= 2) // показатель не меньше 2
			break;
	}
	return {x, dhPublic(x)};
}

QByteArray dhSecret(const QByteArray& secret, const QString& peerHex)
{
	static const QRegularExpression rx(QStringLiteral("^[1-9a-f][0-9a-f]{0,511}$"));
	if (!rx.match(peerHex).hasMatch())
		return {};
	const QByteArray be = QByteArray::fromHex((peerHex.size() % 2 ? "0" + peerHex.toLatin1() : peerHex.toLatin1()));
	const Big y = fromBytes(be);
	Big one{};
	one[0] = 1;
	Big pm1 = prime();
	subInPlace(pm1, one);
	if (cmp(y, one) <= 0 || cmp(y, pm1) >= 0)
		return {};
	return toBytes(mont().pow(y, secret));
}

// ---- сопряжение ----

QString pairT(const QString& pairId, const QString& nh, const QString& A, const QString& B)
{
	return QStringLiteral("caspian-pair-v1|%1|%2|%3|%4").arg(pairId, nh, A, B);
}

QByteArray pairMk(const QByteArray& S, const QString& code, const QString& T)
{
	return hmac(S, ("mk|" + code + "|" + T).toUtf8());
}

QString pairProof(const QByteArray& mk, const QString& T)
{
	return QString::fromLatin1(hmac(mk, ("board|" + T).toUtf8()).toHex());
}

void pairWrap(const QByteArray& mk, const QString& T, const QString& hostId, const QByteArray& K, QString& ct, QString& tag)
{
	const QByteArray w = hmac(mk, ("wrap|" + T).toUtf8());
	QByteArray c(K.size(), 0);
	for (int i = 0; i < K.size(); ++i)
		c[i] = char(K[i] ^ w[i]);
	ct = QString::fromLatin1(c.toHex());
	tag = QString::fromLatin1(hmac(mk, ("host|" + ct + "|" + T + "|" + hostId).toUtf8()).toHex());
}

QString pairSas(const QByteArray& mk, const QString& T)
{
	const QByteArray h = hmac(mk, ("sas|" + T).toUtf8());
	const quint32 v = (quint32(quint8(h[0])) << 24) | (quint32(quint8(h[1])) << 16) | (quint32(quint8(h[2])) << 8) | quint8(h[3]);
	return QStringLiteral("%1").arg(v % 10000, 4, 10, QLatin1Char('0'));
}

QString mutual(const QString& keyHex, const QString& who, const QString& c, const QString& a)
{
	return QString::fromLatin1(hmac(keyHex.toUtf8(), (who + "|" + c + "|" + a).toUtf8()).toHex());
}

}
