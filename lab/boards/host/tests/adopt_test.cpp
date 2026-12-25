// Проверка подписи для привязки по ключу: adopt_test <закрытый ключ PKCS#8 PEM> <файл данных> <файл подписи>
// Подпись затем проверяется openssl (tests/adopt_check.sh) и тем же кодом, что на доске (AdoptCheck.kt в тестах приложения).
// Без аргументов печатает пример K и ответа доски для сверки с Kotlin.
#include "AdoptKey.h"

#include <QFile>

#include <cstdio>

int main(int argc, char** argv)
{
	if (argc < 4)
	{
		const QString T = AdoptKey::transcript("00112233445566778899aabbccddeeff", "a1", "b2", "host1", QStringLiteral("ПК 604"), 8765, "192.168.0.18:8790");
		const QString K = AdoptKey::deriveKey(QByteArray(256, '\x07'), T);
		printf("K=%s\nproof=%s\n", K.toLatin1().constData(), AdoptKey::boardProof(K, T).toLatin1().constData());
		return 0;
	}
	QFile key(QString::fromLocal8Bit(argv[1])), data(QString::fromLocal8Bit(argv[2])), out(QString::fromLocal8Bit(argv[3]));
	if (!key.open(QIODevice::ReadOnly) || !data.open(QIODevice::ReadOnly) || !out.open(QIODevice::WriteOnly))
		return 2;
	const QByteArray sig = AdoptKey::sign(key.readAll(), data.readAll());
	if (sig.isEmpty())
	{
		fprintf(stderr, "подпись не получилась\n");
		return 1;
	}
	out.write(sig);
	return 0;
}
