// Проверка HostCrypto по общим векторам docs/protocol-vectors.json (те же, что у pc/test_host.py и Android).
#include "HostCrypto.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>

using namespace HostCrypto;

static int fails = 0;
static void check(bool ok, const char* what)
{
	QTextStream(stdout) << (ok ? "ok   " : "FAIL ") << what << "\n";
	if (!ok)
		++fails;
}

int main(int argc, char** argv)
{
	QCoreApplication app(argc, argv);
	QFile f(VECTORS_PATH);
	if (!f.open(QIODevice::ReadOnly))
	{
		QTextStream(stdout) << "FAIL нет файла векторов\n";
		return 1;
	}
	const QJsonObject V = QJsonDocument::fromJson(f.readAll()).object();
	auto s = [&](const char* k) { return V.value(k).toString(); };

	const QByteArray a = QByteArray::fromHex(s("a_hex").toLatin1()), b = QByteArray::fromHex(s("b_hex").toLatin1());
	check(dhPublic(a) == s("A"), "A = 2^a mod p");
	check(dhPublic(b) == s("B"), "B = 2^b mod p");
	const QByteArray S = dhSecret(a, s("B")), S2 = dhSecret(b, s("A"));
	check(S.size() == 256 && S == S2, "общий секрет совпадает с двух сторон");
	check(QString::fromLatin1(QCryptographicHash::hash(S, QCryptographicHash::Sha256).toHex()) == s("shared_sha256"), "sha256 секрета из векторов");
	check(dhSecret(a, "1").isEmpty() && dhSecret(a, "0").isEmpty() && dhSecret(a, "").isEmpty() && dhSecret(a, "0a").isEmpty(),
		  "пир 1 / 0 / пусто / ведущий ноль отвергается");
	QString pm1 = QStringLiteral("ffffffffffffffffc90fdaa22168c234c4c6628b80dc1cd129024e088a67cc74020bbea63b139b22514a08798e3404ddef9519b3cd3a431b302b0a6df25f14374fe1356d6d51c245e485b576625e7ec6f44c42e9a637ed6b0bff5cb6f406b7edee386bfb5a899fa5ae9f24117c4b1fe649286651ece45b3dc2007cb8a163bf0598da48361c55d39a69163fa8fd24cf5f83655d23dca3ad961c62f356208552bb9ed529077096966d670c354e4abc9804f1746c08ca18217c32905e462e36ce3be39e772c180e86039b2783a2ec07a28fb5c55df06f4c52c9de2bcbf6955817183995497cea956ae515d2261898fa051015728e5a8aacaa68fffffffffffffffe");
	check(dhSecret(a, pm1).isEmpty(), "пир p-1 отвергается");

	const QString T = pairT(s("pair_id"), s("nh"), s("A"), s("B"));
	check(T == s("T"), "T");
	const QByteArray mk = pairMk(S, s("code"), T);
	check(QString::fromLatin1(mk.toHex()) == s("mk"), "mk");
	check(pairProof(mk, T) == s("proof_board"), "proof");
	QString ct, tag;
	pairWrap(mk, T, s("host_id"), QByteArray::fromHex(s("K").toLatin1()), ct, tag);
	check(ct == s("ct") && tag == s("tag"), "ct и tag");
	check(pairSas(mk, T) == s("sas"), "SAS");

	const QJsonObject rp = V.value("req_params").toObject();
	QMap<QString, QString> params;
	for (auto it = rp.begin(); it != rp.end(); ++it)
		params.insert(it.key(), it.value().toString());
	check(QString::fromUtf8(canon(s("req_path"), params)) == s("req_canon"), "canon запроса");
	check(sign(s("K"), s("req_path"), params) == s("req_sig"), "подпись запроса");
	check(mutual(s("K"), "host", s("resp_c"), s("resp_a")) == s("resp_host_x"), "взаимная проверка host");
	check(mutual(s("K"), "board", s("resp_c"), s("resp_a")) == s("resp_board_x"), "взаимная проверка board");

	QMap<QString, QString> q;
	check(parseQuery("d=a%20b&n=1&p=x+y", q) && q["d"] == "a b" && q["p"] == "x+y", "query: %-коды, плюс остаётся плюсом");
	check(!parseQuery("d=1&d=2", q), "query: повтор ключа — отказ");

	Guard g;
	check(g.accept(1'000'000'000) && !g.accept(1'000'000'000), "Guard: повтор");
	check(g.accept(1'000'000'000 + 5) && !g.accept(1'000'000'000 - Window - 1), "Guard: старше окна");
	Guard g2(5'000'000'000);
	check(!g2.accept(5'000'000'500), "Guard: ниже порога после перезапуска");
	check(g2.accept(5'001'000'001), "Guard: выше порога");

	const DhKey k1 = dhKeypair(), k2 = dhKeypair();
	check(dhSecret(k1.secret, k2.pub) == dhSecret(k2.secret, k1.pub) && !k1.pub.isEmpty(), "случайные ключи согласуются");

	QTextStream(stdout) << (fails ? "ПРОВАЛЕНО: " : "всё верно, ошибок: ") << fails << "\n";
	return fails ? 1 : 0;
}
